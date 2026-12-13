#include "psp_nativemaker/display.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t invalid_pointer=0x80000103,invalid_size=0x80000104,invalid_mode=0x80000107,invalid_format=0x80000108,invalid_value=0x800001fe,cannot_wait=0x800201a7;
constexpr std::uint64_t max64=std::numeric_limits<std::uint64_t>::max();
std::uint64_t frame_end(std::uint64_t n) noexcept {
    auto whole=n/LcdTiming::frame_denominator,rest=n%LcdTiming::frame_denominator;
    auto extra=(rest*LcdTiming::frame_numerator+LcdTiming::frame_denominator-1)/LcdTiming::frame_denominator;
    if(whole>(max64-extra)/LcdTiming::frame_numerator)return max64;
    return whole*LcdTiming::frame_numerator+extra;
}
bool output(psprecomp::GuestMemory &m,std::uint32_t p){return !p||(!(p&3)&&m.contains(p,4));}
std::uint8_t expand(unsigned x,unsigned bits){return static_cast<std::uint8_t>((x*255u+((1u<<bits)-1u)/2)/((1u<<bits)-1u));}
}
std::uint64_t LcdTiming::vcount(std::uint64_t now) noexcept {
    return now/frame_numerator*frame_denominator+(now%frame_numerator+blank_us)*frame_denominator/frame_numerator;
}
std::uint64_t LcdTiming::start(std::uint64_t count) noexcept {if(!count)return 0;auto end=frame_end(count);return end==max64?max64:end-blank_us;}
bool LcdTiming::in_vblank(std::uint64_t now) noexcept {auto n=vcount(now);return n&&now>=start(n)&&now<frame_end(n);}
Display::Display(psprecomp::Runtime &r,std::shared_ptr<VirtualClock> c,std::shared_ptr<Scheduler> s):rt_(r),clock_(std::move(c)),scheduler_(s){if(!clock_||!s)throw std::invalid_argument("Display needs guest clock and scheduler");}
void Display::sync(){if(pending_&&frame_count()>=latch_frame_){current_=latched_;pending_=false;}}
FrameBuffer Display::framebuffer(bool latched){sync();return latched?latched_:current_;}
std::uint32_t Display::set_framebuffer(FrameBuffer fb,bool next){
    sync();auto &m=rt_.memory();
    if(fb.format>3)return invalid_format;
    if((fb.address&15)|| (fb.address&&!m.contains(fb.address,1)))return invalid_pointer;
    if((fb.stride&63)||(fb.address&&!fb.stride))return invalid_size;
    const std::uint64_t span=(std::uint64_t(271)*fb.stride+480)*(fb.format==3?4u:2u);
    auto valid_span=[&](std::uint32_t address){return !address||(span<=std::numeric_limits<std::uint32_t>::max()&&m.contains(address,static_cast<std::size_t>(span)));};
    if(!valid_span(fb.address)||(next&&!valid_span(current_.address)))return invalid_pointer;
    if(!next&&(fb.stride!=latched_.stride||fb.format!=latched_.format))return invalid_mode;
    latched_=fb;
    if(next){current_.stride=fb.stride;current_.format=fb.format;pending_=true;latch_frame_=frame_count()+1;}
    else {current_=fb;pending_=false;}
    return 0;
}
std::uint32_t Display::wait(std::uint32_t frames,bool cb,bool current_blank){
    if(!frames||frames>0x7fffffffu)return invalid_value;
    auto scheduler=scheduler_.lock();if(!scheduler)return cannot_wait;
    if(current_blank&&LcdTiming::in_vblank(clock_->now()))return 1;
    auto at=LcdTiming::start(frame_count()+frames);if(at==max64)return invalid_value;
    auto clock=clock_;auto result=scheduler->wait_external(0,[clock,at]()->std::optional<std::uint32_t>{if(clock->now()>=at)return 0;return {};},cb);
    if(result==0&&clock_->now()<at){scheduler->schedule_event(at,[](Scheduler &){});}
    return result;
}
std::uint32_t Display::current_hcount() const {
    auto n=frame_count();auto start=LcdTiming::start(n);auto elapsed=clock_->now()>=start?clock_->now()-start:0;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(285,elapsed*286*LcdTiming::frame_denominator/LcdTiming::frame_numerator));
}
std::uint32_t Display::accumulated_hcount() const {return static_cast<std::uint32_t>(frame_count()*286+current_hcount())+hcount_offset_;}
std::vector<std::uint8_t> Display::capture_rgba(){
    std::vector<std::uint8_t> image(rgba_bytes);capture_rgba(image);return image;
}
void Display::capture_rgba(std::span<std::uint8_t> image){
    if(image.size()<rgba_bytes)throw std::invalid_argument("LCD RGBA buffer too small");
    image=image.first(rgba_bytes);auto fb=framebuffer();
    if(!fb.address){std::fill(image.begin(),image.end(),0);for(std::size_t i=3;i<image.size();i+=4)image[i]=255;return;}
    auto &m=rt_.memory();unsigned bytes=fb.format==3?4:2;std::array<std::uint8_t,480*2> row;
    for(unsigned y=0;y<272;++y){auto address=std::uint64_t(fb.address)+std::uint64_t(y)*fb.stride*bytes;
        if(address>0xffffffffull||!m.contains(static_cast<std::uint32_t>(address),480*bytes))throw std::runtime_error("LCD framebuffer range invalid");
        auto dst=image.subspan(y*480*4,480*4);
        // Preserve one observed guest-memory read per scanline. The 8888
        // path writes directly into caller memory, then forces opaque LCD alpha.
        if(fb.format==3){m.copy_out(static_cast<std::uint32_t>(address),dst);for(unsigned x=3;x<dst.size();x+=4)dst[x]=255;continue;}
        m.copy_out(static_cast<std::uint32_t>(address),row);
        for(unsigned x=0;x<480;++x){auto p=&dst[x*4],q=&row[x*2];unsigned v=q[0]|(unsigned(q[1])<<8);
            if(fb.format==0){p[0]=expand(v&31,5);p[1]=expand((v>>5)&63,6);p[2]=expand((v>>11)&31,5);}else if(fb.format==1){p[0]=expand(v&31,5);p[1]=expand((v>>5)&31,5);p[2]=expand((v>>10)&31,5);}else{p[0]=expand(v&15,4);p[1]=expand((v>>4)&15,4);p[2]=expand((v>>8)&15,4);}p[3]=255;
        }
    }
}
void Display::install_imports(const std::shared_ptr<Display> &d){
    auto add=[&](auto nid,auto fn){rt_.register_hle("sceDisplay",nid,fn);};
    add(0x0E20F177u,[d](auto &,auto &c){if(c.gpr[4]){c.set_gpr(2,invalid_mode);return;}if(c.gpr[5]!=480||c.gpr[6]!=272){c.set_gpr(2,invalid_size);return;}d->mode_set_=true;c.set_gpr(2,d->wait(1,false,false));});
    add(0xDEA197D4u,[](auto &r,auto &c){auto &m=r.memory();auto a=c.gpr[4],b=c.gpr[5],e=c.gpr[6];if(!output(m,a)||!output(m,b)||!output(m,e)){c.set_gpr(2,invalid_pointer);return;}if(a)m.store32(a,0);if(b)m.store32(b,480);if(e)m.store32(e,272);c.set_gpr(2,0);});
    add(0x289D82FEu,[d](auto &,auto &c){auto sync=c.gpr[7];c.set_gpr(2,sync>1?invalid_mode:d->set_framebuffer({c.gpr[4],c.gpr[5],c.gpr[6]},sync==1));});
    add(0xEEDA2E54u,[d](auto &r,auto &c){auto &m=r.memory();auto a=c.gpr[4],b=c.gpr[5],e=c.gpr[6];if(c.gpr[7]>1){c.set_gpr(2,invalid_mode);return;}if(!output(m,a)||!output(m,b)||!output(m,e)){c.set_gpr(2,invalid_pointer);return;}auto f=d->framebuffer(c.gpr[7]==1);if(a)m.store32(a,f.address);if(b)m.store32(b,f.stride);if(e)m.store32(e,f.format);c.set_gpr(2,0);});
    add(0x984C27E7u,[d](auto &,auto &c){c.set_gpr(2,d->wait(1,false,false));});
    add(0x36CDFADEu,[d](auto &,auto &c){c.set_gpr(2,d->wait(1,false,true));});
    add(0x40F1469Cu,[d](auto &,auto &c){c.set_gpr(2,d->wait(c.gpr[4],false,false));});
    add(0x8EB9EC49u,[d](auto &,auto &c){c.set_gpr(2,d->wait(1,true,true));});
    add(0x46F186C3u,[d](auto &,auto &c){c.set_gpr(2,d->wait(1,true,false));});
    add(0x77ED8B3Au,[d](auto &,auto &c){c.set_gpr(2,d->wait(c.gpr[4],true,false));});
    add(0xDBA6C4C4u,[](auto &,auto &c){c.fpr[0]=59.9400599f;});
    add(0x9C6EAAD7u,[d](auto &,auto &c){c.set_gpr(2,static_cast<std::uint32_t>(d->frame_count()));});
    add(0x4D4E10ECu,[d](auto &,auto &c){c.set_gpr(2,LcdTiming::in_vblank(d->clock_->now()));});
    add(0x773DD3A3u,[d](auto &,auto &c){c.set_gpr(2,d->current_hcount());});
    add(0x210EAB3Au,[d](auto &,auto &c){c.set_gpr(2,d->accumulated_hcount());});
    add(0xA83EF139u,[d](auto &,auto &c){if(c.gpr[4]&0x80000000u){c.set_gpr(2,invalid_value);return;}d->hcount_offset_+=c.gpr[4]-d->accumulated_hcount();c.set_gpr(2,0);});
    add(0xB4F378FAu,[d](auto &,auto &c){c.set_gpr(2,d->mode_set_&&d->framebuffer().address!=0);});
}
std::shared_ptr<Display> install_display(psprecomp::Runtime &r,const std::shared_ptr<VirtualClock> &c,const std::shared_ptr<Scheduler> &s){auto d=std::make_shared<Display>(r,c,s);d->install_imports(d);return d;}
}
