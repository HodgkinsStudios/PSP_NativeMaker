#include "psp_nativemaker/scheduler.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <vector>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t bad_ptr=0x800200d3, bad_arg=0x800200d2, bad_attr=0x80020191, bad_prio=0x80020193, bad_stack=0x80020194, unknown=0x80020198, dormant=0x800201a2, not_dormant=0x800201a4, timed_out=0x800201a8, deleted=0x800201b5, no_mem=0x80020190, sema_empty=0x800201ad, event_miss=0x800201af, sentinel=0xfffffff0, interrupt_return=0xffffffd0, callback_return=0xffffffe0,direct_return=0xffffffc0, unknown_cb=0x800201a1;
constexpr std::uint32_t no_fill_stack=0x00100000u, clear_stack=0x00200000u, low_stack=0x00400000u;
bool ptr(psprecomp::Runtime &r,std::uint32_t p){return p&&(p&3)==0&&r.memory().contains(p,4);}
bool name_ok(psprecomp::Runtime &r,std::uint32_t p){if(!p)return false;for(unsigned i=0;i<32;++i){if(std::uint64_t(p)+i>0xffffffffull||!r.memory().contains(p+i,1))return false;if(!r.memory().load8(p+i))return true;}return true;}
std::array<std::uint8_t,32> read_name(psprecomp::Runtime &r,std::uint32_t p){std::array<std::uint8_t,32> result{};for(unsigned i=0;i<31;++i){auto v=r.memory().load8(p+i);if(!v)break;result[i]=v;}return result;}
// PSP status ABI fields are explicitly serialized, never host struct memcpy.
template<std::size_t N> void word(std::array<std::uint8_t,N>& b,std::size_t offset,std::uint32_t v){for(unsigned j=0;j<4;++j)b.at(offset+j)=static_cast<std::uint8_t>(v>>(8*j));}
template<std::size_t N> std::uint32_t write_status(psprecomp::Runtime &r,std::uint32_t p,const std::array<std::uint8_t,N>& data){if(!ptr(r,p))return bad_ptr;auto wanted=r.memory().load32(p);if(wanted<4||wanted>N)return 0x800201bcu;if(!r.memory().contains(p,wanted))return bad_ptr;r.memory().copy_in(p,std::span(data.data(),wanted));return 0;}
// PSP user thread stack layout: metadata, arguments, initial frame.
// Native return uses the existing scheduler sentinel rather than guest code.
bool valid_stack(psprecomp::Runtime &r,Block b,std::size_t n){
    return !(b.address&15)&&!(b.size&15)&&b.size>=512&&n<=b.size-336&&std::uint64_t(b.address)+b.size<=0xffffffffull&&r.memory().contains(b.address,b.size);
}
void prepare_stack(psprecomp::Runtime &r,psprecomp::AllegrexContext &c,Block b,std::uint32_t uid,std::span<const std::uint8_t> args,std::uint32_t attr=0){
    const auto k=b.address+b.size-256u;
    const auto arg=(k-static_cast<std::uint32_t>(args.size()))&~15u;
    auto &m=r.memory();if(!(attr&no_fill_stack)){std::vector<std::uint8_t> fill(b.size,0xff);m.copy_in(b.address,fill);}
    std::array<std::uint8_t,256> zero{};m.copy_in(k,zero);
    m.store32(b.address,uid);m.store32(k+0xc0,uid);m.store32(k+0xc8,b.address);
    m.store32(k+0xf8,0xffffffffu);m.store32(k+0xfc,0xffffffffu);
    if(!args.empty())m.copy_in(arg,args);
    c.gpr[26]=k;c.gpr[29]=arg-64;c.gpr[30]=c.gpr[29];c.gpr[31]=sentinel;
    c.gpr[4]=static_cast<std::uint32_t>(args.size());c.gpr[5]=args.empty()?0:arg;
}
bool prio(std::uint32_t p){return p>=8&&p<=119;}
std::uint64_t deadline(std::uint64_t now,std::uint32_t delta){return now+std::min<std::uint64_t>(delta,std::numeric_limits<std::uint64_t>::max()-now);}
}
Scheduler::Scheduler(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<SyncObjects> s,std::uint32_t b,std::uint32_t e):Scheduler(r,std::move(c),std::move(s),std::make_shared<Partition>(b,e,r.uid_source())){}
Scheduler::Scheduler(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<SyncObjects> s,std::shared_ptr<Partition> p):rt_(r),clock_(std::move(c)),sync_(std::move(s)),stacks_(std::move(p)){
    if(!clock_||!sync_||!stacks_||!stacks_->uses(r.uid_source()))throw std::invalid_argument("Invalid scheduler partition ownership");
    auto b=stacks_->bounds();if(b.address<0x08800000u||std::uint64_t(b.address)+b.size>0x08000000ull+r.memory().size())throw std::invalid_argument("Invalid scheduler stack arena");
    r.enable_scheduled_execution();
}
void Scheduler::ready(Thread &t){t.state=State::Ready;t.order=++order_;t.wait=Wait::None;t.deadline.reset();t.callback_wait=false;t.external_poll={};}
void Scheduler::finish(Thread &t,bool remove,std::uint32_t status){
    if(!mutexes_.empty())for(const auto &[id,thread]:threads_)if(&thread==&t){for(auto &[mid,m]:mutexes_)if(m.owner==id){m.owner=0;m.count=0;}break;}
if(t.direct){auto cancel=std::move(t.direct->cancel);t.direct.reset();if(cancel)cancel();}t.state=State::Dormant;t.wait=Wait::None;t.deadline.reset();t.remove=remove||t.auto_remove;t.suspended=false;t.callback_wait=false;t.callback_check=false;t.continuation.reset();t.external_poll={};t.exit_status=status;for(auto it=callbacks_.begin();it!=callbacks_.end();){auto owner=threads_.find(it->second.owner);if(owner!=threads_.end()&& &owner->second==&t)it=callbacks_.erase(it);else ++it;}if(current_&& &t==&threads_.at(current_)){dispatch_owner_=0;if(irq_owner_==current_){irq_owner_=0;irq_enabled_=true;}}}
std::uint32_t Scheduler::adopt(const psprecomp::AllegrexContext &ctx,std::uint32_t priority){if(exited_||!prio(priority)||!rt_.has_function(ctx.pc))return bad_arg;auto id=rt_.uid_source()->allocate();if(!id)return no_mem;Thread t;t.ctx=ctx;t.priority=t.initial_priority=priority;t.initial_gp=ctx.gpr[28];t.entry=ctx.pc;t.module_uid=module_owner_resolver_?module_owner_resolver_(ctx.pc):0;ready(t);threads_.emplace(id,t);return id;}
std::uint32_t Scheduler::adopt_entry(const psprecomp::AllegrexContext &ctx,std::uint32_t priority,Block stack,std::span<const std::uint8_t> args){
    if(!valid_stack(rt_,stack,args.size()))return bad_stack;
    const auto id=adopt(ctx,priority);if(id>=0x80000000u)return id;
    prepare_stack(rt_,threads_.at(id).ctx,stack,id,args);return id;
}
std::uint32_t Scheduler::adopt_allocated_entry(const psprecomp::AllegrexContext &ctx,std::uint32_t priority,std::uint32_t size,std::span<const std::uint8_t> args){
    if(size<512||size>0x1000000)return bad_stack;
    auto uid=stacks_->allocate(size,Allocation::High,0,BlockOwner::ThreadStack);if(!uid)return no_mem;
    const auto b=stacks_->block(*uid,BlockOwner::ThreadStack);
    if(!b||!valid_stack(rt_,*b,args.size())){stacks_->release(*uid,BlockOwner::ThreadStack);return bad_stack;}
    const auto id=adopt_entry(ctx,priority,*b,args);
    if(id>=0x80000000u){stacks_->release(*uid,BlockOwner::ThreadStack);return id;}
    auto &t=threads_.at(id);t.stack=*uid;t.auto_remove=true;return id;
}
std::optional<psprecomp::AllegrexContext> Scheduler::context(std::uint32_t id) const {auto i=threads_.find(id);if(i==threads_.end())return {};return i->second.ctx;}
std::uint32_t Scheduler::current_module_uid() const noexcept {auto i=threads_.find(current_);return i==threads_.end()?0:i->second.module_uid;}
bool Scheduler::block(Thread &t,Wait w,std::uint32_t id,std::uint32_t value,std::uint32_t mode,std::uint32_t out,std::uint32_t timeout){
    if(!interrupts_enabled()||t.continuation||(timeout&&!ptr(rt_,timeout)))return false;
    t.state=State::Waiting;t.wait=w;t.target=id;t.value=value;t.mode=mode;t.out=out;t.timeout=timeout;t.order=++order_;
    t.deadline=timeout?std::optional<std::uint64_t>(deadline(clock_->now(),rt_.memory().load32(timeout))):std::nullopt;return true;
}
std::string_view Scheduler::wait_name(Wait w) noexcept {
    switch(w){case Wait::None:return "none";case Wait::Delay:return "delay";case Wait::Sleep:return "sleep";case Wait::End:return "end";case Wait::Sema:return "sema";case Wait::Event:return "event";case Wait::External:return "external";case Wait::Mutex:return "mutex";case Wait::Fpl:return "fpl";}return "unknown";
}
bool Scheduler::current_wait_pending() const noexcept {
    auto it=threads_.find(current_);
    return it!=threads_.end()&&it->second.state==State::Waiting&&!in_interrupt();
}
void Scheduler::wake(Thread &t,std::uint32_t result){
    if(wait_observer_)for(const auto &[id,thread]:threads_)if(&thread==&t){wait_observer_(id,wait_name(t.wait),t.target,result);break;}
    if(t.timeout&&t.deadline)rt_.memory().store32(t.timeout,static_cast<std::uint32_t>(*t.deadline>clock_->now()?*t.deadline-clock_->now():0));
    if(t.callback_wait)t.callback_check=true;
    ++t.releases;
    if(t.continuation&&t.continuation->state==State::Waiting){t.continuation->ctx.set_gpr(2,result);t.continuation->state=State::Ready;t.continuation->order=++order_;t.wait=Wait::None;t.deadline.reset();t.callback_wait=false;t.external_poll={};}
    else {t.ctx.set_gpr(2,result);ready(t);}
}
bool Scheduler::waiting_on(const Thread&t,Wait w,std::uint32_t id) const {
    return !t.remove&&t.wait==w&&t.target==id&&(t.state==State::Waiting||(t.continuation&&t.continuation->state==State::Waiting));
}
std::uint32_t Scheduler::count_waiters(Wait w,std::uint32_t id) const {
    std::uint32_t count=0;for(const auto &[uid,t]:threads_)if(waiting_on(t,w,id))++count;return count;
}
void Scheduler::cancel_waiters(Wait w,std::uint32_t id,std::uint32_t pattern){
    // Keep callback continuations and suspended state; wake() updates the
    // saved caller context rather than interrupting a running callback.
    for(auto &[uid,t]:threads_)if(waiting_on(t,w,id)){
        if(w==Wait::Event&&t.out)rt_.memory().store32(t.out,pattern);
        wake(t,0x800201a9u);
    }
}
std::uint64_t Scheduler::schedule_event(std::uint64_t when,EventAction action,std::uint32_t priority,bool passive){
    if(!action||event_token_==std::numeric_limits<std::uint64_t>::max())throw std::invalid_argument("Invalid scheduler event");
    const auto token=++event_token_;events_.emplace(std::make_tuple(std::max(when,clock_->now()),priority,token),Event{std::move(action),passive});return token;
}
bool Scheduler::cancel_event(std::uint64_t token){for(auto i=events_.begin();i!=events_.end();++i)if(std::get<2>(i->first)==token){events_.erase(i);return true;}return false;}
std::uint32_t Scheduler::notify_callback(std::uint32_t id,std::uint32_t arg){auto i=callbacks_.find(id);if(i==callbacks_.end())return unknown_cb;auto &cb=i->second;if(cb.count==0x7fffffffu)return bad_arg;++cb.count;cb.arg=arg;return 0;}
std::uint32_t Scheduler::wake_thread(std::uint32_t id){auto i=threads_.find(id);if(i==threads_.end()||i->second.remove)return unknown;auto &t=i->second;if(t.state==State::Dormant)return dormant;
    if((t.state==State::Waiting||(t.continuation&&t.continuation->state==State::Waiting))&&t.wait==Wait::Sleep)wake(t,0);
    else if(t.wakes!=0x7fffffffu)++t.wakes;else return bad_arg;
    return 0;
}
bool Scheduler::references_code(std::uint32_t begin,std::uint32_t end) const noexcept {
    auto inside=[&](std::uint32_t p){p=psprecomp::GuestMemory::canonical(p);return p>=begin&&p<end;};
    auto context=[&](const psprecomp::AllegrexContext& c){return inside(c.pc)||inside(c.gpr[31]);};
    if(current_&&context(rt_.cpu()))return true;
    for(auto &[id,t]:threads_){if(t.state==State::Dormant||t.remove)continue;
        if(inside(t.entry)||context(t.ctx)||(t.continuation&&context(t.continuation->ctx))||(t.direct&&(inside(t.direct->call.entry)||(t.direct->caller&&context(*t.direct->caller)))))return true;
    }
    for(auto &[id,cb]:callbacks_)if(inside(cb.entry))return true;
    return irq_ctx_&&context(*irq_ctx_);
}
std::uint32_t Scheduler::request_exit_callback(){
    if(exited_||!exit_callback_||!has_callback(exit_callback_))return unknown_cb;
    return notify_callback(exit_callback_,0);
}
std::uint32_t Scheduler::current_priority() const {auto i=threads_.find(current_);return i==threads_.end()?32:i->second.priority;}
std::uint32_t Scheduler::wait_external(std::uint32_t object,ExternalPoll poll,bool callbacks,std::optional<std::uint64_t> deadline){
    if(in_interrupt()||!current_||!poll)return 0x800201a7u;
    auto &t=threads_.at(current_);
    if(!interrupts_enabled()||dispatch_owner_||t.continuation)return 0x800201a7u;
    if(auto value=poll()){if(callbacks&&pending_callback(current_))t.callback_check=true;return *value;}
    if(!block(t,Wait::External,object,0,0,0,0))return 0x800201a7u;
    t.external_poll=std::move(poll);t.callback_wait=callbacks;t.deadline=deadline;return 0;
}
bool Scheduler::call_native(NativeCall call,NativeCallComplete complete,std::function<void()> cancel){
    if(!current_||in_interrupt()||!complete||call.arg_count>call.args.size()||!rt_.has_function(call.entry))return false;
    auto &t=threads_.at(current_);if(t.direct||t.continuation||t.state!=State::Running)return false;
    const auto sp=rt_.cpu().gpr[29];if(sp<64||!rt_.memory().contains((sp-64)&~15u,64))return false;
    if(t.stack){auto b=stacks_->block(t.stack,BlockOwner::ThreadStack);if(!b||((sp-64)&~15u)<b->address||sp>std::uint64_t(b->address)+b->size)return false;}
    t.direct=DirectContinuation{call,std::move(complete),std::move(cancel),{}};return true;
}
bool Scheduler::enter_direct(Thread &t,psprecomp::AllegrexContext &ctx){
    auto &d=*t.direct;if(!d.caller)d.caller=ctx;
    if(d.call.arg_count>d.call.args.size()||!rt_.has_function(d.call.entry))return false;
    ctx=*d.caller;ctx.pc=d.call.entry;
    for(unsigned i=0;i<std::min(rt_.psp_eabi()?8u:4u,d.call.arg_count);++i)ctx.set_gpr(4+i,d.call.args[i]);
    ctx.set_gpr(28,d.call.gp);ctx.set_gpr(29,(ctx.gpr[29]-64)&~15u);
    for(unsigned i=rt_.psp_eabi()?8u:4u;i<d.call.arg_count;++i)rt_.memory().store32(ctx.gpr[29]+4*i,d.call.args[i]);
    ctx.set_gpr(31,direct_return);return true;
}
bool Scheduler::return_direct(Thread &t,psprecomp::AllegrexContext &ctx){
    auto &d=*t.direct;auto outcome=d.complete(ctx.gpr[2]);
    if(auto next=std::get_if<NativeCall>(&outcome)){d.call=*next;return enter_direct(t,ctx);}
    ctx=*d.caller;ctx.set_gpr(2,std::get<std::uint32_t>(outcome));t.direct.reset();return true;
}
std::uint32_t Scheduler::pending_callback(std::uint32_t owner) const {
    for(const auto &[id,cb]:callbacks_)if(cb.owner==owner&&cb.count)return id;
    return 0;
}
bool Scheduler::begin_callback(std::uint32_t owner,Thread &t){
    auto id=pending_callback(owner);if(!id)return false;
    auto &cb=callbacks_.at(id);auto sp=t.ctx.gpr[29];
    if(sp<64||!rt_.memory().contains((sp-64)&~15u,64)){rt_.stop("Invalid callback stack");return false;}
    if(t.stack){auto b=stacks_->block(t.stack,BlockOwner::ThreadStack);if(!b||((sp-64)&~15u)<b->address||sp>std::uint64_t(b->address)+b->size){rt_.stop("Callback stack outside owner stack");return false;}}
    t.continuation=Continuation{t.ctx,t.state,t.order,id};
    t.ctx.pc=cb.entry;t.ctx.set_gpr(4,cb.count);t.ctx.set_gpr(5,cb.arg);t.ctx.set_gpr(6,cb.common);
    t.ctx.set_gpr(28,cb.gp);t.ctx.set_gpr(29,(sp-64)&~15u);t.ctx.set_gpr(31,callback_return);
    cb.count=0;cb.arg=0;t.state=State::Ready;return true;
}
void Scheduler::end_callback(Thread &t,std::uint32_t result){
    auto saved=*t.continuation;t.continuation.reset();if(result)callbacks_.erase(saved.callback);
    t.ctx=saved.ctx;t.state=saved.state;t.order=saved.order;
    if(t.state==State::Waiting&&t.wait==Wait::Sleep&&t.wakes){--t.wakes;wake(t,0);}
}
std::uint32_t Scheduler::acquire_mutex(std::uint32_t id,std::uint32_t count,std::uint32_t owner){
    auto i=mutexes_.find(id);if(i==mutexes_.end())return 0x800201c3u;
    auto &m=i->second;
    if(!count||count>0x7fffffffu||(!(m.attr&0x200)&&count>1))return 0x800201bdu;
    if(m.owner==owner){if(!(m.attr&0x200))return 0x800201c8u;if(count>0x7fffffffu-m.count)return 0x800201c6u;m.count+=count;return 0;}
    if(m.count)return 0x800201c4u;
    m.owner=owner;m.count=count;return 0;
}
std::uint32_t Scheduler::acquire_fpl(std::uint32_t id,std::uint32_t out){
    auto i=pools_.find(id);if(i==pools_.end())return 0x8002019du;
    if(!ptr(rt_,out))return bad_ptr;
    auto &p=i->second;if(!p.free_count)return no_mem;
    auto slot=std::find(p.used.begin(),p.used.end(),false);if(slot==p.used.end())throw std::logic_error("FPL free count mismatch");
    auto address=p.address+static_cast<std::uint32_t>(slot-p.used.begin())*p.stride;
    rt_.memory().store32(out,address);*slot=true;--p.free_count;return 0;
}
void Scheduler::service_waiters(){
    std::vector<Thread*> waiters;for(auto &[id,t]:threads_)if(t.state==State::Waiting&&!t.continuation&&(!interrupts_enabled()||!t.callback_wait||t.suspended||!pending_callback(id)))waiters.push_back(&t);
    // FIFO across objects, priority ordering for waiters on priority objects.
    std::sort(waiters.begin(),waiters.end(),[](auto a,auto b){return a->order<b->order;});
    for(std::size_t i=0;i<waiters.size();++i){auto *a=waiters[i];bool priority=a->wait==Wait::Sema?(sync_->sema_attr(a->target)&0x100)!=0:a->wait==Wait::Event?(sync_->event_attr(a->target)&0x100)!=0:(a->wait==Wait::Mutex&&mutexes_.contains(a->target)&&(mutexes_.at(a->target).attr&0x100)!=0)||(a->wait==Wait::Fpl&&pools_.contains(a->target)&&(pools_.at(a->target).attr&0x100)!=0);if(!priority)continue;for(std::size_t j=i+1;j<waiters.size();++j)if(waiters[j]->wait==a->wait&&waiters[j]->target==a->target&&(waiters[j]->priority<waiters[i]->priority||(waiters[j]->priority==waiters[i]->priority&&waiters[j]->order<waiters[i]->order)))std::swap(waiters[i],waiters[j]);}
    std::vector<std::uint32_t> blocked_semas;
    for(auto *p:waiters){auto &t=*p;std::uint32_t result=0;bool done=false;const bool expired=t.deadline&&*t.deadline<=clock_->now();
        switch(t.wait){case Wait::Delay:done=expired;break;case Wait::Sleep:break;
        case Wait::End:{auto it=threads_.find(t.target);done=it==threads_.end()||it->second.state==State::Dormant;break;}
        case Wait::Sema:if(std::find(blocked_semas.begin(),blocked_semas.end(),t.target)==blocked_semas.end()){result=sync_->poll(t.target,std::bit_cast<std::int32_t>(t.value));done=result!=sema_empty;if(result==0x80020199)result=deleted;if(!done&&!expired)blocked_semas.push_back(t.target);}break;
        case Wait::Event:{std::uint32_t observed=0;result=sync_->poll_event(t.target,t.value,t.mode,observed);done=result!=event_miss;if(result==0x8002019a)result=deleted;if(t.out&&(result==0||(result==event_miss&&expired)))rt_.memory().store32(t.out,observed);break;}
        case Wait::Mutex:{
            if(expired){result=timed_out;done=true;break;}
            for(const auto &[id,thread]:threads_)if(&thread==&t){result=acquire_mutex(t.target,t.value,id);break;}
            done=result!=0x800201c4u;if(result==0x800201c3u)result=deleted;break;}
        case Wait::Fpl:if(expired){result=timed_out;done=true;}else{result=acquire_fpl(t.target,t.out);done=result!=no_mem;if(result==0x8002019du)result=deleted;}break;
        case Wait::External:if(t.external_poll){auto value=t.external_poll();if(value){result=*value;done=true;}}else {result=bad_arg;done=true;}break;
        default:break;}
        if(done)wake(t,result);else if(expired)wake(t,timed_out);
    }
}
bool Scheduler::queue_interrupt(InterruptResolver resolver){if(!resolver||pending_irqs_.size()>=1024)return false;pending_irqs_.push_back(std::move(resolver));return true;}
std::uint32_t Scheduler::suspend_interrupts(){if(in_interrupt())return 0;auto token=irq_enabled_?1u:0u;if(irq_enabled_)irq_owner_=current_;irq_enabled_=false;return token;}
void Scheduler::resume_interrupts(std::uint32_t token){if(in_interrupt())return;irq_enabled_=(token&1)!=0;if(irq_enabled_)irq_owner_=0;else if(!irq_owner_)irq_owner_=current_;}
bool Scheduler::service_interrupt(std::uint32_t blocks,std::uint32_t micros){
    if(!irq_ctx_&&irq_enabled_){while(!pending_irqs_.empty()){
        auto resolver=std::move(pending_irqs_.front());pending_irqs_.pop_front();auto call=resolver();if(!call)continue;
        if(!rt_.has_function(call->entry))throw std::runtime_error("Interrupt handler has no native entry");
        if(!irq_stack_){auto stack=stacks_->allocate(4096,Allocation::High,0,BlockOwner::ThreadStack);if(!stack)throw std::runtime_error("Interrupt stack allocation failed");irq_stack_=*stack;}
        auto stack=stacks_->block(irq_stack_,BlockOwner::ThreadStack);if(!stack)throw std::runtime_error("Interrupt stack missing");
        irq_return_action_=std::move(call->on_return);irq_ctx_=rt_.cpu();auto &c=*irq_ctx_;c.pc=call->entry;c.set_gpr(4,call->arg0);c.set_gpr(5,call->arg1);c.set_gpr(6,call->arg2);c.set_gpr(28,call->gp);c.set_gpr(29,(stack->address+stack->size-64)&~15u);c.set_gpr(31,interrupt_return);break;
    }}
    if(!irq_ctx_)return false;
    const auto saved=rt_.cpu();
    try{rt_.cpu()=*irq_ctx_;if(rt_.cpu().pc==interrupt_return){irq_ctx_.reset();rt_.cpu()=saved;auto action=std::move(irq_return_action_);if(action)action();}else if(rt_.step_scheduled(blocks))*irq_ctx_=rt_.cpu();rt_.cpu()=saved;clock_->advance(micros);}
    catch(...){rt_.cpu()=saved;throw;}return true;
}
std::vector<Scheduler::ThreadSnapshot> Scheduler::snapshot_threads() const {
    if(running_||current_)throw std::logic_error("Thread snapshot requires a dispatch boundary");
    std::vector<ThreadSnapshot> result;result.reserve(threads_.size());
    for(const auto &[id,t]:threads_){
        if(t.remove)continue;
        auto kind=wait_name(t.wait);
        result.push_back({id,t.ctx.pc,t.entry,t.priority,t.target,t.state,kind,t.run_time,t.deadline,t.suspended,t.continuation.has_value(),t.direct.has_value()});
    }
    return result;
}
Scheduler::Result Scheduler::run(std::uint64_t slices,std::uint32_t blocks,std::uint32_t micros){
    if(exited_)return Result::Complete;
    if(!blocks||!micros||rt_.stopped()||current_||running_)return Result::Fault;
    running_=true;struct RunGuard{bool &running;~RunGuard(){running=false;}} guard{running_};
    for(std::uint64_t n=0;n<slices;++n){
        // Bound zero-time rearming and preserve deterministic priority/insertion order.
        try{for(unsigned j=0;j<1024&&!events_.empty()&&std::get<0>(events_.begin()->first)<=clock_->now();++j){auto event=std::move(events_.begin()->second.action);events_.erase(events_.begin());event(*this);if(rt_.stopped())return Result::Fault;}}
        catch(const std::exception &e){rt_.stop(e.what());return Result::Fault;}
        if(!events_.empty()&&std::get<0>(events_.begin()->first)<=clock_->now())continue;
        try{if(service_interrupt(blocks,micros)){if(rt_.stopped())return Result::Fault;continue;}service_waiters();}catch(const std::exception &e){rt_.stop(e.what());return Result::Fault;}for(auto it=threads_.begin();it!=threads_.end();){if(it->second.remove){if(it->second.stack){if(it->second.attr&clear_stack){auto b=stacks_->block(it->second.stack,BlockOwner::ThreadStack);if(b)rt_.memory().zero(b->address,b->size);}stacks_->release(it->second.stack,BlockOwner::ThreadStack);}it=threads_.erase(it);}else ++it;}
        auto best=threads_.end();bool waiting=false;std::optional<std::uint64_t> next;
        for(auto it=threads_.begin();it!=threads_.end();++it){auto &t=it->second;if((t.state==State::Ready||(interrupts_enabled()&&t.state==State::Waiting&&t.callback_wait&&pending_callback(it->first)))&&!t.suspended&&(!dispatch_owner_||it->first==dispatch_owner_)&&(!irq_owner_||it->first==irq_owner_)&&(best==threads_.end()||t.priority<best->second.priority||(t.priority==best->second.priority&&t.order<best->second.order)))best=it;if(t.suspended&&t.state==State::Ready)waiting=true;if(t.state==State::Waiting){waiting=true;if(t.deadline&&(!next||*t.deadline<*next))next=t.deadline;}}
        if(!events_.empty()&&(!next||std::get<0>(events_.begin()->first)<*next))next=std::get<0>(events_.begin()->first);
        if(best==threads_.end()){if(!waiting&&std::none_of(events_.begin(),events_.end(),[](const auto &e){return !e.second.passive;}))return Result::Complete;if(!next)return Result::Deadlock;if(*next>clock_->now())clock_->advance(*next-clock_->now());continue;}
        auto &t=best->second;current_=best->first;
        if(interrupts_enabled()&&!t.continuation&&(t.callback_wait||t.callback_check)){
            if(!begin_callback(current_,t)){if(rt_.stopped()){current_=0;return Result::Fault;}t.callback_check=false;}
        }
        t.state=State::Running;rt_.cpu()=t.ctx;
        try {if(rt_.cpu().pc==callback_return&&t.continuation){end_callback(t,rt_.cpu().gpr[2]);rt_.cpu()=t.ctx;}else if(rt_.cpu().pc==direct_return&&t.direct){if(!return_direct(t,rt_.cpu())){rt_.stop("Invalid native service continuation");current_=0;return Result::Fault;}}else if(rt_.cpu().pc==sentinel)finish(t,false,rt_.cpu().gpr[2]);else if(!rt_.step_scheduled(blocks)){t.ctx=rt_.cpu();current_=0;return exited_?Result::Complete:Result::Fault;}else if(t.direct&&!t.direct->caller){if(!enter_direct(t,rt_.cpu())){rt_.stop("Invalid native service callback");current_=0;return Result::Fault;}}} catch(const std::exception &e){rt_.stop(e.what());current_=0;return Result::Fault;}
        t.ctx=rt_.cpu();current_=0;try{clock_->advance(micros);}catch(const std::exception &e){rt_.stop(e.what());return Result::Fault;}t.run_time+=micros;if(t.state==State::Running){if(t.continuation){t.state=State::Ready;t.order=++order_;}else ready(t);}
    }return Result::Budget;
}
// Buffered message pipes use partition-owned guest RAM and a circular byte
// queue. These nonblocking operations never schedule a synthetic peer.
std::uint32_t Scheduler::try_pipe(std::uint32_t id,std::uint32_t data,std::uint32_t size,
                                  std::uint32_t mode,std::uint32_t result,bool send){
    constexpr std::uint32_t unknown=0x8002019eu,full=0x800201b3u,empty=0x800201b4u;
    if(mode>1)return 0x80020195u;
    auto &mem=rt_.memory();
    if((size&0x80000000u)||(size&&(!data||!mem.contains(data,size)))||(result&&!ptr(rt_,result)))return bad_ptr;
    auto it=pipes_.find(id);if(it==pipes_.end())return unknown;
    auto &p=it->second;
    if(!size){if(result)mem.store32(result,0);return 0;}
    if(!p.capacity){if(mode==1&&result)mem.store32(result,0);return send?full:empty;}
    if(size>p.capacity)return 0x800201bcu;
    const auto available=send?p.capacity-p.used:p.used;
    if(!available||(send&&mode==0&&size>available))return send?full:empty;
    const auto count=std::min(size,available);
    const auto offset=send?(p.read_offset+p.used)%p.capacity:p.read_offset;
    const auto first=std::min(count,p.capacity-offset);
    std::vector<std::uint8_t> bytes(count);
    auto before=std::span(bytes).first(first),after=std::span(bytes).subspan(first);
    if(send){
        mem.copy_out(data,bytes);mem.copy_in(p.address+offset,before);
        if(!after.empty())mem.copy_in(p.address,after);
        p.used+=count;
    }else{
        mem.copy_out(p.address+offset,before);
        if(!after.empty())mem.copy_out(p.address,after);
        mem.copy_in(data,bytes);p.read_offset=(p.read_offset+count)%p.capacity;p.used-=count;
    }
    // FULL receive polls may consume available bytes but still report EMPTY
    // if the whole requested span was not available (reference HLE behavior).
    if(!send&&mode==0&&count!=size)return empty;
    if(result)mem.store32(result,count);
    return 0;
}

