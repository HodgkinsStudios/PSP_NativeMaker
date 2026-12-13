#include "psp_nativemaker/utility_dialogs.hpp"
#include "psp_nativemaker/native_session.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_message_fixture{void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,p=0x08808000,sp=0x08a20000;
constexpr unsigned init=0x2ad8e239,update=0x95fc253b,status=0x9a1c91d7,shutdown=0x67af3428,abort_id=0x4928bd96;
using Button=UtilityDialogs::MessageButton;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct Fixture{
 Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sy=install_sync_objects(r);std::shared_ptr<Scheduler> s=install_scheduler(r,clock,sy,0x08900000,0x08910000);std::shared_ptr<UtilityDialogs> u;
 explicit Fixture(bool enabled=true){u=install_utility_dialogs(r,clock,true,{},enabled);}
 unsigned call(unsigned n,unsigned a=0){AllegrexContext c{};c.gpr[4]=a;r.invoke_import("sceUtility",n,c);return c.gpr[2];}
 void set(unsigned size,unsigned type,unsigned options){auto&m=r.memory();m.zero(p,712);m.store32(p,size);m.store32(p+48,0x12345678);m.store32(p+52,type);m.store32(p+56,0x80110307);const std::string text="Proceed?";for(unsigned i=0;i<text.size();++i)m.store8(p+60+i,text[i]);if(size>=580){m.store32(p+572,options);m.store32(p+576,0x12345678);}if(size==708){m.store8(p+580,'O');m.store8(p+644,'C');}m.store32(p+size,0xdeadbeef);}
 void start(){check(call(init,p)==0&&call(status)==1&&!u->pending_message(),"init lifecycle");clock->advance(1000);check(call(status)==2&&u->pending_message().has_value(),"running lifecycle");}
 void finish(){check(call(status)==3&&call(shutdown)==0&&call(status)==4,"finished shutdown");clock->advance(1000);check(call(status)==4&&call(status)==0&&!u->pending_message(),"shutdown reset");}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 Fixture f;auto&m=f.r.memory();check(f.call(update,1)==0x80110001&&f.call(abort_id)==0x80110001&&f.call(init,0)==0x80110002,"invalid lifecycle/address");
 f.set(580,1,0x110);f.start();auto q=f.u->pending_message();check(q->text=="Proceed?"&&q->yes_no&&q->default_no&&q->can_cancel&&!q->ok,"V2 yes/no descriptor");
 check(f.call(init,p)==0x80110001&&f.call(0xf6269b82,p)==0x80110001&&f.call(0xf3f76017)==0x80110005,"shared dialog exclusion");
 check(f.call(update,1)==0&&m.load32(p+48)==0x12345678&&m.load32(p+576)==0x12345678,"no automatic result");
 check(f.u->submit_message(Button::No)&&!f.u->submit_message(Button::YesOrOk),"one host response");m.store8(p+60,'X');check(f.call(update,1)==0x80110002&&m.load32(p+576)==0x12345678,"mutated descriptor rejects without writes");m.store8(p+60,'P');
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader loader(f.r);loader.load("message",image,sha256_file(argv[1]),root);module_message_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"native import link");AllegrexContext c{};c.pc=root;c.gpr[4]=1;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;auto id=f.s->adopt(c,32);check(f.s->run(30)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0,"native Update");check(m.load32(p+48)==0&&m.load32(p+576)==2&&m.load32(p+580)==0xdeadbeef,"V2 result and bounds");f.finish();
 f.set(708,1,0xa0);f.start();q=f.u->pending_message();check(q->ok&&!q->yes_no&&!q->can_cancel&&q->ok_label=="O"&&q->cancel_label=="C","V3 labels and no cancel");check(!f.u->submit_message(Button::Cancel)&&!f.u->submit_message(Button::No)&&f.u->submit_message(Button::YesOrOk),"button constraints");check(f.call(update,4)==0x800200d2&&f.call(update,1)==0&&m.load32(p+576)==1&&m.load32(p+708)==0xdeadbeef,"V3 OK result");f.finish();
 f.set(572,0,0);f.start();q=f.u->pending_message();check(q->is_error&&q->error_code==0x80110307&&!q->yes_no&&q->can_cancel,"V1 error descriptor");check(!f.u->submit_message(Button::YesOrOk)&&f.u->submit_message(Button::Cancel)&&f.call(update,1)==0&&m.load32(p+572)==0xdeadbeef,"V1 cancel bounded");f.finish();
 f.set(708,1,0x10);f.start();check(f.call(abort_id)==0&&!f.u->pending_message()&&f.call(status)==2&&m.load32(p+576)==0x12345678,"abort deferred");check(f.call(update,1)==0&&m.load32(p+576)==0,"abort result");f.finish();
 f.set(708,1,0x100);check(f.call(init,p)==0x80110501&&f.call(status)==0,"invalid default option");f.set(708,0,0);m.store32(p+56,3);check(f.call(init,p)==0x80110502,"invalid error code");f.set(576,1,0);check(f.call(init,p)==0x80110004,"invalid version size");
 Fixture disabled(false);disabled.set(708,1,0x20);check(disabled.call(init,p)==0x80000004&&disabled.call(status)==0,"disabled host rejects");
 // Exercise the actual common NativeSession setup seam, not just direct service construction.
 NativeSessionConfig config;config.image=argv[1];config.argument="fixture";config.message_dialog_enabled=true;
 GeneratedModule module{module_message_fixture::register_generated_functions,sha256_file(argv[1]),root};
 NativeSession session(config,module);check(session.link().installed&&session.utility_dialogs,"common session message service");session.start();
 auto&sm=session.runtime.memory();sm.zero(p,708);sm.store32(p,708);sm.store32(p+52,1);sm.store32(p+572,0x20);sm.store8(p+60,'Y');
 AllegrexContext call{};call.gpr[4]=p;session.runtime.invoke_import("sceUtility",init,call);check(call.gpr[2]==0,"common session opt-in init");session.clock->advance(1000);
 check(session.utility_dialogs->pending_message()->text=="Y"&&session.utility_dialogs->submit_message(Button::YesOrOk),"common session host action");
 // Entry argument is 8 bytes, not a legal Update speed; the direct fixture
 // above verifies the generated Update with speed 1. The common adapter
 // still supplies the same service and owns its state independently.
 config.message_dialog_enabled=false;NativeSession other(config,module);check(other.link().installed&&other.utility_dialogs&&!other.utility_dialogs->pending_message(),"independent disabled session");
 other.runtime.memory().zero(p,708);other.runtime.memory().store32(p,708);other.runtime.memory().store32(p+52,1);other.runtime.memory().store32(p+572,0x20);call.gpr[4]=p;other.runtime.invoke_import("sceUtility",init,call);check(call.gpr[2]==0x80000004,"default session disabled");
 std::cout<<"Message dialog V1/V2/V3, explicit host actions, shared lifecycle, bounded writeback, generated native Update, rejection and abort passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
