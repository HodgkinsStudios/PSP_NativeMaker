#include "psp_nativemaker/inet.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_inet_udp_fixture {void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,base=0x08808000,addr=base,src=base+32,len=base+64,data=base+96,opt=base+256,sp=0x08a20000;
constexpr IPv4Address a{192,0,2,1},b{192,0,2,2},c{192,0,2,3},loop{127,0,0,1},any{};
constexpr unsigned init=0x17943399,term=0xa9ed66b9,socket=0x8b7b220f,nid_close=0x8d7284ea,bind=0x1a33f9ae,connect=0x410b34aa,sockname=0x162e6fd5,shutdown=0x4cfe4e56,send=0x7aa671bc,recv=0xcda85c99,sendto=0x05038fc7,recvfrom=0xc91142e4,setopt=0x2fe71fe7,nid_getopt=0x4a114c7c,geterrno=0xfbabe411,inet_addr=0xb75d5b0a,fail=0xffffffffu;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct F {
 Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
 F(std::shared_ptr<LocalInetBus> bus,IPv4Address ip){install_inet(r,std::move(bus),ip);}
 unsigned call(unsigned nid,std::initializer_list<unsigned> args={}){AllegrexContext q{};q.gpr[29]=sp;unsigned n=0;for(auto v:args){if(n<4)q.gpr[4+n]=v;else r.memory().store32(sp+4*n,v);++n;}r.invoke_import("sceNetInet",nid,q);return q.gpr[2];}
 void sockaddr(unsigned at,IPv4Address ip,unsigned port){std::array<std::uint8_t,16> buf{};buf[0]=16;buf[1]=2;buf[2]=port>>8;buf[3]=port;std::copy(ip.begin(),ip.end(),buf.begin()+4);r.memory().copy_in(at,buf);}
 unsigned create(){return call(socket,{2,0x20000002,17});}
 unsigned bind_to(unsigned fd,IPv4Address ip,unsigned port){sockaddr(addr,ip,port);return call(bind,{fd,addr,16});}
 unsigned to(unsigned fd,IPv4Address ip,unsigned port,unsigned n=4){sockaddr(addr,ip,port);r.memory().store32(data,0x12345678);return call(sendto,{fd,data,n,0,addr,16});}
 unsigned from(unsigned fd,unsigned n=4,unsigned flags=0){r.memory().store32(len,16);return call(recvfrom,{fd,data,n,flags,src,len});}
 unsigned error(){return call(geterrno);}
 bool source(IPv4Address ip,unsigned port){std::array<std::uint8_t,4> found{};r.memory().copy_out(src+4,found);return found==ip&&r.memory().load8(src+2)==(port>>8)&&r.memory().load8(src+3)==(port&255)&&r.memory().load32(len)==16;}
 void text(std::string_view t){for(unsigned i=0;i<t.size();++i)r.memory().store8(data+i,t[i]);r.memory().store8(data+t.size(),0);}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 auto bus=make_local_inet_bus();F x(bus,a),y(bus,b),z(bus,c),disabled({},a),duplicate(bus,a),other(make_local_inet_bus(),b);
 check(disabled.call(init)==0x80000004,"explicit bus required");check(x.call(socket,{2,2,17})==fail&&x.error()==115,"init required");check(x.call(init)==0&&y.call(init)==0&&z.call(init)==0&&other.call(init)==0,"init local hosts");check(duplicate.call(init)==0x80410203,"duplicate assigned IP");
 check(x.call(socket,{2,3,6})==fail&&x.error()==124,"raw sockets unsupported");auto xf=x.create(),yf=y.create(),zf=z.create();check(xf==1&&yf==1&&zf==1,"instance descriptors");
 check(x.bind_to(xf,a,5000)==0&&y.bind_to(yf,any,6000)==0&&z.bind_to(zf,loop,6000)==0,"bind");auto duplicate_port=y.create();check(y.bind_to(duplicate_port,b,6000)==fail&&y.error()==112,"wildcard collision");check(y.bind_to(duplicate_port,a,6001)==fail&&y.error()==125,"cannot bind another host");
 auto img=Elf32Image::from_file(argv[1]);ModuleLoader loader(x.r);loader.load("inet_udp",img,sha256_file(argv[1]),root);module_inet_udp_fixture::register_generated_functions(x.r);check(loader.link_imports().installed,"native import linked");
 x.sockaddr(addr,b,6000);x.r.memory().store32(data,0x11223344);x.r.memory().store32(sp+16,addr);x.r.memory().store32(sp+20,16);AllegrexContext q{};q.pc=root;q.gpr[4]=xf;q.gpr[5]=data;q.gpr[6]=4;q.gpr[29]=sp;q.gpr[31]=0xfffffff0;auto tid=x.s->adopt(q,32);check(x.s->run(100,4)==Scheduler::Result::Complete&&x.s->context(tid)->gpr[2]==4,"native o32 sendto");
 check(y.from(yf,2,2)==2&&y.r.memory().load16(data)==0x3344&&y.source(a,5000),"peek and source sockaddr");check(y.from(yf)==4&&y.r.memory().load32(data)==0x11223344,"peek does not consume");check(y.from(yf)==fail&&y.error()==11,"nonblocking empty");
 check(x.to(xf,b,6000,0)==0&&y.from(yf)==0&&y.source(a,5000),"zero-length real datagram");check(x.to(xf,b,6000)==4&&y.from(yf,1)==1&&y.from(yf)==fail,"datagram truncation discards rest");check(x.to(xf,c,6000)==fail&&x.error()==111,"loopback endpoint not externally reachable");
 check(z.to(zf,loop,6000)==4&&z.from(zf)==4&&z.source(loop,6000),"private loopback");check(z.to(zf,a,5000)==fail&&z.error()==114,"loopback cannot route externally");
 x.sockaddr(addr,b,6000);check(x.call(connect,{xf,addr,16})==0&&x.call(send,{xf,data,4,0})==4,"connected UDP");check(y.from(yf)==4,"connected send delivers");y.sockaddr(addr,a,5000);check(y.call(connect,{yf,addr,16})==0,"connected receive filter");auto zu=z.create();check(z.to(zu,b,6000)==fail&&z.error()==111,"connected filter rejects wrong source");
 y.r.memory().store32(opt,4);check(y.call(setopt,{yf,0xffff,0x1002,opt,4})==0,"receive quota");check(x.to(xf,b,6000)==4&&x.to(xf,b,6000)==fail&&x.error()==11,"backpressure");y.r.memory().store32(len,4);check(y.call(nid_getopt,{yf,0xffff,0x1002,opt,len})==0&&y.r.memory().load32(opt)==4,"option value");
 y.r.memory().store32(len,16);check(y.call(recvfrom,{yf,data,4,0,data,len})==fail&&y.error()==14,"overlapping result rejected without consuming");check(y.from(yf)==4,"valid receive after invalid pointer");
 x.r.memory().store32(len,16);check(x.call(sockname,{xf,src,len})==0&&x.source(a,5000),"getsockname");check(x.call(shutdown,{xf,1})==0&&x.call(send,{xf,data,4,0})==fail&&x.error()==110,"shutdown write");
 check(x.call(nid_close,{xf})==0&&x.call(nid_close,{xf})==fail&&x.error()==9,"nid_close and stale descriptor");check(x.call(term)==0&&duplicate.call(init)==0,"address released at term");
 x.text("192.0.2.7");check(x.call(inet_addr,{data})==0x070200c0,"inet_addr network bytes");x.text("192.0.2.256");check(x.call(inet_addr,{data})==fail,"invalid address");
 auto of=other.create();check(other.bind_to(of,b,6000)==0&&other.from(of)==fail&&other.error()==11,"bus isolation");
 std::cout<<"Native UDP sendto, multi-instance datagrams, connected filtering, truncation/peek, quotas, ABI and lifetime passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
