#include "psp_nativemaker/inet.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_inet_tcp_fixture {void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,base=0x08808000,addr=base,src=base+32,len=base+64,data=base+96,opt=base+256,sp=0x08a20000;
constexpr IPv4Address a{192,0,2,1},b{192,0,2,2},c{192,0,2,3},loop{127,0,0,1},any{};
constexpr unsigned init=0x17943399,term=0xa9ed66b9,socket=0x8b7b220f,nid_close=0x8d7284ea,bind=0x1a33f9ae,connect=0x410b34aa,sockname=0x162e6fd5,shutdown=0x4cfe4e56,send=0x7aa671bc,recv=0xcda85c99,sendto=0x05038fc7,recvfrom=0xc91142e4,setopt=0x2fe71fe7,nid_getopt=0x4a114c7c,geterrno=0xfbabe411,inet_addr=0xb75d5b0a,fail=0xffffffffu;
constexpr unsigned listen_nid=0xd10a1a7a,accept_nid=0xdb094e1b,poll_nid=0xfaabb1dd,select_nid=0x5be8d595;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct F {
 Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,0x08900000,0x08910000);
 F(std::shared_ptr<LocalInetBus> bus,IPv4Address ip){install_inet(r,std::move(bus),ip);}
 unsigned call(unsigned nid,std::initializer_list<unsigned> args={}){AllegrexContext q{};q.gpr[29]=sp;unsigned n=0;for(auto v:args){if(n<4)q.gpr[4+n]=v;else r.memory().store32(sp+4*n,v);++n;}r.invoke_import("sceNetInet",nid,q);return q.gpr[2];}
 void sockaddr(unsigned at,IPv4Address ip,unsigned port){std::array<std::uint8_t,16> buf{};buf[0]=16;buf[1]=2;buf[2]=port>>8;buf[3]=port;std::copy(ip.begin(),ip.end(),buf.begin()+4);r.memory().copy_in(at,buf);}
 unsigned create(){return call(socket,{2,0x20000001,6});}
 unsigned bind_to(unsigned fd,IPv4Address ip,unsigned port){sockaddr(addr,ip,port);return call(bind,{fd,addr,16});}
 unsigned to(unsigned fd,IPv4Address ip,unsigned port,unsigned n=4){sockaddr(addr,ip,port);r.memory().store32(data,0x12345678);return call(sendto,{fd,data,n,0,addr,16});}
 unsigned from(unsigned fd,unsigned n=4,unsigned flags=0){r.memory().store32(len,16);return call(recvfrom,{fd,data,n,flags,src,len});}
 unsigned error(){return call(geterrno);}
 bool source(IPv4Address ip,unsigned port){std::array<std::uint8_t,4> found{};r.memory().copy_out(src+4,found);return found==ip&&r.memory().load8(src+2)==(port>>8)&&r.memory().load8(src+3)==(port&255)&&r.memory().load32(len)==16;}
 void text(std::string_view t){for(unsigned i=0;i<t.size();++i)r.memory().store8(data+i,t[i]);r.memory().store8(data+t.size(),0);}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 auto bus=make_local_inet_bus();F x(bus,a),y(bus,b),z(bus,c);check(x.call(init)==0&&y.call(init)==0&&z.call(init)==0,"init");
 auto xf=x.create(),yf=y.create(),zf=z.create();check(y.bind_to(yf,any,6000)==0&&y.call(listen_nid,{yf,1})==0,"listen");
 auto udp=y.call(socket,{2,2,17});check(y.bind_to(udp,b,6000)==0,"independent TCP and UDP port spaces");
 check(y.call(accept_nid,{yf,0,0})==fail&&y.error()==11,"empty accept");check(x.bind_to(xf,a,5000)==0,"client bind");x.sockaddr(addr,b,6000);z.sockaddr(addr,b,6000);check(x.call(connect,{xf,addr,16})==0,"connection");check(z.call(connect,{zf,addr,16})==fail&&z.error()==11,"backlog full");
 y.r.memory().store32(opt,yf);y.r.memory().store16(opt+4,1);check(y.call(poll_nid,{opt,1,0})==1&&y.r.memory().load16(opt+6)==1,"listener readable");
 auto img=Elf32Image::from_file(argv[1]);ModuleLoader loader(y.r);loader.load("inet_tcp",img,sha256_file(argv[1]),root);module_inet_tcp_fixture::register_generated_functions(y.r);check(loader.link_imports().installed,"native accept linked");
 y.r.memory().store32(len,16);AllegrexContext q{};q.pc=root;q.gpr[4]=yf;q.gpr[5]=src;q.gpr[6]=len;q.gpr[29]=sp;q.gpr[31]=0xfffffff0;auto tid=y.s->adopt(q,32);check(y.s->run(100,4)==Scheduler::Result::Complete,"native accept completes");auto peer=y.s->context(tid)->gpr[2];check(peer==3&&y.source(a,5000),"native accepted peer");
 check(z.call(connect,{zf,addr,16})==0,"backlog released");check(y.call(accept_nid,{yf,0,0})==4,"second accept");
 y.r.memory().store32(opt,6);check(y.call(setopt,{peer,0xffff,0x1002,opt,4})==0,"stream quota");x.r.memory().store32(data,0x11223344);x.r.memory().store32(data+4,0x55667788);
 check(x.call(send,{xf,data,8,0})==6,"partial send");check(x.call(send,{xf,data+6,2,0})==fail&&x.error()==11,"full receive queue");
 check(y.call(recv,{peer,data,2,2})==2&&y.r.memory().load16(data)==0x3344,"stream peek");check(y.call(recv,{peer,data,4,0})==4&&y.r.memory().load32(data)==0x11223344,"stream read");check(x.call(send,{xf,data+6,2,0})==2,"send after drain");check(y.call(recv,{peer,data,4,0})==4&&y.r.memory().load32(data)==0x55667788,"stream preserves byte ordering");
 auto rd=base+320,wr=base+352,tv=base+384;for(unsigned i=0;i<8;++i){y.r.memory().store32(rd+4*i,0);y.r.memory().store32(wr+4*i,0);}y.r.memory().store32(rd,1u<<peer);y.r.memory().store32(wr,1u<<peer);y.r.memory().store32(tv,0);y.r.memory().store32(tv+4,0);
 check(y.call(select_nid,{peer+1,rd,wr,0,tv})==1&&y.r.memory().load32(rd)==0&&y.r.memory().load32(wr)==(1u<<peer),"select writable not readable");
 check(x.call(shutdown,{xf,1})==0&&y.call(recv,{peer,data,4,0})==0,"half close EOF");check(y.call(send,{peer,data,4,0})==4&&x.call(recv,{xf,data,4,0})==4,"reverse direction after half close");
 check(x.call(nid_close,{xf})==0,"close client");y.r.memory().store32(opt,peer);y.r.memory().store16(opt+4,1);check(y.call(poll_nid,{opt,1,0})==1&&y.r.memory().load16(opt+6)==0x11,"poll EOF and hangup");check(y.call(recv,{peer,data,4,0})==0&&y.call(send,{peer,data,4,0})==fail,"closed peer");
 y.r.memory().store32(opt,254);check(y.call(poll_nid,{opt,1,0})==1&&y.r.memory().load16(opt+6)==0x20,"invalid descriptor readiness");check(y.call(nid_close,{yf})==0,"listener closed");auto fresh=y.create();check(y.bind_to(fresh,b,6000)==fail&&y.error()==112,"accepted sockets retain local port");check(y.call(nid_close,{peer})==0&&y.call(nid_close,{4})==0,"child lifetime");check(y.bind_to(fresh,b,6000)==0,"port reusable after last child");
 std::cout<<"Native accept, bounded stream, backpressure, half-close, EOF, readiness, TCP/UDP isolation passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
