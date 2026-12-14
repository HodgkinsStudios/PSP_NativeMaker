#pragma once
#include "psprecomp/runtime.hpp"
#include <memory>
#include "psp_nativemaker/scheduler.hpp"
namespace psp_nativemaker {
// Synchronous device I/O. Mounts are explicit host-provided directories.
// No implicit host filesystem, async emulation, or game-specific paths.
class DeviceIo {
public:
    explicit DeviceIo(std::shared_ptr<psprecomp::UidSource> uids);
    ~DeviceIo();
    DeviceIo(const DeviceIo&)=delete;
    DeviceIo& operator=(const DeviceIo&)=delete;
    // Virtual standard streams are isolated from the host process descriptors.
    // Input is a finite byte sequence; empty input returns EOF. Output is bounded.
    void set_stdin(std::span<const std::uint8_t> bytes);
    std::vector<std::uint8_t> take_output(std::uint32_t fd);
    // Bounded, mount-confined read for native module source providers.
    std::optional<std::vector<std::uint8_t>> read_file(std::string_view path,std::size_t limit=16*1024*1024);
    void mount(std::string device, const std::filesystem::path &root, bool writable=false);
    // Explicit synthetic 2048-byte sector map for an extracted, immutable disc tree.
    // Optional host-only .nativemaker-iso-layout.tsv preserves original file LBNs.
    // File extents only; not a reconstruction of original ISO9660 metadata.
    void mount_disc_tree(std::string device,const std::filesystem::path &root);
    void set_available(std::string_view device,bool available);
    std::uint32_t open(std::string_view path,std::uint32_t flags,std::uint32_t mode);
    std::uint32_t close(std::uint32_t id);
    std::uint32_t read(psprecomp::GuestMemory &mem,std::uint32_t id,std::uint32_t ptr,std::uint32_t size);
    std::uint32_t write(const psprecomp::GuestMemory &mem,std::uint32_t id,std::uint32_t ptr,std::uint32_t size);
    std::uint64_t seek(std::uint32_t id,std::int64_t offset,std::uint32_t whence);
    // PSP SceIoStat (88 bytes); private fields preserved except UMD LBN.
    std::uint32_t getstat(psprecomp::GuestMemory &mem,std::string_view path,std::uint32_t ptr);
    std::uint32_t dopen(std::string_view path);
    std::uint32_t dread(psprecomp::GuestMemory &mem,std::uint32_t id,std::uint32_t ptr);
    std::uint32_t dclose(std::uint32_t id);
    std::uint32_t mkdir(std::string_view path,std::uint32_t mode);
    std::uint32_t remove(std::string_view path);
    std::uint32_t rmdir(std::string_view path);
    std::uint32_t rename(std::string_view from,std::string_view to);
    // Memory-stick query subset. State is tied to the explicit ms0 mount.
    std::uint32_t devctl(psprecomp::GuestMemory&,std::string_view device,std::uint32_t command,std::uint32_t in,std::uint32_t in_size,std::uint32_t out,std::uint32_t out_size);
private:
    friend void install_async_device_io(psprecomp::Runtime &,const std::shared_ptr<DeviceIo> &,const std::shared_ptr<Scheduler> &,const std::shared_ptr<VirtualClock> &,std::uint32_t);
    std::uint32_t open_at(std::uint32_t id,std::string_view path,std::uint32_t flags,std::uint32_t mode);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::shared_ptr<DeviceIo> install_device_io(psprecomp::Runtime &rt);
// Experimental async service. Host disk work is performed at deterministic
// guest deadlines, not on an unsynchronized background thread.
void install_async_device_io(psprecomp::Runtime &,const std::shared_ptr<DeviceIo> &,const std::shared_ptr<Scheduler> &,const std::shared_ptr<VirtualClock> &,std::uint32_t latency_us=100);
}
