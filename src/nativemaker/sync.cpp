#include "psp_nativemaker/sync.hpp"
#include <bit>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t bad_attr=0x80020191,bad_count=0x800201bd,unknown_sema=0x80020199,unknown_event=0x8002019a,sema_zero=0x800201ad,sema_overflow=0x800201ae,event_condition=0x800201af,bad_mode=0x80020195,bad_pointer=0x800200d3,no_memory=0x80020190;
std::int32_t signed_arg(std::uint32_t v){return std::bit_cast<std::int32_t>(v);}
SyncObjects::Name read_name(psprecomp::GuestMemory &m,std::uint32_t p){SyncObjects::Name name{};for(unsigned i=0;i<31;++i){auto b=m.load8(p+i);if(!b)break;name[i]=b;}return name;}
bool valid_name(psprecomp::GuestMemory &m,std::uint32_t p){if(!p)return false;for(unsigned i=0;i<32;++i){if(std::uint64_t(p)+i>0xffffffffull||!m.contains(p+i,1))return false;if(!m.load8(p+i))return true;}return true;}
}
std::uint32_t SyncObjects::create_sema(std::uint32_t attr,std::int32_t initial,std::int32_t max,Name name){if(attr&~0x100u)return bad_attr;if(max<=0||initial<0||initial>max)return bad_count;auto id=ids_->allocate();if(!id)return no_memory;semas_.emplace(id,Semaphore{initial,max,initial,attr,name});return id;}
std::uint32_t SyncObjects::delete_sema(std::uint32_t id){return semas_.erase(id)?0:unknown_sema;}
std::uint32_t SyncObjects::signal(std::uint32_t id,std::int32_t n){auto i=semas_.find(id);if(i==semas_.end())return unknown_sema;if(n<=0)return bad_count;if(n>i->second.max-i->second.count)return sema_overflow;i->second.count+=n;return 0;}
std::uint32_t SyncObjects::validate_sema_wait(std::uint32_t id,std::int32_t n) const {auto i=semas_.find(id);if(i==semas_.end())return unknown_sema;if(n<=0||n>i->second.max)return bad_count;return 0;}
std::uint32_t SyncObjects::poll(std::uint32_t id,std::int32_t n){auto i=semas_.find(id);if(i==semas_.end())return unknown_sema;if(n<=0||n>i->second.max)return bad_count;if(n>i->second.count)return sema_zero;i->second.count-=n;return 0;}
std::uint32_t SyncObjects::create_event(std::uint32_t attr,std::uint32_t initial,Name name){if(attr&~0x300u)return bad_attr;auto id=ids_->allocate();if(!id)return no_memory;events_.emplace(id,Event{initial,attr,initial,name});return id;}
std::uint32_t SyncObjects::delete_event(std::uint32_t id){return events_.erase(id)?0:unknown_event;}
std::uint32_t SyncObjects::set_event(std::uint32_t id,std::uint32_t bits){auto i=events_.find(id);if(i==events_.end())return unknown_event;i->second.bits|=bits;return 0;}
std::uint32_t SyncObjects::clear_event(std::uint32_t id,std::uint32_t keep){auto i=events_.find(id);if(i==events_.end())return unknown_event;i->second.bits&=keep;return 0;}
std::uint32_t SyncObjects::poll_event(std::uint32_t id,std::uint32_t bits,std::uint32_t mode,std::uint32_t &observed){auto i=events_.find(id);if(i==events_.end())return unknown_event;if((mode&~0x31u)||((mode&0x30u)==0x30u))return bad_mode;if(!bits)return 0x800201b1u;observed=i->second.bits;bool match=mode&1?(observed&bits)!=0:(observed&bits)==bits;if(!match)return event_condition;if(mode&0x10)i->second.bits=0;else if(mode&0x20)i->second.bits&=~bits;return 0;}
std::optional<SyncObjects::Semaphore> SyncObjects::sema_status(std::uint32_t id) const {auto i=semas_.find(id);if(i==semas_.end())return {};return i->second;}
std::optional<SyncObjects::Event> SyncObjects::event_status(std::uint32_t id) const {auto i=events_.find(id);if(i==events_.end())return {};return i->second;}
std::uint32_t SyncObjects::reset_sema(std::uint32_t id,std::int32_t count){auto i=semas_.find(id);if(i==semas_.end())return unknown_sema;if(count>i->second.max)return bad_count;i->second.count=count<0?i->second.initial:count;return 0;}
std::uint32_t SyncObjects::reset_event(std::uint32_t id,std::uint32_t bits){auto i=events_.find(id);if(i==events_.end())return unknown_event;i->second.bits=bits;return 0;}
std::vector<std::uint32_t> SyncObjects::ids(std::uint32_t type) const {
    std::vector<std::uint32_t> result;
    if(type==2)for(const auto &[id,obj]:semas_)result.push_back(id);
    if(type==3)for(const auto &[id,obj]:events_)result.push_back(id);
    return result;
}
std::uint32_t SyncObjects::id_type(std::uint32_t uid) const {if(semas_.contains(uid))return 2;if(events_.contains(uid))return 3;return 0;}
std::shared_ptr<SyncObjects> install_sync_objects(psprecomp::Runtime &rt){auto s=std::make_shared<SyncObjects>(rt.uid_source());auto add=[&](auto nid,auto fn){rt.register_hle("ThreadManForUser",nid,fn);};
    add(0xD6DA4BA1u,[s](auto &r,auto &c){auto opt=r.guest_arg(c,4);if(!valid_name(r.memory(),c.gpr[4])||!opt){c.set_gpr(2,bad_pointer);return;}if(*opt!=0){r.stop("Unsupported semaphore options");return;}c.set_gpr(2,s->create_sema(c.gpr[5],signed_arg(c.gpr[6]),signed_arg(c.gpr[7]),read_name(r.memory(),c.gpr[4])));});
    add(0x28B6489Cu,[s](auto &,auto &c){c.set_gpr(2,s->delete_sema(c.gpr[4]));});
    add(0x3F53E640u,[s](auto &,auto &c){c.set_gpr(2,s->signal(c.gpr[4],signed_arg(c.gpr[5])));});
    add(0x58B1F937u,[s](auto &,auto &c){c.set_gpr(2,s->poll(c.gpr[4],signed_arg(c.gpr[5])));});
    add(0x55C20A00u,[s](auto &r,auto &c){if(!valid_name(r.memory(),c.gpr[4])){c.set_gpr(2,bad_pointer);return;}if(c.gpr[7]!=0){r.stop("Unsupported event flag options");return;}c.set_gpr(2,s->create_event(c.gpr[5],c.gpr[6],read_name(r.memory(),c.gpr[4])));});
    add(0xEF9E4C70u,[s](auto &,auto &c){c.set_gpr(2,s->delete_event(c.gpr[4]));});
    add(0x1FB15A32u,[s](auto &,auto &c){c.set_gpr(2,s->set_event(c.gpr[4],c.gpr[5]));});
    add(0x812346E4u,[s](auto &,auto &c){c.set_gpr(2,s->clear_event(c.gpr[4],c.gpr[5]));});
    add(0x30FD48F0u,[s](auto &r,auto &c){auto out=c.gpr[7];if(out&&((out&3)||!r.memory().contains(out,4))){c.set_gpr(2,bad_pointer);return;}std::uint32_t observed=0;auto result=s->poll_event(c.gpr[4],c.gpr[5],c.gpr[6],observed);if(out&&(result==0||result==event_condition))r.memory().store32(out,observed);c.set_gpr(2,result);});
    return s;
}
}
