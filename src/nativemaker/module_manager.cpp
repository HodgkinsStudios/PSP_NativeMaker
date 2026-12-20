#include "psp_nativemaker/module_manager.hpp"
#include "psprecomp/sha256.hpp"
#include <algorithm>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t unsupported=0x80000004u,bad_ptr=0x800200d3u,bad_arg=0x800200d2u,unknown=0x8002012eu,busy=0x80020143u,no_mem=0x80020190u,context_error=0x800201a7u;
bool overlap(ModuleRange a,ModuleRange b){return a.begin<b.end&&b.begin<a.end;}
std::optional<std::string> path_string(psprecomp::GuestMemory&m,std::uint32_t p){if(!p)return {};std::string s;for(unsigned i=0;i<1024;++i){if(std::uint64_t(p)+i>0xffffffffull||!m.contains(p+i,1))return {};auto c=m.load8(p+i);if(!c)return s;s+=char(c);}return {};}
}
NativeModuleManager::NativeModuleManager(psprecomp::Runtime&r,std::shared_ptr<Scheduler>s,std::shared_ptr<ModuleLoader>l,Source src,bool missing):rt_(r),scheduler_(std::move(s)),loader_(std::move(l)),source_(std::move(src)),allow_missing_(missing){if(!scheduler_||!loader_||&loader_->runtime_!=&r)throw std::invalid_argument("Module manager requires matching scheduler and loader");}
void NativeModuleManager::gate(const Slot&s,bool available){for(auto r:s.ranges)if(r.flags&1)rt_.set_scheduled_code_available(r.begin,r.end,available);}
void NativeModuleManager::reserve_slot(const Slot&s){for(auto r:s.ranges)loader_->reserved_.push_back({r.begin,r.end,0});}
void NativeModuleManager::release_slot(const Slot&s){
    for(auto r:s.ranges)if(std::none_of(loader_->reserved_.begin(),loader_->reserved_.end(),[&](auto a){return a.begin==r.begin&&a.end==r.end;}))throw std::logic_error("Missing catalog reservation");
    for(auto r:s.ranges)std::erase_if(loader_->reserved_,[&](auto a){return a.begin==r.begin&&a.end==r.end;});
}
void NativeModuleManager::approve(std::string path,const psprecomp::Elf32Image&image,std::string_view hash,std::uint32_t base){
    if(path.empty()||path.size()>1023||!image.is_psp_prx()||hash!=psprecomp::sha256_bytes(image.bytes().data(),image.bytes().size())||scheduler_->current())throw std::invalid_argument("Invalid approved native module");
    Slot slot{std::move(path),std::string(hash),base,{}};
    for(auto&s:slots_)if(s.path==slot.path)throw std::invalid_argument("Duplicate module path");
    for(auto&s:image.segments())if(s.type==1&&s.memory_size){auto b=std::uint64_t(base)+s.vaddr,e=b+s.memory_size;if(b<0x08800000ull||e>std::uint64_t(psprecomp::GuestMemory::kPhysicalBase)+rt_.memory().size()||s.file_size>s.memory_size)throw std::invalid_argument("Invalid module catalog range");ModuleRange r{std::uint32_t(b),std::uint32_t(e),s.flags};
        for(auto&m:loader_->modules_)for(auto a:m.ranges)if(overlap(r,a))throw std::invalid_argument("Catalog overlaps loaded module");
        for(auto a:loader_->reserved_)if(overlap(r,a))throw std::invalid_argument("Catalog overlaps reservation");
        for(auto&s:slots_)for(auto a:s.ranges)if(overlap(r,a))throw std::invalid_argument("Catalog overlaps another slot");
        for(auto a:slot.ranges)if(overlap(r,a))throw std::invalid_argument("Catalog overlaps itself");
        slot.ranges.push_back(r);
    }
    if(slot.ranges.empty()||std::none_of(slot.ranges.begin(),slot.ranges.end(),[](auto r){return r.flags&1;}))throw std::invalid_argument("No native module code range");
    // Preflight all relocations and lifecycle exports without touching runtime RAM.
    psprecomp::GuestMemory staged(rt_.memory().size());auto rs=image.load_and_relocate(staged,base);auto info=image.find_module_info(staged,base);
    if(rs.invalid||rs.unsupported||!info)throw std::invalid_argument("Invalid catalog PRX metadata");
    bool start=false,stop=false;for(auto&e:image.scan_exports(staged,*info)){if(!e.library.empty())throw std::invalid_argument("Named dynamic exports not yet supported");if(!e.variable&&(e.nid==0xd632acdbu||e.nid==0xcee8593cu)){if(!rt_.has_function(e.address)||std::none_of(slot.ranges.begin(),slot.ranges.end(),[&](auto r){return (r.flags&1)&&e.address>=r.begin&&std::uint64_t(e.address)+4<=r.end;}))throw std::invalid_argument("Missing generated lifecycle code");if(e.nid==0xd632acdbu){if(start)throw std::invalid_argument("Duplicate module_start");start=true;}else{if(stop)throw std::invalid_argument("Duplicate module_stop");stop=true;}}}
    if(!start)throw std::invalid_argument("No module_start export");
    loader_->reserved_.reserve(loader_->reserved_.size()+slot.ranges.size());
    slots_.push_back(std::move(slot));reserve_slot(slots_.back());gate(slots_.back(),false);
}
void NativeModuleManager::erase_unlinked(std::string_view id){auto i=std::find_if(loader_->modules_.begin(),loader_->modules_.end(),[&](auto&m){return m.id==id;});if(i==loader_->modules_.end())return;for(auto r:i->ranges)rt_.memory().zero(r.begin,r.end-r.begin);loader_->modules_.erase(i);}
void NativeModuleManager::register_host_provider(HostProvider p){
    if(scheduler_->current()||p.identity.empty()||p.identity.size()>27||!p.acquire||!p.start||!p.stop||!p.release||std::any_of(host_slots_.begin(),host_slots_.end(),[&](const auto&s){return s.provider.identity==p.identity;}))throw std::invalid_argument("Invalid/duplicate firmware service provider");
    host_slots_.push_back({std::move(p)});
}
std::optional<std::string> NativeModuleManager::firmware_identity(std::span<const std::uint8_t> data){
    if(data.size()<4||data.size()>16*1024*1024)return {};
    if(data[0]=='~'&&data[1]=='P'&&data[2]=='S'&&data[3]=='P'){
        // PSP container header metadata, not a claim of cryptographic verification.
        if(data.size()<0x150)return {};
        const auto declared=std::uint32_t(data[0x2c])|(std::uint32_t(data[0x2d])<<8)|(std::uint32_t(data[0x2e])<<16)|(std::uint32_t(data[0x2f])<<24);
        if(declared!=data.size())return {};
        std::string name;for(unsigned i=10;i<38;++i){auto c=data[i];if(!c)return name.empty()?std::nullopt:std::optional<std::string>(name);if(c<32||c>126)return {};name+=char(c);}return {};
    }
    if(data[0]!=0x7f||data[1]!='E'||data[2]!='L'||data[3]!='F')return {};
    try{auto image=psprecomp::Elf32Image::from_bytes(std::vector<std::uint8_t>(data.begin(),data.end()),"firmware identity");if(!image.is_psp_prx())return {};
        psprecomp::GuestMemory staged;auto rs=image.load_and_relocate(staged,0x08800000u);auto info=image.find_module_info(staged,0x08800000u);if(rs.invalid||rs.unsupported||!info||info->name.empty())return {};return info->name;
    }catch(const std::exception&){return {};}
}
NativeModuleManager::HostSlot* NativeModuleManager::host_uid(std::uint32_t uid){if(!uid)return nullptr;auto it=std::find_if(host_slots_.begin(),host_slots_.end(),[&](auto&s){return s.uid==uid;});return it==host_slots_.end()?nullptr:&*it;}
std::uint32_t NativeModuleManager::load_host(std::string_view path){
    if(host_slots_.empty()||!source_)return unsupported;
    try{auto data=source_(path);if(!data)return 0x80010002u;auto name=firmware_identity(*data);if(!name)return unsupported;
        auto it=std::find_if(host_slots_.begin(),host_slots_.end(),[&](const auto&s){return s.provider.identity==*name;});if(it==host_slots_.end())return unsupported;
        if(it->uid)return busy;
        auto uid=rt_.uid_source()->allocate();if(!uid)return no_mem;
        if(!it->provider.acquire())return unsupported;
        it->uid=uid;it->started=false;return uid;
    }catch(const std::exception&){return bad_arg;}
}
std::uint32_t NativeModuleManager::load(std::string_view path,std::uint32_t flags,std::uint32_t options){
    if(!scheduler_->current()||scheduler_->in_interrupt())return context_error;
    if(flags)return unsupported;
    auto it=std::find_if(slots_.begin(),slots_.end(),[&](auto&s){return s.path==path;});
    if(it==slots_.end()){
        if(options){
            if(host_slots_.empty())return unsupported;
            auto&m=rt_.memory();if((options&3)||!m.contains(options,20))return bad_ptr;
            if(m.load32(options)!=20)return bad_arg;
            // A host replacement has no guest text/data allocation. Validate
            // known partition/position/access selectors; opaque flags and
            // reserved bytes are unused in this no-allocation provider path.
            if(m.load32(options+4)>2||m.load32(options+8)>2||m.load8(options+16)>2||m.load8(options+17)>1)return unsupported;
        }
        return load_host(path);
    }
    if(options)return unsupported;
    if(!source_)return unsupported;if(it->uid)return busy;
    auto index=std::size_t(it-slots_.begin());auto id=std::string("native-catalog:")+std::to_string(index);if(std::any_of(loader_->modules_.begin(),loader_->modules_.end(),[&](auto&m){return m.id==id;}))return busy;std::uint32_t uid=0;
    bool released=false;
    auto rollback=[&]{active_.erase(uid);gate(*it,false);erase_unlinked(id);if(released)reserve_slot(*it);};
    try{auto data=source_(path);if(!data||data->size()>16*1024*1024||psprecomp::sha256_bytes(data->data(),data->size())!=it->hash)return bad_arg;
        auto image=psprecomp::Elf32Image::from_bytes(std::move(*data),std::string(path));release_slot(*it);released=true;const auto&m=loader_->load(id,image,it->hash,it->base);uid=m.uid;std::uint32_t start=0,stop=0,gp=m.gp;
        for(auto&e:m.exports)if(!e.variable&&e.library.empty()){if(e.nid==0xd632acdbu)start=e.address;if(e.nid==0xcee8593cu)stop=e.address;}
        gate(*it,true);if(!start||!rt_.has_function(start)||(stop&&!rt_.has_function(stop))){rollback();return unsupported;}
        active_.emplace(uid,Instance{index,State::Loaded,start,stop,gp});
        if(!loader_->link_imports(allow_missing_).installed){rollback();return unsupported;}it->uid=uid;return uid;
    }catch(const std::exception&){rollback();return bad_arg;}
}
std::uint32_t NativeModuleManager::transition(std::uint32_t uid,std::uint32_t args,std::uint32_t argp,std::uint32_t status,std::uint32_t options,bool start,const std::shared_ptr<NativeModuleManager>&self){
    if(!scheduler_->current()||scheduler_->in_interrupt())return context_error;
    if(auto* h=host_uid(uid)){
        if(options){auto&m=rt_.memory();if((options&3)||!m.contains(options,20))return bad_ptr;if(m.load32(options)!=20)return bad_arg;
            // No guest lifecycle thread is created by a synchronous service.
            // Only size and known stack partition selectors are supported.
            if(m.load32(options+4)>2)return unsupported;
        }
        if(h->started==start)return busy;
        if((args&&(!argp||!rt_.memory().contains(argp,args)))||(status&&((status&3)||!rt_.memory().contains(status,4))))return bad_ptr;
        try{if(!(start?h->provider.start():h->provider.stop()))return busy;h->started=start;if(status)rt_.memory().store32(status,0);return uid;}catch(const std::exception&){return bad_arg;}
    }
    if(options)return unsupported;
    auto i=active_.find(uid);if(i==active_.end())return unknown;auto &m=i->second;auto required=start?State::Loaded:State::Started;auto entry=start?m.start:m.stop;
    if(m.state!=required)return busy;
    if(!entry)return unsupported;
    if((args&&(!argp||!rt_.memory().contains(argp,args)))||(status&&((status&3)||!rt_.memory().contains(status,4))))return bad_ptr;
    m.state=start?State::Starting:State::Stopping;
    if(!scheduler_->call_native({entry,m.gp,{args,argp,0}},[self,uid,status,start,required](std::uint32_t result)->Scheduler::NativeCallResult{auto&m=self->active_.at(uid);if(status)self->rt_.memory().store32(status,result);m.state=result==0?(start?State::Started:State::Loaded):required;return uid;},[self,uid,required]{auto i=self->active_.find(uid);if(i!=self->active_.end())i->second.state=required;})){m.state=required;return context_error;}
    return 0;
}
std::uint32_t NativeModuleManager::unload(std::uint32_t uid){
    if(!scheduler_->current()||scheduler_->in_interrupt())return context_error;
    if(auto* h=host_uid(uid)){if(h->started)return busy;try{if(!h->provider.release())return busy;h->uid=0;return uid;}catch(const std::exception&){return bad_arg;}}
    auto i=active_.find(uid);if(i==active_.end())return unknown;if(i->second.state!=State::Loaded)return busy;
    auto&slot=slots_.at(i->second.slot);for(auto r:slot.ranges)if((r.flags&1)&&scheduler_->references_code(r.begin,r.end))return busy;
    auto id=std::string("native-catalog:")+std::to_string(i->second.slot);auto pos=std::find_if(loader_->modules_.begin(),loader_->modules_.end(),[&](auto&m){return m.id==id;});if(pos==loader_->modules_.end())return unknown;
    auto saved=std::move(*pos);loader_->modules_.erase(pos);
    if(!loader_->link_imports(allow_missing_).installed){loader_->modules_.push_back(std::move(saved));return busy;}
    gate(slot,false);reserve_slot(slot);for(auto r:saved.ranges)rt_.memory().zero(r.begin,r.end-r.begin);slot.uid=0;active_.erase(i);return uid;
}
void NativeModuleManager::install_imports(const std::shared_ptr<NativeModuleManager>&s){
    std::weak_ptr<ModuleLoader> weak=loader_;
    scheduler_->set_module_owner_resolver([weak](std::uint32_t address){auto loader=weak.lock();return loader?loader->module_uid_by_address(address):0u;});
    auto add=[&](unsigned nid,auto f){rt_.register_hle("ModuleMgrForUser",nid,[s,f](auto&r,auto&c){c.set_gpr(2,f(*s,r,c));});};
    add(0x977de386u,[](auto&s,auto&r,auto&c){auto path=path_string(r.memory(),c.gpr[4]);return path?s.load(*path,c.gpr[5],c.gpr[6]):bad_ptr;});
    auto transition=[s](bool start,auto&r,auto&c){auto opt=r.guest_arg(c,4);if(!opt)return bad_ptr;return s->transition(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*opt,start,s);};
    add(0x50f0c1ecu,[transition](auto&,auto&r,auto&c){return transition(true,r,c);});add(0xd1ff982au,[transition](auto&,auto&r,auto&c){return transition(false,r,c);});
    add(0xd8b73127u,[](auto&s,auto&,auto&c){auto uid=s.loader_->module_uid_by_address(c.gpr[4]);return uid?uid:unknown;});
    add(0xf0a26395u,[](auto&s,auto&,auto&){return s.scheduler_->current_module_uid();});
    add(0x2e0911aau,[](auto&s,auto&,auto&c){return s.unload(c.gpr[4]);});
}
std::shared_ptr<NativeModuleManager> install_module_manager(psprecomp::Runtime&r,const std::shared_ptr<Scheduler>&s,const std::shared_ptr<ModuleLoader>&l,NativeModuleManager::Source src,bool missing){auto m=std::make_shared<NativeModuleManager>(r,s,l,std::move(src),missing);m->install_imports(m);return m;}
}
