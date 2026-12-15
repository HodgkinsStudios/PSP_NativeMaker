#include "psp_nativemaker/native_session.hpp"
#include "psp_nativemaker/module_manager.hpp"
#include "psp_nativemaker/software_ge.hpp"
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
#include <algorithm>
#include <stdexcept>
#ifdef PSP_NATIVEMAKER_POSIX_IO
#include <unistd.h>
#endif

namespace psp_nativemaker {
namespace {
std::uint32_t checked_ram(const NativeSessionConfig& c){
    if(c.ram_mib!=32&&c.ram_mib!=64)throw std::invalid_argument("RAM model must be 32 or 64 MiB");
    if(c.entry_stack<512||c.entry_stack>0x1000000||(c.entry_stack&15))throw std::invalid_argument("Invalid entry stack size");
    if(c.entry_priority<8||c.entry_priority>119)throw std::invalid_argument("Invalid entry priority");
    if(c.argument.size()>4095||c.argument.size()+1>c.entry_stack-336||c.argument.find('\0')!=std::string::npos)throw std::invalid_argument("Invalid guest argument");
    return c.ram_mib*1024u*1024u;
}
}
NativeSession::NativeSession(NativeSessionConfig c,const GeneratedModule& generated)
    :config_(std::move(c)),runtime(checked_ram(config_)){
    if(!generated.register_functions)throw std::invalid_argument("Missing generated module registration");
    auto image=psprecomp::Elf32Image::from_file(config_.image);const auto hash=psprecomp::sha256_bytes(image.bytes().data(),image.bytes().size());
    if(hash!=generated.source_sha256)throw std::runtime_error("Generated registry executable SHA-256 mismatch");
    runtime.set_psp_eabi();loader=std::make_shared<ModuleLoader>(runtime);module=loader->load("main",image,hash,generated.load_base);
    generated.register_functions(runtime);if(!runtime.has_function(module.entry))throw std::runtime_error("Entry has no generated code");
    std::uint32_t high=0x08800000;for(auto r:module.ranges)high=std::max(high,r.end);const auto heap_begin=(std::uint64_t(high)+0xfff)&~0xfffull;
    const std::uint32_t end=psprecomp::GuestMemory::kPhysicalBase+runtime.memory().size();
    if(heap_begin+config_.entry_stack+0x10000ull>end)throw std::runtime_error("Insufficient shared user RAM");
    loader->reserve(static_cast<std::uint32_t>(heap_begin),end);
    partition=install_user_partition(runtime,static_cast<std::uint32_t>(heap_begin),end);clock=install_system_clock(runtime);sync=install_sync_objects(runtime);scheduler=install_scheduler(runtime,clock,sync,partition);
    display=install_display(runtime,clock,scheduler);controller=install_controller(runtime,clock,scheduler);ge=install_ge(runtime,clock,scheduler);auto sw=install_software_ge(ge,config_.experimental_early_depth,config_.experimental_gl_compute,config_.experimental_texture_cache,config_.experimental_gl_batch,config_.experimental_gl_resident,config_.experimental_gl_multistate,config_.experimental_gl_hardware,config_.experimental_gl_canonical,config_.experimental_gl_canonical_adaptive,config_.experimental_gl_canonical_ram_clut);
    if(config_.profile_ge){profile=std::make_shared<ProfiledGe>(sw);ge->set_backend(profile);}audio=install_audio(runtime,clock,scheduler);install_sas(runtime,clock,scheduler);
    std::shared_ptr<DeviceIo> io;std::shared_ptr<SavedataStore> save;AtracDecoder atrac;VideoDecoder video;VideoStreamDecoder video_stream;
#ifdef PSP_NATIVEMAKER_POSIX_IO
    io=install_device_io(runtime);if(!config_.disc.empty())io->mount_disc_tree("disc0",config_.disc);if(!config_.ms0.empty())io->mount("ms0",config_.ms0,true);
    if(!config_.native_savedata_root.empty()){
        // The experimental native envelope is not a PSP memory-stick file.
        // Do not place it in the original media or guest-mounted directories.
        const auto root=std::filesystem::canonical(config_.native_savedata_root);
        auto contains=[](const auto& parent,const auto& child){
            auto a=parent.begin(),b=child.begin();
            for(;a!=parent.end()&&b!=child.end()&&*a==*b;++a,++b){}
            return a==parent.end();
        };
        for(const auto& path:{config_.image,config_.disc,config_.ms0})if(!path.empty()){
            const auto other=std::filesystem::canonical(path);
            if(contains(root,other)||contains(other,root))throw std::invalid_argument("Native savedata root must be disjoint from image and mounted media");
        }
        // Open the original final component with O_NOFOLLOW in the backend.
        save=make_posix_savedata_store(config_.native_savedata_root);
    }
    install_async_device_io(runtime,io,scheduler,clock);
    if(!config_.decoder.empty()){atrac=ffmpeg_atrac_decoder(config_.decoder);video=ffmpeg_avc_decoder(config_.decoder);if(config_.media_firmware_providers)video_stream=ffmpeg_avc_stream_decoder(config_.decoder);}
#else
    if(!config_.disc.empty()||!config_.ms0.empty()||!config_.decoder.empty()||!config_.native_savedata_root.empty())throw std::runtime_error("POSIX device/media backend unavailable");
#endif
    install_atrac(runtime,atrac);auto mpeg=install_mpeg(runtime,scheduler,video,atrac,video_stream);
    auto umd=install_umd(runtime,clock,scheduler,[io,has_disc=!config_.disc.empty()](bool enabled){if(io&&has_disc)io->set_available("disc0",enabled);});if(!config_.disc.empty())umd->set_medium(true);
    install_firmware(runtime,clock,{},scheduler);utility_dialogs=install_utility_dialogs(runtime,clock,false,save,config_.message_dialog_enabled);install_network(runtime,config_.local_adhoc?make_local_adhoc_bus():nullptr, {0x02,0,0,0,0,1}, {},scheduler);install_inet(runtime);install_apctl(runtime,scheduler);install_interrupts(runtime,scheduler,true);
    auto manager=install_module_manager(runtime,scheduler,loader,[io](std::string_view path){return io?io->read_file(path):std::optional<std::vector<std::uint8_t>>{};},config_.allow_missing);
#ifdef PSP_NATIVEMAKER_POSIX_IO
    if(config_.media_firmware_providers&&(!config_.decoder.is_absolute()||!std::filesystem::is_regular_file(config_.decoder)||::access(config_.decoder.c_str(),X_OK)!=0))throw std::invalid_argument("Media firmware providers require an executable decoder");
#endif
    if(config_.media_firmware_providers&&video){
        auto add=[&](std::string name,Mpeg::FirmwareRole role){manager->register_host_provider({std::move(name),[mpeg,role]{return mpeg->acquire_firmware(role);},[mpeg,role]{return mpeg->start_firmware(role);},[mpeg,role]{return mpeg->stop_firmware(role);},[mpeg,role]{return mpeg->release_firmware(role);}});};
        add("sceVideocodec_Driver",Mpeg::FirmwareRole::VideoCodec);
        add("sceMpegbase_Driver",Mpeg::FirmwareRole::MpegBase);
        add("sceMpeg_library",Mpeg::FirmwareRole::MpegLibrary);
    }
}
LinkReport NativeSession::link(){
    if(link_attempted_)throw std::logic_error("Native session already linked or rejected");
    link_attempted_=true;auto report=loader->link_imports(config_.allow_missing);linked_=report.installed;return report;
}
void NativeSession::start(){
    if(!linked_||started_)throw std::logic_error("Native session requires a successful preflight and a single start");
    std::vector<std::uint8_t> bytes(config_.argument.begin(),config_.argument.end());bytes.push_back(0);
    psprecomp::AllegrexContext c{};c.pc=module.entry;c.gpr[28]=module.gp;auto tid=scheduler->adopt_allocated_entry(c,config_.entry_priority,config_.entry_stack,bytes);
    if(!tid||tid>=0x80000000u)throw std::runtime_error("Cannot adopt entry thread");started_=true;
}
Scheduler::Result NativeSession::run(std::uint64_t slices){
    if(!started_||!slices||slices>10000000)throw std::invalid_argument("Invalid native session run");
    if(result_==Scheduler::Result::Budget)result_=scheduler->run(slices,64,1);
    return result_;
}
}
