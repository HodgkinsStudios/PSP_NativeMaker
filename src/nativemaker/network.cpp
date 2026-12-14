#include "psp_nativemaker/network.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include <algorithm>
#include <charconv>
#include <string_view>
#include <deque>
#include <map>
#include <optional>
#include <tuple>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t unsupported=0x80000004,invalid=0x80410711,not_init=0x80410712,already=0x80410713,invalid_id=0x80410701,invalid_addr=0x80410702,invalid_port=0x80410703,invalid_buf=0x80410704,invalid_len=0x80410705,no_space=0x80400706,would_block=0x80410709,port_in_use=0x8041070a,not_connected=0x8041070b;
constexpr std::size_t max_packet=65507,max_queue=256,max_pool=16*1024*1024;
constexpr MacAddress broadcast{255,255,255,255,255,255};
struct Packet{MacAddress source;std::uint16_t port;std::vector<std::uint8_t> bytes;};
struct Endpoint{MacAddress mac;std::uint16_t port;std::size_t limit,queued=0;std::deque<Packet> queue;};
using Key=std::pair<MacAddress,std::uint16_t>;
struct Group {std::uint32_t type;std::string product,name;bool operator==(const Group&) const=default;};
struct Participant {bool controlled=false;std::optional<Group> group;};
bool unicast(const MacAddress&m){return !(m[0]&1)&&std::any_of(m.begin(),m.end(),[](auto b){return b!=0;});}
bool ptr(const psprecomp::GuestMemory&m,std::uint32_t a,std::size_t n,unsigned align=1){return a&&!(a&(align-1))&&std::uint64_t(a)+n<=0x100000000ull&&m.contains(a,n);}
std::optional<MacAddress> read_mac(const psprecomp::GuestMemory&m,std::uint32_t a){if(!ptr(m,a,6))return {};MacAddress r{};m.copy_out(a,r);return r;}
std::optional<std::uint32_t> arg(psprecomp::Runtime&r,const psprecomp::AllegrexContext&c,unsigned i){return r.guest_arg(c,4+i);}
bool overlaps(std::uint32_t a,std::size_t n,std::uint32_t b,std::size_t z){auto x=psprecomp::GuestMemory::canonical(a),y=psprecomp::GuestMemory::canonical(b);return x<std::uint64_t(y)+z&&y<std::uint64_t(x)+n;}
}
class LocalAdhocBus {
public:
 std::map<MacAddress,std::weak_ptr<Participant>> participants;
 std::map<Key,std::weak_ptr<Endpoint>> endpoints;
 bool route(const MacAddress& from,const MacAddress& to) const {
  auto x=participants.find(from),y=participants.find(to);if(x==participants.end()||y==participants.end())return false;
  auto a=x->second.lock(),b=y->second.lock();if(!a||!b)return false;
  if(!a->controlled&&!b->controlled)return true;
  return a->controlled&&b->controlled&&a->group&&b->group&&*a->group==*b->group;
 }
 // On a membership transition, purge packets to/from the old member even
 // if its new group has the same name, preventing stale packet delivery.
 void purge(const MacAddress& mac){for(auto&entry:endpoints)if(auto e=entry.second.lock()){
   const auto& key=entry.first;
   std::erase_if(e->queue,[&](const Packet&p){if(key.first!=mac&&p.source!=mac)return false;e->queued-=p.bytes.size();return true;});
 }}
 void clean(){std::erase_if(participants,[](const auto&x){return x.second.expired();});std::erase_if(endpoints,[](const auto&x){return x.second.expired();});}
};
std::shared_ptr<LocalAdhocBus> make_local_adhoc_bus(){return std::make_shared<LocalAdhocBus>();}
namespace {
// Original bounded resolver model: API identifiers/error values are public PSP
// interface facts, no emulator implementation copied. Addresses are network bytes.
constexpr std::uint32_t resolver_not_init=0x80410401, resolver_no_dns=0x80410402,
 resolver_ptr=0x80410403,resolver_length=0x80410404,resolver_bad_id=0x80410408,
 resolver_limit=0x80410406,resolver_host=0x80410414;
std::optional<std::string> hostname(std::string_view input){
 if(input.empty()||input.size()>253)return {};
 if(input.back()=='.')input.remove_suffix(1);
 if(input.empty())return {};
 std::string result;unsigned label=0;
 for(char c:input){if(c>='A'&&c<='Z')c=char(c-'A'+'a');
  if(c=='.'){if(!label||result.back()=='-')return {};label=0;}
  else {if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-')||(!label&&c=='-')||++label>63)return {};}
  result+=c;
 }if(!label||result.back()=='-')return {};return result;
}
std::optional<IPv4Address> numeric_ipv4(std::string_view name){
 IPv4Address out{};for(unsigned i=0;i<4;++i){auto dot=name.find('.');
  if((i==3)!=(dot==std::string_view::npos))return {};
  auto part=name.substr(0,dot);unsigned n=0;auto [end,err]=std::from_chars(part.data(),part.data()+part.size(),n);
  if(err!=std::errc{}||end!=part.data()+part.size()||n>255||part.empty()||(part.size()>1&&part.front()=='0'))return {};
  out[i]=static_cast<std::uint8_t>(n);if(i<3)name.remove_prefix(dot+1);
 }return out;
}
constexpr std::uint32_t ctl_invalid=0x80410b04,ctl_already=0x80410b07,ctl_uninit=0x80410b08,
 ctl_connected=0x80410b02,ctl_disconnected=0x80410b09,ctl_no_id=0x80410b06,ctl_busy=0x80410b10,ctl_limit=0x80410b12;
class Net : public std::enable_shared_from_this<Net> {
 psprecomp::Runtime&r_;std::shared_ptr<LocalAdhocBus> bus_;MacAddress mac_;std::shared_ptr<Participant> session_;bool adhoc_=false;std::size_t pool_=0,allocated_=0;std::map<std::uint32_t,std::shared_ptr<Endpoint>> sockets_;
 std::weak_ptr<Scheduler> scheduler_;bool ctl_=false,ctl_transition_=false;Group product_{};
 struct Handler {std::uint32_t entry,gp,arg;};std::map<std::uint32_t,Handler> handlers_;
 // Call registered guest handlers through the native continuation scheduler.
 // This deliberately delivers on the caller thread, not a PSP WLAN worker.
 Scheduler::NativeCallResult next_handler(const std::vector<std::uint32_t>& ids,std::size_t& index,std::uint32_t event){
  while(index<ids.size()){auto it=handlers_.find(ids[index++]);if(it!=handlers_.end()){
   auto&h=it->second;if(!r_.has_function(h.entry)){ctl_transition_=false;return ctl_invalid;}
   return Scheduler::NativeCall{h.entry,h.gp,{event,0,h.arg}};
  }}ctl_transition_=false;return std::uint32_t(0);
 }
 std::uint32_t transition(std::optional<Group> group,std::uint32_t event){
  if(ctl_transition_)return ctl_busy;
  if(!handlers_.empty()){
   auto sched=scheduler_.lock();if(!sched||!sched->current())return unsupported;
   auto ids=std::make_shared<std::vector<std::uint32_t>>();for(auto&[id,h]:handlers_){if(!r_.has_function(h.entry))return ctl_invalid;ids->push_back(id);}
   auto index=std::make_shared<std::size_t>(0);auto first=next_handler(*ids,*index,event);auto call=std::get_if<Scheduler::NativeCall>(&first);if(!call)return ctl_invalid;
   auto weak=weak_from_this();if(!sched->call_native(*call,[weak,ids,index,event](std::uint32_t)->Scheduler::NativeCallResult{
    auto self=weak.lock();return self?self->next_handler(*ids,*index,event):std::uint32_t(ctl_uninit);
   },[weak]{if(auto self=weak.lock())self->ctl_transition_=false;}))return ctl_busy;
   ctl_transition_=true;
  }
  bus_->purge(mac_);session_->group=std::move(group);return 0;
 }
 ResolverRecords records_;bool resolver_=false;struct Resolver{std::uint32_t work,size;};std::map<std::uint32_t,Resolver> resolvers_;
 auto& mem(){return r_.memory();}
public:
 Net(psprecomp::Runtime&r,std::shared_ptr<LocalAdhocBus>b,MacAddress m,ResolverRecords records,std::shared_ptr<Scheduler> scheduler):r_(r),bus_(std::move(b)),mac_(m),scheduler_(std::move(scheduler)){
  for(auto&[name,address]:records){auto key=hostname(name);if(!key||!records_.emplace(*key,address).second)throw std::invalid_argument("Invalid or duplicate resolver hostname");}
 }
 ~Net(){if(session_&&bus_)bus_->purge(mac_);}
 std::uint32_t ctl_init(std::uint32_t stack,std::uint32_t priority,std::uint32_t product){
  if(ctl_)return ctl_already;
  if(!session_||!adhoc_)return ctl_uninit;
  if(stack<512||stack>max_pool||priority<8||priority>119||!ptr(mem(),product,13,4))return ctl_invalid;
  auto type=mem().load32(product);if(type>2)return ctl_invalid;std::string name;
  for(unsigned i=0;i<9;++i){auto c=mem().load8(product+4+i);if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9')))return ctl_invalid;name+=static_cast<char>(c);}
  product_={type,std::move(name),{}};bus_->purge(mac_);session_->controlled=true;session_->group.reset();ctl_=true;return 0;
 }
 std::uint32_t ctl_term(){if(!ctl_)return ctl_uninit;if(ctl_transition_)return ctl_busy;
  bus_->purge(mac_);session_->group.reset();handlers_.clear();ctl_=false;return 0;}
 std::uint32_t ctl_connect(std::uint32_t address){if(!ctl_)return ctl_uninit;if(ctl_transition_)return ctl_busy;if(session_->group)return ctl_connected;
  std::string name;bool ended=false;for(unsigned i=0;i<=8;++i){if(std::uint64_t(address)+i>0xffffffffull||!ptr(mem(),address+i,1))return ctl_invalid;auto c=mem().load8(address+i);if(!c){ended=true;break;}if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')))return ctl_invalid;name+=static_cast<char>(c);}
  if(!ended||name.empty())return ctl_invalid;
  auto group=product_;group.name=std::move(name);return transition(std::move(group),1);
 }
 std::uint32_t ctl_disconnect(){if(!ctl_)return ctl_uninit;if(ctl_transition_)return ctl_busy;if(!session_->group)return ctl_disconnected;return transition({},2);}
 std::uint32_t ctl_add(std::uint32_t entry,std::uint32_t common,std::uint32_t gp){if(!ctl_)return ctl_uninit;if(scheduler_.expired())return unsupported;if(!entry||!r_.has_function(entry))return ctl_invalid;
  if(handlers_.size()>=32)return ctl_limit;
  auto id=r_.uid_source()->allocate();if(!id)return ctl_limit;handlers_.emplace(id,Handler{entry,gp,common});return id;}
 std::uint32_t ctl_del(std::uint32_t id){if(!ctl_)return ctl_uninit;return handlers_.erase(id)?0:ctl_no_id;}
 std::uint32_t resolver_init(){if(resolver_)return resolver_not_init;resolver_=true;return 0;}
 std::uint32_t resolver_term(){if(!resolver_)return resolver_not_init;resolvers_.clear();resolver_=false;return 0;}
 std::uint32_t resolver_create(std::uint32_t out,std::uint32_t work,std::uint32_t size){
  if(!resolver_)return resolver_not_init;
  if(!size||size>max_pool)return resolver_length;
  if(!ptr(mem(),out,4,4)||!ptr(mem(),work,size)||overlaps(out,4,work,size))return resolver_ptr;
  for(auto&[id,v]:resolvers_)if(overlaps(work,size,v.work,v.size)||overlaps(out,4,v.work,v.size))return resolver_ptr;
  if(resolvers_.size()>=16)return resolver_limit;
  auto id=r_.uid_source()->allocate();if(!id)return resolver_limit;
  resolvers_.emplace(id,Resolver{work,size});mem().store32(out,id);return 0;
 }
 std::uint32_t resolver_delete(std::uint32_t id){if(!resolver_)return resolver_not_init;return resolvers_.erase(id)?0:resolver_bad_id;}
 std::uint32_t resolve(std::uint32_t id,std::uint32_t name,std::uint32_t out,std::uint32_t timeout,std::uint32_t retry){
  if(!resolver_)return resolver_not_init;
  if(!resolvers_.contains(id))return resolver_bad_id;
  if(timeout>0x7fffffff||retry>0x7fffffff)return invalid;
  if(!ptr(mem(),out,4)||!name)return resolver_ptr;
  std::string raw;bool terminated=false;for(unsigned i=0;i<=254;++i){if(std::uint64_t(name)+i>0xffffffffull||!ptr(mem(),name+i,1))return resolver_ptr;
   auto ch=mem().load8(name+i);if(!ch){terminated=true;break;}raw+=static_cast<char>(ch);}
  if(!terminated)return resolver_host;
  auto key=hostname(raw);if(!key)return resolver_host;
  auto value=numeric_ipv4(raw);if(!value){auto it=records_.find(*key);if(it==records_.end())return records_.empty()?resolver_no_dns:0x80410411;value=it->second;}
  mem().copy_in(out,*value);return 0;
 }
 std::uint32_t init(std::uint32_t pool,std::uint32_t callpri,std::uint32_t callstack,std::uint32_t netpri,std::uint32_t netstack){if(session_)return already;if(!bus_||!unicast(mac_))return unsupported;if(pool<1024||pool>max_pool||callpri<8||callpri>119||netpri<8||netpri>119||callstack<512||netstack<512)return invalid;bus_->clean();if(bus_->participants.contains(mac_))return invalid_addr;session_=std::make_shared<Participant>();bus_->participants[mac_]=session_;pool_=pool;return 0;}
 std::uint32_t term(){if(!session_)return not_init;if(adhoc_)return 0x80410714;bus_->purge(mac_);session_.reset();pool_=0;bus_->clean();return 0;}
 std::uint32_t local(std::uint32_t out){if(!session_)return not_init;if(!ptr(mem(),out,6))return invalid_addr;mem().copy_in(out,mac_);return 0;}
 // Virtual device identity is independent of network initialization. It
 // never exposes host NIC identity, and a missing bus leaves the radio off.
 std::uint32_t wlan_address(std::uint32_t out){if(!ptr(mem(),out,6))return 0x800200d3u;if(!unicast(mac_))return unsupported;mem().copy_in(out,mac_);return 0;}
 std::uint32_t wlan_switch()const{return bus_&&unicast(mac_)?1u:0u;}
 void parse_mac(std::uint32_t text,std::uint32_t out){
  if(!ptr(mem(),text,18)||!ptr(mem(),out,6))return;
  std::array<std::uint8_t,18> input{};mem().copy_out(text,input);if(input.back())return;
  auto hex=[](unsigned c)->int{if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;};
  MacAddress value{};for(unsigned i=0;i<6;++i){auto a=hex(input[i*3]),b=hex(input[i*3+1]);if(a<0||b<0||(i<5&&input[i*3+2]!=':'))return;value[i]=static_cast<std::uint8_t>(a*16+b);}mem().copy_in(out,value);
 }
 std::uint32_t format(std::uint32_t a,std::uint32_t b){auto mac=read_mac(mem(),a);if(!mac||!ptr(mem(),b,18))return invalid_addr;constexpr char h[]="0123456789abcdef";std::array<std::uint8_t,18> result{};for(unsigned i=0;i<6;++i){result[i*3]=h[(*mac)[i]>>4];result[i*3+1]=h[(*mac)[i]&15];if(i<5)result[i*3+2]=':';}mem().copy_in(b,result);return 0;}
 std::uint32_t adhoc_init(){if(!session_)return not_init;if(adhoc_)return already;adhoc_=true;return 0;}
 std::uint32_t adhoc_term(){if(!adhoc_)return not_init;if(ctl_)return ctl_busy;bus_->purge(mac_);sockets_.clear();allocated_=0;adhoc_=false;bus_->clean();return 0;}
 std::uint32_t create(std::uint32_t addr,std::uint32_t port,std::uint32_t cap,std::uint32_t flag){if(!adhoc_)return not_init;auto m=read_mac(mem(),addr);if(!m||*m!=mac_)return invalid_addr;if(port>65535)return invalid_port;if(!cap||cap>max_pool)return invalid_buf;if(flag)return unsupported;if(cap>pool_-allocated_||sockets_.size()>=64)return no_space;bus_->clean();if(!port){for(port=49152;port<=65535&&bus_->endpoints.contains({mac_,static_cast<std::uint16_t>(port)});++port){}if(port>65535)return invalid_port;}auto key=Key{mac_,static_cast<std::uint16_t>(port)};if(bus_->endpoints.contains(key))return port_in_use;auto e=std::make_shared<Endpoint>(Endpoint{mac_,static_cast<std::uint16_t>(port),cap,0,{}});std::uint32_t id=1;while(sockets_.contains(id))++id;sockets_[id]=e;bus_->endpoints[key]=e;allocated_+=cap;return id;}
 std::uint32_t erase(std::uint32_t id,std::uint32_t flag){if(!adhoc_)return not_init;if(flag)return unsupported;auto it=sockets_.find(id);if(it==sockets_.end())return invalid_id;allocated_-=it->second->limit;sockets_.erase(it);bus_->clean();return 0;}
 std::uint32_t send(std::uint32_t id,std::uint32_t dst,std::uint32_t port,std::uint32_t data,std::uint32_t len,std::uint32_t timeout,std::uint32_t nonblock){(void)timeout;if(!adhoc_)return not_init;if(session_->controlled&&!session_->group)return not_connected;auto it=sockets_.find(id);if(it==sockets_.end())return invalid_id;auto m=read_mac(mem(),dst);if(!m||(!unicast(*m)&&*m!=broadcast))return invalid_addr;if(!port||port>65535)return invalid_port;if(!len||len>max_packet)return invalid_len;if(!ptr(mem(),data,len))return invalid_addr;if(nonblock>1)return invalid;bus_->clean();std::vector<std::shared_ptr<Endpoint>> dest;for(auto&[k,w]:bus_->endpoints)if(k.second==port&&(k.first==*m||(*m==broadcast&&k.first!=mac_))&&bus_->route(mac_,k.first))if(auto e=w.lock())dest.push_back(std::move(e));if(dest.empty())return not_connected;for(auto&e:dest)if(e->limit-e->queued<len||e->queue.size()>=max_queue)return nonblock?would_block:unsupported;Packet p{mac_,it->second->port,std::vector<std::uint8_t>(len)};mem().copy_out(data,p.bytes);for(auto&e:dest){e->queue.push_back(p);e->queued+=len;}return 0;}
 std::uint32_t recv(std::uint32_t id,std::uint32_t mac,std::uint32_t port,std::uint32_t data,std::uint32_t lenptr,std::uint32_t timeout,std::uint32_t nonblock){(void)timeout;if(!adhoc_)return not_init;auto it=sockets_.find(id);if(it==sockets_.end())return invalid_id;if(!ptr(mem(),mac,6)||!ptr(mem(),port,2,2)||!ptr(mem(),lenptr,4,4))return invalid_addr;auto cap=mem().load32(lenptr);if(!cap||cap>max_packet)return invalid_len;if(!ptr(mem(),data,cap)||overlaps(mac,6,port,2)||overlaps(mac,6,lenptr,4)||overlaps(port,2,lenptr,4)||overlaps(data,cap,mac,6)||overlaps(data,cap,port,2)||overlaps(data,cap,lenptr,4))return invalid_addr;if(nonblock>1)return invalid;auto&e=*it->second;if(e.queue.empty())return nonblock?would_block:unsupported;auto&p=e.queue.front();if(p.bytes.size()>cap){mem().store32(lenptr,static_cast<std::uint32_t>(p.bytes.size()));return no_space;}mem().copy_in(mac,p.source);mem().store16(port,p.port);mem().copy_in(data,p.bytes);mem().store32(lenptr,static_cast<std::uint32_t>(p.bytes.size()));e.queued-=p.bytes.size();e.queue.pop_front();return 0;}
 std::uint32_t stats(std::uint32_t lenptr,std::uint32_t out){if(!adhoc_)return not_init;if(!ptr(mem(),lenptr,4,4))return invalid_addr;auto need=static_cast<std::uint32_t>(20*sockets_.size());if(!out){mem().store32(lenptr,need);return 0;}auto cap=mem().load32(lenptr);if(cap<need){mem().store32(lenptr,need);return no_space;}if(need&&(!ptr(mem(),out,need,4)||overlaps(lenptr,4,out,need)))return invalid_addr;unsigned i=0;for(auto&[id,e]:sockets_){auto a=out+20*i++;mem().store32(a,i<sockets_.size()?a+20:0);mem().store32(a+4,id);mem().copy_in(a+8,e->mac);mem().store16(a+14,e->port);mem().store32(a+16,static_cast<std::uint32_t>(e->queued));}mem().store32(lenptr,need);return 0;}
};
}
void install_network(psprecomp::Runtime&r,std::shared_ptr<LocalAdhocBus> bus,MacAddress mac,ResolverRecords records,std::shared_ptr<Scheduler> scheduler){auto s=std::make_shared<Net>(r,std::move(bus),mac,std::move(records),std::move(scheduler));auto add=[&](const char*lib,auto nid,auto f){r.register_hle(lib,nid,[s,f](auto&r,auto&c){c.set_gpr(2,f(*s,r,c));});};
 add("sceWlanDrv",0x0c622081u,[](auto&s,auto&,auto&c){return s.wlan_address(c.gpr[4]);});
 add("sceWlanDrv",0xd7763699u,[](auto&s,auto&,auto&){return s.wlan_switch();});
 r.register_hle("sceNet",0xd27961c9u,[s](auto&,auto&c){s->parse_mac(c.gpr[4],c.gpr[5]);});
 add("sceNetAdhocctl",0xe26f226eu,[](auto&s,auto&,auto&c){return s.ctl_init(c.gpr[4],c.gpr[5],c.gpr[6]);});
 add("sceNetAdhocctl",0x9d689e13u,[](auto&s,auto&,auto&){return s.ctl_term();});
 add("sceNetAdhocctl",0x0ad043edu,[](auto&s,auto&,auto&c){return s.ctl_connect(c.gpr[4]);});
 add("sceNetAdhocctl",0x34401d65u,[](auto&s,auto&,auto&){return s.ctl_disconnect();});
 add("sceNetAdhocctl",0x20b317a0u,[](auto&s,auto&,auto&c){return s.ctl_add(c.gpr[4],c.gpr[5],c.gpr[28]);});
 add("sceNetAdhocctl",0x6402490bu,[](auto&s,auto&,auto&c){return s.ctl_del(c.gpr[4]);});
 add("sceNetResolver",0xf3370e61u,[](auto&s,auto&,auto&){return s.resolver_init();});
 add("sceNetResolver",0x6138194au,[](auto&s,auto&,auto&){return s.resolver_term();});
 add("sceNetResolver",0x244172afu,[](auto&s,auto&,auto&c){return s.resolver_create(c.gpr[4],c.gpr[5],c.gpr[6]);});
 add("sceNetResolver",0x94523e09u,[](auto&s,auto&,auto&c){return s.resolver_delete(c.gpr[4]);});
 add("sceNetResolver",0x224c5f44u,[](auto&s,auto&r,auto&c){auto retry=arg(r,c,0);return retry?s.resolve(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*retry):resolver_ptr;});
 add("sceNet",0x39af39a6u,[](auto&s,auto&r,auto&c){auto stack=arg(r,c,0);return stack?s.init(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*stack):invalid;});
 add("sceNet",0x281928a9u,[](auto&s,auto&,auto&){return s.term();});add("sceNet",0x89360950u,[](auto&s,auto&,auto&c){return s.format(c.gpr[4],c.gpr[5]);});add("sceNet",0x0bf0a3aeu,[](auto&s,auto&,auto&c){return s.local(c.gpr[4]);});
 add("sceNetAdhoc",0xe1d621d7u,[](auto&s,auto&,auto&){return s.adhoc_init();});add("sceNetAdhoc",0xa62c6f57u,[](auto&s,auto&,auto&){return s.adhoc_term();});add("sceNetAdhoc",0x6f92741bu,[](auto&s,auto&,auto&c){return s.create(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7]);});add("sceNetAdhoc",0x7f27bb5eu,[](auto&s,auto&,auto&c){return s.erase(c.gpr[4],c.gpr[5]);});add("sceNetAdhoc",0xc7c1fc57u,[](auto&s,auto&,auto&c){return s.stats(c.gpr[4],c.gpr[5]);});
 add("sceNetAdhoc",0xabed3790u,[](auto&s,auto&r,auto&c){auto a=arg(r,c,0),b=arg(r,c,1),d=arg(r,c,2);return a&&b&&d?s.send(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*a,*b,*d):invalid;});
 add("sceNetAdhoc",0xdfe53e03u,[](auto&s,auto&r,auto&c){auto a=arg(r,c,0),b=arg(r,c,1),d=arg(r,c,2);return a&&b&&d?s.recv(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*a,*b,*d):invalid;});
}
}
