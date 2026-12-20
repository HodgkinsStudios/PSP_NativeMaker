#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <unordered_map>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
void require(bool condition,const char *message) {if(!condition)throw std::runtime_error(message);}
bool overlaps(ModuleRange a,ModuleRange b){return a.begin<b.end && b.begin<a.end;}
bool covers(const std::vector<ModuleRange>& ranges,std::uint32_t at,std::uint64_t length,bool executable=false){
    return std::any_of(ranges.begin(),ranges.end(),[&](auto r){return at>=r.begin && std::uint64_t(at)+length<=r.end && (!executable || (r.flags&1));});
}
}
void ModuleLoader::reserve(std::uint32_t begin,std::uint32_t end){
    require(begin>=0x08800000u && begin<end && std::uint64_t(end)<=0x08000000ull+runtime_.memory().size(),"Invalid reserved user RAM range");
    ModuleRange r{begin,end,0};
    for(auto &m:modules_) for(auto a:m.ranges)require(!overlaps(a,r),"Reservation overlaps module");
    for(auto a:reserved_)require(!overlaps(a,r),"Reservation overlap");
    reserved_.push_back(r);
}
const LoadedModule &ModuleLoader::load(std::string id,const psprecomp::Elf32Image &image,std::string_view expected,std::uint32_t base){
    require(!id.empty(),"Empty module identity");
    for(auto &m:modules_)require(m.id!=id,"Duplicate module identity");
    require(image.type()==2 || image.is_psp_prx(),"Unsupported executable type");
    LoadedModule m; m.id=std::move(id);m.sha256=psprecomp::sha256_bytes(image.bytes().data(),image.bytes().size());m.load_base=base;
    require(m.sha256==expected,"Executable SHA-256 mismatch");
    const auto offset=image.is_psp_prx()?std::uint64_t(base):0ull;
    for(auto &s:image.segments())if(s.type==1){
        require(s.file_size<=s.memory_size,"Invalid segment file size");
        if(!s.memory_size)continue;
        const auto b=offset+s.vaddr,e=b+s.memory_size;
        require(b>=0x08800000ull && e<=0x08000000ull+runtime_.memory().size(),"Segment outside canonical user RAM");
        ModuleRange r{static_cast<std::uint32_t>(b),static_cast<std::uint32_t>(e),s.flags};
        for(auto a:m.ranges)require(!overlaps(a,r),"Overlapping segments unsupported");
        for(auto &old:modules_)for(auto a:old.ranges)require(!overlaps(a,r),"Module address collision");
        for(auto a:reserved_)require(!overlaps(a,r),"Module overlaps reserved RAM");
        m.ranges.push_back(r);
    }
    require(!m.ranges.empty(),"No loadable segments");
    const auto entry=offset+image.entry();require(entry<=0xffffffffull && (entry&3)==0 && covers(m.ranges,static_cast<std::uint32_t>(entry),4,true),"Entry outside executable segment");m.entry=static_cast<std::uint32_t>(entry);
    // Relocate in private RAM. Validation failure leaves the target unchanged.
    psprecomp::GuestMemory staged(runtime_.memory().size());
    const auto stats=image.load_and_relocate(staged,base);
    require(!stats.invalid && !stats.unsupported,"Invalid or unsupported relocation");
    for(auto &s:image.sections())if(s.name==".rodata.sceModuleInfo" || s.name==".sceModuleInfo"){
        const auto at=offset+s.address;require(s.size>=52 && at<=0xffffffffull && covers(m.ranges,static_cast<std::uint32_t>(at),52),"Invalid module information bounds");
    }
    if(auto info=image.find_module_info(staged,base)){
        auto table=[&](std::uint32_t b,std::uint32_t e){return b==e || (e>b && covers(m.ranges,b,std::uint64_t(e)-b));};
        require(table(info->stub_top,info->stub_end)&&table(info->ent_top,info->ent_end),"Invalid module table bounds");
        m.has_module_info=true;m.gp=info->gp;
        m.imports=image.scan_imports(staged,*info);m.exports=image.scan_exports(staged,*info);
        for(auto &i:m.imports)require(covers(m.ranges,i.stub_address,8,true),"Import outside executable range");
        for(auto &e:m.exports)require(covers(m.ranges,e.address,e.variable?1:4,!e.variable),"Export outside module range");
    }
    m.uid=runtime_.uid_source()->allocate();require(m.uid!=0,"Module UID exhausted");
    // Reserve registry storage before committing; ordinary RAM copies cannot fail on checked ranges.
    modules_.reserve(modules_.size()+1);
    for(auto r:m.ranges){const auto off=r.begin-psprecomp::GuestMemory::kPhysicalBase;runtime_.memory().copy_in(r.begin,std::span<const std::uint8_t>(staged.bytes()).subspan(off,r.end-r.begin));}
    modules_.push_back(std::move(m));return modules_.back();
}
std::uint32_t ModuleLoader::module_uid_by_address(std::uint32_t address) const noexcept {
    for(const auto &m:modules_) for(auto range:m.ranges)
        if(address>=range.begin && address<range.end)return m.uid;
    return 0;
}
LinkReport ModuleLoader::link_imports(bool allow_missing) {
    using Key=std::pair<std::string,std::uint32_t>;
    using Candidate=std::pair<const LoadedModule*,const psprecomp::PspExport*>;
    std::map<Key,std::vector<Candidate>> providers;
    std::set<std::uint32_t> stubs;
    for(const auto &m:modules_) {
        for(const auto &e:m.exports) if(!e.variable&&!e.library.empty())
            providers[{e.library,e.nid}].emplace_back(&m,&e);
        for(const auto &i:m.imports) stubs.insert(i.stub_address);
    }
    std::unordered_map<std::uint32_t,std::uint32_t> routes;
    std::set<std::uint32_t> seen;
    LinkReport report;bool valid=true;
    for(const auto &m:modules_) for(const auto &i:m.imports) {
        ImportLink link{m.id,i.library,{},i.nid,i.stub_address,0,ImportLinkStatus::Missing};
        auto found=providers.find({i.library,i.nid});
        if(i.library.empty() || (i.stub_address&3) || !seen.insert(i.stub_address).second) {
            link.status=ImportLinkStatus::Invalid;valid=false;
        } else if(!runtime_.has_function(i.stub_address)) {
            link.status=ImportLinkStatus::MissingAot;valid=false;
        } else if(found!=providers.end()) {
            if(found->second.size()!=1) {link.status=ImportLinkStatus::Ambiguous;valid=false;}
            else {
                auto [owner,exp]=found->second.front();link.provider=owner->id;link.target=exp->address;
                if((exp->address&3)||stubs.contains(exp->address)) {link.status=ImportLinkStatus::Invalid;valid=false;}
                else if(!runtime_.has_function(exp->address)) {link.status=ImportLinkStatus::MissingAot;valid=false;}
                else {link.status=ImportLinkStatus::Native;routes.emplace(i.stub_address,exp->address);}
            }
        } else if(runtime_.has_hle(i.library,i.nid)) link.status=ImportLinkStatus::Hle;
        else if(!allow_missing) valid=false;
        report.imports.push_back(std::move(link));
    }
    if(valid){runtime_.set_scheduled_import_links(std::move(routes));report.installed=true;}
    return report;
}

}
