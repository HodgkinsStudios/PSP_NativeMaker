#pragma once
#include "psp_nativemaker/scheduler.hpp"
#include <array>
#include <deque>
#include <map>
#include <span>
namespace psp_nativemaker {
template<std::size_t N> struct GeMatrix {
    std::array<float,N> values{};
    unsigned cursor{},written{};
    bool complete()const noexcept{return written==((1u<<N)-1);}
};
struct GeRegisters {
    std::array<std::uint32_t,256> command{};
    std::uint32_t offset{},vertex{},index{};
    std::array<std::uint8_t,1024> palette{};
    std::size_t palette_loaded{};
    std::array<GeMatrix<12>,8> bones{};
    unsigned bone_cursor{};
    GeMatrix<12> world,view,texture_matrix;
    GeMatrix<16> projection;
    GeRegisters(){for(unsigned i=0;i<256;++i)command[i]=i<<24;}
    std::uint32_t data(unsigned op)const{return command.at(op)&0xffffff;}
    std::uint32_t relative(std::uint32_t low)const{return (offset+((data(0x10)&0xf0000)<<8)+low)&0xfffffff;}
};
struct GeImmediateVertex {
    double x{},y{},z{},u{},v{},q{};
    std::uint32_t color{},secondary{},fog{};
};
enum class GeFlushReason : unsigned { Unspecified,EventEnd,EventFault,Stall,CommandFetch,Transfer,Clut,TextureBarrier,ImmediateCommand,EndSignalFinish,Budget,GroupLimit,SourceHazard,ScalarDraw,Count };
class GeBackend {
public:
    virtual ~GeBackend()=default;
    // Optional command-event-local batching. No pending guest writes may
    // survive flush/end, including exceptions or scheduler yields.
    virtual bool wants_batching() const noexcept{return false;}
    // Only after GE proves the complete CLUT source is valid RAM. Backends
    // must own immutable palette snapshots for every queued draw.
    virtual bool defer_validated_ram_clut() noexcept{return false;}
    virtual void begin_batch(){}
    virtual void flush_batch(){}
    virtual void flush_batch(GeFlushReason){flush_batch();}
    virtual void end_batch(){flush_batch();}
    virtual void end_batch(GeFlushReason){end_batch();}
    // Must actually draw or throw an explicit unsupported-state error.
    virtual void draw(psprecomp::GuestMemory &,GeRegisters &,unsigned primitive,unsigned count)=0;
    virtual void draw_immediate(psprecomp::GuestMemory &,const GeRegisters &,unsigned primitive,std::uint32_t flags,std::span<const GeImmediateVertex>);
};
class Ge:public std::enable_shared_from_this<Ge> {
public:
    enum class Status:std::uint32_t {Complete,Queued,Drawing,Stalled,Paused};
    Ge(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<Scheduler>);
    const GeRegisters &registers()const{return regs_;}
    void set_backend(std::shared_ptr<GeBackend> backend){backend_=std::move(backend);}
    void install_imports(const std::shared_ptr<Ge>&);
private:
    struct Return {std::uint32_t pc,offset;};
    struct Callback {std::uint32_t signal{},signal_arg{},finish{},finish_arg{},gp{};std::uint64_t generation{};};
    struct List {std::uint32_t pc,stall;Status status=Status::Queued;std::array<Return,2> stack{};unsigned depth{};std::uint32_t signal_stack{},signal_stack_count{};bool started{};bool finished{},signaled{},awaiting_finish{};std::uint32_t token{},cb=0xffffffffu;std::uint64_t cb_generation{};
        unsigned imm_prim=7,imm_pending{},imm_total{};std::uint32_t imm_flags{};std::array<GeImmediateVertex,3> imm{};
    };
    psprecomp::Runtime &rt_;std::shared_ptr<VirtualClock> clock_;std::weak_ptr<Scheduler> scheduler_;
    GeRegisters regs_;std::shared_ptr<GeBackend> backend_;std::map<std::uint32_t,List> lists_;std::deque<std::uint32_t> queue_;std::uint32_t next_id_=1;bool armed_{},paused_{},finish_handler_{};
    std::array<std::optional<Callback>,16> callbacks_{};std::uint64_t callback_generation_{};
    std::uint32_t set_callback(std::uint32_t,std::uint32_t);
    std::uint32_t unset_callback(std::uint32_t);
    bool queue_callback(std::uint32_t,bool);
    void finish_list(std::uint32_t);
    bool valid(std::uint32_t)const;
    std::uint32_t enqueue(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,bool);
    std::uint32_t update(std::uint32_t,std::uint32_t);
    std::uint32_t sync(std::uint32_t,std::uint32_t,bool);
    std::uint32_t stop_lists(std::uint32_t,std::uint32_t);
    std::uint32_t resume();
    std::uint32_t dequeue(std::uint32_t);
    void finish_immediate(List&);void submit_immediate(List&,std::uint32_t);
    void arm();void process();GeFlushReason process_commands(bool batch);
};
std::shared_ptr<Ge> install_ge(psprecomp::Runtime &,const std::shared_ptr<VirtualClock>&,const std::shared_ptr<Scheduler>&);
}
