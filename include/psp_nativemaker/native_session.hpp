#pragma once
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/audio.hpp"
#include "psp_nativemaker/controller.hpp"
#include "psp_nativemaker/ge_profile.hpp"
#include "psp_nativemaker/utility_dialogs.hpp"
#include <filesystem>
#include <memory>
#include <string>

namespace psp_nativemaker {
// C++ glue for one owner-supplied statically generated module. This descriptor
// is NOT a stable binary ABI for translated code; rebuild on runtime changes.
struct GeneratedModule {
    void (*register_functions)(psprecomp::Runtime&){};
    std::string source_sha256;
    std::uint32_t load_base{};
};
struct NativeSessionConfig {
    std::filesystem::path image,disc,ms0,decoder;
    std::string argument="disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";
    std::uint32_t ram_mib=32,entry_stack=0x80000,entry_priority=32;
    bool allow_missing=false,profile_ge=false;
    bool message_dialog_enabled=false;
    bool media_firmware_providers=false;
    bool experimental_early_depth=false;
    bool experimental_gl_compute=false;
    bool experimental_texture_cache=false;
    bool experimental_gl_batch=false;
    bool experimental_gl_resident=false;
    bool experimental_gl_multistate=false;
    bool experimental_gl_hardware=false;
    bool experimental_gl_canonical=false;
    bool experimental_gl_canonical_adaptive=false;
    bool experimental_gl_canonical_ram_clut=false;
    // An isolated in-process PSP ad-hoc bus; no host sockets or discovery.
    bool local_adhoc=false;
    // Explicit native-only save store, separate from mounted guest media.
    std::filesystem::path native_savedata_root;
};
// One common setup path for diagnostic and future interactive hosts. Keep
// service handles private to the owning host thread. No guest code patches.
class NativeSession {
    NativeSessionConfig config_;
    bool link_attempted_=false,linked_=false,started_=false;
    Scheduler::Result result_=Scheduler::Result::Budget;
public:
    NativeSession(NativeSessionConfig, const GeneratedModule&);
    NativeSession(const NativeSession&)=delete;
    NativeSession& operator=(const NativeSession&)=delete;
    // Exposed for C++ diagnostic adapters; not the public C host ABI.
    psprecomp::Runtime runtime;
    LoadedModule module;
    std::shared_ptr<ModuleLoader> loader;
    std::shared_ptr<Partition> partition;
    std::shared_ptr<VirtualClock> clock;
    std::shared_ptr<SyncObjects> sync;
    std::shared_ptr<Scheduler> scheduler;
    std::shared_ptr<Display> display;
    std::shared_ptr<Controller> controller;
    std::shared_ptr<Ge> ge;
    std::shared_ptr<ProfiledGe> profile;
    std::shared_ptr<Audio> audio;
    std::shared_ptr<UtilityDialogs> utility_dialogs;
    LinkReport link();
    void start();
    Scheduler::Result run(std::uint64_t slices);
    bool started() const noexcept {return started_;}
    Scheduler::Result result() const noexcept {return result_;}
};
}