void Scheduler::install_imports(const std::shared_ptr<Scheduler> &s){
    rt_.register_hle("LoadExecForUser",0x4AC57943u,[s](auto &,auto &c){
        if(!s->current_||s->in_interrupt()){c.set_gpr(2,0x800201a7u);return;}
        if(!s->has_callback(c.gpr[4])){c.set_gpr(2,unknown_cb);return;}
        s->exit_callback_=c.gpr[4];c.set_gpr(2,0);
    });
    rt_.register_hle("LoadExecForUser",0x05572A5Fu,[s](auto &r,auto &c){
        if(!s->current_||s->in_interrupt()){c.set_gpr(2,0x800201a7u);return;}
        s->exited_=true;r.stop("Guest requested exit game");
    });
    auto add=[&](auto nid,auto fn){rt_.register_hle("ThreadManForUser",nid,[s,fn,nid](auto &r,auto &c){if(s->in_interrupt()){if(nid==0xC11BA8C4u||nid==0xD59EAD2Fu)fn(*s,r,c);else c.set_gpr(2,0x80020064u);return;}if(!s->current_){r.stop("Thread service outside scheduled dispatch");return;}fn(*s,r,c);});};
    add(0xE81CAF8Fu,[](auto &s,auto &r,auto &c){
        if(!name_ok(r,c.gpr[4])||!r.has_function(c.gpr[5])){c.set_gpr(2,bad_arg);return;}
        auto id=r.uid_source()->allocate();if(!id){c.set_gpr(2,no_mem);return;}
        s.callbacks_.emplace(id,Callback{s.current_,c.gpr[5],c.gpr[28],c.gpr[6],0,0,read_name(r,c.gpr[4])});c.set_gpr(2,id);
    });
    add(0xEDBA5844u,[](auto &s,auto &,auto &c){c.set_gpr(2,s.callbacks_.erase(c.gpr[4])?0:unknown_cb);});
    add(0xC11BA8C4u,[](auto &s,auto &,auto &c){c.set_gpr(2,s.notify_callback(c.gpr[4],c.gpr[5]));});
    add(0xBA4051D6u,[](auto &s,auto &,auto &c){auto i=s.callbacks_.find(c.gpr[4]);if(i==s.callbacks_.end()){c.set_gpr(2,unknown_cb);return;}i->second.count=0;i->second.arg=0;c.set_gpr(2,0);});
    add(0x2A3D44FFu,[](auto &s,auto &,auto &c){auto i=s.callbacks_.find(c.gpr[4]);c.set_gpr(2,i==s.callbacks_.end()?unknown_cb:i->second.count);});
    add(0x349D6D6Cu,[](auto &s,auto &,auto &c){auto &t=s.threads_.at(s.current_);if(t.continuation){c.set_gpr(2,0);return;}t.callback_check=s.pending_callback(s.current_)!=0;c.set_gpr(2,t.callback_check?1:0);});
    // Reuse ordinary wait validation and mark actual blocked calls callback-aware.
    auto cb_wait=[&](auto nid,auto ordinary){add(nid,[ordinary](auto &s,auto &r,auto &c){
        auto &t=s.threads_.at(s.current_);if(t.continuation){c.set_gpr(2,0x800201a7);return;}
        r.invoke_import("ThreadManForUser",ordinary,c);if(t.state==State::Waiting)t.callback_wait=true;
        else if(!c.gpr[2]&&s.pending_callback(s.current_))t.callback_check=true;
    });};
    // Ordinary kernel mutexes: scheduler-owned UID and actual native wait continuation.
    add(0xB7D098C6u,[](auto &s,auto &r,auto &c){
        const auto name=c.gpr[4],attr=c.gpr[5],n=c.gpr[6],opt=c.gpr[7];
        if(!name_ok(r,name)||(opt&&!ptr(r,opt))){c.set_gpr(2,bad_ptr);return;}
        if(attr&~0x300u){c.set_gpr(2,bad_attr);return;}
        if(n>0x7fffffffu||(!(attr&0x200)&&n>1)){c.set_gpr(2,0x800201bdu);return;}
        if(opt&&r.memory().load32(opt)!=4){c.set_gpr(2,bad_arg);return;}
        const auto id=r.uid_source()->allocate();if(!id){c.set_gpr(2,no_mem);return;}
        s.mutexes_.emplace(id,Mutex{attr,n,n,n?s.current_:0,read_name(r,name)});c.set_gpr(2,id);
    });
    add(0xF8170FBEu,[](auto &s,auto &,auto &c){const auto id=c.gpr[4];if(!s.mutexes_.erase(id)){c.set_gpr(2,0x800201c3u);return;}for(auto &[uid,t]:s.threads_)if(s.waiting_on(t,Wait::Mutex,id))s.wake(t,deleted);c.set_gpr(2,0);});
    add(0x0DDCD2C9u,[](auto &s,auto &,auto &c){c.set_gpr(2,s.acquire_mutex(c.gpr[4],c.gpr[5],s.current_));});
    add(0xB011B11Fu,[](auto &s,auto &r,auto &c){
        const auto id=c.gpr[4],n=c.gpr[5],to=c.gpr[6];
        if(to&&!ptr(r,to)){c.set_gpr(2,bad_ptr);return;}
        auto &t=s.threads_.at(s.current_);
        if(!s.interrupts_enabled()||s.dispatch_owner_||t.continuation){c.set_gpr(2,0x800201a7u);return;}
        auto result=s.acquire_mutex(id,n,s.current_);
        if(result==0x800201c4u){if(!s.block(t,Wait::Mutex,id,n,0,0,to)){c.set_gpr(2,0x800201a7u);return;}result=0;}
        c.set_gpr(2,result);
    });
    cb_wait(0x5BF4DD27u,0xB011B11Fu);
    add(0x6B30100Fu,[](auto &s,auto &,auto &c){
        const auto n=c.gpr[5];auto i=s.mutexes_.find(c.gpr[4]);if(i==s.mutexes_.end()){c.set_gpr(2,0x800201c3u);return;}
        auto &m=i->second;if(!n||n>0x7fffffffu||(!(m.attr&0x200)&&n>1)){c.set_gpr(2,0x800201bdu);return;}
        if(m.owner!=s.current_||!m.count){c.set_gpr(2,0x800201c5u);return;}
        if(n>m.count){c.set_gpr(2,0x800201c7u);return;}m.count-=n;if(!m.count)m.owner=0;c.set_gpr(2,0);
    });
    add(0x87D9223Cu,[](auto &s,auto &r,auto &c){
        const auto id=c.gpr[4],out=c.gpr[6];const auto signed_count=std::bit_cast<std::int32_t>(c.gpr[5]);
        auto i=s.mutexes_.find(id);if(i==s.mutexes_.end()){c.set_gpr(2,0x800201c3u);return;}
        if(out&&!ptr(r,out)){c.set_gpr(2,bad_ptr);return;}
        auto &m=i->second;if(signed_count>1&&!(m.attr&0x200)){c.set_gpr(2,0x800201bdu);return;}
        if(out)r.memory().store32(out,s.count_waiters(Wait::Mutex,id));m.count=signed_count>0?static_cast<std::uint32_t>(signed_count):0;m.owner=m.count?s.current_:0;s.cancel_waiters(Wait::Mutex,id,0);c.set_gpr(2,0);
    });
    add(0xA9C2CB9Au,[](auto &s,auto &r,auto &c){
        auto i=s.mutexes_.find(c.gpr[4]);if(i==s.mutexes_.end()){c.set_gpr(2,0x800201c3u);return;}const auto &m=i->second;
        std::array<std::uint8_t,56> b{};word(b,0,b.size());std::copy(m.name.begin(),m.name.end(),b.begin()+4);word(b,36,m.attr);word(b,40,m.initial);word(b,44,m.count);word(b,48,m.owner?m.owner:0xffffffffu);word(b,52,s.count_waiters(Wait::Mutex,c.gpr[4]));c.set_gpr(2,write_status(r,c.gpr[5],b));
    });
    // Nonblocking buffered message pipes; ordinary kernel UID and partition
    // ownership. Blocking Send/Receive and CB variants stay unregistered.
    add(0x7c0dc2a0u,[](auto&s,auto&r,auto&c){
        const auto name=c.gpr[4],partition=c.gpr[5],attr=c.gpr[6],size=c.gpr[7];
        const auto opt=r.guest_arg(c,4);
        if(!name||!name_ok(r,name)||!opt){c.set_gpr(2,name?bad_ptr:no_mem);return;}
        if(partition<1||partition>6){c.set_gpr(2,bad_arg);return;}
        if(partition!=2){c.set_gpr(2,0x800200d1u);return;}
        if(attr&~0x51ffu){c.set_gpr(2,bad_attr);return;}
        if(*opt){if(!ptr(r,*opt)){c.set_gpr(2,bad_ptr);return;}if(r.memory().load32(*opt)!=4u){c.set_gpr(2,0x800201bcu);return;}}
        if(size&0x80000000u){c.set_gpr(2,0x800201bcu);return;}
        std::uint32_t allocation=0,address=0;
        if(size){
            auto a=s.stacks_->allocate(size,(attr&0x4000u)?Allocation::High:Allocation::Low,0,BlockOwner::MessagePipe);
            if(!a){c.set_gpr(2,no_mem);return;}allocation=*a;
            auto b=s.stacks_->block(allocation,BlockOwner::MessagePipe);
            if(!b||!r.memory().contains(b->address,size)){s.stacks_->release(allocation,BlockOwner::MessagePipe);c.set_gpr(2,no_mem);return;}
            address=b->address;
        }
        const auto id=r.uid_source()->allocate();
        if(!id){if(allocation)s.stacks_->release(allocation,BlockOwner::MessagePipe);c.set_gpr(2,no_mem);return;}
        try{s.pipes_.emplace(id,MessagePipe{attr,size,address,allocation,0,0,read_name(r,name)});}
        catch(...){if(allocation)s.stacks_->release(allocation,BlockOwner::MessagePipe);throw;}
        c.set_gpr(2,id);
    });
    auto poll_pipe=[](auto&s,auto&r,auto&c,bool send){
        auto out=r.guest_arg(c,4);if(!out){c.set_gpr(2,bad_ptr);return;}
        c.set_gpr(2,s.try_pipe(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*out,send));
    };
    add(0x884c9f90u,[poll_pipe](auto&s,auto&r,auto&c){poll_pipe(s,r,c,true);});
    add(0xdf52098fu,[poll_pipe](auto&s,auto&r,auto&c){poll_pipe(s,r,c,false);});
    add(0xf0b7da1cu,[](auto&s,auto&,auto&c){
        auto it=s.pipes_.find(c.gpr[4]);if(it==s.pipes_.end()){c.set_gpr(2,0x8002019eu);return;}
        if(it->second.allocation&&!s.stacks_->release(it->second.allocation,BlockOwner::MessagePipe))throw std::logic_error("Msgpipe backing lost");
        s.pipes_.erase(it);c.set_gpr(2,0);
    });
    add(0x33be4024u,[](auto&s,auto&r,auto&c){
        auto it=s.pipes_.find(c.gpr[4]);if(it==s.pipes_.end()){c.set_gpr(2,0x8002019eu);return;}
        const auto &p=it->second;
        std::array<std::uint8_t,56> b{};word(b,0,b.size());std::copy(p.name.begin(),p.name.end(),b.begin()+4);
        word(b,36,p.attr);word(b,40,p.capacity);word(b,44,p.capacity-p.used);
        c.set_gpr(2,write_status(r,c.gpr[5],b));
    });
    add(0x349b864du,[](auto&s,auto&r,auto&c){
        auto it=s.pipes_.find(c.gpr[4]);if(it==s.pipes_.end()){c.set_gpr(2,0x8002019eu);return;}
        auto a=c.gpr[5],b=c.gpr[6];if((a&&!ptr(r,a))||(b&&!ptr(r,b))){c.set_gpr(2,bad_ptr);return;}
        it->second.used=it->second.read_offset=0;if(a)r.memory().store32(a,0);if(b)r.memory().store32(b,0);c.set_gpr(2,0);
    });
    // Fixed-length pools: partition-owned backing, distinct UID, native wait continuations.
    add(0xC07BB470u,[](auto &s,auto &r,auto &c){
        auto name=c.gpr[4],partition=c.gpr[5],attr=c.gpr[6],size=c.gpr[7];
        auto count=r.guest_arg(c,4),opt=r.guest_arg(c,5);
        if(!name_ok(r,name)||!count||!opt){c.set_gpr(2,bad_ptr);return;}
        if(partition<1||partition>6){c.set_gpr(2,bad_arg);return;}if(partition!=2){c.set_gpr(2,0x800200d1u);return;}
        if(attr&~0x41ffu){c.set_gpr(2,bad_attr);return;}
        std::uint32_t align=4;
        if(*opt){if(!ptr(r,*opt)||!r.memory().contains(*opt,8)){c.set_gpr(2,bad_ptr);return;}if(r.memory().load32(*opt)!=8){c.set_gpr(2,bad_arg);return;}align=r.memory().load32(*opt+4);if(align&&!std::has_single_bit(align)){c.set_gpr(2,bad_arg);return;}align=std::max(align,4u);}
        const auto stride=(std::uint64_t(size)+align-1)&~(std::uint64_t(align)-1);
        if(!size||!*count||stride>0xffffffffu||stride*std::uint64_t(*count)>0xffffffffu){c.set_gpr(2,0x800201b7u);return;}
        auto bytes=static_cast<std::uint32_t>(stride*std::uint64_t(*count));
        if(bytes>s.stacks_->max_free()){c.set_gpr(2,no_mem);return;}
        // Allocate the bitmap before committing guest memory. Bit-packed metadata is bounded by the guest arena.
        std::vector<bool> used(*count,false);auto label=read_name(r,name);
        auto allocation=s.stacks_->allocate(bytes,(attr&0x4000u)?Allocation::HighAligned:Allocation::LowAligned,align,BlockOwner::FixedPool);
        if(!allocation){c.set_gpr(2,no_mem);return;}
        auto backing=s.stacks_->block(*allocation,BlockOwner::FixedPool);auto id=r.uid_source()->allocate();
        if(!backing||!id){s.stacks_->release(*allocation,BlockOwner::FixedPool);c.set_gpr(2,no_mem);return;}
        try{s.pools_.emplace(id,FixedPool{attr,size,static_cast<std::uint32_t>(stride),backing->address,*allocation,label,std::move(used),*count});}catch(...){s.stacks_->release(*allocation,BlockOwner::FixedPool);throw;}
        c.set_gpr(2,id);
    });
    add(0xED1410E0u,[](auto &s,auto &,auto &c){auto id=c.gpr[4];auto i=s.pools_.find(id);if(i==s.pools_.end()){c.set_gpr(2,0x8002019du);return;}if(!s.stacks_->release(i->second.allocation,BlockOwner::FixedPool))throw std::logic_error("FPL backing lost");s.pools_.erase(i);for(auto &[uid,t]:s.threads_)if(s.waiting_on(t,Wait::Fpl,id))s.wake(t,deleted);c.set_gpr(2,0);});
    add(0x623AE665u,[](auto &s,auto &,auto &c){c.set_gpr(2,s.acquire_fpl(c.gpr[4],c.gpr[5]));});
    add(0xD979E9BFu,[](auto &s,auto &r,auto &c){auto id=c.gpr[4],out=c.gpr[5],to=c.gpr[6];if(to&&!ptr(r,to)){c.set_gpr(2,bad_ptr);return;}auto &t=s.threads_.at(s.current_);if(!s.interrupts_enabled()||s.dispatch_owner_||t.continuation){c.set_gpr(2,0x800201a7u);return;}auto result=s.acquire_fpl(id,out);if(result==no_mem){if(!s.block(t,Wait::Fpl,id,0,0,out,to)){c.set_gpr(2,0x800201a7u);return;}result=0;}c.set_gpr(2,result);});
    cb_wait(0xE7282CB6u,0xD979E9BFu);
    add(0xF6414A71u,[](auto &s,auto &,auto &c){auto i=s.pools_.find(c.gpr[4]);if(i==s.pools_.end()){c.set_gpr(2,0x8002019du);return;}auto &p=i->second;auto address=c.gpr[5];if(address<p.address||(address-p.address)%p.stride){c.set_gpr(2,0x800201b6u);return;}auto slot=(address-p.address)/p.stride;if(slot>=p.used.size()||!p.used[slot]){c.set_gpr(2,0x800201b6u);return;}p.used[slot]=false;++p.free_count;c.set_gpr(2,0);});
    add(0xA8AA591Fu,[](auto &s,auto &r,auto &c){auto id=c.gpr[4],out=c.gpr[5];if(!s.pools_.contains(id)){c.set_gpr(2,0x8002019du);return;}if(out&&!ptr(r,out)){c.set_gpr(2,bad_ptr);return;}if(out)r.memory().store32(out,s.count_waiters(Wait::Fpl,id));s.cancel_waiters(Wait::Fpl,id,0);c.set_gpr(2,0);});
    add(0xD8199E4Cu,[](auto &s,auto &r,auto &c){auto i=s.pools_.find(c.gpr[4]);if(i==s.pools_.end()){c.set_gpr(2,0x8002019du);return;}const auto &p=i->second;std::array<std::uint8_t,56>b{};word(b,0,b.size());std::copy(p.name.begin(),p.name.end(),b.begin()+4);word(b,36,p.attr);word(b,40,p.block_size);word(b,44,static_cast<std::uint32_t>(p.used.size()));word(b,48,p.free_count);word(b,52,s.count_waiters(Wait::Fpl,c.gpr[4]));c.set_gpr(2,write_status(r,c.gpr[5],b));});
    cb_wait(0x68DA9E36u,0xCEADEB47u);cb_wait(0x82826F70u,0x9ACE131Eu);
    cb_wait(0x840E8133u,0x278C0DF5u);cb_wait(0x6D212BACu,0x4E3A1105u);cb_wait(0x328C546Au,0x402FCF22u);
    add(0x730ED8BCu,[](auto &s,auto &r,auto &c){auto i=s.callbacks_.find(c.gpr[4]);if(i==s.callbacks_.end()){c.set_gpr(2,unknown_cb);return;}const auto &cb=i->second;std::array<std::uint8_t,56> data{};word(data,0,data.size());std::copy(cb.name.begin(),cb.name.end(),data.begin()+4);word(data,36,cb.owner);word(data,40,cb.entry);word(data,44,cb.common);word(data,48,cb.count);word(data,52,cb.arg);c.set_gpr(2,write_status(r,c.gpr[5],data));});
    add(0x17C1684Eu,[](auto &s,auto &r,auto &c){
        auto id=c.gpr[4]?c.gpr[4]:s.current_;auto i=s.threads_.find(id);if(i==s.threads_.end()||i->second.remove){c.set_gpr(2,unknown);return;}const auto &t=i->second;
        std::array<std::uint8_t,104> data{};word(data,0,data.size());std::copy(t.name.begin(),t.name.end(),data.begin()+4);word(data,36,t.attr);
        auto state=t.state;auto status=state==State::Dormant?16u:state==State::Running?1u:state==State::Ready?2u:4u;if(t.suspended)status=state==State::Waiting?12u:8u;
        word(data,40,status);word(data,44,t.entry);if(auto b=s.stacks_->block(t.stack,BlockOwner::ThreadStack)){word(data,48,b->address);word(data,52,b->size);}word(data,56,t.initial_gp);
        word(data,60,t.initial_priority);word(data,64,t.priority);std::uint32_t wait=0;if(state==State::Waiting){switch(t.wait){case Wait::Sleep:wait=1;break;case Wait::Delay:wait=2;break;case Wait::Sema:wait=3;break;case Wait::Event:wait=4;break;case Wait::End:wait=9;break;case Wait::External:wait=23;break;case Wait::Mutex:wait=13;break;case Wait::Fpl:wait=7;break;default:break;}}
        word(data,68,wait);word(data,72,wait?t.target:0);word(data,76,t.wakes);word(data,80,t.exit_status);word(data,84,static_cast<std::uint32_t>(t.run_time));word(data,88,static_cast<std::uint32_t>(t.run_time>>32));word(data,100,t.releases);
        c.set_gpr(2,write_status(r,c.gpr[5],data));
    });
    add(0x94416130u,[](auto &s,auto &r,auto &c){
        auto type=c.gpr[4],buf=c.gpr[5],capacity=c.gpr[6],out=c.gpr[7];if(capacity>0x3fffffffu||(capacity&&(!buf||(buf&3)||!r.memory().contains(buf,std::uint64_t(capacity)*4)))||(out&&!ptr(r,out))){c.set_gpr(2,bad_ptr);return;}
        std::vector<std::uint32_t> ids;if(type==2||type==3)ids=s.sync_->ids(type);else if(type==12){for(const auto &[id,m]:s.mutexes_)ids.push_back(id);}else if(type==6){for(const auto &[id,p]:s.pools_)ids.push_back(id);}else if(type==7){for(const auto &[id,p]:s.pipes_)ids.push_back(id);}else if(type==8){for(const auto &[id,cb]:s.callbacks_)ids.push_back(id);}else if(type==1||(type>=64&&type<=67)){for(const auto &[id,t]:s.threads_){if(t.remove)continue;const auto state=t.continuation?t.continuation->state:t.state;if(type==1||(type==64&&state==State::Waiting&&t.wait==Wait::Sleep)||(type==65&&state==State::Waiting&&t.wait==Wait::Delay)||(type==66&&t.suspended)||(type==67&&state==State::Dormant))ids.push_back(id);}}else {c.set_gpr(2,0x800201bbu);return;}
        auto n=std::min<std::size_t>(capacity,ids.size());for(std::size_t j=0;j<n;++j)r.memory().store32(buf+static_cast<std::uint32_t>(j*4),ids[j]);if(out)r.memory().store32(out,static_cast<std::uint32_t>(ids.size()));c.set_gpr(2,static_cast<std::uint32_t>(n));
    });
    add(0x57CF62DDu,[](auto &s,auto &,auto &c){auto id=c.gpr[4];auto i=s.threads_.find(id);std::uint32_t type=(i!=s.threads_.end()&&!i->second.remove)?1:s.callbacks_.contains(id)?8:s.mutexes_.contains(id)?12:s.pools_.contains(id)?6:s.pipes_.contains(id)?7:s.sync_->id_type(id);c.set_gpr(2,type?type:bad_arg);});
    add(0xFCCFAD26u,[](auto &s,auto &,auto &c){auto i=s.threads_.find(c.gpr[4]?c.gpr[4]:s.current_);if(i==s.threads_.end()||i->second.remove){c.set_gpr(2,unknown);return;}c.set_gpr(2,i->second.wakes);i->second.wakes=0;});
    add(0x2C34E053u,[](auto &s,auto &,auto &c){auto i=s.threads_.find(c.gpr[4]);if(i==s.threads_.end()||i->second.remove){c.set_gpr(2,unknown);return;}auto &t=i->second;if(t.state!=State::Waiting&&(!t.continuation||t.continuation->state!=State::Waiting)){c.set_gpr(2,0x800201a6);return;}s.wake(t,0x800201aa);c.set_gpr(2,0);});
    add(0xEA748E31u,[](auto &s,auto &,auto &c){if((c.gpr[4]|c.gpr[5])&~0x4000u){c.set_gpr(2,bad_attr);return;}auto &t=s.threads_.at(s.current_);t.attr=(t.attr&~c.gpr[4])|c.gpr[5];c.set_gpr(2,0);});
    // Suspension is orthogonal to waiting: a suspended waiter can satisfy its
    // condition, but it cannot execute until explicitly resumed.
    add(0x9944F31Fu,[](auto &s,auto &,auto &c){
        auto id=c.gpr[4]; if(!id||id==s.current_){c.set_gpr(2,0x80020197);return;}
        auto i=s.threads_.find(id); if(i==s.threads_.end()||i->second.remove){c.set_gpr(2,unknown);return;}
        auto &t=i->second; if(t.state==State::Dormant){c.set_gpr(2,dormant);return;}
        if(t.suspended){c.set_gpr(2,0x800201a3);return;} t.suspended=true;c.set_gpr(2,0);
    });
    add(0x75156E8Fu,[](auto &s,auto &,auto &c){
        auto id=c.gpr[4];if(!id||id==s.current_){c.set_gpr(2,0x80020197);return;}
        auto i=s.threads_.find(id);if(i==s.threads_.end()||i->second.remove){c.set_gpr(2,unknown);return;}
        auto &t=i->second;if(!t.suspended){c.set_gpr(2,0x800201a5);return;}
        t.suspended=false;c.set_gpr(2,0);
    });
    auto terminate=[](bool remove){return [remove](auto &s,auto &,auto &c){
        auto id=c.gpr[4];if(!id||id==s.current_){c.set_gpr(2,0x80020197);return;}
        if(s.dispatch_owner_){c.set_gpr(2,0x800201a7);return;}
        auto i=s.threads_.find(id);if(i==s.threads_.end()||i->second.remove){c.set_gpr(2,unknown);return;}
        auto &t=i->second;if(t.state==State::Dormant&&!remove){c.set_gpr(2,dormant);return;}
        s.finish(t,remove,t.state==State::Dormant?t.exit_status:0x800201ac);c.set_gpr(2,0);
    };};
    add(0x616403BAu,terminate(false));add(0x383F7BCCu,terminate(true));
    add(0x94AA61EEu,[](auto &s,auto &,auto &c){c.set_gpr(2,s.threads_.at(s.current_).priority);});
    add(0x3B183E26u,[](auto &s,auto &,auto &c){auto i=s.threads_.find(c.gpr[4]);if(i==s.threads_.end()||i->second.remove){c.set_gpr(2,unknown);return;}c.set_gpr(2,i->second.state==State::Dormant?i->second.exit_status:not_dormant);});
    // Preserve the previous enabled token for nested disable/restore calls.
    add(0x3AD58B8Cu,[](auto &s,auto &,auto &c){c.set_gpr(2,s.dispatch_owner_?0:1);s.dispatch_owner_=s.current_;});
    add(0x27E22EC2u,[](auto &s,auto &,auto &c){s.dispatch_owner_=c.gpr[4]?0:s.current_;c.set_gpr(2,0);});
    add(0x293B45B8u,[](auto &s,auto &,auto &c){c.set_gpr(2,s.current_);});
    add(0x446D8DE6u,[](auto &s,auto &r,auto &c){auto a=r.guest_arg(c,4),opt=r.guest_arg(c,5);if(!a||!opt){c.set_gpr(2,bad_ptr);return;}auto attr=*a;if(*opt||attr&~(0x80004000u|no_fill_stack|clear_stack|low_stack)){c.set_gpr(2,bad_attr);return;}if(!prio(c.gpr[6])){c.set_gpr(2,bad_prio);return;}if(c.gpr[7]<512||c.gpr[7]>0x1000000){c.set_gpr(2,bad_stack);return;}if(!name_ok(r,c.gpr[4])||!r.has_function(c.gpr[5])){c.set_gpr(2,bad_arg);return;}auto stack=s.stacks_->allocate(c.gpr[7],(attr&low_stack)?Allocation::Low:Allocation::High,0,BlockOwner::ThreadStack);if(!stack){c.set_gpr(2,no_mem);return;}auto id=r.uid_source()->allocate();if(!id){s.stacks_->release(*stack,BlockOwner::ThreadStack);c.set_gpr(2,no_mem);return;}Thread t;t.stack=*stack;t.entry=c.gpr[5];t.module_uid=s.current_module_uid();t.priority=t.initial_priority=c.gpr[6];t.initial_gp=t.ctx.gpr[28]=c.gpr[28];t.attr=attr|0x80000000u;t.name=read_name(r,c.gpr[4]);s.threads_.emplace(id,t);c.set_gpr(2,id);});
    add(0xF475845Du,[](auto &s,auto &r,auto &c){auto i=s.threads_.find(c.gpr[4]);if(i==s.threads_.end()){c.set_gpr(2,unknown);return;}auto &t=i->second;if(t.state!=State::Dormant||t.remove){c.set_gpr(2,not_dormant);return;}auto b=s.stacks_->block(t.stack,BlockOwner::ThreadStack);auto raw_n=c.gpr[5],src=c.gpr[6];auto n=src?raw_n:0u;if((raw_n&0x80000000u)||!b||!valid_stack(r,*b,n)||(n&&!r.memory().contains(src,n))){c.set_gpr(2,bad_arg);return;}std::vector<std::uint8_t> data(n);for(std::uint32_t j=0;j<n;++j)data[j]=r.memory().load8(src+j);auto gp=t.initial_gp;t.priority=t.initial_priority;t.run_time=0;t.releases=0;t.ctx={};t.ctx.pc=t.entry;t.ctx.gpr[28]=gp;prepare_stack(r,t.ctx,*b,i->first,data,t.attr);t.wakes=0;t.suspended=false;t.exit_status=not_dormant;s.ready(t);c.set_gpr(2,0);});
    add(0xAA73C935u,[](auto &s,auto &,auto &c){s.finish(s.threads_.at(s.current_),false,c.gpr[4]);c.set_gpr(2,c.gpr[4]);});
    add(0x809CE29Bu,[](auto &s,auto &,auto &c){s.finish(s.threads_.at(s.current_),true,c.gpr[4]);c.set_gpr(2,c.gpr[4]);});
    add(0x9FA03CD3u,[](auto &s,auto &,auto &c){auto i=s.threads_.find(c.gpr[4]);if(i==s.threads_.end()){c.set_gpr(2,unknown);return;}if(i->second.state!=State::Dormant){c.set_gpr(2,not_dormant);return;}i->second.remove=true;c.set_gpr(2,0);});
    add(0x71BC9871u,[](auto &s,auto &,auto &c){auto i=s.threads_.find(c.gpr[4]?c.gpr[4]:s.current_);if(i==s.threads_.end()){c.set_gpr(2,unknown);return;}if(!prio(c.gpr[5])){c.set_gpr(2,bad_prio);return;}i->second.priority=c.gpr[5];c.set_gpr(2,0);});
    add(0xCEADEB47u,[](auto &s,auto &,auto &c){if(!s.interrupts_enabled()||s.dispatch_owner_||s.threads_.at(s.current_).continuation){c.set_gpr(2,0x800201a7);return;}auto &t=s.threads_.at(s.current_);s.block(t,Wait::Delay,0,0,0,0,0);t.deadline=deadline(s.clock_->now(),std::max(1u,c.gpr[4]));c.set_gpr(2,0);});
    add(0x9ACE131Eu,[](auto &s,auto &,auto &c){auto &t=s.threads_.at(s.current_);if(t.wakes)--t.wakes;else if(!s.interrupts_enabled()||s.dispatch_owner_||t.continuation){c.set_gpr(2,0x800201a7);return;}else s.block(t,Wait::Sleep,0,0,0,0,0);c.set_gpr(2,0);});
    add(0xD59EAD2Fu,[](auto &s,auto &,auto &c){c.set_gpr(2,s.wake_thread(c.gpr[4]));});
    add(0x278C0DF5u,[](auto &s,auto &r,auto &c){auto i=s.threads_.find(c.gpr[4]);if(i==s.threads_.end()){c.set_gpr(2,unknown);return;}if(c.gpr[4]==s.current_){c.set_gpr(2,bad_arg);return;}if(c.gpr[5]&&!ptr(r,c.gpr[5])){c.set_gpr(2,bad_ptr);return;}if(i->second.state!=State::Dormant){if(!s.interrupts_enabled()||s.dispatch_owner_||s.threads_.at(s.current_).continuation){c.set_gpr(2,0x800201a7);return;}s.block(s.threads_.at(s.current_),Wait::End,c.gpr[4],0,0,0,c.gpr[5]);}c.set_gpr(2,0);});
    // Object status layouts: 32-byte name, initial/current values and live wait count.
    add(0xBC6FEBC5u,[](auto &s,auto &r,auto &c){auto id=c.gpr[4];auto obj=s.sync_->sema_status(id);if(!obj){c.set_gpr(2,0x80020199u);return;}std::array<std::uint8_t,56> b{};word(b,0,b.size());std::copy(obj->name.begin(),obj->name.end(),b.begin()+4);word(b,36,obj->attr);word(b,40,obj->initial);word(b,44,obj->count);word(b,48,obj->max);word(b,52,s.count_waiters(Wait::Sema,id));c.set_gpr(2,write_status(r,c.gpr[5],b));});
    add(0xA66B0120u,[](auto &s,auto &r,auto &c){auto id=c.gpr[4];auto obj=s.sync_->event_status(id);if(!obj){c.set_gpr(2,0x8002019au);return;}std::array<std::uint8_t,52> b{};word(b,0,b.size());std::copy(obj->name.begin(),obj->name.end(),b.begin()+4);word(b,36,obj->attr);word(b,40,obj->initial);word(b,44,obj->bits);word(b,48,s.count_waiters(Wait::Event,id));c.set_gpr(2,write_status(r,c.gpr[5],b));});
    add(0x8FFDF9A2u,[](auto &s,auto &r,auto &c){auto id=c.gpr[4],out=c.gpr[6];if(out&&!ptr(r,out)){c.set_gpr(2,bad_ptr);return;}auto result=s.sync_->reset_sema(id,std::bit_cast<std::int32_t>(c.gpr[5]));if(!result){auto count=s.count_waiters(Wait::Sema,id);if(out)r.memory().store32(out,count);s.cancel_waiters(Wait::Sema,id,0);}c.set_gpr(2,result);});
    add(0xCD203292u,[](auto &s,auto &r,auto &c){auto id=c.gpr[4],pattern=c.gpr[5],out=c.gpr[6];if(out&&!ptr(r,out)){c.set_gpr(2,bad_ptr);return;}auto result=s.sync_->reset_event(id,pattern);if(!result){auto count=s.count_waiters(Wait::Event,id);if(out)r.memory().store32(out,count);s.cancel_waiters(Wait::Event,id,pattern);}c.set_gpr(2,result);});
    add(0x4E3A1105u,[](auto &s,auto &r,auto &c){auto id=c.gpr[4],n=c.gpr[5],to=c.gpr[6];if(to&&!ptr(r,to)){c.set_gpr(2,bad_ptr);return;}auto result=s.sync_->validate_sema_wait(id,std::bit_cast<std::int32_t>(n));if(result){c.set_gpr(2,result);return;}bool queued=false;for(auto &[uid,t]:s.threads_)if((t.state==State::Waiting||(t.continuation&&t.continuation->state==State::Waiting))&&t.wait==Wait::Sema&&t.target==id){queued=true;break;}result=queued?sema_empty:s.sync_->poll(id,std::bit_cast<std::int32_t>(n));if(result==sema_empty){if(!s.interrupts_enabled()||s.dispatch_owner_||s.threads_.at(s.current_).continuation){c.set_gpr(2,0x800201a7);return;}s.block(s.threads_.at(s.current_),Wait::Sema,id,n,0,0,to);result=0;}c.set_gpr(2,result);});
    add(0x402FCF22u,[](auto &s,auto &r,auto &c){auto out=c.gpr[7];auto timeout=r.guest_arg(c,4);if(!timeout||(out&&!ptr(r,out))){c.set_gpr(2,bad_ptr);return;}auto to=*timeout;if(to&&!ptr(r,to)){c.set_gpr(2,bad_ptr);return;}auto id=c.gpr[4];std::uint32_t observed=0;auto result=s.sync_->poll_event(id,c.gpr[5],c.gpr[6],observed);if(out&&result==0)r.memory().store32(out,observed);if(result==event_miss){if(!s.interrupts_enabled()||s.dispatch_owner_||s.threads_.at(s.current_).continuation){c.set_gpr(2,0x800201a7);return;}if(!(s.sync_->event_attr(id)&0x200))for(auto &[uid,t]:s.threads_)if((t.state==State::Waiting||(t.continuation&&t.continuation->state==State::Waiting))&&t.wait==Wait::Event&&t.target==id){c.set_gpr(2,0x800201b0);return;}s.block(s.threads_.at(s.current_),Wait::Event,id,c.gpr[5],c.gpr[6],out,to);result=0;}c.set_gpr(2,result);});
}
std::shared_ptr<Scheduler> install_scheduler(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<SyncObjects> s,std::uint32_t b,std::uint32_t e){auto state=std::make_shared<Scheduler>(r,std::move(c),std::move(s),b,e);state->install_imports(state);return state;}
std::shared_ptr<Scheduler> install_scheduler(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<SyncObjects> s,std::shared_ptr<Partition> p){auto state=std::make_shared<Scheduler>(r,std::move(c),std::move(s),std::move(p));state->install_imports(state);return state;}
}
