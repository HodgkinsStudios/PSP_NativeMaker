#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
namespace psp_nativemaker {
// Native-only persistence, not Sony encrypted memory-stick save format.
struct SaveKey{std::string game,slot,file;};
constexpr std::size_t savedata_max_bytes=16*1024*1024;
struct SaveRecord{std::array<std::uint8_t,1284> metadata{};std::vector<std::uint8_t> data;};
enum class SaveStatus{Ok,NotFound,Corrupt,NoDevice,Protected,NoSpace,Exists,Io,Invalid};
struct SaveRead{SaveStatus status=SaveStatus::Io;SaveRecord record;};
bool valid_save_key(const SaveKey&)noexcept;
class SavedataStore{
public:
    virtual ~SavedataStore()=default;
    virtual SaveRead load(const SaveKey&)=0;
    virtual SaveStatus save(const SaveKey&,const SaveRecord&,bool overwrite)=0;
};
#ifdef PSP_NATIVEMAKER_POSIX_IO
// Explicit dedicated native directory. Never call on original PSP save folders.
std::shared_ptr<SavedataStore> make_posix_savedata_store(const std::filesystem::path& root);
#endif
}
