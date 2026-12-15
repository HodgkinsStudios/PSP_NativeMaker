#include "psp_nativemaker/utility_dialogs.hpp"
#include "psp_nativemaker/native_session.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_savedata_fixture{void register_generated_functions(Runtime&);}
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned root=0x08804000,p=0x08808000,buf=0x08809000,sp=0x08a20000;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
struct Temp{std::filesystem::path dir=std::filesystem::temp_directory_path()/("nm-save-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));Temp(){check(std::filesystem::create_directory(dir),"create scratch root");}~Temp(){std::error_code ec;std::filesystem::remove_all(dir,ec);}};
struct F{Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects>sy=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sy,0x08900000,0x08910000);std::shared_ptr<UtilityDialogs>u;
 F(std::shared_ptr<SavedataStore> store){u=install_utility_dialogs(r,clock,true,std::move(store));}
 void params(unsigned mode,unsigned capacity=16,unsigned size=4,unsigned overwrite=0){auto&m=r.memory();m.zero(p,1536);m.store32(p,1536);m.store32(p+48,mode);m.store32(p+56,overwrite);auto str=[&](unsigned a,std::string_view v){for(unsigned i=0;i<v.size();++i)m.store8(a+i,v[i]);};str(p+60,"TEST00001");str(p+76,"00");str(p+100,"DATA.BIN");m.store32(p+116,buf);m.store32(p+120,capacity);m.store32(p+124,size);}
 unsigned call(unsigned n,unsigned a=0){AllegrexContext c{};c.gpr[4]=a;r.invoke_import("sceUtility",n,c);return c.gpr[2];}
 void init(){check(call(0x50c4cd57,p)==0&&call(0x8874dbe0)==1,"initialize");clock->advance(1000);check(call(0x8874dbe0)==2,"running");}
 void shutdown(){check(call(0x8874dbe0)==3&&call(0x9790b33c)==0&&call(0x8874dbe0)==4,"shutdown");clock->advance(1000);check(call(0x8874dbe0)==4&&call(0x8874dbe0)==0,"released");}
 unsigned update(){check(call(0xd4b95ffb,1)==0,"update");return r.memory().load32(p+28);}
};}
int main(int argc,char**argv){if(argc!=2)return 2;try{
 Temp t;auto store=make_posix_savedata_store(t.dir);F f(store);auto&m=f.r.memory();F disabled(nullptr);disabled.params(0);check(disabled.call(0x50c4cd57,p)==0x80000004,"explicit backend");
 f.params(2);check(f.call(0x50c4cd57,p)==0x80000004,"unsupported mode");f.params(0);m.store8(p+1412,1);check(f.call(0x50c4cd57,p)==0x80000004,"unsupported attachment");f.params(0);m.store32(p+116,p|0x40000000);check(f.call(0x50c4cd57,p)==0x80110002,"alias overlap");check(!valid_save_key({"../outside","00","data.bin"}),"traversal");
 f.params(0);m.store32(buf,0xdeadbeef);f.init();check(f.update()==0x80110307&&m.load32(buf)==0xdeadbeef,"missing save leaves buffer intact");f.shutdown();
 f.params(1);m.store32(buf,0x03020001);m.store8(p+128,0x41);f.init();check(f.call(0xf3f76017)==0x80110005&&f.call(0xf6269b82,p)==0x80110001,"exclusive dialogs");m.store32(p+116,buf+16);check(f.call(0xd4b95ffb,1)==0x80110002,"descriptor mutation");m.store32(p+116,buf);
 auto image=Elf32Image::from_file(argv[1]);ModuleLoader l(f.r);l.load("save",image,sha256_file(argv[1]),root);module_savedata_fixture::register_generated_functions(f.r);check(l.link_imports().installed,"AOT savedata import link");AllegrexContext c{};c.pc=root;c.gpr[4]=1;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;auto id=f.s->adopt(c,32);check(f.s->run(30)==Scheduler::Result::Complete&&f.s->context(id)->gpr[2]==0&&m.load32(p+28)==0,"native save");f.shutdown();
 F second(make_posix_savedata_store(t.dir));auto&n=second.r.memory();second.params(0);second.init();check(second.update()==0&&n.load32(buf)==0x03020001&&n.load8(p+128)==0x41&&n.load32(p+124)==4,"fresh runtime persisted data and metadata");second.shutdown();second.params(0,2);n.store32(buf,0x12345678);second.init();check(second.update()==0x80110308&&n.load32(buf)==0x12345678,"insufficient capacity");second.shutdown();
 second.params(1);n.store32(buf,0xabcd1234);second.init();check(second.update()==0x80110385,"no implicit overwrite");second.shutdown();second.params(1,16,4,1);second.init();check(second.update()==0,"explicit overwrite");second.shutdown();check(store->load({"test00001","00","data.bin"}).record.data==std::vector<std::uint8_t>({0x34,0x12,0xcd,0xab}),"casefold and replacement");
 auto file=std::filesystem::directory_iterator(t.dir)->path();{std::fstream io(file,std::ios::in|std::ios::out|std::ios::binary);io.seekp(-1,std::ios::end);io.put(0);check(bool(io),"corrupt scratch save");}auto key=SaveKey{"TEST00001","00","DATA.BIN"};check(store->load(key).status==SaveStatus::Corrupt&&store->save(key,{},true)==SaveStatus::Corrupt,"reject corrupt save and replacement");std::filesystem::remove(file);std::filesystem::create_symlink("missing-target",file);check(store->load(key).status==SaveStatus::Corrupt&&store->save(key,{},true)==SaveStatus::Corrupt,"symlink rejected");
 // Exercise actual common NativeSession wiring, including opt-in isolation.
 auto native_root=t.dir/"native",ms0=t.dir/"ms0";std::filesystem::create_directory(native_root);std::filesystem::create_directory(ms0);
 NativeSessionConfig cfg;cfg.image=argv[1];cfg.ms0=ms0;cfg.argument="fixture";
 GeneratedModule mod{module_savedata_fixture::register_generated_functions,sha256_file(argv[1]),root};
 auto session_call=[](NativeSession&session,unsigned nid,unsigned arg=0){AllegrexContext c{};c.gpr[4]=arg;session.runtime.invoke_import("sceUtility",nid,c);return c.gpr[2];};
 auto session_params=[](NativeSession&session,unsigned mode){auto&m=session.runtime.memory();m.zero(p,1536);m.store32(p,1536);m.store32(p+48,mode);auto text=[&](unsigned offset,std::string_view s){for(unsigned i=0;i<s.size();++i)m.store8(p+offset+i,s[i]);};text(60,"TEST00002");text(76,"00");text(100,"DATA.BIN");m.store32(p+116,buf);m.store32(p+120,16);m.store32(p+124,4);};
 {NativeSession session(cfg,mod);check(session.link().installed,"default session link");session_params(session,0);check(session_call(session,0x50c4cd57,p)==0x80000004,"default savedata remains disabled");}
 cfg.native_savedata_root=native_root;
 for(unsigned mode:{1u,0u}){
   NativeSession session(cfg,mod);check(session.link().installed,"native save session link");session_params(session,mode);auto&mem=session.runtime.memory();mem.store32(buf,mode?0x5678abcd:0xdeadbeef);
   check(session_call(session,0x50c4cd57,p)==0&&session_call(session,0x8874dbe0)==1,"common session save init");session.clock->advance(1000);
   check(session_call(session,0x8874dbe0)==2&&session_call(session,0xd4b95ffb,1)==0&&mem.load32(p+28)==0,"common session save update");
   check(mem.load32(buf)==0x5678abcd,"common session persistence");check(session_call(session,0x8874dbe0)==3&&session_call(session,0x9790b33c)==0,"common session shutdown");session.clock->advance(1000);check(session_call(session,0x8874dbe0)==4&&session_call(session,0x8874dbe0)==0,"common session released");
 }
 check(std::filesystem::is_empty(ms0)&&std::distance(std::filesystem::directory_iterator(native_root),std::filesystem::directory_iterator{})==1,"save envelopes kept outside mounted media");
 auto rejected=[&](const std::filesystem::path&path){cfg.native_savedata_root=path;try{NativeSession session(cfg,mod);}catch(const std::exception&){return true;}return false;};
 check(rejected(ms0)&&rejected(t.dir)&&rejected(native_root/"missing"),"common session rejects overlapping/missing root");
 auto link=t.dir/"save-link";std::filesystem::create_directory_symlink(native_root,link);check(rejected(link),"direct session rejects symlink root");
 std::cout<<"Native savedata persistence, exact bytes/metadata, guest AOT update, lifecycle, bounds, overwrite, tamper and root confinement passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
