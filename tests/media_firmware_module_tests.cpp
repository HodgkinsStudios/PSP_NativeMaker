#include "psp_nativemaker/module_manager.hpp"
#include "psp_nativemaker/mpeg.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr unsigned host=0x08804000,path=0x08808000,status=path+0x200,sp=0x08a20000;
constexpr unsigned unsupported=0x80000004,busy=0x80020143,unknown=0x8002012e;
void check(bool ok,const char*what){if(!ok)throw std::runtime_error(what);}
std::vector<std::uint8_t> header(std::string_view name){std::vector<std::uint8_t>b(0x150);b[0]='~';b[1]='P';b[2]='S';b[3]='P';std::copy(name.begin(),name.end(),b.begin()+10);b[0x2c]=0x50;b[0x2d]=1;return b;}
void str(Runtime&r,std::string_view s){for(unsigned i=0;i<s.size();++i)r.memory().store8(path+i,s[i]);r.memory().store8(path+s.size(),0);}
unsigned call(Runtime&r,AllegrexContext&c,std::string_view lib,unsigned nid,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0,unsigned opt=0){c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;c.gpr[7]=e;r.memory().store32(c.gpr[29]+16,opt);r.invoke_import(std::string(lib),nid,c);return c.gpr[2];}
void main_call(Runtime&r,AllegrexContext&c){
 auto mod=[&](unsigned n,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0,unsigned o=0){return call(r,c,"ModuleMgrForUser",n,a,b,d,e,o);};
 auto mpg=[&](unsigned n){return call(r,c,"sceMpeg",n);};
 str(r,"disc0:/absent");check(mod(0x977de386,path)==0x80010002,"absent module");
 str(r,"disc0:/malformed");check(mod(0x977de386,path)==unsupported,"invalid container");
 str(r,"disc0:/unknown");check(mod(0x977de386,path)==unsupported,"unknown role");
 str(r,"disc0:/renamed.prx");constexpr unsigned options=status+32; r.memory().store32(options,20);r.memory().store32(options+4,1);r.memory().store32(options+8,1);r.memory().store32(options+12,0xa5a5a5a5);r.memory().store32(options+16,0xcafe0100);check(mod(0x977de386,path,0,options+1)==0x800200d3,"misaligned options");auto uid=mod(0x977de386,path,0,options);check(uid&&uid<0x80000000,"registered identity not filename");check(mod(0x977de386,path)==busy,"duplicate rejected");
 check(mpg(0x682a619b)==0x80618009,"unstarted lease blocks MPEG initialization");
 check(mod(0x50f0c1ec,uid,4,0,status)==0x800200d3,"bad arguments");
 r.memory().store32(status,0xdeadbeef);check(mod(0x50f0c1ec,uid,0,0,status)==uid&&r.memory().load32(status)==0,"actual service start");
 check(mod(0x50f0c1ec,uid)==busy,"duplicate start rejected");check(mpg(0x682a619b)==0,"MPEG init after start");check(mod(0xd1ff982a,uid)==busy,"active service blocks stop");check(mod(0x2e0911aa,uid)==busy,"started lease cannot unload");
 check(mpg(0x874624d6)==0,"MPEG finish");check(mod(0xd1ff982a,uid)==uid,"stop idle service");check(mod(0x2e0911aa,uid)==uid,"release lease");check(mod(0x2e0911aa,uid)==unknown,"stale UID rejected");
 auto next=mod(0x977de386,path);check(next&&next!=uid&&next<0x80000000,"fresh load");check(mod(0x2e0911aa,next)==next,"unload unstarted lease");c.pc=0xfffffff0;
}
}
int main(){try{
 auto h=header("sceVideocodec_Driver");check(NativeModuleManager::firmware_identity(h)=="sceVideocodec_Driver","header metadata");h[0x2c]=0;check(!NativeModuleManager::firmware_identity(h),"size mismatch");
 Runtime r;auto clock=install_system_clock(r);auto sync=install_sync_objects(r);auto sched=install_scheduler(r,clock,sync,0x08a00000,0x08a10000);auto loader=std::make_shared<ModuleLoader>(r);
 auto source=[](std::string_view p)->std::optional<std::vector<std::uint8_t>>{if(p=="disc0:/malformed")return std::vector<std::uint8_t>{0,1};if(p=="disc0:/unknown")return header("unrecognized");if(p=="disc0:/renamed.prx")return header("sceVideocodec_Driver");return {};};
 auto mgr=install_module_manager(r,sched,loader,source);auto mpeg=install_mpeg(r,sched,[](auto,auto,auto,auto)->std::optional<std::vector<VideoFrame>>{return {};});using R=Mpeg::FirmwareRole;auto role=R::VideoCodec;
 NativeModuleManager::HostProvider provider{"sceVideocodec_Driver",[mpeg,role]{return mpeg->acquire_firmware(role);},[mpeg,role]{return mpeg->start_firmware(role);},[mpeg,role]{return mpeg->stop_firmware(role);},[mpeg,role]{return mpeg->release_firmware(role);}};
 mgr->register_host_provider(provider);bool dup=false;try{mgr->register_host_provider(provider);}catch(const std::invalid_argument&){dup=true;}check(dup,"duplicate provider rejection");
 Mpeg no_decoder(r,sched);check(!no_decoder.acquire_firmware(role),"decoder required");r.register_function(host,main_call,"host_fixture");AllegrexContext c{};c.pc=host;c.gpr[29]=sp;c.gpr[31]=0xfffffff0;check(sched->adopt(c,32)<0x80000000,"adopt");check(sched->run(40)==Scheduler::Result::Complete,"lifecycle fixture complete");
 std::cout<<"Media provider identity, missing/malformed/unknown module, ownership, status, active service and stale UID checks passed\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
