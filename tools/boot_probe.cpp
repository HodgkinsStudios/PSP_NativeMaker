// Headless, strict single-module native startup diagnostic. The optional
// generated module is supplied by the owner and never packaged here.
#include "psp_nativemaker/native_session.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/module_manager.hpp"
#include "psp_nativemaker/partition.hpp"
#include "psp_nativemaker/clock.hpp"
#include "psp_nativemaker/sync.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/display.hpp"
#include "psp_nativemaker/controller.hpp"
#include "psp_nativemaker/ge.hpp"
#include "psp_nativemaker/software_ge.hpp"
#include "psp_nativemaker/ge_profile.hpp"
#include "psp_nativemaker/audio.hpp"
#include "psp_nativemaker/sas.hpp"
#include "psp_nativemaker/atrac.hpp"
#include "psp_nativemaker/mpeg.hpp"
#include "psp_nativemaker/umd.hpp"
#include "psp_nativemaker/firmware.hpp"
#include "psp_nativemaker/utility_dialogs.hpp"
#include "psp_nativemaker/network.hpp"
#include "psp_nativemaker/inet.hpp"
#include "psp_nativemaker/apctl.hpp"
#include "psp_nativemaker/interrupts.hpp"
#include "psp_nativemaker/io.hpp"
#include "psprecomp/sha256.hpp"
#include "psprecomp/common.hpp"
#include "psprecomp/scheduled_profile.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <stdexcept>
#include <charconv>
#include <set>
#include <map>
#include <tuple>
#include <sstream>
#include <array>
#include <chrono>
#include <cerrno>
#ifdef PSP_NATIVEMAKER_POSIX_IO
#include <fcntl.h>
#include <unistd.h>
#endif
#ifndef PSP_NATIVEMAKER_BOOT_NAMESPACE
#error Specify the generated module namespace
#endif
namespace PSP_NATIVEMAKER_BOOT_NAMESPACE {
    void register_generated_functions(psprecomp::Runtime&);
    const char *generated_source_sha256() noexcept;
    std::uint32_t generated_load_base() noexcept;
}
namespace generated=PSP_NATIVEMAKER_BOOT_NAMESPACE;
using namespace psp_nativemaker;
namespace {
struct CapturePoint {std::uint64_t guest_us;std::string path;};
struct Options {std::vector<CapturePoint> captures;std::string image,disc,ms0,decoder,native_savedata_root,replay,capture,argument="disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";std::uint64_t slices=100000,sample_slices=0;std::uint32_t ram_mib=32,entry_stack=0x80000,entry_priority=32;bool allow_missing=false,control_stdin=false,profile_ge=false,profile_aot=false,trace_services=false,trace_paths=false,media_modules=false,local_adhoc=false,early_depth=false,gl_compute=false,texture_cache=false,gl_batch=false,gl_resident=false,gl_multistate=false,gl_hardware=false,gl_canonical=false,gl_canonical_adaptive=false,gl_canonical_ram_clut=false;};
Options parse(int argc,char**argv){if(argc<2)throw std::invalid_argument("Usage: psp_boot_probe <decrypted ELF/PRX> [--disc dir] [--ms0 dir] [--native-savedata-root dir] [--decoder absolute-executable] [--arg guest-path] [--ram-mib 32|64] [--entry-stack bytes] [--entry-priority 8..119] [--slices count] [--sample-slices count] [--input-script file] [--capture-ppm new-file] [--capture-at guest-us:new-file] [--control-stdin] [--profile-ge] [--profile-aot] [--trace-services] [--trace-paths] [--media-modules] [--local-adhoc] [--early-depth] [--gl-compute] [--gl-batch] [--gl-resident] [--gl-multistate] [--gl-hardware] [--gl-canonical] [--gl-canonical-adaptive] [--gl-canonical-ram-clut] [--texture-cache] [--allow-missing]");Options o;o.image=argv[1];for(int i=2;i<argc;++i){std::string f=argv[i];if(f=="--allow-missing"){o.allow_missing=true;continue;}if(f=="--control-stdin"){o.control_stdin=true;continue;}if(f=="--profile-ge"){o.profile_ge=true;continue;}if(f=="--profile-aot"){o.profile_aot=true;continue;}if(f=="--trace-services"){o.trace_services=true;continue;}if(f=="--trace-paths"){o.trace_paths=true;continue;}if(f=="--media-modules"){o.media_modules=true;continue;}if(f=="--local-adhoc"){o.local_adhoc=true;continue;}if(f=="--early-depth"){o.early_depth=true;continue;}if(f=="--gl-canonical-ram-clut"){o.gl_canonical_ram_clut=true;continue;}if(f=="--gl-canonical-adaptive"){o.gl_canonical_adaptive=true;continue;}if(f=="--gl-canonical"){o.gl_canonical=true;continue;}if(f=="--gl-hardware"){o.gl_hardware=true;continue;}if(f=="--gl-multistate"){o.gl_multistate=true;continue;}if(f=="--gl-resident"){o.gl_resident=true;continue;}if(f=="--gl-batch"){o.gl_batch=true;continue;}if(f=="--gl-compute"){o.gl_compute=true;continue;}if(f=="--texture-cache"){o.texture_cache=true;continue;}if(i+1>=argc)throw std::invalid_argument("Missing option value");std::string v=argv[++i];if(f=="--disc")o.disc=v;else if(f=="--ms0")o.ms0=v;else if(f=="--native-savedata-root")o.native_savedata_root=v;else if(f=="--decoder")o.decoder=v;else if(f=="--arg")o.argument=v;else if(f=="--input-script")o.replay=v;else if(f=="--capture-ppm")o.capture=v;else if(f=="--capture-at"){auto colon=v.find(':');std::uint64_t when=0;if(colon==std::string::npos||colon==0||colon+1==v.size())throw std::invalid_argument("Invalid capture point");auto [end,err]=std::from_chars(v.data(),v.data()+colon,when);if(err!=std::errc{}||end!=v.data()+colon||o.captures.size()>=64)throw std::invalid_argument("Invalid capture time/count");o.captures.push_back({when,v.substr(colon+1)});}else if(f=="--ram-mib"||f=="--entry-stack"||f=="--entry-priority"){std::string_view digits(v);int radix=10;if(digits.starts_with("0x")||digits.starts_with("0X")){digits.remove_prefix(2);radix=16;}std::uint32_t n=0;auto [last,err]=std::from_chars(digits.data(),digits.data()+digits.size(),n,radix);if(err!=std::errc{}||last!=digits.data()+digits.size())throw std::invalid_argument("Invalid boot profile integer");if(f=="--ram-mib"){if(n!=32&&n!=64)throw std::invalid_argument("RAM model must be 32 or 64 MiB");o.ram_mib=n;}else if(f=="--entry-stack"){if(n<512||n>0x1000000||(n&15))throw std::invalid_argument("Invalid entry stack size");o.entry_stack=n;}else{if(n<8||n>119)throw std::invalid_argument("Invalid entry priority");o.entry_priority=n;}}else if(f=="--slices"||f=="--sample-slices"){std::size_t used=0;auto count=std::stoull(v,&used);if(used!=v.size()||!count||count>10000000)throw std::invalid_argument("Invalid slice count");(f=="--slices"?o.slices:o.sample_slices)=count;}else throw std::invalid_argument("Unknown option "+f);}if(o.sample_slices&&1+(o.slices-1)/o.sample_slices>10000)throw std::invalid_argument("Too many diagnostic samples");if(o.control_stdin&&!o.sample_slices)throw std::invalid_argument("Interactive control requires --sample-slices");if(!o.captures.empty()&&!o.sample_slices)throw std::invalid_argument("Timed captures require --sample-slices");for(std::size_t i=1;i<o.captures.size();++i)if(o.captures[i].guest_us<=o.captures[i-1].guest_us)throw std::invalid_argument("Capture times must be strictly increasing");if(o.argument.size()>4095)throw std::invalid_argument("Guest argument too long");if(o.argument.size()+1>o.entry_stack-336)throw std::invalid_argument("Guest argument does not fit entry stack");if(o.gl_multistate&&!o.gl_resident)throw std::invalid_argument("--gl-multistate requires --gl-resident");if(o.gl_resident&&!o.gl_batch)throw std::invalid_argument("--gl-resident requires --gl-batch");if(o.gl_canonical_ram_clut&&!o.gl_canonical)throw std::invalid_argument("--gl-canonical-ram-clut requires --gl-canonical");if(o.gl_canonical_adaptive&&!o.gl_canonical)throw std::invalid_argument("--gl-canonical-adaptive requires --gl-canonical");if(o.gl_canonical&&!o.gl_compute)throw std::invalid_argument("--gl-canonical requires --gl-compute");if(o.gl_hardware&&!o.gl_compute)throw std::invalid_argument("--gl-hardware requires --gl-compute");if(o.gl_batch&&!o.gl_compute)throw std::invalid_argument("--gl-batch requires --gl-compute");return o;}
void write_capture(const std::string& path,const std::vector<std::uint8_t>& rgba){
    if(rgba.size()!=480u*272u*4u)throw std::runtime_error("Unexpected scanout size");
    const std::string header="P6\n480 272\n255\n";
    std::vector<std::uint8_t> ppm;ppm.reserve(header.size()+480u*272u*3u);ppm.insert(ppm.end(),header.begin(),header.end());for(std::size_t i=0;i<rgba.size();i+=4)ppm.insert(ppm.end(),rgba.begin()+i,rgba.begin()+i+3);
#ifdef PSP_NATIVEMAKER_POSIX_IO
    // O_EXCL prevents overwriting an existing file, including a dangling symlink.
    const int fd=::open(path.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);
    if(fd<0)throw std::runtime_error("Cannot exclusively create capture output");
    std::size_t at=0;while(at<ppm.size()){auto n=::write(fd,ppm.data()+at,ppm.size()-at);if(n<0&&errno==EINTR)continue;if(n<=0){::close(fd);throw std::runtime_error("Capture write failed");}at+=static_cast<std::size_t>(n);}if(::close(fd)!=0)throw std::runtime_error("Capture close failed");
#else
    if(std::filesystem::exists(std::filesystem::symlink_status(path)))throw std::runtime_error("Capture output already exists");
    std::ofstream cap(path,std::ios::binary);if(!cap)throw std::runtime_error("Cannot open capture output");cap.write(reinterpret_cast<const char*>(ppm.data()),ppm.size());cap.close();if(!cap)throw std::runtime_error("Capture write failed");
#endif
}
const char* name(Scheduler::Result r){switch(r){case Scheduler::Result::Complete:return "complete";case Scheduler::Result::Budget:return "budget";case Scheduler::Result::Deadlock:return "deadlock";case Scheduler::Result::Fault:return "fault";}return "unknown";}
}
int main(int argc,char**argv){try{
    auto o=parse(argc,argv);std::vector<ControllerReplayEvent> replay;
    if(!o.replay.empty()){if(std::filesystem::file_size(o.replay)>4*1024*1024)throw std::invalid_argument("Controller replay file too large");std::ifstream file(o.replay);if(!file)throw std::runtime_error("Cannot open controller replay");replay=parse_controller_replay(file);}
    std::set<std::filesystem::path> capture_paths;auto validate_capture=[&](const std::string& path){if(std::filesystem::exists(std::filesystem::symlink_status(path)))throw std::invalid_argument("Capture output already exists");auto normalized=std::filesystem::weakly_canonical(std::filesystem::absolute(path));if(!capture_paths.insert(normalized).second)throw std::invalid_argument("Duplicate capture path");};if(!o.capture.empty())validate_capture(o.capture);for(const auto& p:o.captures)validate_capture(p.path);
    NativeSession session({o.image,o.disc,o.ms0,o.decoder,o.argument,o.ram_mib,o.entry_stack,o.entry_priority,o.allow_missing,o.profile_ge,false,o.media_modules,o.early_depth,o.gl_compute,o.texture_cache,o.gl_batch,o.gl_resident,o.gl_multistate,o.gl_hardware,o.gl_canonical,o.gl_canonical_adaptive,o.gl_canonical_ram_clut,o.local_adhoc,o.native_savedata_root},
        {generated::register_generated_functions,generated::generated_source_sha256(),generated::generated_load_base()});
    auto &rt=session.runtime;const auto &m=session.module;const auto &hash=m.sha256;
    std::unique_ptr<psprecomp::ScheduledDispatchProfile> aot_profile;
    if(o.profile_aot)aot_profile=std::make_unique<psprecomp::ScheduledDispatchProfile>(rt);
    auto partition=session.partition;auto clock=session.clock;auto sync=session.sync;auto scheduler=session.scheduler;
    auto display=session.display;auto controller=session.controller;auto ge=session.ge;auto profile=session.profile;auto audio=session.audio;
    // Bounded cumulative numeric diagnostics, disabled by default. Do not
    // record arbitrary guest payloads; distinguish provisional wait results.
    using ServiceKey=std::tuple<std::string,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,bool,bool>;
    struct Counts {std::uint64_t count{},first{},last{};};
    std::map<ServiceKey,Counts> services;
    std::map<std::tuple<std::string,std::uint32_t,std::uint32_t,std::uint32_t>,Counts> waits;
    std::uint64_t dropped_services=0,dropped_waits=0;
    auto count=[&](auto &map,auto key,auto &dropped){
        auto i=map.find(key);if(i==map.end()){if(map.size()>=16384){++dropped;return;}i=map.emplace(std::move(key),Counts{0,clock->now(),0}).first;}
        ++i->second.count;i->second.last=clock->now();
    };
    if(o.trace_services||o.trace_paths){
        rt.observe_registered_hle([&](std::string_view lib,std::uint32_t nid,std::uint32_t, std::uint32_t a0,std::uint32_t a1,std::uint32_t result,bool stopped){
            // Opt-in private diagnostic: only file/module path-taking calls,
            // bounded output; never log arbitrary pointed-to buffers.
            if(o.trace_paths && ((lib=="ModuleMgrForUser"&&nid==0x977DE386u)||(lib=="IoFileMgrForUser"&&(nid==0x109F50BCu||nid==0x89AA9906u||nid==0xB29DDF9Cu||nid==0x54F5FB11u||nid==0xACE946E8u)))){
                static constexpr unsigned max_path_events=4096;
                static unsigned path_events=0;
                if(path_events<max_path_events){
                    ++path_events;std::string path;bool valid=false;
                    for(unsigned i=0;i<1024&&a0&&std::uint64_t(a0)+i<=0xffffffffu&&rt.memory().contains(a0+i,1);++i){auto ch=rt.memory().load8(a0+i);if(!ch){valid=true;break;}path+=ch>=32&&ch<=126&&ch!='"'&&ch!='\\'?char(ch):'?';}
                    std::cout<<"path_call guest_us="<<clock->now()<<" library="<<lib<<" nid="<<psprecomp::hex32(nid)<<" arg="<<psprecomp::hex32(a1)<<" result="<<psprecomp::hex32(result)<<" path=\""<<(valid?path:"<invalid>")<<"\"\n";
                }else if(path_events==max_path_events){++path_events;std::cout<<"path_trace_limit\n";}
            }
            if(o.trace_services&&lib=="sceUtility"&&nid==0x50c4cd57u){
                // Metadata only: no slot names, keys, payload bytes or addresses.
                static unsigned save_calls=0;
                if(save_calls++<128){
                    const auto&mem=rt.memory();
                    auto field=[&](unsigned offset){return a0&&std::uint64_t(a0)+offset+4<=0x100000000ull&&mem.contains(a0+offset,4)?mem.load32(a0+offset):0u;};
                    const auto size=field(0);
                    std::cout<<"savedata_init guest_us="<<clock->now()<<" size="<<size<<" mode="<<(size>=52?field(48):0)<<" bind="<<(size>=56?field(52):0)<<" overwrite="<<(size>=60?field(56):0)<<" capacity="<<(size>=124?field(120):0)<<" data_size="<<(size>=128?field(124):0)<<" result="<<psprecomp::hex32(result)<<'\n';
                }
            }
            if(!o.trace_services)return;
            const bool sema=lib=="ThreadManForUser"&&(nid==0x3F53E640u||nid==0x4E3A1105u||nid==0x6D212BACu||nid==0x28B6489Cu||nid==0x58B1F937u);
            const bool create=lib=="ThreadManForUser"&&nid==0xD6DA4BA1u;
            // Retain exact kernel/PSP error codes, and exact semaphore creation UID;
            // other non-error return values are grouped by zero/nonzero.
            auto code=sema||create||(result&0x80000000u)?result:result?1u:0u;
            // For ATRAC SetDataAndGetID, report the supplied capacity and declared RIFF
            // extent (zero means no recognized RIFF/WAVE prefix). Never log input bytes.
            const bool atrac_load=lib=="sceAtrac3plus"&&nid==0x7A20E7AFu;
            std::uint32_t declared=0;
            if(atrac_load&&a1>=12&&rt.memory().contains(a0,12)&&rt.memory().load32(a0)==0x46464952u&&rt.memory().load32(a0+8)==0x45564157u){
                const auto length=rt.memory().load32(a0+4);if(length<=0xfffffff7u)declared=length+8;
            }
            count(services,ServiceKey{std::string(lib),nid,scheduler->current(),sema?a0:create&&!(result&0x80000000u)?result:declared,sema||atrac_load?a1:0u,code,scheduler->current_wait_pending(),stopped},dropped_services);
        });
        if(o.trace_services)scheduler->set_wait_observer([&](auto id,auto kind,auto object,auto result){count(waits,std::make_tuple(std::string(kind),id,object,result),dropped_waits);});
    }
    auto print_services=[&]{
        std::cout<<"service_snapshot guest_us="<<clock->now()<<" keys="<<services.size()<<" dropped="<<dropped_services<<" wait_keys="<<waits.size()<<" wait_dropped="<<dropped_waits<<'\n';
        for(const auto &[key,n]:services){const auto &[lib,nid,thread,object,arg,result,pending,stopped]=key;
            std::cout<<"service library="<<lib<<" nid="<<psprecomp::hex32(nid)<<" thread="<<thread<<" object="<<object<<" arg="<<arg<<" result="<<psprecomp::hex32(result)<<" pending="<<pending<<" stopped="<<stopped<<" count="<<n.count<<" first_us="<<n.first<<" last_us="<<n.last<<'\n';}
        for(const auto &[key,n]:waits){const auto &[kind,thread,object,result]=key;
            std::cout<<"wait_complete kind="<<kind<<" thread="<<thread<<" object="<<object<<" result="<<psprecomp::hex32(result)<<" count="<<n.count<<" first_us="<<n.first<<" last_us="<<n.last<<'\n';}
        for(const auto &sem:sync->snapshot_semaphores())std::cout<<"semaphore id="<<sem.id<<" count="<<sem.count<<" max="<<sem.max<<" attr="<<sem.attr<<'\n';
    };
    auto links=session.link();unsigned missing=0;for(auto&i:links.imports)if(i.status!=ImportLinkStatus::Native&&i.status!=ImportLinkStatus::Hle){++missing;std::cout<<"unresolved "<<i.library<<" "<<psprecomp::hex32(i.nid)<<" status="<<static_cast<unsigned>(i.status)<<'\n';}
    std::cout<<"sha256="<<hash<<" entry="<<psprecomp::hex32(m.entry)<<" gp="<<psprecomp::hex32(m.gp)<<" functions="<<rt.function_count()<<" imports="<<links.imports.size()<<" unresolved="<<missing<<" diagnostic_missing="<<o.allow_missing<<'\n';
    if(!links.installed){std::cout<<"result=preflight_rejected\n";return 2;}
    session.start();
    auto input_status=schedule_controller_replay(controller,scheduler,replay);
    auto result=Scheduler::Result::Budget;std::size_t capture_index=0;
    std::uint64_t scheduler_host_ns=0;
    auto dispatch=[&](std::uint64_t n){
        if(!profile)return session.run(n);
        const auto start=std::chrono::steady_clock::now();auto value=session.run(n);
        scheduler_host_ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());return value;
    };
    auto print_aot_profile=[&]{
        if(!aot_profile)return;
        const auto buckets=aot_profile->snapshot();std::uint64_t samples=0,ns=0;
        for(const auto &b:buckets){samples+=b.samples;ns+=b.host_ns;
            std::cout<<"aot_profile pc="<<psprecomp::hex32(b.first_pc)<<" name="<<b.name<<" samples="<<b.samples<<" host_ns="<<b.host_ns<<" blocks="<<b.guest_blocks<<" failures="<<b.failures<<'\n';}
        std::cout<<"aot_profile_total dispatches="<<aot_profile->dispatches()<<" links="<<aot_profile->links()<<" rate="<<aot_profile->rate()<<" samples="<<samples<<" host_ns="<<ns<<'\n';
    };
    auto print_profile=[&]{
        auto stats=profile->snapshot();std::uint64_t ns=0,calls=0,failures=0;
        for(unsigned mode=0;mode<2;++mode){const auto &buckets=mode?stats.immediate:stats.regular;for(unsigned prim=0;prim<buckets.size();++prim){const auto&b=buckets[prim];if(!b.calls)continue;ns+=b.host_ns;calls+=b.calls;failures+=b.failures;std::cout<<"ge_profile mode="<<(mode?"immediate":"regular")<<" primitive="<<prim<<" calls="<<b.calls<<" vertices="<<b.vertices<<" host_ns="<<b.host_ns<<" failures="<<b.failures<<'\n';}}
        if(stats.batch_flush.calls){ns+=stats.batch_flush.host_ns;failures+=stats.batch_flush.failures;std::cout<<"ge_profile batch_flush calls="<<stats.batch_flush.calls<<" host_ns="<<stats.batch_flush.host_ns<<" failures="<<stats.batch_flush.failures<<'\n';}
        std::cout<<"ge_profile_total calls="<<calls<<" failures="<<failures<<" backend_host_ns="<<ns<<" scheduler_host_ns="<<scheduler_host_ns<<'\n';
    };
    auto print_threads=[&]{
        const auto threads=scheduler->snapshot_threads();
        std::cout<<"thread_snapshot guest_us="<<clock->now()<<" count="<<threads.size()<<'\n';
        for(const auto&t:threads){
            const char* state=t.state==Scheduler::State::Dormant?"dormant":t.state==Scheduler::State::Ready?"ready":t.state==Scheduler::State::Running?"running":"waiting";
            std::cout<<"thread id="<<t.id<<" pc="<<psprecomp::hex32(t.pc)<<" entry="<<psprecomp::hex32(t.entry)<<" priority="<<t.priority<<" state="<<state<<" wait="<<t.wait_kind<<" target="<<t.wait_target<<" run_us="<<t.run_us<<" suspended="<<t.suspended<<" callback="<<t.callback_active<<" native_call="<<t.native_call_active;
            if(t.deadline)std::cout<<" deadline="<<*t.deadline;
            std::cout<<'\n';
        }
    };
    if(!o.sample_slices)result=dispatch(o.slices);
    else {
        std::uint64_t samples=0,lit_samples=0,pcm_frames=0,nonzero_frames=0;unsigned max_lit=0,peak=0;
        auto run_slices=[&](std::uint64_t count){
        for(std::uint64_t remaining=count;remaining&&result==Scheduler::Result::Budget;){
            const auto chunk=std::min(remaining,o.sample_slices);result=dispatch(chunk);remaining-=chunk;
            // Observation only: sample the current LCD, and consume the bounded host PCM history.
            auto rgba=display->capture_rgba();unsigned lit=0;for(std::size_t i=0;i<rgba.size();i+=4)if(rgba[i]||rgba[i+1]||rgba[i+2])++lit;
            while(capture_index<o.captures.size()&&o.captures[capture_index].guest_us<=clock->now()){const auto& p=o.captures[capture_index];write_capture(p.path,rgba);std::cout<<"timed_capture requested_us="<<p.guest_us<<" actual_us="<<clock->now()<<" sha256="<<psprecomp::sha256_bytes(rgba.data(),rgba.size())<<'\n';++capture_index;}
            ++samples;if(lit)++lit_samples;max_lit=std::max(max_lit,lit);
            auto pcm=audio->drain_pcm();std::uint64_t nz=0;unsigned p=0;for(std::size_t i=0;i+1<pcm.size();i+=2){if(pcm[i]||pcm[i+1])++nz;p=std::max({p,static_cast<unsigned>(std::abs(int(pcm[i]))),static_cast<unsigned>(std::abs(int(pcm[i+1])))});}
            pcm_frames+=pcm.size()/2;nonzero_frames+=nz;peak=std::max(peak,p);
            std::cout<<"observation "<<samples<<" guest_us="<<clock->now()<<" vblanks="<<display->frame_count()<<" nonblack_pixels="<<lit<<" pcm_frames="<<pcm.size()/2<<" pcm_nonzero_frames="<<nz<<" pcm_peak="<<p<<" pcm_dropped="<<audio->dropped_frames()<<'\n';
        }
        };
        run_slices(o.slices);
        // Explicit local host control at dispatch boundaries. No wall-clock
        // pacing, guest memory writes, or title-specific state manipulation.
        // Initial replay events keep their original schedule; live input is
        // permitted only once all replay events have been delivered.
        if(o.control_stdin){
            std::array<char,4097> line{};
            std::size_t commands=0;
            for(;;){
                std::cout<<"control_ready guest_us="<<clock->now()<<" result="<<name(result)<<" observations="<<samples<<std::endl;
                if(!std::cin.getline(line.data(),line.size())){
                    if(!std::cin.eof())throw std::runtime_error("Unreadable or oversized control line");
                    break;
                }
                if(++commands>10000)throw std::runtime_error("Control command limit reached");
                const std::string text(line.data());
                if(text.size()!=static_cast<std::size_t>(std::cin.gcount())-(std::cin.eof()?0:1))throw std::runtime_error("NUL in control line");
                std::istringstream row(text);std::string cmd,arg,extra;row>>cmd;
                if(cmd=="quit"&&!(row>>extra))break;
                try{
                    if(cmd=="run"){
                        if(!(row>>arg)||(row>>extra))throw std::invalid_argument("run requires one slice count");
                        std::uint64_t n=0;auto [end,err]=std::from_chars(arg.data(),arg.data()+arg.size(),n);
                        if(err!=std::errc{}||end!=arg.data()+arg.size()||!n||n>10000000)throw std::invalid_argument("Invalid control slice count");
                        if(result!=Scheduler::Result::Budget)throw std::invalid_argument("Guest is no longer runnable");
                        if(1+(n-1)/o.sample_slices>10000-samples)throw std::invalid_argument("Observation limit exceeded");
                        run_slices(n);
                    }else if(cmd=="input"){
                        if(result!=Scheduler::Result::Budget)throw std::invalid_argument("Guest is no longer runnable");
                        if(input_status->applied!=input_status->requested)throw std::invalid_argument("Scheduled replay still pending");
                        std::string buttons,x,y;
                        if(!(row>>buttons>>x>>y)||(row>>extra)||buttons.find('#')!=std::string::npos||x.find('#')!=std::string::npos||y.find('#')!=std::string::npos)throw std::invalid_argument("input requires buttons x y");
                        std::istringstream event("0 "+buttons+" "+x+" "+y+"\n");auto parsed=parse_controller_replay(event);
                        if(parsed.size()!=1)throw std::invalid_argument("Invalid live input");
                        controller->set_input(parsed.front().input);
                        std::cout<<"control_input guest_us="<<clock->now()<<" buttons="<<psprecomp::hex32(parsed.front().input.buttons)<<" x="<<unsigned(parsed.front().input.x)<<" y="<<unsigned(parsed.front().input.y)<<'\n';
                    }else if(cmd=="threads"){
                        if(row>>extra)throw std::invalid_argument("threads takes no arguments");
                        print_threads();
                    }else if(cmd=="services"){
                        if(row>>extra)throw std::invalid_argument("services takes no arguments");
                        if(!o.trace_services)throw std::invalid_argument("Service tracing is disabled");
                        print_services();
                    }else if(cmd=="regs"||cmd=="peek32"){
                        if(!(row>>arg)||(row>>extra))throw std::invalid_argument("Expected one unsigned integer");
                        auto first=arg.data();int radix=10;if(arg.starts_with("0x")){first+=2;radix=16;}
                        std::uint32_t value=0;auto [end,err]=std::from_chars(first,arg.data()+arg.size(),value,radix);
                        if(err!=std::errc{}||end!=arg.data()+arg.size())throw std::invalid_argument("Invalid unsigned integer");
                        if(cmd=="regs"){
                            auto context=scheduler->context(value);if(!context)throw std::invalid_argument("Unknown thread");
                            std::cout<<"registers thread="<<value<<" pc="<<psprecomp::hex32(context->pc);
                            for(unsigned i=0;i<32;++i)std::cout<<" r"<<i<<'='<<psprecomp::hex32(context->gpr[i]);std::cout<<'\n';
                        }else{
                            if((value&3)||!rt.memory().contains(value,4))throw std::invalid_argument("Invalid aligned guest address");
                            std::cout<<"peek32 address="<<psprecomp::hex32(value)<<" value="<<psprecomp::hex32(rt.memory().load32(value))<<'\n';
                        }
                    }else if(cmd=="profile"){
                        if(row>>extra)throw std::invalid_argument("profile takes no arguments");
                        if(!profile&&!aot_profile)throw std::invalid_argument("Profiling is disabled");
                        if(profile)print_profile();if(aot_profile)print_aot_profile();
                    }else if(cmd=="capture"){
                        std::string path;std::getline(row>>std::ws,path);
                        if(path.empty())throw std::invalid_argument("capture requires a new output path");
                        validate_capture(path);auto frame=display->capture_rgba();write_capture(path,frame);
                        std::cout<<"control_capture guest_us="<<clock->now()<<" sha256="<<psprecomp::sha256_bytes(frame.data(),frame.size())<<'\n';
                    }else throw std::invalid_argument("Unknown control command");
                }catch(const std::invalid_argument&e){std::cout<<"control_error "<<e.what()<<'\n';}
            }
        }
        std::cout<<"observations="<<samples<<" nonblack_observations="<<lit_samples<<" max_nonblack_pixels="<<max_lit<<" pcm_frames="<<pcm_frames<<" pcm_nonzero_frames="<<nonzero_frames<<" pcm_peak="<<peak<<" pcm_dropped="<<audio->dropped_frames()<<'\n';
    }
    if(profile)print_profile();
    if(aot_profile)print_aot_profile();
    if(o.trace_services)print_services();
    if(o.control_stdin)print_threads();
    std::cout<<"result="<<name(result)<<" pc="<<psprecomp::hex32(rt.cpu().pc)<<" v0="<<psprecomp::hex32(rt.cpu().gpr[2])<<" guest_us="<<clock->now()<<" vblanks="<<display->frame_count()<<" reason="<<rt.stop_reason()<<'\n';
    std::cout<<"partition_free="<<partition->total_free()<<" partition_max_free="<<partition->max_free()<<'\n';
    auto rgba=display->capture_rgba();std::size_t lit=0;for(std::size_t i=0;i<rgba.size();i+=4)if(rgba[i]||rgba[i+1]||rgba[i+2])++lit;
    if(!o.replay.empty())std::cout<<"replay_requested="<<input_status->requested<<" replay_applied="<<input_status->applied<<" last_requested_us="<<input_status->last_requested_us<<" last_applied_us="<<input_status->last_applied_us<<'\n';
    if(!o.capture.empty())write_capture(o.capture,rgba);
    if(!o.captures.empty())std::cout<<"timed_captures_requested="<<o.captures.size()<<" written="<<capture_index<<'\n';
    const auto fb=display->framebuffer();std::cout<<"scanout_sha256="<<psprecomp::sha256_bytes(rgba.data(),rgba.size())<<" nonblack_pixels="<<lit<<" framebuffer="<<psprecomp::hex32(fb.address)<<" stride="<<fb.stride<<" format="<<fb.format<<'\n';
    auto &reg=ge->registers();std::cout<<"ge_vertex="<<psprecomp::hex32(reg.vertex)<<" ge_index="<<psprecomp::hex32(reg.index)<<'\n';for(unsigned i=0;i<256;++i)if(reg.data(i))std::cout<<"ge_reg "<<psprecomp::hex32(reg.command[i])<<'\n';for(auto&[key,n]:rt.hle_histogram())std::cout<<"import_calls "<<key<<" "<<n<<'\n';
    if(o.trace_services){
        auto matrix=[&](const char *label,const auto &m){
            std::cout<<"ge_matrix "<<label<<" written="<<psprecomp::hex32(m.written)<<" cursor="<<m.cursor<<" values=";
            for(auto v:m.values)std::cout<<psprecomp::hex32(std::bit_cast<std::uint32_t>(v))<<",";
            std::cout<<'\n';
        };
        matrix("world",reg.world);matrix("view",reg.view);matrix("projection",reg.projection);matrix("texture",reg.texture_matrix);
    }
    return result==Scheduler::Result::Complete?0:result==Scheduler::Result::Budget?3:4;
}catch(const std::exception&e){std::cerr<<"boot probe: "<<e.what()<<'\n';return 2;}}
