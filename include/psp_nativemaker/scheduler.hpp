#pragma once
#include "psp_nativemaker/clock.hpp"
#include "psp_nativemaker/partition.hpp"
#include "psp_nativemaker/sync.hpp"
#include <map>
#include <deque>
#include <array>
#include <functional>
#include <tuple>
#include <optional>
#include <variant>
namespace psp_nativemaker {
// Cooperative host dispatcher with bounded generated basic blocks. Guest time
// is deterministic but the cost model is experimental, not cycle accurate.
class Scheduler {
public:
    enum class Result { Complete, Budget, Deadlock, Fault };
    enum class State { Dormant, Ready, Running, Waiting };
    Scheduler(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<SyncObjects>,std::uint32_t stack_begin,std::uint32_t stack_end);
    Scheduler(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<SyncObjects>,std::shared_ptr<Partition>);
    std::uint32_t adopt_allocated_entry(const psprecomp::AllegrexContext &,std::uint32_t priority,std::uint32_t stack_size,std::span<const std::uint8_t> args);
    std::uint32_t adopt(const psprecomp::AllegrexContext &,std::uint32_t priority);
    // Caller reserves this entry stack outside the scheduler allocation arena.
    std::uint32_t adopt_entry(const psprecomp::AllegrexContext &,std::uint32_t priority,Block,std::span<const std::uint8_t> args);
    Result run(std::uint64_t slices,std::uint32_t blocks=64,std::uint32_t micros=1);
    void install_imports(const std::shared_ptr<Scheduler> &);
    std::optional<psprecomp::AllegrexContext> context(std::uint32_t id) const;
    std::uint32_t current() const noexcept {return current_;}
    // Owner of host-adopted threads is the loaded entry module; guest-created
    // threads inherit their creating thread's owner (not the currently executing PC).
    void set_module_owner_resolver(std::function<std::uint32_t(std::uint32_t)> resolver){module_owner_resolver_=std::move(resolver);}
    std::uint32_t current_module_uid() const noexcept;
    // Host diagnostics only; snapshots are copies, valid at dispatch boundaries.
    struct ThreadSnapshot {
        std::uint32_t id{},pc{},entry{},priority{},wait_target{};
        State state{};
        std::string_view wait_kind;
        std::uint64_t run_us{};
        std::optional<std::uint64_t> deadline;
        bool suspended{},callback_active{},native_call_active{};
    };
    [[nodiscard]] std::vector<ThreadSnapshot> snapshot_threads() const;
    // Diagnostics distinguish a blocked import's provisional value from the
    // final result delivered when the wait completes.
    [[nodiscard]] bool current_wait_pending() const noexcept;
    using WaitObserver=std::function<void(std::uint32_t,std::string_view,std::uint32_t,std::uint32_t)>;
    void set_wait_observer(WaitObserver observer){wait_observer_=std::move(observer);}
    // Host-side events run in timestamp/priority/insertion order at dispatch boundaries.
    // Serialize all calls on the scheduler host thread; events may not run it recursively.
    using EventAction=std::function<void(Scheduler &)>;
    std::uint64_t schedule_event(std::uint64_t when,EventAction action,std::uint32_t priority=32,bool passive=false);
    bool cancel_event(std::uint64_t token);
    std::uint64_t guest_time() const noexcept {return clock_->now();}
    std::uint32_t notify_callback(std::uint32_t id,std::uint32_t arg);
    std::uint32_t wake_thread(std::uint32_t id);
    bool has_callback(std::uint32_t id) const {return callbacks_.contains(id);}
    std::uint32_t current_priority() const;
    // Host requests notification only; the guest exit callback decides when to exit.
    std::uint32_t request_exit_callback();
    bool exited() const noexcept {return exited_;}
    bool references_code(std::uint32_t begin,std::uint32_t end) const noexcept;
    struct InterruptCall { std::uint32_t entry{},gp{},arg0{},arg1{},arg2{}; std::function<void()> on_return{}; };
    using InterruptResolver=std::function<std::optional<InterruptCall>()>;
    bool queue_interrupt(InterruptResolver);
    std::uint32_t suspend_interrupts();
    void resume_interrupts(std::uint32_t token);
    bool in_interrupt() const noexcept {return irq_ctx_.has_value();}
    bool interrupts_enabled() const noexcept {return irq_enabled_&&!in_interrupt();}
    // Same-thread guest subroutine for service-owned callback ABIs. Original
    // import return context is saved after the generated wrapper retires.
    struct NativeCall {std::uint32_t entry{},gp{};std::array<std::uint32_t,5> args{};unsigned arg_count=3;};
    using NativeCallResult=std::variant<std::uint32_t,NativeCall>;
    using NativeCallComplete=std::function<NativeCallResult(std::uint32_t)>;
    bool call_native(NativeCall,NativeCallComplete,std::function<void()> cancel={});
    // A service poll returns nullopt until completion or a guest return code.
    using ExternalPoll=std::function<std::optional<std::uint32_t>()>;
    std::uint32_t wait_external(std::uint32_t object,ExternalPoll poll,bool callbacks,std::optional<std::uint64_t> deadline={});
private:
    enum class Wait { None, Delay, Sleep, End, Sema, Event, External, Mutex, Fpl };
    struct Mutex { std::uint32_t attr{},initial{},count{},owner{}; std::array<std::uint8_t,32> name{}; };
    std::map<std::uint32_t,Mutex> mutexes_;
    struct FixedPool {std::uint32_t attr,block_size,stride,address,allocation;std::array<std::uint8_t,32> name;std::vector<bool> used;std::uint32_t free_count;};
    std::map<std::uint32_t,FixedPool> pools_;
    struct MessagePipe {
        std::uint32_t attr,capacity,address,allocation,read_offset{},used{};
        std::array<std::uint8_t,32> name;
    };
    std::map<std::uint32_t,MessagePipe> pipes_;
    std::uint32_t try_pipe(std::uint32_t id,std::uint32_t data,std::uint32_t size,
                           std::uint32_t mode,std::uint32_t result,bool send);
    std::uint32_t acquire_fpl(std::uint32_t id,std::uint32_t out);
    std::uint32_t acquire_mutex(std::uint32_t id,std::uint32_t count,std::uint32_t owner);
    struct Callback { std::uint32_t owner{},entry{},gp{},common{},count{},arg{}; std::array<std::uint8_t,32> name{}; };
    struct Continuation { psprecomp::AllegrexContext ctx; State state; std::uint64_t order; std::uint32_t callback; };
    struct DirectContinuation {NativeCall call;NativeCallComplete complete;std::function<void()> cancel;std::optional<psprecomp::AllegrexContext> caller;};
    struct Thread { psprecomp::AllegrexContext ctx{}; State state=State::Dormant; std::uint32_t entry{},module_uid{},priority{},stack{},wakes{},initial_priority{},initial_gp{},attr=0x80000000u,releases{}; std::array<std::uint8_t,32> name{}; std::uint64_t run_time{}; std::uint64_t order{}; Wait wait=Wait::None; std::uint32_t target{},value{},mode{},out{},timeout{}; std::optional<std::uint64_t> deadline; bool remove{},auto_remove{},suspended{},callback_wait{},callback_check{}; std::optional<Continuation> continuation; std::optional<DirectContinuation> direct; ExternalPoll external_poll; std::uint32_t exit_status=0x800201a2; };
    psprecomp::Runtime &rt_; std::shared_ptr<VirtualClock> clock_; std::shared_ptr<SyncObjects> sync_; std::shared_ptr<Partition> stacks_; std::map<std::uint32_t,Thread> threads_; std::uint32_t current_{}; std::uint64_t order_{}; std::uint32_t dispatch_owner_{}; std::map<std::uint32_t,Callback> callbacks_;
    std::function<std::uint32_t(std::uint32_t)> module_owner_resolver_;
    struct Event {EventAction action;bool passive{};};
    std::map<std::tuple<std::uint64_t,std::uint32_t,std::uint64_t>,Event> events_;
    std::uint64_t event_token_{}; bool running_{}; bool exited_{}; std::uint32_t exit_callback_{};
    bool irq_enabled_=true; std::uint32_t irq_owner_{},irq_stack_{};
    std::deque<InterruptResolver> pending_irqs_;
    std::optional<psprecomp::AllegrexContext> irq_ctx_;
    std::function<void()> irq_return_action_;
    bool service_interrupt(std::uint32_t blocks,std::uint32_t micros);
    std::uint32_t pending_callback(std::uint32_t) const;
    bool begin_callback(std::uint32_t,Thread &);
    void end_callback(Thread &,std::uint32_t);
    bool enter_direct(Thread &,psprecomp::AllegrexContext &);
    bool return_direct(Thread &,psprecomp::AllegrexContext &);
    void ready(Thread &); void finish(Thread &,bool,std::uint32_t); void service_waiters();
    bool block(Thread &,Wait,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
    WaitObserver wait_observer_;
    void wake(Thread &,std::uint32_t);
    [[nodiscard]] bool waiting_on(const Thread&,Wait,std::uint32_t) const;
    std::uint32_t count_waiters(Wait,std::uint32_t) const;
    void cancel_waiters(Wait,std::uint32_t,std::uint32_t pattern);
    static std::string_view wait_name(Wait) noexcept;
};
std::shared_ptr<Scheduler> install_scheduler(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<SyncObjects>,std::uint32_t stack_begin,std::uint32_t stack_end);
std::shared_ptr<Scheduler> install_scheduler(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<SyncObjects>,std::shared_ptr<Partition>);
}
