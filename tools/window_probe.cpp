// Optional X11 presentation adapter, separate from guest execution. No title
// assumptions or guest writes. Execution uses the C host ABI; a read-only
// scheduler snapshot is retained for host diagnostics.
#include "psp_nativemaker/host_api.hpp"
#include "psprecomp/common.hpp"
#include "posix_pcm_player.hpp"
#include "x11_scanout.hpp"
#include "x11_window_icon.hpp"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>
#ifndef PSP_NATIVEMAKER_BOOT_NAMESPACE
#error Specify the generated module namespace
#endif
namespace PSP_NATIVEMAKER_BOOT_NAMESPACE {
    void register_generated_functions(psprecomp::Runtime&);
    const char* generated_source_sha256() noexcept;
    std::uint32_t generated_load_base() noexcept;
}
namespace generated=PSP_NATIVEMAKER_BOOT_NAMESPACE;
using namespace psp_nativemaker;
namespace {
using Clock=std::chrono::steady_clock;
struct Options {NativeSessionConfig config;std::filesystem::path audio_player;std::uint64_t limit=0;std::uint32_t batch=256;bool unpaced=false;};
std::uint64_t number(std::string_view v){int base=10;if(v.starts_with("0x")||v.starts_with("0X")){v.remove_prefix(2);base=16;}std::uint64_t n{};auto [p,e]=std::from_chars(v.data(),v.data()+v.size(),n,base);if(e!=std::errc{}||p!=v.data()+v.size())throw std::invalid_argument("Invalid unsigned option");return n;}
Options parse(int argc,char**argv){if(argc<2)throw std::invalid_argument("Usage: native_title_window IMAGE --ms0 PRIVATE_DIR [--native-savedata-root DIR] [--disc DIR] [--decoder PATH] [--ram-mib 32|64] [--entry-stack N] [--entry-priority N] [--arg PATH] [--slices N] [--batch N] [--unpaced] [--audio-player ABSOLUTE_FFPLAY] [--media-modules] [--local-adhoc] [--early-depth] [--gl-compute] [--gl-batch] [--gl-resident] [--gl-multistate] [--gl-hardware] [--gl-canonical] [--gl-canonical-adaptive] [--gl-canonical-ram-clut] [--texture-cache] [--allow-missing]");Options o;o.config.image=argv[1];for(int i=2;i<argc;++i){std::string_view f=argv[i];if(f=="--unpaced"){o.unpaced=true;continue;}if(f=="--allow-missing"){o.config.allow_missing=true;continue;}if(f=="--media-modules"){o.config.media_firmware_providers=true;continue;}if(f=="--local-adhoc"){o.config.local_adhoc=true;continue;}if(f=="--early-depth"){o.config.experimental_early_depth=true;continue;}if(f=="--gl-canonical-ram-clut"){o.config.experimental_gl_canonical_ram_clut=true;continue;}if(f=="--gl-canonical-adaptive"){o.config.experimental_gl_canonical_adaptive=true;continue;}if(f=="--gl-canonical"){o.config.experimental_gl_canonical=true;continue;}if(f=="--gl-hardware"){o.config.experimental_gl_hardware=true;continue;}if(f=="--gl-multistate"){o.config.experimental_gl_multistate=true;continue;}if(f=="--gl-resident"){o.config.experimental_gl_resident=true;continue;}if(f=="--gl-batch"){o.config.experimental_gl_batch=true;continue;}if(f=="--gl-compute"){o.config.experimental_gl_compute=true;continue;}if(f=="--texture-cache"){o.config.experimental_texture_cache=true;continue;}if(++i==argc)throw std::invalid_argument("Missing option value");std::string v=argv[i];if(f=="--ms0")o.config.ms0=v;else if(f=="--native-savedata-root")o.config.native_savedata_root=v;else if(f=="--disc")o.config.disc=v;else if(f=="--decoder")o.config.decoder=v;else if(f=="--arg")o.config.argument=v;else if(f=="--audio-player")o.audio_player=v;else{auto n=number(v);if(f=="--slices")o.limit=n;else if(f=="--batch"&&n>=1&&n<=10000)o.batch=static_cast<std::uint32_t>(n);else if(f=="--ram-mib"&&(n==32||n==64))o.config.ram_mib=static_cast<std::uint32_t>(n);else if(f=="--entry-stack"&&n<=0x1000000)o.config.entry_stack=static_cast<std::uint32_t>(n);else if(f=="--entry-priority"&&n<=119)o.config.entry_priority=static_cast<std::uint32_t>(n);else throw std::invalid_argument("Unknown or invalid option: "+std::string(f));}}if(o.config.media_firmware_providers&&o.config.decoder.empty())throw std::invalid_argument("--media-modules requires --decoder");if(o.config.experimental_gl_multistate&&!o.config.experimental_gl_resident)throw std::invalid_argument("--gl-multistate requires --gl-resident");if(o.config.experimental_gl_resident&&!o.config.experimental_gl_batch)throw std::invalid_argument("--gl-resident requires --gl-batch");if(o.config.experimental_gl_canonical_ram_clut&&!o.config.experimental_gl_canonical)throw std::invalid_argument("--gl-canonical-ram-clut requires --gl-canonical");if(o.config.experimental_gl_canonical_adaptive&&!o.config.experimental_gl_canonical)throw std::invalid_argument("--gl-canonical-adaptive requires --gl-canonical");if(o.config.experimental_gl_canonical&&!o.config.experimental_gl_compute)throw std::invalid_argument("--gl-canonical requires --gl-compute");if(o.config.experimental_gl_hardware&&!o.config.experimental_gl_compute)throw std::invalid_argument("--gl-hardware requires --gl-compute");if(o.config.experimental_gl_batch&&!o.config.experimental_gl_compute)throw std::invalid_argument("--gl-batch requires --gl-compute");if(o.config.ms0.empty())throw std::invalid_argument("Explicit private ms0 root required");return o;}
struct CloseDisplay {void operator()(::Display*d)const{if(d)XCloseDisplay(d);}};
struct FreeImage {void operator()(XImage*i)const{if(i)XDestroyImage(i);}};
class WindowHost {
    std::unique_ptr<::Display,CloseDisplay> d_;
    Window w_{};GC gc_{};Atom close_{},protocol_{};Visual* visual_{};int depth_{};
    int width_=960,height_=544;bool focus_=false,alive_=true,repaint_=true,keymap_dirty_=true;
    std::array<char,32> keymap_{};
    std::uint64_t presentations_=0,keymap_queries_=0;
    std::unique_ptr<XImage,FreeImage> image_;
    std::vector<uint8_t> frame_=std::vector<uint8_t>(NM_HOST_RGBA_BYTES);
    static constexpr std::array<KeySym,16> keys_={XK_BackSpace,XK_Return,XK_Up,XK_Right,XK_Down,XK_Left,XK_q,XK_e,XK_i,XK_l,XK_k,XK_j,XK_a,XK_d,XK_w,XK_s};
    std::array<KeyCode,16> codes_{};
    void refresh_codes(){for(unsigned i=0;i<keys_.size();++i)codes_[i]=XKeysymToKeycode(d_.get(),keys_[i]);}
    std::array<std::array<unsigned long,256>,3> color_lut_{};
    unsigned long color(unsigned value,unsigned long mask)const {if(!mask)return 0;unsigned shift=0;while(!(mask&1)){mask>>=1;++shift;}return ((value*mask+127)/255)<<shift;}
public:
    WindowHost():d_(XOpenDisplay(nullptr)){
        if(!d_)throw std::runtime_error("Cannot open X11 display (DISPLAY is unset or unavailable)");
        int screen=DefaultScreen(d_.get());visual_=DefaultVisual(d_.get(),screen);depth_=DefaultDepth(d_.get(),screen);if(visual_->c_class!=TrueColor)throw std::runtime_error("X11 TrueColor visual required");
        for(unsigned i=0;i<256;++i){color_lut_[0][i]=color(i,visual_->red_mask);color_lut_[1][i]=color(i,visual_->green_mask);color_lut_[2][i]=color(i,visual_->blue_mask);}
        w_=XCreateSimpleWindow(d_.get(),RootWindow(d_.get(),screen),0,0,width_,height_,0,0,0);if(!w_)throw std::runtime_error("Cannot create X11 window");
        nm_host_tools::set_window_icon(d_.get(),w_);
        XStoreName(d_.get(),w_,"PSP_NativeMaker — native test (F10 quits)");XSelectInput(d_.get(),w_,ExposureMask|StructureNotifyMask|FocusChangeMask|KeyPressMask|KeyReleaseMask);
        protocol_=XInternAtom(d_.get(),"WM_PROTOCOLS",False);close_=XInternAtom(d_.get(),"WM_DELETE_WINDOW",False);XSetWMProtocols(d_.get(),w_,&close_,1);
        gc_=XCreateGC(d_.get(),w_,0,nullptr);if(!gc_)throw std::runtime_error("Cannot create X11 graphics context");
        refresh_codes();XMapWindow(d_.get(),w_);XFlush(d_.get());
    }
    ~WindowHost(){if(gc_)XFreeGC(d_.get(),gc_);if(w_)XDestroyWindow(d_.get(),w_);}
    bool poll(){while(XPending(d_.get())){XEvent e;XNextEvent(d_.get(),&e);switch(e.type){case ClientMessage:if(e.xclient.message_type==protocol_&&e.xclient.format==32&&static_cast<Atom>(e.xclient.data.l[0])==close_)alive_=false;break;case DestroyNotify:w_=0;alive_=false;break;case FocusIn:focus_=true;keymap_dirty_=true;break;case FocusOut:focus_=false;keymap_dirty_=true;keymap_.fill(0);break;case MappingNotify:XRefreshKeyboardMapping(&e.xmapping);refresh_codes();keymap_dirty_=true;break;case Expose:repaint_=true;break;case ConfigureNotify:width_=e.xconfigure.width;height_=e.xconfigure.height;repaint_=true;break;case KeyPress:keymap_dirty_=true;if(XLookupKeysym(&e.xkey,0)==XK_F10)alive_=false;break;case KeyRelease:keymap_dirty_=true;break;}}return alive_;}
    ControllerInput input(){ControllerInput in;if(!focus_)return in;if(keymap_dirty_){XQueryKeymap(d_.get(),keymap_.data());++keymap_queries_;keymap_dirty_=false;}auto down=[&](unsigned i){auto k=codes_[i];return k&&((static_cast<unsigned char>(keymap_[k/8])>>(k%8))&1);};constexpr std::array<uint32_t,12> bits={1,8,0x10,0x20,0x40,0x80,0x100,0x200,0x1000,0x2000,0x4000,0x8000};for(unsigned i=0;i<bits.size();++i)if(down(i))in.buttons|=bits[i];in.x=down(12)==down(13)?128:down(12)?0:255;in.y=down(14)==down(15)?128:down(14)?0:255;return in;}
    bool focused()const noexcept{return focus_;}
    std::uint64_t presentations()const noexcept{return presentations_;}
    std::uint64_t keymap_queries()const noexcept{return keymap_queries_;}
    std::uint64_t frame_fingerprint()const noexcept{std::uint64_t hash=14695981039346656037ull;for(auto b:frame_){hash^=b;hash*=1099511628211ull;}return hash;}
    void present(const nm_host_api_v1* api,nm_host_session*h,bool changed){if(!changed&&!repaint_)return;if(changed&&api->capture_rgba(h,frame_.data(),frame_.size())!=NM_HOST_OK)throw std::runtime_error("Native framebuffer capture failed");
        // Keep the native 480:272 aspect ratio. Cap allocation for unusual
        // oversized X11 windows; no change to guest display dimensions.
        const int maxw=std::clamp(width_,1,1920),maxh=std::clamp(height_,1,1088);const int iw=std::max(1,std::min(maxw,maxh*480/272)),ih=std::max(1,iw*272/480);
        if(!image_||image_->width!=iw||image_->height!=ih){image_.reset(XCreateImage(d_.get(),visual_,depth_,ZPixmap,0,nullptr,iw,ih,32,0));if(!image_)throw std::runtime_error("Cannot allocate X11 image");image_->data=static_cast<char*>(std::calloc(static_cast<std::size_t>(image_->bytes_per_line),ih));if(!image_->data)throw std::bad_alloc();}
        const bool native32=image_->bits_per_pixel==32&&((std::endian::native==std::endian::little&&image_->byte_order==LSBFirst)||(std::endian::native==std::endian::big&&image_->byte_order==MSBFirst));
        const bool integer_scaled=native32&&nm_host_tools::x11_try_integer_scale(frame_.data(),image_->data,image_->bytes_per_line,iw,ih,color_lut_);
        if(!integer_scaled){std::array<unsigned,1920> xmap{};for(int x=0;x<iw;++x)xmap[x]=4*(x*480/iw);
        for(int y=0;y<ih;++y){const auto*source=&frame_[(y*272/ih*480)*4];auto*destination=image_->data+static_cast<std::size_t>(y)*image_->bytes_per_line;
            for(int x=0;x<iw;++x){const auto*p=source+xmap[x];auto v=color_lut_[0][p[0]]|color_lut_[1][p[1]]|color_lut_[2][p[2]];
                if(native32){const auto packed=static_cast<std::uint32_t>(v);std::memcpy(destination+4*x,&packed,4);}else XPutPixel(image_.get(),x,y,v);
            }}}
        if(repaint_)XClearWindow(d_.get(),w_);XPutImage(d_.get(),w_,gc_,image_.get(),0,0,(width_-iw)/2,(height_-ih)/2,iw,ih);XFlush(d_.get());repaint_=false;++presentations_;
    }
};
void check(const nm_host_api_v1* api,nm_host_session*h,int rc){if(rc==NM_HOST_OK)return;char error[512];api->last_error(h,error,sizeof(error));throw std::runtime_error(error);}
}
int main(int argc,char**argv){const char* phase="argument validation";try{auto o=parse(argc,argv);phase="runtime initialization";std::cerr<<"[startup] "<<phase<<'\n'<<std::flush;auto native=std::make_unique<NativeSession>(o.config,GeneratedModule{generated::register_generated_functions,generated::generated_source_sha256(),generated::generated_load_base()});phase="import preflight";std::cerr<<"[startup] "<<phase<<'\n'<<std::flush;if(!native->link().installed)throw std::runtime_error("Import preflight failed");phase="guest startup";std::cerr<<"[startup] "<<phase<<'\n'<<std::flush;native->start();phase="host API setup";const auto*api=nm_get_host_api(NM_HOST_ABI_V1,sizeof(nm_host_api_v1));if(!api)throw std::runtime_error("Unsupported host API");auto scheduler=native->scheduler;std::unique_ptr<nm_host_session,decltype(api->destroy)> h(make_host_session(std::move(native)),api->destroy);
    phase="X11 window creation";std::cerr<<"[startup] "<<phase<<'\n'<<std::flush;WindowHost window;phase="audio setup";std::cerr<<"[startup] "<<phase<<'\n'<<std::flush;std::unique_ptr<nm_host_tools::PcmPlayer> player;if(!o.audio_player.empty())player=std::make_unique<nm_host_tools::PcmPlayer>(o.audio_player);phase="initial framebuffer";std::cerr<<"[startup] "<<phase<<'\n'<<std::flush;nm_host_state_v1 state{sizeof(state)};check(api,h.get(),api->state(h.get(),&state));window.present(api,h.get(),true);std::uint64_t slices=0,presented=state.vblanks,pcm_discarded=0;auto origin=Clock::now();auto guest_origin=state.guest_us;std::array<int16_t,4096> pcm{};bool closed=false;
    const auto started=Clock::now();auto next_report=started+std::chrono::seconds(5);
    std::uint64_t run_us=0,present_us=0,input_changes=0;ControllerInput previous{};
    auto report=[&](const char* reason){
        const auto wall_us=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-started).count();
        std::cout<<"window_progress reason="<<reason<<" wall_us="<<wall_us<<" guest_us="<<state.guest_us<<" vblanks="<<state.vblanks<<" pc="<<psprecomp::hex32(state.pc)<<" result="<<state.result<<" slices_requested="<<slices<<" presentations="<<window.presentations()<<" frame_fnv64="<<std::hex<<window.frame_fingerprint()<<std::dec<<" focused="<<window.focused()<<" buttons="<<previous.buttons<<" analog_x="<<unsigned(previous.x)<<" analog_y="<<unsigned(previous.y)<<" input_changes="<<input_changes<<" keymap_queries="<<window.keymap_queries()<<" run_host_us="<<run_us<<" present_host_us="<<present_us<<" pcm_discarded="<<pcm_discarded<<'\n';
        const auto threads=scheduler->snapshot_threads();
        std::cout<<"window_threads guest_us="<<state.guest_us<<" count="<<threads.size()<<'\n';
        for(const auto&t:threads){
            const char* status=t.state==Scheduler::State::Dormant?"dormant":t.state==Scheduler::State::Ready?"ready":t.state==Scheduler::State::Running?"running":"waiting";
            std::cout<<"window_thread id="<<t.id<<" pc="<<psprecomp::hex32(t.pc)<<" state="<<status<<" wait="<<t.wait_kind<<" target="<<t.wait_target<<" run_us="<<t.run_us<<" suspended="<<t.suspended;
            if(t.deadline)std::cout<<" deadline="<<*t.deadline;std::cout<<'\n';
        }
        std::cout<<std::flush;
    };
    report("startup");
    std::cout<<"X11 native presentation: keyboard enabled; "<<(player?"experimental ffplay audio":"audio drained but not played")<<"; media modules "<<(o.config.media_firmware_providers?"experimental":"disabled")<<"; early depth "<<(o.config.experimental_early_depth?"experimental":"disabled")<<"; GL compute "<<(o.config.experimental_gl_compute?"experimental":"disabled")<<"; GL batching "<<(o.config.experimental_gl_batch?"experimental":"disabled")<<"; GL resident "<<(o.config.experimental_gl_resident?"experimental":"disabled")<<"; GL multi-state "<<(o.config.experimental_gl_multistate?"experimental":"disabled")<<"; texture cache "<<(o.config.experimental_texture_cache?"experimental":"disabled")<<"; F10 quits\n"<<std::flush;
    phase="interactive execution";
    while(state.result==NM_HOST_BUDGET&&(!o.limit||slices<o.limit)){
        if(!window.poll()){closed=true;break;}
        if(Clock::now()>=next_report){report("periodic");next_report=Clock::now()+std::chrono::seconds(5);}
        if(player)player->pump();
        if(!o.unpaced){const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-origin).count();const auto guest=state.guest_us-guest_origin;const auto wall=static_cast<std::uint64_t>(std::max<std::int64_t>(elapsed,0));if(guest>wall){std::this_thread::sleep_for(std::chrono::microseconds(std::min<std::uint64_t>(guest-wall,16000)));continue;}if(wall-guest>50000){origin=Clock::now();guest_origin=state.guest_us;}}
        auto in=window.input();if(in.buttons!=previous.buttons||in.x!=previous.x||in.y!=previous.y){++input_changes;previous=in;}check(api,h.get(),api->set_input(h.get(),in.buttons,in.x,in.y));auto batch=o.limit?std::min<std::uint64_t>(o.batch,o.limit-slices):o.batch;const auto run_start=Clock::now();check(api,h.get(),api->run(h.get(),batch));run_us+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-run_start).count();slices+=batch;check(api,h.get(),api->state(h.get(),&state));
        if(!window.poll()){closed=true;break;}const auto present_start=Clock::now();window.present(api,h.get(),state.vblanks!=presented||state.result!=NM_HOST_BUDGET);present_us+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-present_start).count();presented=state.vblanks;
        // Bounded guest PCM consumption; when configured, stream to an
        // independent host sink, using a bounded host queue and dropping only on saturation.
        for(unsigned i=0;i<64;++i){uint32_t written=0;check(api,h.get(),api->drain_pcm(h.get(),pcm.data(),pcm.size()/2,&written));if(!written)break;if(player)player->push(pcm.data(),written);else pcm_discarded+=written;}

    }
    if(player)player->finish(!closed);check(api,h.get(),api->state(h.get(),&state));report("exit");char error[512]{};api->last_error(h.get(),error,sizeof(error));std::cout<<"window_result="<<(closed?"closed":state.result==NM_HOST_COMPLETE?"complete":state.result==NM_HOST_BUDGET?"budget":state.result==NM_HOST_DEADLOCK?"deadlock":"fault")<<" guest_us="<<state.guest_us<<" vblanks="<<state.vblanks<<" v0="<<state.v0<<" slices_requested="<<slices<<" pcm_discarded="<<pcm_discarded<<" pcm_submitted="<<(player?player->submitted():0)<<" pcm_sink_dropped="<<(player?player->dropped():0)<<" pcm_sink_peak_queued="<<(player?player->peak_queued():0)<<" audio_player_failed="<<(player&&player->failed())<<" audio_dropped_frames="<<state.audio_dropped_frames<<" reason="<<error<<'\n';return closed||state.result==NM_HOST_COMPLETE?0:state.result==NM_HOST_BUDGET?3:4;
}catch(const std::exception&e){std::cerr<<"window probe ("<<phase<<"): "<<e.what()<<'\n';return 2;}}
