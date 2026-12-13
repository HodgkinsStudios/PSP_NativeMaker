#include "psp_nativemaker/inet.hpp"
#include <algorithm>
#include <charconv>
#include <deque>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace psp_nativemaker {
namespace {
// PSP ABI numbers only, checked against the supplied public interface tables.
constexpr std::uint32_t failure=0xffffffffu, unsupported=0x80000004u, already=0x80410201u;
constexpr unsigned bad_fd=9,again=11,fault=14,inval=22,not_supported=95,no_buf=105,af_not_supported=106,no_opt=109,
    shutdown_err=110,refused=111,in_use=112,unreachable=114,net_down=115,dest_required=121,msg_size=122,
    proto_not_supported=123,type_not_supported=124,not_available=125,not_connected=128,is_connected=127;
constexpr std::uint32_t nonblock_type=0x20000000, socket_level=0xffff, peek=2,dontwait=0x80;
constexpr std::size_t max_datagram=65507,max_packets=256,max_buffer=256*1024,max_fds=255;
constexpr IPv4Address any{},loopback{127,0,0,1};
struct Address { IPv4Address ip{};std::uint16_t port=0;bool operator==(const Address&)const=default; };
struct Datagram { Address source; std::vector<std::uint8_t> bytes; };
struct HostIdentity {};
struct Socket {
    IPv4Address host;
    std::optional<Address> local,peer;
    bool nonblocking=false,read_closed=false,write_closed=false;
    std::size_t recv_limit=41600,send_limit=16384,queued=0;
    std::deque<Datagram> packets;
    unsigned type=2; bool listening=false,connected=false; unsigned backlog=0;
    std::weak_ptr<Socket> partner;
    std::deque<std::shared_ptr<Socket>> pending;
    std::deque<std::uint8_t> stream;
};
bool assigned(const IPv4Address& ip){return ip[0]>0&&ip[0]<224&&ip[0]!=127;}
bool valid(const psprecomp::GuestMemory& m,std::uint32_t p,std::size_t n,unsigned align=1){return p&&!(p&(align-1))&&std::uint64_t(p)+n<=0x100000000ull&&m.contains(p,n);}
bool overlap(std::uint32_t a,std::size_t n,std::uint32_t b,std::size_t z){auto x=psprecomp::GuestMemory::canonical(a),y=psprecomp::GuestMemory::canonical(b);return n&&z&&x<std::uint64_t(y)+z&&y<std::uint64_t(x)+n;}
std::optional<std::uint32_t> stack_arg(psprecomp::Runtime& r,const psprecomp::AllegrexContext& c,unsigned i){return r.guest_arg(c,4+i);}
std::optional<IPv4Address> parse_ip(std::string_view name){
    IPv4Address out{};
    for(unsigned i=0;i<4;++i){auto dot=name.find('.');if((i==3)!=(dot==std::string_view::npos))return {};
        auto part=name.substr(0,dot);unsigned n=0;auto [end,err]=std::from_chars(part.data(),part.data()+part.size(),n);
        if(part.empty()||err!=std::errc{}||end!=part.data()+part.size()||n>255||(part.size()>1&&part.front()=='0'))return {};
        out[i]=static_cast<std::uint8_t>(n);if(i<3)name.remove_prefix(dot+1);
    }return out;
}
std::uint32_t ip_word(const IPv4Address& ip){return std::uint32_t(ip[0])|(std::uint32_t(ip[1])<<8)|(std::uint32_t(ip[2])<<16)|(std::uint32_t(ip[3])<<24);}
}
class LocalInetBus {
public:
    std::map<IPv4Address,std::weak_ptr<HostIdentity>> hosts;
    std::vector<std::weak_ptr<Socket>> bound;
    void clean(){std::erase_if(hosts,[](const auto& e){return e.second.expired();});std::erase_if(bound,[](const auto& e){return e.expired();});}
    bool conflicts(const Socket& s,const Address& a){clean();for(auto& w:bound)if(auto b=w.lock();b&&b.get()!=&s&&b->type==s.type&&b->host==s.host&&b->local&&b->local->port==a.port){if(a.ip==any||b->local->ip==any||a.ip==b->local->ip)return true;}return false;}
    std::shared_ptr<Socket> destination(const Socket& s,const Address& a){
        clean();auto host=a.ip==loopback?s.host:a.ip;
        for(auto& w:bound)if(auto b=w.lock();b&&b->type==s.type&&b->host==host&&b->local&&b->local->port==a.port&&(b->local->ip==any||b->local->ip==a.ip))return b;
        return {};
    }
};
std::shared_ptr<LocalInetBus> make_local_inet_bus(){return std::make_shared<LocalInetBus>();}
namespace {
class Inet {
    psprecomp::Runtime& r_;std::shared_ptr<LocalInetBus> bus_;IPv4Address ip_;
    std::shared_ptr<HostIdentity> identity_;std::map<unsigned,std::shared_ptr<Socket>> sockets_;unsigned errno_=0;
    auto& mem(){return r_.memory();}
    std::uint32_t fail(unsigned code){errno_=code;return failure;}
    std::shared_ptr<Socket> socket_at(unsigned fd){if(!identity_){fail(net_down);return {};}auto it=sockets_.find(fd);if(it==sockets_.end()){fail(bad_fd);return {};}return it->second;}
    std::optional<Address> address(std::uint32_t p,std::uint32_t len){
        if(len!=16){fail(inval);return {};}
        if(!valid(mem(),p,16)){fail(fault);return {};}
        if(mem().load8(p+1)!=2){fail(af_not_supported);return {};}
        if(auto n=mem().load8(p);n!=0&&n!=16){fail(inval);return {};}
        Address a; a.port=static_cast<std::uint16_t>((unsigned(mem().load8(p+2))<<8)|mem().load8(p+3));
        mem().copy_out(p+4,a.ip);return a;
    }
    bool check_output(std::uint32_t p,std::uint32_t lenptr,std::uint32_t data=0,std::size_t n=0){
        if(!valid(mem(),lenptr,4,4)||!valid(mem(),p,16)||overlap(p,16,lenptr,4)||overlap(p,16,data,n)||overlap(lenptr,4,data,n)){fail(fault);return false;}
        if(mem().load32(lenptr)<16){fail(inval);return false;}return true;
    }
    void write_address(std::uint32_t p,std::uint32_t lenptr,const Address& a){
        std::array<std::uint8_t,16> b{};b[0]=16;b[1]=2;b[2]=static_cast<std::uint8_t>(a.port>>8);b[3]=static_cast<std::uint8_t>(a.port);std::copy(a.ip.begin(),a.ip.end(),b.begin()+4);mem().copy_in(p,b);mem().store32(lenptr,16);
    }
    bool bind_to(const std::shared_ptr<Socket>& s,Address a){
        if(s->local){fail(inval);return false;}
        if(a.ip!=any&&a.ip!=ip_&&a.ip!=loopback){fail(not_available);return false;}
        if(!a.port){for(unsigned p=49152;p<=65535;++p){a.port=static_cast<std::uint16_t>(p);if(!bus_->conflicts(*s,a))break;a.port=0;}if(!a.port){fail(in_use);return false;}}
        else if(bus_->conflicts(*s,a)){fail(in_use);return false;}
        s->local=a;bus_->bound.emplace_back(s);return true;
    }
    bool auto_bind(const std::shared_ptr<Socket>& s){return s->local||bind_to(s,{});}
    bool routable(const Address& a){if(!a.port||(!assigned(a.ip)&&a.ip!=loopback)){fail(inval);return false;}return true;}
    bool would_block(const Socket& s,std::uint32_t flags){fail((s.nonblocking||(flags&dontwait))?again:not_supported);return false;}
public:
    Inet(psprecomp::Runtime& r,std::shared_ptr<LocalInetBus> bus,IPv4Address ip):r_(r),bus_(std::move(bus)),ip_(ip){}
    std::uint32_t init(){if(identity_)return already;if(!bus_||!assigned(ip_))return unsupported;bus_->clean();if(bus_->hosts.contains(ip_))return 0x80410203u;identity_=std::make_shared<HostIdentity>();bus_->hosts[ip_]=identity_;errno_=0;return 0;}
    std::uint32_t term(){if(!identity_)return fail(net_down);sockets_.clear();identity_.reset();bus_->clean();return 0;}
    std::uint32_t error()const{return errno_;}
    std::uint32_t bad_stack(){return fail(fault);}
    std::uint32_t inet_addr(std::uint32_t p){std::string s;for(unsigned i=0;i<=15;++i){if(std::uint64_t(p)+i>0xffffffffu||!valid(mem(),p+i,1))return fail(fault);auto b=mem().load8(p+i);if(!b){auto ip=parse_ip(s);return ip?ip_word(*ip):fail(inval);}s+=static_cast<char>(b);}return fail(inval);}
    std::uint32_t create(unsigned family,unsigned type,unsigned protocol){
        if(!identity_)return fail(net_down);
        if(family!=2)return fail(af_not_supported);
        auto kind=type&~nonblock_type;
        if(kind!=1&&kind!=2)return fail(type_not_supported);
        if(protocol!=0&&protocol!=(kind==1?6u:17u))return fail(proto_not_supported);
        if(sockets_.size()>=max_fds)return fail(no_buf);
        unsigned fd=1;while(sockets_.contains(fd))++fd;
        auto s=std::make_shared<Socket>();s->host=ip_;s->type=kind;s->nonblocking=(type&nonblock_type)!=0;sockets_.emplace(fd,std::move(s));return fd;
    }
    std::uint32_t close(unsigned fd){auto s=socket_at(fd);if(!s)return failure;sockets_.erase(fd);s.reset();bus_->clean();return 0;}
    std::uint32_t bind(unsigned fd,std::uint32_t p,std::uint32_t len){auto s=socket_at(fd);if(!s)return failure;auto a=address(p,len);if(!a)return failure;return bind_to(s,*a)?0:failure;}
    std::uint32_t connect(unsigned fd,std::uint32_t p,std::uint32_t len){auto s=socket_at(fd);if(!s)return failure;auto a=address(p,len);if(!a||!routable(*a))return failure;if(!auto_bind(s))return failure;
        if(s->type==1){
            if(s->connected||s->listening)return fail(is_connected);
            if(s->local->ip==loopback&&a->ip!=loopback)return fail(unreachable);
            auto listener=bus_->destination(*s,*a);
            if(!listener||!listener->listening)return fail(refused);
            if(listener->pending.size()>=listener->backlog){would_block(*s,0);return failure;}
            auto server=std::make_shared<Socket>();server->type=1;server->host=listener->host;
            server->local=*a;server->peer=*s->local;if(server->peer->ip==any)server->peer->ip=a->ip==loopback?loopback:ip_;
            server->nonblocking=listener->nonblocking;server->recv_limit=listener->recv_limit;server->send_limit=listener->send_limit;
            server->connected=true;server->partner=s;s->connected=true;s->partner=server;s->peer=*a;
            listener->pending.push_back(server);bus_->bound.emplace_back(server);return 0;
        }
        // Connecting a datagram socket restricts which sources are accepted.
        s->peer=*a;std::erase_if(s->packets,[&](const Datagram& d){if(d.source==*a)return false;s->queued-=d.bytes.size();return true;});return 0;
    }
    std::uint32_t listen(unsigned fd,unsigned backlog){auto s=socket_at(fd);if(!s)return failure;if(s->type!=1||s->connected)return fail(not_supported);if(backlog>0x7fffffffu)return fail(inval);if(!auto_bind(s))return failure;s->backlog=std::clamp(backlog,1u,128u);s->listening=true;return 0;}
    std::uint32_t accept(unsigned fd,std::uint32_t p,std::uint32_t lenptr){auto s=socket_at(fd);if(!s)return failure;if(!s->listening)return fail(inval);if((p||lenptr)&&!check_output(p,lenptr))return failure;if(s->pending.empty()){would_block(*s,0);return failure;}if(sockets_.size()>=max_fds)return fail(no_buf);unsigned next=1;while(sockets_.contains(next))++next;auto child=s->pending.front();if(p)write_address(p,lenptr,*child->peer);sockets_.emplace(next,child);s->pending.pop_front();return next;}
    std::uint32_t sockname(unsigned fd,std::uint32_t p,std::uint32_t lenptr){auto s=socket_at(fd);if(!s||!check_output(p,lenptr))return failure;write_address(p,lenptr,s->local.value_or(Address{}));return 0;}
    std::uint32_t shutdown(unsigned fd,unsigned how){auto s=socket_at(fd);if(!s)return failure;if(how>2)return fail(inval);if(!s->peer)return fail(not_connected);if(how==0||how==2){s->read_closed=true;s->packets.clear();s->stream.clear();s->queued=0;}if(how==1||how==2)s->write_closed=true;return 0;}
    std::uint32_t send(unsigned fd,std::uint32_t data,std::uint32_t n,std::uint32_t flags,std::optional<Address> dest={}){
        auto s=socket_at(fd);if(!s)return failure;if(flags&~dontwait)return fail(not_supported);if(s->write_closed)return fail(shutdown_err);
        if(s->type==1){
            if(dest)return fail(is_connected);if(!s->connected)return fail(not_connected);
            if(n&&!valid(mem(),data,n))return fail(fault);if(!n)return 0;
            auto d=s->partner.lock();if(!d||d->read_closed)return fail(shutdown_err);
            auto count=std::min({std::size_t(n),s->send_limit,d->recv_limit-d->queued});
            if(!count){would_block(*s,flags);return failure;}
            std::vector<std::uint8_t> bytes(count);mem().copy_out(data,bytes);d->stream.insert(d->stream.end(),bytes.begin(),bytes.end());d->queued+=count;return static_cast<std::uint32_t>(count);
        }
        if(n>max_datagram||n>s->send_limit)return fail(msg_size);
        if(n&&!valid(mem(),data,n))return fail(fault);
        if(!dest)dest=s->peer;
        if(!dest)return fail(dest_required);
        if(!routable(*dest)||!auto_bind(s))return failure;
        if(s->local->ip==loopback&&dest->ip!=loopback)return fail(unreachable);
        auto d=bus_->destination(*s,*dest);if(!d)return fail(bus_->hosts.contains(dest->ip)||dest->ip==loopback?refused:unreachable);
        auto source=*s->local;if(source.ip==any)source.ip=dest->ip==loopback?loopback:ip_;
        if(d->read_closed||(d->peer&&*d->peer!=source))return fail(refused);
        if(n>d->recv_limit||n>d->recv_limit-d->queued||d->packets.size()>=max_packets){would_block(*s,flags);return failure;}
        Datagram p{source,std::vector<std::uint8_t>(n)};if(n)mem().copy_out(data,p.bytes);d->packets.push_back(std::move(p));d->queued+=n;return n;
    }
    std::uint32_t sendto(unsigned fd,std::uint32_t data,std::uint32_t n,std::uint32_t flags,std::uint32_t p,std::uint32_t len){if(!p&&!len)return send(fd,data,n,flags);auto a=address(p,len);if(!a)return failure;return send(fd,data,n,flags,*a);}
    std::uint32_t receive(unsigned fd,std::uint32_t data,std::uint32_t n,std::uint32_t flags,std::uint32_t p=0,std::uint32_t lenptr=0){
        auto s=socket_at(fd);if(!s)return failure;if(flags&~(peek|dontwait))return fail(not_supported);if(n>max_buffer)return fail(msg_size);if(n&&!valid(mem(),data,n))return fail(fault);
        if((p||lenptr)&&!check_output(p,lenptr,data,n))return failure;
        if(s->read_closed)return 0;
        if(s->type==1){
            if(!s->connected)return fail(not_connected);if(!n)return 0;
            auto d=s->partner.lock();if(s->stream.empty()){if(!d||d->write_closed)return 0;would_block(*s,flags);return failure;}
            auto count=std::min<std::size_t>(n,s->stream.size());std::vector<std::uint8_t> bytes(s->stream.begin(),s->stream.begin()+count);mem().copy_in(data,bytes);if(p)write_address(p,lenptr,*s->peer);
            if(!(flags&peek)){s->stream.erase(s->stream.begin(),s->stream.begin()+count);s->queued-=count;}return static_cast<std::uint32_t>(count);
        }
        if(s->packets.empty()){would_block(*s,flags);return failure;}
        const auto& packet=s->packets.front();auto count=std::min<std::size_t>(n,packet.bytes.size());if(count)mem().copy_in(data,std::span<const std::uint8_t>(packet.bytes.data(),count));if(p)write_address(p,lenptr,packet.source);
        if(!(flags&peek)){s->queued-=packet.bytes.size();s->packets.pop_front();}return static_cast<std::uint32_t>(count);
    }
    bool readable(const Socket& s){if(s.listening)return !s.pending.empty();if(s.read_closed)return true;if(s.type==2)return !s.packets.empty();auto p=s.partner.lock();return s.connected&&(!s.stream.empty()||!p||p->write_closed);}
    bool writable(const Socket& s){if(s.write_closed||s.listening)return false;if(s.type==2)return true;auto p=s.partner.lock();return s.connected&&p&&!p->read_closed&&p->queued<p->recv_limit;}
    bool hungup(const Socket& s){return s.type==1&&s.connected&&s.partner.expired();}
    std::uint32_t poll(std::uint32_t ptr,unsigned count,std::int32_t timeout){
        if(!identity_)return fail(net_down);if(count>256||timeout< -1)return fail(inval);if(count&&!valid(mem(),ptr,count*8,4))return fail(fault);
        std::vector<std::uint16_t> results(count);unsigned ready=0;
        for(unsigned i=0;i<count;++i){auto at=ptr+i*8;auto fd=static_cast<std::int32_t>(mem().load32(at));auto events=mem().load16(at+4);if(events&~0x17du)return fail(not_supported);if(fd<0)continue;auto it=sockets_.find(fd);if(it==sockets_.end()){results[i]=0x20;}else{auto& sock=*it->second;if(readable(sock))results[i]|=events&0x41;if(writable(sock))results[i]|=events&0x104;if(hungup(sock))results[i]|=0x10;}if(results[i])++ready;}
        if(!ready&&timeout)return fail(not_supported);for(unsigned i=0;i<count;++i)mem().store16(ptr+i*8+6,results[i]);return ready;
    }
    std::uint32_t select(unsigned n,std::uint32_t rd,std::uint32_t wr,std::uint32_t ex,std::uint32_t tv){
        if(!identity_)return fail(net_down);if(n>256)return fail(inval);std::array<std::uint32_t,3> ptr{rd,wr,ex};
        for(unsigned i=0;i<3;++i)if(ptr[i]){if(!valid(mem(),ptr[i],32,4)||overlap(ptr[i],32,tv,tv?8:0))return fail(fault);for(unsigned j=0;j<i;++j)if(ptr[j]&&overlap(ptr[i],32,ptr[j],32))return fail(fault);}
        bool immediate=false;if(tv){if(!valid(mem(),tv,8,4))return fail(fault);auto sec=mem().load32(tv),usec=mem().load32(tv+4);if(sec>0x7fffffffu||usec>=1000000)return fail(inval);immediate=!sec&&!usec;}
        std::array<std::array<std::uint32_t,8>,3> result{};unsigned ready=0;
        for(unsigned fd=0;fd<n;++fd)for(unsigned i=0;i<3;++i)if(ptr[i]&&(mem().load32(ptr[i]+4*(fd/32))&(1u<<(fd%32)))){auto it=sockets_.find(fd);if(it==sockets_.end())return fail(bad_fd);auto& sock=*it->second;bool yes=i==0?readable(sock):i==1?writable(sock):false;if(yes){result[i][fd/32]|=1u<<(fd%32);++ready;}}
        if(!ready&&!immediate)return fail(not_supported);for(unsigned i=0;i<3;++i)if(ptr[i])for(unsigned j=0;j<8;++j)mem().store32(ptr[i]+4*j,result[i][j]);return ready;
    }
    std::uint32_t setopt(unsigned fd,unsigned level,unsigned name,std::uint32_t p,std::uint32_t len){auto s=socket_at(fd);if(!s)return failure;if(level!=socket_level)return fail(no_opt);if(len!=4)return fail(inval);if(!valid(mem(),p,4,4))return fail(fault);auto value=mem().load32(p);
        switch(name){case 0x1001:case 0x1002:if(value==0||value>max_buffer||(name==0x1002&&value<s->queued))return fail(inval);if(name==0x1001)s->send_limit=value;else s->recv_limit=value;break;case 0x1009:s->nonblocking=value!=0;break;case 0x100a:s->nonblocking=false;break;default:return fail(no_opt);}return 0;
    }
    std::uint32_t getopt(unsigned fd,unsigned level,unsigned name,std::uint32_t p,std::uint32_t lenptr){auto s=socket_at(fd);if(!s)return failure;if(level!=socket_level)return fail(no_opt);if(!valid(mem(),p,4,4)||!valid(mem(),lenptr,4,4)||overlap(p,4,lenptr,4))return fail(fault);if(mem().load32(lenptr)<4)return fail(inval);std::uint32_t value=0;
        switch(name){case 0x1001:value=static_cast<std::uint32_t>(s->send_limit);break;case 0x1002:value=static_cast<std::uint32_t>(s->recv_limit);break;case 0x1008:value=s->type;break;case 0x1009:value=s->nonblocking?0x80:0;break;case 0x100a:value=s->nonblocking?0:1;break;default:return fail(no_opt);}mem().store32(p,value);mem().store32(lenptr,4);return 0;
    }
};
}
void install_inet(psprecomp::Runtime& r,std::shared_ptr<LocalInetBus> bus,IPv4Address address){
    auto s=std::make_shared<Inet>(r,std::move(bus),address);auto add=[&](auto nid,auto f){r.register_hle("sceNetInet",nid,[s,f](auto&r,auto&c){c.set_gpr(2,f(*s,r,c));});};
    add(0x17943399u,[](auto&s,auto&,auto&){return s.init();});add(0xa9ed66b9u,[](auto&s,auto&,auto&){return s.term();});
    add(0x8b7b220fu,[](auto&s,auto&,auto&c){return s.create(c.gpr[4],c.gpr[5],c.gpr[6]);});add(0x8d7284eau,[](auto&s,auto&,auto&c){return s.close(c.gpr[4]);});
    add(0x1a33f9aeu,[](auto&s,auto&,auto&c){return s.bind(c.gpr[4],c.gpr[5],c.gpr[6]);});add(0x410b34aau,[](auto&s,auto&,auto&c){return s.connect(c.gpr[4],c.gpr[5],c.gpr[6]);});
    add(0x162e6fd5u,[](auto&s,auto&,auto&c){return s.sockname(c.gpr[4],c.gpr[5],c.gpr[6]);});add(0x4cfe4e56u,[](auto&s,auto&,auto&c){return s.shutdown(c.gpr[4],c.gpr[5]);});
    add(0x7aa671bcu,[](auto&s,auto&,auto&c){return s.send(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7]);});add(0xcda85c99u,[](auto&s,auto&,auto&c){return s.receive(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7]);});
    add(0x05038fc7u,[](auto&s,auto&r,auto&c){auto p=stack_arg(r,c,0),len=stack_arg(r,c,1);return p&&len?s.sendto(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*p,*len):s.bad_stack();});
    add(0xc91142e4u,[](auto&s,auto&r,auto&c){auto p=stack_arg(r,c,0),len=stack_arg(r,c,1);return p&&len?s.receive(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*p,*len):s.bad_stack();});
    add(0x2fe71fe7u,[](auto&s,auto&r,auto&c){auto len=stack_arg(r,c,0);return len?s.setopt(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*len):s.bad_stack();});
    add(0x4a114c7cu,[](auto&s,auto&r,auto&c){auto len=stack_arg(r,c,0);return len?s.getopt(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*len):s.bad_stack();});
    add(0xd10a1a7au,[](auto&s,auto&,auto&c){return s.listen(c.gpr[4],c.gpr[5]);});add(0xdb094e1bu,[](auto&s,auto&,auto&c){return s.accept(c.gpr[4],c.gpr[5],c.gpr[6]);});
    add(0xfaabb1ddu,[](auto&s,auto&,auto&c){return s.poll(c.gpr[4],c.gpr[5],static_cast<std::int32_t>(c.gpr[6]));});add(0x5be8d595u,[](auto&s,auto&r,auto&c){auto tv=stack_arg(r,c,0);return tv?s.select(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*tv):s.bad_stack();});
    add(0xfbabe411u,[](auto&s,auto&,auto&){return s.error();});add(0xb75d5b0au,[](auto&s,auto&,auto&c){return s.inet_addr(c.gpr[4]);});
}
}
