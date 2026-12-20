#pragma once
#include "psprecomp/elf32.hpp"
#include "psprecomp/runtime.hpp"
#include <string>
#include <vector>
namespace psp_nativemaker {
struct ModuleRange { std::uint32_t begin, end, flags; };
struct LoadedModule {
    std::string id, sha256;
    std::uint32_t entry{}, load_base{}, gp{}, uid{};
    bool has_module_info{};
    std::vector<ModuleRange> ranges;
    std::vector<psprecomp::PspImport> imports;
    std::vector<psprecomp::PspExport> exports;
};
enum class ImportLinkStatus { Native, Hle, Missing, Ambiguous, MissingAot, Invalid };
struct ImportLink {
    std::string importer,library,provider;
    std::uint32_t nid{},stub{},target{};
    ImportLinkStatus status{};
};
struct LinkReport { std::vector<ImportLink> imports; bool installed{}; };
// Strict pre-execution loader. Does not start PRX threads or load encrypted firmware.
class ModuleLoader {
public:
    explicit ModuleLoader(psprecomp::Runtime &runtime): runtime_(runtime) {}
    const LoadedModule &load(std::string id, const psprecomp::Elf32Image &image,
        std::string_view expected_sha256, std::uint32_t base=psprecomp::kDefaultPspUserLoadBase);
    void reserve(std::uint32_t begin,std::uint32_t end);
    // Resolve named function exports to exact AOT entry PCs, with HLE fallback.
    // Invoke after all generated registries and scheduler are installed, before run.
    // Missing imports prevent installation by default. Ambiguity/invalid AOT is
    // always fatal to installation. A failed attempt leaves previous routes intact.
    LinkReport link_imports(bool allow_missing=false);
    // Exact loaded segment ownership, excluding reserved/catalog-only RAM.
    std::uint32_t module_uid_by_address(std::uint32_t address) const noexcept;
    const std::vector<LoadedModule> &modules() const noexcept {return modules_;}
private:
    friend class NativeModuleManager;
    psprecomp::Runtime &runtime_;
    std::vector<LoadedModule> modules_;
    std::vector<ModuleRange> reserved_;
};
}
