#include "psp_nativemaker/utility_dialogs.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_osk_fixture{void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,p=0x08808000,fields=p+0x100,out1=p+0x200,out2=p+0x300,desc=p+0x400,initial=p+0x500,sp=0x08a20000;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
void text(GuestMemory&m,unsigned p,std::u16string_view s){for(unsigned i=0;i<s.size();++i)m.store16(p+2*i,s[i]);m.store16(p+2*s.size(),0);}
std::u16string read(GuestMemory&m,unsigned p){std::u16string s;for(unsigned i=0;i<50;++i){auto c=m.load16(p+2*i);if(!c)return s;s+=static_cast<char16_t>(c);}throw std::runtime_error("Unterminated output");}
struct F{Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects>sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sy,0x08900000,0x08910000);std::shared_ptr<UtilityDialogs>u;
 F(bool enabled=true){u=install_utility_dialogs(r,clock,enabled);auto&m=r.memory();m.zero(p,64);m.store32(p,64);m.store32(p+48,2);m.store32(p+52,fields);m.zero(fields,104);for(unsigned i=0;i<2;++i){auto a=fields+52*i;m.store32(a+8,2);m.store32(a+16,i?0:9);m.store32(a+20,1);m.store32(a+28,desc);m.store32(a+32,i?initial:0);m.store32(a+36,8);m.store32(a+40,i?out2:out1);m.store32(a+48,5);}text(m,desc,u"Name");text(m,initial,u"猫");}
 unsigned call(unsigned n,unsigned a=0){AllegrexContext c{};c.gpr[4]=a;r.invoke_import("sceUtility",n,c);return c.gpr[2];}
 void init(){check(call(0xf6269b82,p)==0&&call(0xf3f76017)==1&&!u->pending_osk(),"initializing");clock->advance(1000);check(call(0xf3f76017)==2,"running");}
 void shutdown(){check(call(0xf3f76017)==3&&call(0x3dfaeba9)==0&&call(0xf3f76017)==4,"finished and shutdown");clock->advance(1000);check(call(0xf3f76017)==4&&call(0xf3f76017)==0,"shutdown once then none");}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 F f;auto&m=f.r.memory();check(f.call(0x4b85c861,1)==0x80110001&&f.call(0xf6269b82,0)==0x80110002,"bad lifecycle and pointer");m.store32(fields+52+40,out1|0x40000000);check(f.call(0xf6269b82,p)==0x80110002,"alias overlap rejected");m.store32(fields+52+40,out2);f.init();check(f.call(0xf6269b82,p)==0x80110001&&f.call(0x3dfaeba9)==0x80110001,"busy and premature shutdown");auto req=f.u->pending_osk();check(req&&req->fields.size()==2&&req->fields[1].initial==u"猫"&&req->fields[0].max_chars==5,"real UTF16 request");m.store16(out1,0x1234);check(f.call(0x4b85c861,1)==0&&m.load16(out1)==0x1234&&!f.u->submit_osk({u"abc",u"猫"})&&!f.u->submit_osk({u"ABCDEF",u"猫"}),"no automatic completion and filters");check(f.u->submit_osk({u"A12",u"猫"})&&!f.u->submit_osk({u"B",u"猫"}),"one host response");m.store32(fields+40,out2);check(f.call(0x4b85c861,1)==0x80110002&&m.load16(out1)==0x1234,"mutated pointer rejects without write");m.store32(fields+40,out1);
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader l(f.r);l.load("osk",image,sha256_file(argv[1]),root);module_osk_fixture::register_generated_functions(f.r);check(l.link_imports().installed,"AOT OSK import link");AllegrexContext c{};c.pc=root;c.gpr[4]=1;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;auto id=f.s->adopt(c,32);check(f.s->run(30)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0,"native update");check(read(m,out1)==u"A12"&&read(m,out2)==u"猫"&&m.load32(fields+44)==2&&m.load32(fields+52+44)==0&&m.load32(p+28)==0,"UTF16 output and field results");f.shutdown();f.init();check(f.u->submit_osk({},true)&&f.call(0x4b85c861,1)==0&&read(m,out1).empty()&&read(m,out2)==u"猫"&&m.load32(fields+44)==1&&m.load32(p+28)==1,"explicit cancel retains initial");f.shutdown();F disabled(false);check(disabled.call(0xf6269b82,p)==0x80000004&&disabled.call(0xf3f76017)==0,"no UI backend fails");
 std::cout<<"Host-driven multi-field UTF16 OSK, lifecycle, filters, cancellation, alias/pointer checks and generated native update passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
