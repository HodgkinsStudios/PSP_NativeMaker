#pragma once
#include "psprecomp/runtime.hpp"
#include <map>
#include <array>
#include <optional>
#include <memory>
#include <vector>
namespace psp_nativemaker {
// Synchronization object state. Scheduler owns wait queues and cancellation.
class SyncObjects {
public:
    explicit SyncObjects(std::shared_ptr<psprecomp::UidSource> ids):ids_(std::move(ids)){}
    using Name=std::array<std::uint8_t,32>;
    std::uint32_t create_sema(std::uint32_t attr,std::int32_t initial,std::int32_t max,Name name={});
    std::uint32_t delete_sema(std::uint32_t uid);
    std::uint32_t signal(std::uint32_t uid,std::int32_t count);
    std::uint32_t poll(std::uint32_t uid,std::int32_t count);
    std::uint32_t create_event(std::uint32_t attr,std::uint32_t initial,Name name={});
    std::uint32_t delete_event(std::uint32_t uid);
    std::uint32_t set_event(std::uint32_t uid,std::uint32_t bits);
    std::uint32_t clear_event(std::uint32_t uid,std::uint32_t keep);
    std::uint32_t poll_event(std::uint32_t uid,std::uint32_t bits,std::uint32_t mode,std::uint32_t &observed);
    std::uint32_t validate_sema_wait(std::uint32_t id,std::int32_t n) const;
    std::vector<std::uint32_t> ids(std::uint32_t type) const;
    std::uint32_t id_type(std::uint32_t uid) const;
    struct SemaphoreSnapshot {std::uint32_t id;std::int32_t count,max;std::uint32_t attr;};
    [[nodiscard]] std::vector<SemaphoreSnapshot> snapshot_semaphores() const {
        std::vector<SemaphoreSnapshot> result;for(const auto &[id,s]:semas_)result.push_back({id,s.count,s.max,s.attr});return result;
    }
    std::uint32_t sema_attr(std::uint32_t id) const {auto i=semas_.find(id);return i==semas_.end()?0:i->second.attr;}
    std::uint32_t event_attr(std::uint32_t id) const {auto i=events_.find(id);return i==events_.end()?0:i->second.attr;}
    struct Semaphore {std::int32_t count,max,initial;std::uint32_t attr;Name name;};
    struct Event {std::uint32_t bits,attr,initial;Name name;};
    std::optional<Semaphore> sema_status(std::uint32_t id) const;
    std::optional<Event> event_status(std::uint32_t id) const;
    std::uint32_t reset_sema(std::uint32_t id,std::int32_t count);
    std::uint32_t reset_event(std::uint32_t id,std::uint32_t pattern);
private:
    std::shared_ptr<psprecomp::UidSource> ids_;
    std::map<std::uint32_t,Semaphore> semas_;
    std::map<std::uint32_t,Event> events_;
};
std::shared_ptr<SyncObjects> install_sync_objects(psprecomp::Runtime &rt);
}
