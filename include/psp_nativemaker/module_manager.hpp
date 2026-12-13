#pragma once
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include <functional>
#include <map>
namespace psp_nativemaker {
// Dynamic guest lifecycle of statically compiled, explicitly approved PRXs.
// Host must reserve catalog slots outside every heap/stack/other module arena.
// This initial subset accepts lifecycle-only modules (no named exports).
class NativeModuleManager {
public:
    using Source=std::function<std::optional<std::vector<std::uint8_t>>(std::string_view)>;
    NativeModuleManager(psprecomp::Runtime&,std::shared_ptr<Scheduler>,std::shared_ptr<ModuleLoader>,Source,bool allow_missing=false);
    void approve(std::string path,const psprecomp::Elf32Image&,std::string_view expected_sha256,std::uint32_t base);
    void install_imports(const std::shared_ptr<NativeModuleManager>&);
    // Optional, scoped firmware service replacements. Each provider owns a
    // functional host service and must actually acquire/start/stop/release it.
    // The module identity is read from the requested file, never its basename.
    struct HostProvider {
        std::string identity;
        std::function<bool()> acquire,start,stop,release;
    };
    void register_host_provider(HostProvider);
    static std::optional<std::string> firmware_identity(std::span<const std::uint8_t>);
private:
    enum class State{Loaded,Starting,Started,Stopping};
    struct Slot{std::string path,hash;std::uint32_t base{};std::vector<ModuleRange> ranges;std::uint32_t uid{};};
    struct Instance{std::size_t slot;State state;std::uint32_t start,stop,gp;};
    psprecomp::Runtime &rt_;std::shared_ptr<Scheduler> scheduler_;std::shared_ptr<ModuleLoader> loader_;Source source_;bool allow_missing_;
    std::vector<Slot> slots_;std::map<std::uint32_t,Instance> active_;
    struct HostSlot{HostProvider provider;std::uint32_t uid{};bool started{};};
    std::vector<HostSlot> host_slots_;
    HostSlot* host_uid(std::uint32_t);
    std::uint32_t load_host(std::string_view);
    std::uint32_t load(std::string_view path,std::uint32_t flags,std::uint32_t options);
    std::uint32_t transition(std::uint32_t uid,std::uint32_t args,std::uint32_t argp,std::uint32_t status,std::uint32_t options,bool start,const std::shared_ptr<NativeModuleManager>&);
    std::uint32_t unload(std::uint32_t uid);
    void gate(const Slot&,bool available);
    void reserve_slot(const Slot&);
    void release_slot(const Slot&);
    void erase_unlinked(std::string_view id);
};
std::shared_ptr<NativeModuleManager> install_module_manager(psprecomp::Runtime&,const std::shared_ptr<Scheduler>&,const std::shared_ptr<ModuleLoader>&,NativeModuleManager::Source source={},bool allow_missing=false);
}
