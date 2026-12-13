#include "psp_nativemaker/apctl.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include <algorithm>
#include <vector>
namespace psp_nativemaker {
namespace {
constexpr unsigned unsupported=0x80000004u,invalid=0x80410a02u,invalid_id=0x80410a09u,already=0x80410a01u,not_disconnected=0x80410a04u,not_bss=0x80410a05u,wlan_off=0x80410a06u;
bool valid(const psprecomp::GuestMemory& m,unsigned p,std::size_t n,unsigned alignment=1){return p&&!(p&(alignment-1))&&std::uint64_t(p)+n<=0x100000000ull&&m.contains(p,n);}
bool profile_valid(const VirtualAccessPoint& p){return p.id&&p.id<=0x7fffffffu&&!p.name.empty()&&p.name.size()<64&&!p.ssid.empty()&&p.ssid.size()<=32&&p.name.find('\0')==std::string::npos&&p.ssid.find('\0')==std::string::npos&&p.channel>=1&&p.channel<=14&&p.strength<=100&&p.ip[0]>0&&p.ip[0]<224&&p.ip[0]!=127&&!(p.bssid[0]&1)&&std::any_of(p.bssid.begin(),p.bssid.end(),[](auto b){return b;});}
std::string ip_string(const IPv4Address& ip){return std::to_string(ip[0])+'.'+std::to_string(ip[1])+'.'+std::to_string(ip[2])+'.'+std::to_string(ip[3]);}
struct Handler {unsigned entry,gp,common;};
struct Transition {unsigned old_state,new_state,event;};
struct Sequence {std::vector<Transition> steps;std::vector<unsigned> ids;std::size_t step=0,handler=0;};
class Apctl : public std::enable_shared_from_this<Apctl> {
    psprecomp::Runtime& r_;std::weak_ptr<Scheduler> scheduler_;std::optional<VirtualAccessPoint> profile_;
    bool init_=false,busy_=false;unsigned state_=0;std::map<unsigned,Handler> handlers_;
    auto& mem(){return r_.memory();}
    Scheduler::NativeCallResult next(Sequence& seq){
        while(seq.step<seq.steps.size()){
            const auto& t=seq.steps[seq.step];state_=t.new_state;
            while(seq.handler<seq.ids.size()){
                auto it=handlers_.find(seq.ids[seq.handler++]);if(it==handlers_.end())continue;
                auto& h=it->second;if(!r_.has_function(h.entry)){busy_=false;state_=0;return std::uint32_t(invalid);}
                return Scheduler::NativeCall{h.entry,h.gp,{t.old_state,t.new_state,t.event,0,h.common},5};
            }
            ++seq.step;seq.handler=0;
        }busy_=false;return std::uint32_t(0);
    }
    unsigned transition(std::vector<Transition> steps){
        if(busy_)return not_disconnected;
        if(handlers_.empty()){state_=steps.back().new_state;return 0;}
        auto scheduler=scheduler_.lock();if(!scheduler||!scheduler->current())return unsupported;
        auto seq=std::make_shared<Sequence>();seq->steps=std::move(steps);
        for(auto&[id,h]:handlers_){if(!r_.has_function(h.entry))return invalid;seq->ids.push_back(id);}
        const auto initial=state_;auto first=next(*seq);auto native=std::get_if<Scheduler::NativeCall>(&first);
        if(!native){state_=initial;return invalid;}
        auto weak=weak_from_this();if(!scheduler->call_native(*native,[weak,seq](unsigned)->Scheduler::NativeCallResult{if(auto s=weak.lock())return s->next(*seq);return std::uint32_t(unsupported);},[weak]{if(auto s=weak.lock()){s->state_=0;s->busy_=false;}})){state_=initial;return unsupported;}
        busy_=true;return 0;
    }
    unsigned write(std::uint32_t out,std::span<const std::uint8_t> bytes){if(!valid(mem(),out,bytes.size()))return invalid;mem().copy_in(out,bytes);return 0;}
    unsigned write_u32(unsigned out,unsigned v){if(!valid(mem(),out,4,4))return invalid;mem().store32(out,v);return 0;}
    unsigned write_string(unsigned out,const std::string& str,std::size_t n){std::vector<std::uint8_t> bytes(n);std::copy(str.begin(),str.end(),bytes.begin());return write(out,bytes);}
public:
    Apctl(psprecomp::Runtime&r,std::shared_ptr<Scheduler> s,std::optional<VirtualAccessPoint> p):r_(r),scheduler_(s),profile_(std::move(p)){if(profile_&&!profile_valid(*profile_))throw std::invalid_argument("invalid virtual AP profile");}
    unsigned init(unsigned stack,unsigned priority){if(init_)return already;if(stack<512||stack>16*1024*1024||priority<8||priority>119)return invalid;init_=true;state_=0;return 0;}
    unsigned term(){if(!init_)return unsupported;if(busy_||state_!=0)return not_disconnected;handlers_.clear();init_=false;return 0;}
    unsigned connect(unsigned id){if(!init_)return unsupported;if(busy_||state_!=0)return not_disconnected;if(!profile_)return wlan_off;if(id!=profile_->id)return invalid_id;return transition({{0,2,0},{2,3,3},{3,4,4}});}
    unsigned disconnect(){if(!init_)return unsupported;if(busy_)return not_disconnected;if(state_!=4)return not_bss;return transition({{4,0,5}});}
    unsigned getstate(unsigned out){if(!init_)return unsupported;return write_u32(out,state_);}
    unsigned add(unsigned entry,unsigned common,unsigned gp){if(!init_||scheduler_.expired())return unsupported;if(!r_.has_function(entry)||handlers_.size()>=32)return invalid;auto id=r_.uid_source()->allocate();if(!id)return invalid;handlers_.emplace(id,Handler{entry,gp,common});return id;}
    unsigned del(unsigned id){if(!init_)return unsupported;return handlers_.erase(id)?0:invalid_id;}
    unsigned getinfo(unsigned code,unsigned out){if(!init_)return unsupported;if(state_!=4||!profile_)return not_bss;auto&p=*profile_;
        switch(code){case 0:return write_string(out,p.name,64);case 1:return write(out,p.bssid);case 2:return write_string(out,p.ssid,32);case 3:return write_u32(out,p.ssid.size());case 4:return write_u32(out,0);
        case 5:case 6:case 7:if(!valid(mem(),out,1))return invalid;mem().store8(out,static_cast<std::uint8_t>(code==5?p.strength:code==6?p.channel:0));return 0;
        case 8:return write_string(out,ip_string(p.ip),16);case 9:return write_string(out,ip_string(p.mask),16);case 10:return write_string(out,ip_string(p.gateway),16);case 11:return write_string(out,ip_string(p.primary_dns),16);case 12:return write_string(out,ip_string(p.secondary_dns),16);
        case 13:case 16:case 17:case 18:return write_u32(out,0);case 14:return write_string(out,"",128);case 15:if(!valid(mem(),out,2,2))return invalid;mem().store16(out,0);return 0;default:return invalid;}
    }
};
}
void install_apctl(psprecomp::Runtime& r,std::shared_ptr<Scheduler> scheduler,std::optional<VirtualAccessPoint> profile){auto service=std::make_shared<Apctl>(r,std::move(scheduler),std::move(profile));auto add=[&](unsigned nid,auto f){r.register_hle("sceNetApctl",nid,[service,f](auto&,auto&c){c.set_gpr(2,f(*service,c));});};
    add(0xe2f91f9bu,[](auto&s,auto&c){return s.init(c.gpr[4],c.gpr[5]);});add(0xb3edd0ecu,[](auto&s,auto&){return s.term();});add(0xcfb957c6u,[](auto&s,auto&c){return s.connect(c.gpr[4]);});add(0x24fe91a1u,[](auto&s,auto&){return s.disconnect();});
    add(0x5deac81bu,[](auto&s,auto&c){return s.getstate(c.gpr[4]);});add(0x2befdf23u,[](auto&s,auto&c){return s.getinfo(c.gpr[4],c.gpr[5]);});add(0x8abadd51u,[](auto&s,auto&c){return s.add(c.gpr[4],c.gpr[5],c.gpr[28]);});add(0x5963991bu,[](auto&s,auto&c){return s.del(c.gpr[4]);});
}
}
