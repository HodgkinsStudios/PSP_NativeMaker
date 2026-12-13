#include "psp_nativemaker/audio.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t busy=0x80260002,invalid_channel=0x80260003,no_channels=0x80260005,invalid_length=0x80260006,invalid_format=0x80260007,not_reserved=0x80260008,invalid_volume=0x8026000b,already_reserved=0x80268002,invalid_pointer=0x80000103,cannot_wait=0x800201a7;
constexpr bool valid_length(std::uint32_t n){return n>=64&&n<=65472&&!(n&63);}
constexpr bool valid_format(std::uint32_t n){return n==0||n==0x10;}
std::int16_t clipped(std::int64_t v){return static_cast<std::int16_t>(std::clamp<std::int64_t>(v,-32768,32767));}
}
std::uint64_t Audio::frame_at(std::uint64_t us) noexcept {return us/1000000*sample_rate+us%1000000*sample_rate/1000000;}
std::uint64_t Audio::deadline(std::uint64_t frame) noexcept {
    const auto tail=(frame%sample_rate*1000000+sample_rate-1)/sample_rate;
    if(frame/sample_rate>(std::numeric_limits<std::uint64_t>::max()-tail)/1000000)return std::numeric_limits<std::uint64_t>::max();
    return frame/sample_rate*1000000+tail;
}
Audio::Audio(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<Scheduler> s):rt_(r),clock_(std::move(c)),scheduler_(s){if(!clock_||!s)throw std::invalid_argument("Audio needs clock and scheduler");cursor_=frame_at(clock_->now());}
void Audio::sync(){
    const auto end=frame_at(clock_->now());
    // Bound catch-up after long host stalls; retain newest one second only.
    if(end-cursor_>history_frames){dropped_+=history_.size()/2+end-cursor_-history_frames;history_.clear();cursor_=end-history_frames;}
    for(;cursor_<end;++cursor_){
        std::int64_t l=0,r=0;
        for(auto &c:channels_)if(!c.pcm.empty()&&cursor_>=c.start&&cursor_-c.start<c.pcm.size()/2){const auto i=static_cast<std::size_t>((cursor_-c.start)*2);l+=c.pcm[i];r+=c.pcm[i+1];}
        for(const auto &b:src_.buffers)if(cursor_>=b.start&&cursor_-b.start<b.pcm.size()/2){const auto i=static_cast<std::size_t>((cursor_-b.start)*2);l+=b.pcm[i];r+=b.pcm[i+1];}
        if(history_.size()==history_frames*2){history_.pop_front();history_.pop_front();++dropped_;}
        history_.push_back(clipped(l));history_.push_back(clipped(r));
    }
    for(auto &c:channels_)if(!c.pcm.empty()&&end>=c.start+c.pcm.size()/2)c.pcm.clear();
    bool completed=false;
    while(!src_.buffers.empty()&&end>=src_.buffers.front().start+src_.buffers.front().pcm.size()/2){src_.buffers.pop_front();completed=true;src_.completion=true;}
    if(completed)src_schedule();
}
std::vector<std::int16_t> Audio::drain_pcm(){sync();std::vector<std::int16_t> result(history_.begin(),history_.end());history_.clear();return result;}
std::uint32_t Audio::reserve(std::uint32_t id,std::uint32_t n,std::uint32_t fmt){
    sync();if(!valid_length(n))return invalid_length;if(!valid_format(fmt))return invalid_format;
    if(id==0xffffffffu){for(id=0;id<channel_count&&channels_[id].reserved;++id){}if(id==channel_count)return no_channels;}
    if(id>=channel_count)return invalid_channel;
    auto &c=channels_[id];if(c.reserved)return already_reserved;c.reserved=true;c.length=n;c.format=fmt;c.left=c.right=0x8000;++c.generation;return id;
}
std::uint32_t Audio::release(std::uint32_t id){sync();if(id>=channel_count)return invalid_channel;auto &c=channels_[id];if(!c.reserved)return not_reserved;if(auto scheduler=scheduler_.lock())scheduler->cancel_event(c.event);c.event=0;c.reserved=false;c.pcm.clear();++c.generation;return 0;}
std::uint32_t Audio::configure(std::uint32_t id,std::uint32_t value,unsigned field){sync();if(id>=channel_count)return invalid_channel;auto &c=channels_[id];if(!c.reserved)return not_reserved;if(field==0){if(!valid_length(value))return invalid_length;c.length=value;}else{if(!valid_format(value))return invalid_format;c.format=value;}return 0;}
std::uint32_t Audio::volume(std::uint32_t id,std::uint32_t l,std::uint32_t r){sync();if(id>=channel_count)return invalid_channel;auto &c=channels_[id];if(!c.reserved)return not_reserved;if(l>0x8000||r>0x8000)return invalid_volume;c.left=l;c.right=r;return 0;}
std::uint32_t Audio::remaining(std::uint32_t id){sync();if(id>=channel_count)return invalid_channel;auto &c=channels_[id];if(!c.reserved)return not_reserved;return c.pcm.empty()?0:static_cast<std::uint32_t>(c.start+c.pcm.size()/2-cursor_);}
std::uint32_t Audio::enqueue(unsigned id,std::uint32_t n,std::uint32_t fmt,std::uint32_t l,std::uint32_t r,std::uint32_t ptr){
    auto &c=channels_[id];auto &m=rt_.memory();const auto bytes=n*(fmt?2u:4u);
    if(!ptr||(ptr&1)||!m.contains(ptr,bytes))return invalid_pointer;
    const auto at=deadline(cursor_+n);if(at<=clock_->now())return cannot_wait;
    auto scheduler=scheduler_.lock();if(!scheduler)return cannot_wait;
    c.pcm.resize(n*2);c.start=cursor_;c.left=l;c.right=r;
    for(unsigned i=0;i<n;++i){const auto a=ptr+i*(fmt?2u:4u);const auto left=std::bit_cast<std::int16_t>(m.load16(a)),right=fmt?left:std::bit_cast<std::int16_t>(m.load16(a+2));c.pcm[i*2]=static_cast<std::int16_t>(std::int64_t(left)*l/32768);c.pcm[i*2+1]=static_cast<std::int16_t>(std::int64_t(right)*r/32768);}
    // Completion event drives idle-time waits and commits audible samples.
    scheduler->cancel_event(c.event);
    c.event=scheduler->schedule_event(at,[weak=weak_from_this(),id](Scheduler &){if(auto a=weak.lock()){a->channels_[id].event=0;a->sync();}});return n;
}
std::uint32_t Audio::output(std::uint32_t id,std::uint32_t l,std::uint32_t r,std::uint32_t ptr,bool blocking){
    sync();if(id>=channel_count)return invalid_channel;auto &c=channels_[id];if(!c.reserved)return not_reserved;
    if(l==0xffffffffu)l=c.left;
    if(r==0xffffffffu)r=c.right;
    if(l>0x8000||r>0x8000)return invalid_volume;
    const auto n=c.length,fmt=c.format;const auto generation=c.generation;
    if(ptr&&((ptr&1)||!rt_.memory().contains(ptr,n*(fmt?2u:4u))))return invalid_pointer;
    if(c.pcm.empty())return ptr?enqueue(id,n,fmt,l,r,ptr):0;
    if(!blocking)return busy;
    auto s=scheduler_.lock();if(!s)return cannot_wait;
    // Capture config at call time; guest PCM is read when the wait completes.
    // A released/re-reserved channel never accepts a previous owner's wait.
    return s->wait_external(id,[self=shared_from_this(),id,generation,n,fmt,l,r,ptr]()->std::optional<std::uint32_t>{self->sync();auto &ch=self->channels_[id];if(!ch.reserved||ch.generation!=generation)return not_reserved;if(!ch.pcm.empty())return {};return ptr?self->enqueue(id,n,fmt,l,r,ptr):0;},false);
}
std::uint32_t Audio::src_reserve(std::uint32_t n,std::uint32_t rate,std::uint32_t fmt){
    sync();n&=0x7fffffffu;
    if(fmt==4)return 0x80000003;
    if(fmt!=2||n<17||n>4111)return 0x80000104;
    constexpr std::array<unsigned,10> allowed{0,8000,11025,12000,16000,22050,24000,32000,44100,48000};
    if(std::find(allowed.begin(),allowed.end(),rate)==allowed.end())return 0x8026000a;
    if(src_.reserved)return already_reserved;
    src_.reserved=true;src_.length=n;src_.rate=rate?rate:44100;src_.remainder=0;src_.completion=false;++src_.generation;return 0;
}
std::uint32_t Audio::src_release(){
    sync();if(!src_.reserved)return not_reserved;
    if(!src_.buffers.empty())return already_reserved;
    src_.reserved=false;src_.completion=false;++src_.generation;return 0;
}
std::uint32_t Audio::src_length(std::uint32_t n){
    sync();if(n<17||n>4111)return invalid_length;
    if(!src_.reserved)return not_reserved;
    src_.length=n;return 0;
}
std::uint32_t Audio::src_remaining(){sync();return src_.reserved?static_cast<std::uint32_t>(src_.buffers.size())*src_.length:not_reserved;}
void Audio::src_schedule(){
    auto scheduler=scheduler_.lock();if(!scheduler)return;
    scheduler->cancel_event(src_.event);src_.event=0;
    if(src_.buffers.empty())return;
    const auto &front=src_.buffers.front();auto at=deadline(front.start+front.pcm.size()/2);
    if(at<=clock_->now())return;
    src_.event=scheduler->schedule_event(at,[weak=weak_from_this(),generation=src_.generation](Scheduler&){if(auto a=weak.lock();a&&a->src_.generation==generation){a->src_.event=0;a->sync();}});
}
std::uint32_t Audio::src_output(std::uint32_t vol,std::uint32_t ptr){
    sync();if(vol>0xfffff)return invalid_volume;
    if(!src_.reserved)return not_reserved;
    if(src_.buffers.size()>=2)return busy;
    auto s=scheduler_.lock();if(!s||s->in_interrupt())return cannot_wait;
    std::uint32_t result=0;
    if(ptr){
        auto &m=rt_.memory();const auto n=src_.length;
        if((ptr&1)||!m.contains(ptr,n*4))return invalid_pointer;
        const bool idle=src_.buffers.empty();if(idle)src_.remainder=0;
        auto total=std::uint64_t(n)*sample_rate+src_.remainder;
        const auto frames=static_cast<unsigned>(total/src_.rate);src_.remainder=static_cast<unsigned>(total%src_.rate);
        SrcBuffer b;b.start=idle?cursor_:src_.buffers.back().start+src_.buffers.back().pcm.size()/2;b.pcm.resize(frames*2);
        // Bounded block-linear interpolation. Tail clamps to the last sample;
        // fractional duration carries across queued buffers. No host clock used.
        for(unsigned i=0;i<frames;++i){const auto q=std::uint64_t(i)*src_.rate;const auto j=std::min<unsigned>(static_cast<unsigned>(q/sample_rate),n-1),k=std::min(j+1,n-1);auto frac=static_cast<std::int64_t>(q%sample_rate);
            for(unsigned ch=0;ch<2;++ch){const auto a=std::bit_cast<std::int16_t>(m.load16(ptr+j*4+ch*2)),z=std::bit_cast<std::int16_t>(m.load16(ptr+k*4+ch*2));auto v=(std::int64_t(a)*(sample_rate-frac)+std::int64_t(z)*frac)/sample_rate;b.pcm[i*2+ch]=clipped(v*vol/32768);}}
        src_.buffers.push_back(std::move(b));result=n;
        if(idle){src_.completion=true;src_schedule();}
    }else if(src_.buffers.empty())return 0;
    if(src_.completion){src_.completion=false;return result;}
    const auto generation=src_.generation;
    return s->wait_external(0x100,[self=shared_from_this(),generation,result]()->std::optional<std::uint32_t>{self->sync();if(!self->src_.reserved||self->src_.generation!=generation)return not_reserved;if(!self->src_.completion)return {};self->src_.completion=false;return result;},false);
}
void Audio::install_imports(const std::shared_ptr<Audio> &a){
    auto add=[&](auto nid,auto fn){rt_.register_hle("sceAudio",nid,[a,fn](auto &,auto &c){c.set_gpr(2,fn(*a,c));});};
    add(0x01562ba3u,[](auto&s,auto&c){return s.src_reserve(c.gpr[4],44100,2);});
    add(0x38553111u,[](auto&s,auto&c){return s.src_reserve(c.gpr[4],c.gpr[5],c.gpr[6]);});
    add(0x43196845u,[](auto&s,auto&){return s.src_release();});
    add(0x5c37c0aeu,[](auto&s,auto&){return s.src_release();});
    add(0x63f2889cu,[](auto&s,auto&c){return s.src_length(c.gpr[4]);});
    add(0x647cef33u,[](auto&s,auto&){return s.src_remaining();});
    add(0x2d53f36eu,[](auto&s,auto&c){return s.src_output(c.gpr[4],c.gpr[5]);});
    add(0xe0727056u,[](auto&s,auto&c){return s.src_output(c.gpr[4],c.gpr[5]);});
    add(0x5ec81c55u,[](auto &s,auto &c){return s.reserve(c.gpr[4],c.gpr[5],c.gpr[6]);});
    add(0x6fc46853u,[](auto &s,auto &c){return s.release(c.gpr[4]);});
    add(0xcb2e439eu,[](auto &s,auto &c){return s.configure(c.gpr[4],c.gpr[5],0);});
    add(0x95fd0c2du,[](auto &s,auto &c){return s.configure(c.gpr[4],c.gpr[5],1);});
    add(0xb7e1d8e7u,[](auto &s,auto &c){return s.volume(c.gpr[4],c.gpr[5],c.gpr[6]);});
    add(0xe9d97901u,[](auto &s,auto &c){return s.remaining(c.gpr[4]);});
    add(0xb011922fu,[](auto &s,auto &c){return s.remaining(c.gpr[4]);});
    add(0x8c1009b2u,[](auto &s,auto &c){return s.output(c.gpr[4],c.gpr[5],c.gpr[5],c.gpr[6],false);});
    add(0x136caf51u,[](auto &s,auto &c){return s.output(c.gpr[4],c.gpr[5],c.gpr[5],c.gpr[6],true);});
    add(0xe2d56b2du,[](auto &s,auto &c){return s.output(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],false);});
    add(0x13f592bcu,[](auto &s,auto &c){return s.output(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],true);});
}
std::shared_ptr<Audio> install_audio(psprecomp::Runtime &r,const std::shared_ptr<VirtualClock> &c,const std::shared_ptr<Scheduler> &s){auto a=std::make_shared<Audio>(r,c,s);a->install_imports(a);return a;}
}
