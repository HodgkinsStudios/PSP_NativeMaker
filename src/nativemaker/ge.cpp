#include "psp_nativemaker/ge.hpp"
#include "psprecomp/common.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <vector>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t invalid_pointer=0x80000103,invalid_mode=0x80000107,invalid_id=0x80000100,busy=0x80000021,unsupported=0x80000004,cannot_wait=0x800201a7;
constexpr auto complete=Ge::Status::Complete;
// GE rectangular copy. Stage the source to keep all guest range checks ahead of
// writes. Overlapping physical ranges are deliberately rejected pending hardware
// measurement of copy order; cached/uncached and VRAM mirrors are normalized.
void transfer(psprecomp::GuestMemory &m,const GeRegisters&r,std::uint32_t mode){
    if(mode>1)throw std::runtime_error("GE unsupported transfer mode");
    const unsigned bpp=mode?4:2,w=(r.data(0xee)&1023)+1,h=((r.data(0xee)>>10)&1023)+1;
    struct Rect{std::uint32_t addr;unsigned stride,x,y;};
    auto rect=[&](unsigned reg,unsigned pos){auto hi=r.data(reg+1),xy=r.data(pos);return Rect{(r.data(reg)&0xfffff0)|((hi&0xff0000)<<8),hi&0x7f8,xy&1023,(xy>>10)&1023};};
    auto src=rect(0xb2,0xeb),dst=rect(0xb4,0xec);
    auto row=[&](Rect q,unsigned i){return std::uint64_t(q.addr)+(std::uint64_t(q.y+i)*q.stride+q.x)*bpp;};
    auto interval=[&](Rect q){if(!q.stride||q.stride>1024||q.x+w>q.stride)throw std::runtime_error("GE invalid transfer stride/width");auto lo=row(q,0),hi=row(q,h-1)+w*bpp;
        if(hi>0x100000000ull)throw std::runtime_error("GE transfer address overflow");
        auto a=psprecomp::GuestMemory::canonical(static_cast<std::uint32_t>(lo));auto len=hi-lo;
        if(!m.contains(static_cast<std::uint32_t>(lo),static_cast<std::size_t>(len)))throw std::runtime_error("GE transfer memory range");
        if(a>=0x04000000&&a<0x04800000){a=0x04000000+((a-0x04000000)%0x200000);if(std::uint64_t(a)+len>0x04200000)throw std::runtime_error("GE transfer crosses VRAM mirror boundary");}
        return std::pair<std::uint64_t,std::uint64_t>{a,std::uint64_t(a)+len};};
    auto [a,b]=interval(src);auto [c,d]=interval(dst);if(a<d&&c<b)throw std::runtime_error("GE overlapping transfer not supported");
    std::vector<std::uint8_t> bytes(std::size_t(w)*h*bpp);
    for(unsigned y=0;y<h;++y)m.copy_out(static_cast<std::uint32_t>(row(src,y)),std::span<std::uint8_t>(bytes).subspan(std::size_t(y)*w*bpp,w*bpp));
    for(unsigned y=0;y<h;++y)m.copy_in(static_cast<std::uint32_t>(row(dst,y)),std::span<const std::uint8_t>(bytes).subspan(std::size_t(y)*w*bpp,w*bpp));
}
}
Ge::Ge(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<Scheduler> s):rt_(r),clock_(std::move(c)),scheduler_(s){if(!clock_||!s)throw std::invalid_argument("GE requires clock and scheduler");}
bool Ge::valid(std::uint32_t a)const{return !(a&3)&&rt_.memory().contains(a,4);}
std::uint32_t Ge::enqueue(std::uint32_t pc,std::uint32_t stall,std::uint32_t cb,std::uint32_t args,bool head){
    pc&=0xfffffff;stall&=0xfffffff;if(!valid(pc)||(stall&&!valid(stall)))return invalid_pointer;
    std::uint32_t stack=0,count=0;
    if(args){
        auto &m=rt_.memory();
        if((args&3u)||!m.contains(args,8))return invalid_pointer;
        const auto size=m.load32(args),context=m.load32(args+4);
        if(size<8)return 0x80000104u;
        if(context){if((context&3u)||!m.contains(context,2048))return invalid_pointer;return unsupported;}
        if(size>=16){
            if(!m.contains(args,16))return invalid_pointer;
            count=m.load32(args+8);stack=m.load32(args+12);
            if(count>=256)return 0x80000104u;
            if((stack&3u)||(count&&(!stack||!m.contains(stack,std::size_t(count)*32))))return invalid_pointer;
            stack=psprecomp::GuestMemory::canonical(stack);
            // Hardware CALL keeps its two register slots. The guest stack
            // is for signal subroutine commands (which still fault explicitly).
            // Track its reservation and prevent sharing with an active list.
            for(auto id:queue_){const auto &other=lists_.at(id);if(stack&&other.started&&other.signal_stack==stack)return busy;}
        }
    }
    if(cb!=0xffffffffu&&(cb>=callbacks_.size()||!callbacks_[cb]))return invalid_id;
    if(head&&!queue_.empty()&&!paused_)return busy;
    if(queue_.size()>=64||next_id_==0x7fffffffu)return busy;
    while(lists_.size()>=64){auto it=std::find_if(lists_.begin(),lists_.end(),[](auto &p){return p.second.status==complete;});if(it==lists_.end())return busy;lists_.erase(it);}
    auto id=next_id_++;auto &l=lists_.emplace(id,List{pc,stall}).first->second;l.cb=cb;l.signal_stack=stack;l.signal_stack_count=count;if(cb!=0xffffffffu)l.cb_generation=callbacks_[cb]->generation;if(head)queue_.push_front(id);else queue_.push_back(id);
    arm();return id;
}
std::uint32_t Ge::update(std::uint32_t id,std::uint32_t stall){auto i=lists_.find(id);if(i==lists_.end())return invalid_id;if(i->second.status==complete)return busy;stall&=0xfffffff;if(stall&&!valid(stall))return invalid_pointer;i->second.stall=stall;if(i->second.status==Status::Stalled&&stall!=i->second.pc)i->second.status=Status::Drawing;arm();return 0;}
std::uint32_t Ge::sync(std::uint32_t id,std::uint32_t mode,bool all){
    if(mode>1)return invalid_mode;
    if(!all&&!lists_.contains(id))return invalid_id;
    if(mode==1){if(all){if(queue_.empty())return 0;return static_cast<std::uint32_t>(paused_?Status::Paused:lists_.at(queue_.front()).status);}return static_cast<std::uint32_t>(lists_.at(id).status);}
    if(all?queue_.empty():lists_.at(id).status==complete)return 0;
    auto s=scheduler_.lock();if(!s)return cannot_wait;
    auto weak=weak_from_this();return s->wait_external(id,[weak,id,all]()->std::optional<std::uint32_t>{auto g=weak.lock();if(!g)return invalid_id;if(all){if(g->queue_.empty())return 0;}else {auto it=g->lists_.find(id);if(it==g->lists_.end())return invalid_id;if(it->second.status==complete)return 0;}return {};},false);
}
std::uint32_t Ge::stop_lists(std::uint32_t mode,std::uint32_t ptr){if(mode>1)return invalid_mode;if(ptr)return unsupported;if(queue_.empty())return busy;auto id=queue_.front();if(mode==1){for(auto x:queue_)lists_.erase(x);queue_.clear();paused_=false;}else{paused_=true;lists_.at(id).status=Status::Paused;}return id;}
std::uint32_t Ge::resume(){if(!paused_)return busy;paused_=false;if(!queue_.empty())lists_.at(queue_.front()).status=Status::Queued;arm();return 0;}
std::uint32_t Ge::dequeue(std::uint32_t id){auto i=lists_.find(id);if(i==lists_.end())return invalid_id;if(i->second.status!=Status::Queued)return busy;auto q=std::find(queue_.begin(),queue_.end(),id);if(q==queue_.end())return invalid_id;queue_.erase(q);lists_.erase(i);if(queue_.empty())paused_=false;arm();return 0;}
void Ge::arm(){if(armed_||paused_||finish_handler_||queue_.empty())return;auto &l=lists_.at(queue_.front());if(l.awaiting_finish)return;if(l.stall&&l.pc==l.stall){l.status=Status::Stalled;return;}auto s=scheduler_.lock();if(!s)return;if(clock_->now()==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("GE clock overflow");armed_=true;auto weak=weak_from_this();s->schedule_event(clock_->now()+1,[weak](Scheduler &){if(auto g=weak.lock()){g->armed_=false;g->process();}});}
void GeBackend::draw_immediate(psprecomp::GuestMemory &,const GeRegisters &,unsigned,std::uint32_t,std::span<const GeImmediateVertex>){throw std::runtime_error("GE immediate backend unavailable");}
void Ge::finish_immediate(List&l){
    if(l.imm_pending&&((l.imm_prim!=4&&l.imm_prim!=5)||l.imm_total<3))throw std::runtime_error("GE incomplete immediate primitive");
    l.imm_prim=7;l.imm_pending=0;l.imm_total=0;
}
void Ge::submit_immediate(List&l,std::uint32_t d){
    const unsigned prim=(d>>8)&7;
    if(prim!=7){finish_immediate(l);l.imm_prim=prim;l.imm_flags=d&0xfff800;}
    if(l.imm_prim==7||l.imm_prim==1||l.imm_prim==2)throw std::runtime_error("GE unsupported immediate primitive sequence");
    const auto f=[&](unsigned op){return double(std::bit_cast<float>(regs_.data(op)<<8));};
    const bool through=regs_.data(0x12)&0x800000;
    const auto x=(int(regs_.data(0xf0)&0xffff)-int(through?0x8000:regs_.data(0x4c)&0xffff))/16.;
    const auto y=(int(regs_.data(0xf1)&0xffff)-int(through?0x8000:regs_.data(0x4d)&0xffff))/16.;
    // Register initialization may contain a zero commit before any framebuffer
    // is configured. The all-zero, non-through point latch is a documented
    // reference-model reset convention; any configured surface draws normally.
    bool reset=!through&&!d&&!regs_.data(0x9d)&&!regs_.data(0x4c)&&!regs_.data(0x4d);
    for(unsigned i=0xf0;i<=0xf9;++i)if(i!=0xf7&&regs_.data(i))reset=false;
    if(reset){l.imm_total=1;return;}
    if(!backend_)throw std::runtime_error("GE immediate primitive without backend");
    if(l.imm_total==std::numeric_limits<unsigned>::max())throw std::runtime_error("GE immediate vertex count overflow");
    l.imm[l.imm_pending++]={x,y,double(regs_.data(0xf2)&0xffff),f(0xf3),f(0xf4),f(0xf5),regs_.data(0xf6)|((d&255)<<24),regs_.data(0xf9),regs_.data(0xf8)&255};++l.imm_total;
    const unsigned needed=l.imm_prim==0?1:l.imm_prim==6?2:3;
    if(l.imm_pending<needed)return;
    if(l.imm_prim==4||l.imm_prim==5){auto triangle=l.imm;if(l.imm_prim==4&&!(l.imm_total&1))std::swap(triangle[0],triangle[1]);
        backend_->draw_immediate(rt_.memory(),regs_,3,l.imm_flags,triangle);
        if(l.imm_prim==4)l.imm[0]=l.imm[1];l.imm[1]=l.imm[2];l.imm_pending=2;
    }else{backend_->draw_immediate(rt_.memory(),regs_,l.imm_prim,l.imm_flags,std::span(l.imm).first(needed));l.imm_pending=0;}
}
void Ge::process(){
    const bool batch=backend_&&backend_->wants_batching();
    if(!batch){process_commands(false);return;}
    backend_->begin_batch();
    GeFlushReason reason;try{reason=process_commands(true);}catch(...){backend_->end_batch(GeFlushReason::EventFault);throw;}
    backend_->end_batch(reason);
}
GeFlushReason Ge::process_commands(bool batch){
    if(paused_||finish_handler_||queue_.empty())return GeFlushReason::EventEnd;
    auto id=queue_.front();auto &l=lists_.at(id);if(l.awaiting_finish)return GeFlushReason::EventEnd;auto &m=rt_.memory();l.status=Status::Drawing;l.started=true;
    for(unsigned budget=0;budget<64;++budget){
        if(l.stall&&l.pc==l.stall){l.status=Status::Stalled;return GeFlushReason::Stall;}
        if(!valid(l.pc))throw std::runtime_error("GE invalid command address "+psprecomp::hex32(l.pc));
        // A display list can reside in EDRAM and be modified by rendering.
        // Do not fetch such a command until pending target writes are visible.
        if(batch&&psprecomp::GuestMemory::canonical(l.pc)<psprecomp::GuestMemory::kPhysicalBase)backend_->flush_batch(GeFlushReason::CommandFetch);
        auto pc=l.pc,word=m.load32(pc),op=word>>24,d=word&0xffffff;l.pc+=4;
        // Transfers/CLUT, immediate mode, synchronization and callbacks are
        // conservative barriers. Ordinary register changes have no memory IO.
        if(batch&&(op==0xea||op==0xc4||op==0xcb||op==0xcc||op==0xf7||op==0x0c||op==0x0e||op==0x0f)){
            bool defer=false;
            if(op==0xc4){
                const auto blocks=d&0x3fu;
                const auto address=(regs_.data(0xb0)&0xfffff0)|((regs_.data(0xb1)&0xf0000)<<8);
                // Invalid/zero loads keep their historical barrier. No EDRAM
                // observation, guest yield or RAM mutation can pass this gate.
                if(blocks&&blocks<=32&&psprecomp::GuestMemory::canonical(address)>=psprecomp::GuestMemory::kPhysicalBase&&m.contains(address,std::size_t(blocks)*32)&&!l.finished&&!l.signaled&&!l.imm_pending)
                    defer=backend_->defer_validated_ram_clut();
            }
            if(!defer)backend_->flush_batch(op==0xea?GeFlushReason::Transfer:op==0xc4?GeFlushReason::Clut:(op==0xcb||op==0xcc)?GeFlushReason::TextureBarrier:op==0xf7?GeFlushReason::ImmediateCommand:GeFlushReason::EndSignalFinish);
        }
        auto error=[&](const char *why){throw std::runtime_error(std::string("GE ")+why+" at "+psprecomp::hex32(pc)+" word "+psprecomp::hex32(word));};
        // Public command encodings; original bounded execution, not a port of another emulator.
        if((l.finished||l.signaled)&&op!=0x0c)error("expected END after SIGNAL/FINISH");
        // Do not silently reinterpret partially assembled vertices under a new
        // raster state. Control flow/stalls and attribute latches are allowed.
        const bool partial=l.imm_pending&&((l.imm_prim!=4&&l.imm_prim!=5)||l.imm_total<3);
        if(partial&&!(op>=0xf0&&op<=0xf9)&&op!=0&&op!=0xff&&op!=0x08&&op!=0x0a&&op!=0x0b)error("state change during incomplete immediate primitive");
        switch(op){
        case 0x00:case 0xff:break;
        case 0xf0:case 0xf1:case 0xf2:case 0xf3:case 0xf4:case 0xf5:case 0xf6:case 0xf8:case 0xf9:break;
        case 0xf7:submit_immediate(l,d);break;
        case 0x01:regs_.vertex=regs_.relative(d);break;
        case 0x02:regs_.index=regs_.relative(d);break;
        case 0x04:finish_immediate(l);if(!backend_)error("primitive without rendering backend");backend_->draw(m,regs_,(d>>16)&7,d&0xffff);break;
        case 0x08:l.pc=regs_.relative(d&0xfffffc);break;
        case 0x0a:if(l.depth==l.stack.size())error("CALL stack overflow");l.stack[l.depth++]={l.pc,regs_.offset};l.pc=regs_.relative(d&0xfffffc);break;
        case 0x0b:if(!l.depth)error("RET stack underflow");--l.depth;l.pc=l.stack[l.depth].pc;regs_.offset=l.stack[l.depth].offset;break;
        case 0x0e:finish_immediate(l);if((d>>16)!=2)error("unsupported SIGNAL behavior");l.signaled=true;l.token=d&0xffff;break;
        case 0x0f:finish_immediate(l);l.finished=true;l.token=d&0xffff;break;
        case 0x0c:
            if(l.signaled){l.signaled=false;queue_callback(id,false);break;}
            if(!l.finished)error("END without SIGNAL/FINISH");
            regs_.command[op]=word;
            if(!queue_callback(id,true))finish_list(id);
            return GeFlushReason::EventEnd;
        case 0x10:case 0x12:case 0x15:case 0x16:break;
        case 0x13:regs_.offset=d<<8;break;
        case 0x14:regs_.offset=pc;break;
        // Float24 matrix streams; track actual writes as provenance. Reset
        // values are zero, and unwritten cells retain that state.
        case 0x2a:if(d>=96)error("bone matrix index out of range");regs_.bone_cursor=d;break;
        case 0x2b:{auto i=regs_.bone_cursor;if(i>=96)error("bone matrix stream overflow");auto &bone=regs_.bones[i/12];bone.values[i%12]=std::bit_cast<float>(d<<8);bone.written|=1u<<(i%12);regs_.bone_cursor=i+1;break;}
        // Retain documented state even when the current draw does not use it.
        // The backend validates the active feature when rendering.
        case 0x2c:case 0x2d:case 0x2e:case 0x2f:case 0x30:case 0x31:case 0x32:case 0x33:
        case 0x36:case 0x37:case 0x38:
        case 0xa1:case 0xa2:case 0xa3:case 0xa4:case 0xa5:case 0xa6:case 0xa7:
        case 0xa9:case 0xaa:case 0xab:case 0xac:case 0xad:case 0xae:case 0xaf:
        case 0xb9:case 0xba:case 0xbb:case 0xbc:case 0xbd:case 0xbe:case 0xbf:
        case 0xc1:case 0xcd:case 0xce:case 0xcf:case 0xd0:
        case 0xe2:case 0xe3:case 0xe4:case 0xe5:case 0xe6:break;
        case 0x3a:case 0x3c:case 0x3e:case 0x40:{
            auto set=[&](auto &matrix){if(d>=matrix.values.size())error("matrix index out of range");matrix.cursor=d;};
            if(op==0x3a)set(regs_.world);else if(op==0x3c)set(regs_.view);else if(op==0x3e)set(regs_.projection);else set(regs_.texture_matrix);break;}
        case 0x3b:case 0x3d:case 0x3f:case 0x41:{
            auto put=[&](auto &matrix){auto i=matrix.cursor;if(i>=matrix.values.size())error("matrix stream overflow");matrix.values[i]=std::bit_cast<float>(d<<8);matrix.written|=1u<<i;matrix.cursor=(i+1)&15;};
            if(op==0x3b)put(regs_.world);else if(op==0x3d)put(regs_.view);else if(op==0x3f)put(regs_.projection);else put(regs_.texture_matrix);break;}
        case 0x42:case 0x43:case 0x44:case 0x45:case 0x46:case 0x47:case 0x48:case 0x49:case 0x4a:case 0x4b:case 0x4c:case 0x4d:break;
        // Explicitly supported state registers. Matrix streams,
        // other signal modes, curves and bounding boxes are not no-ops.
        case 0x17:case 0x18:case 0x19:case 0x1a:case 0x1b:case 0x1c:case 0x1d:case 0x1e:case 0x1f:
        case 0x20:case 0x21:case 0x22:case 0x23:case 0x24:case 0x25:case 0x26:case 0x27:case 0x28:break;
        case 0xea:transfer(m,regs_,d);break;
        case 0xb2:case 0xb3:case 0xb4:case 0xb5:case 0xeb:case 0xec:case 0xee:
        case 0xd6:case 0xd7:case 0xde:case 0xe7:break;
        // No texture cache in scalar backend: FLUSH/SYNC preserve ordering
        // by construction. Unsupported sampling state is rejected at draw.
        case 0xc4:{
            // CLUT load transfers 32-byte blocks into retained GE palette RAM.
            // Limit to the supported 1 KiB logical palette; larger loads are
            // deliberately rejected until wrapping/timing is established.
            const auto blocks=d&0x3fu;
            if(blocks>32)error("unsupported CLUT load count");
            const auto bytes=static_cast<std::size_t>(blocks)*32;
            if(bytes){auto address=(regs_.data(0xb0)&0xfffff0)|((regs_.data(0xb1)&0xf0000)<<8);
                if(!m.contains(address,bytes))error("CLUT load memory range");
                m.copy_out(address,std::span(regs_.palette).first(bytes));regs_.palette_loaded=std::max(regs_.palette_loaded,bytes);}
            break;}
        case 0xa0:case 0xa8:case 0xb0:case 0xb1:case 0xb8:case 0xc5:case 0xc0:case 0xc2:case 0xc3:case 0xc6:case 0xc7:case 0xc8:case 0xc9:case 0xca:case 0xcb:case 0xcc:case 0xdb:
        case 0xd8:case 0xd9:case 0xda:case 0xdc:case 0xdd:case 0xdf:case 0xe0:case 0xe1:
        case 0x50:case 0x51:case 0x53:case 0x54:case 0x55:case 0x56:case 0x57:case 0x58:case 0x5b:case 0x5c:case 0x5d:case 0x5e:
        case 0x5f:case 0x60:case 0x61:case 0x62:
        case 0x63:case 0x64:case 0x65:case 0x66:case 0x67:case 0x68:case 0x69:case 0x6a:case 0x6b:case 0x6c:case 0x6d:case 0x6e:
        case 0x6f:case 0x70:case 0x71:case 0x72:case 0x73:case 0x74:case 0x75:case 0x76:case 0x77:case 0x78:case 0x79:case 0x7a:
        case 0x7b:case 0x7c:case 0x7d:case 0x7e:case 0x7f:case 0x80:case 0x81:case 0x82:case 0x83:case 0x84:case 0x85:case 0x86:
        case 0x87:case 0x88:case 0x89:case 0x8a:case 0x8b:case 0x8c:case 0x8d:case 0x8e:
        case 0x8f:case 0x90:case 0x91:case 0x92:case 0x93:case 0x94:case 0x95:case 0x96:case 0x97:case 0x98:case 0x99:case 0x9a:case 0x9b:case 0x9c:case 0x9d:case 0x9e:case 0x9f:case 0xd2:case 0xd3:case 0xd4:case 0xd5:case 0xe8:case 0xe9:break;
        default:error("unsupported command");
        }
        regs_.command[op]=word;
    }
    if(batch)backend_->flush_batch(GeFlushReason::Budget);
    arm();return GeFlushReason::EventEnd;
}
std::uint32_t Ge::set_callback(std::uint32_t p,std::uint32_t gp){
    auto &m=rt_.memory();if(!p||(p&3)||!m.contains(p,16))return invalid_pointer;
    Callback cb{m.load32(p),m.load32(p+4),m.load32(p+8),m.load32(p+12),gp,0};
    if((cb.signal&&!rt_.has_function(cb.signal))||(cb.finish&&!rt_.has_function(cb.finish)))return invalid_pointer;
    for(unsigned i=0;i<callbacks_.size();++i)if(!callbacks_[i]){cb.generation=++callback_generation_;callbacks_[i]=cb;return i;}
    return 0x80020190u;
}
std::uint32_t Ge::unset_callback(std::uint32_t id){if(id>=callbacks_.size())return invalid_id;callbacks_[id].reset();return 0;}
void Ge::finish_list(std::uint32_t id){if(queue_.empty()||queue_.front()!=id)return;auto &l=lists_.at(id);l.awaiting_finish=false;l.status=complete;queue_.pop_front();if(!queue_.empty())lists_.at(queue_.front()).status=Status::Queued;arm();}
bool Ge::queue_callback(std::uint32_t id,bool finish){
    auto &l=lists_.at(id);auto slot=l.cb;auto generation=l.cb_generation;
    if(slot>=callbacks_.size()||!callbacks_[slot]||callbacks_[slot]->generation!=generation)return false;
    auto &cb=*callbacks_[slot];auto entry=finish?cb.finish:cb.signal;if(!entry)return false;
    auto s=scheduler_.lock();if(!s)throw std::runtime_error("GE interrupt scheduler expired");
    auto weak=weak_from_this();auto token=l.token,pc=l.pc;
    if(!s->queue_interrupt([weak,slot,generation,id,finish,token,pc]()->std::optional<Scheduler::InterruptCall>{
        auto g=weak.lock();if(!g)return {};auto i=g->lists_.find(id);if(i==g->lists_.end())return {};
        if(!g->callbacks_[slot]||g->callbacks_[slot]->generation!=generation){if(finish)g->finish_list(id);return {};}
        auto &cb=*g->callbacks_[slot];auto entry=finish?cb.finish:cb.signal;
        if(finish){g->finish_handler_=true;g->finish_list(id);}
        Scheduler::InterruptCall call{entry,cb.gp,token,finish?cb.finish_arg:cb.signal_arg,pc};
        if(finish)call.on_return=[weak]{if(auto g=weak.lock()){g->finish_handler_=false;g->arm();}};
        return call;
    }))throw std::runtime_error("GE interrupt queue overflow");
    if(finish)l.awaiting_finish=true;
    return true;
}
void Ge::install_imports(const std::shared_ptr<Ge>&g){auto add=[&](auto nid,auto fn){rt_.register_hle("sceGe_user",nid,fn);};
    add(0xE47E40E4u,[](auto &,auto &c){c.set_gpr(2,psprecomp::GuestMemory::kVramPhysicalBase);});
    add(0x1F6752ADu,[](auto &r,auto &c){c.set_gpr(2,r.memory().vram_size());});
    add(0x547EC5F0u,[](auto &r,auto &c){c.set_gpr(2,r.memory().vram_size());});
    add(0xAB49E76Au,[g](auto &,auto &c){c.set_gpr(2,g->enqueue(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],false));});
    add(0x1C0D95A6u,[g](auto &,auto &c){c.set_gpr(2,g->enqueue(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],true));});
    add(0xE0D68148u,[g](auto &,auto &c){c.set_gpr(2,g->update(c.gpr[4],c.gpr[5]));});
    add(0x03444EB4u,[g](auto &,auto &c){c.set_gpr(2,g->sync(c.gpr[4],c.gpr[5],false));});
    add(0xB287BD61u,[g](auto &,auto &c){c.set_gpr(2,g->sync(0,c.gpr[4],true));});
    add(0xB448EC0Du,[g](auto &,auto &c){c.set_gpr(2,g->stop_lists(c.gpr[4],c.gpr[5]));});
    add(0x4C06E472u,[g](auto &,auto &c){c.set_gpr(2,g->resume());});
    add(0x5FB86AB0u,[g](auto &,auto &c){c.set_gpr(2,g->dequeue(c.gpr[4]));});
    add(0xA4FC06A4u,[g](auto &,auto &c){c.set_gpr(2,g->set_callback(c.gpr[4],c.gpr[28]));});
    add(0x05DB22CEu,[g](auto &,auto &c){c.set_gpr(2,g->unset_callback(c.gpr[4]));});
    add(0xDC93CFEFu,[g](auto &,auto &c){c.set_gpr(2,c.gpr[4]<256?g->regs_.command[c.gpr[4]]:invalid_mode);});
}
std::shared_ptr<Ge> install_ge(psprecomp::Runtime &r,const std::shared_ptr<VirtualClock>&c,const std::shared_ptr<Scheduler>&s){auto g=std::make_shared<Ge>(r,c,s);g->install_imports(g);return g;}
}
