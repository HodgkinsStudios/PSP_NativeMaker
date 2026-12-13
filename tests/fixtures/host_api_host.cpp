#include "psp_nativemaker/host_api.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace psprecomp::module_prx_provider {
void register_generated_functions(Runtime&);
const char* generated_source_sha256() noexcept;
std::uint32_t generated_load_base() noexcept;
}
using namespace psp_nativemaker;
namespace g=psprecomp::module_prx_provider;
static void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
int main(int argc,char**argv){if(argc!=2)return 2;try{
    auto api=nm_get_host_api(NM_HOST_ABI_V1,sizeof(nm_host_api_v1));check(api&&api->abi_version==1&&api->struct_size==sizeof(*api),"ABI negotiation");
    check(!nm_get_host_api(2,sizeof(*api))&&!nm_get_host_api(1,sizeof(*api)-1),"ABI rejection");
    NativeSessionConfig c;c.image=argv[1];c.argument="fixture";
    GeneratedModule module{g::register_generated_functions,g::generated_source_sha256(),g::generated_load_base()};
    auto make=[&](unsigned ram){auto cfg=c;cfg.ram_mib=ram;auto s=std::make_unique<NativeSession>(cfg,module);
        bool rejected=false;try{s->start();}catch(const std::logic_error&){rejected=true;}check(rejected,"start requires link");check(s->link().installed,"preflight");s->start();return s;};
    auto a=make(32),b=make(64);check(a->runtime.cpu().vfpu_ctrl[0]==0xe4u&&a->runtime.cpu().vfpu_ctrl[1]==0xe4u,"fresh runtime CPU prefixes");for(const auto &t:a->scheduler->snapshot_threads()){auto c=a->scheduler->context(t.id);check(c&&c->vfpu_ctrl[0]==0xe4u&&c->vfpu_ctrl[1]==0xe4u&&c->vfpu_ctrl[2]==0,"fresh module entry prefixes");}a->runtime.memory().store32(0x04000000,0x00123456);b->runtime.memory().store32(0x04000000,0x00abcdef);
    // Seed actual synthetic PSP audio via the existing HLE channel API. A
    // distinct ramp in each channel catches duplicates or partial-read loss.
    auto call_audio=[&](unsigned nid,unsigned x,unsigned y,unsigned z,unsigned w=0){psprecomp::AllegrexContext c{};c.set_gpr(4,x);c.set_gpr(5,y);c.set_gpr(6,z);c.set_gpr(7,w);a->runtime.invoke_import("sceAudio",nid,c);return c.gpr[2];};
    constexpr unsigned buf=0x08a00000;
    for(unsigned i=0;i<64;++i){a->runtime.memory().store16(buf+4*i,1000+i);a->runtime.memory().store16(buf+4*i+2,static_cast<std::uint16_t>(-2000-int(i)));}
    check(call_audio(0x5ec81c55,0,64,0)==0&&call_audio(0xe2d56b2d,0,0x8000,0x8000,buf)==64,"synthetic PCM enqueue");
    a->clock->advance(1000);
    auto del=[&](nm_host_session*p){api->destroy(p);};std::unique_ptr<nm_host_session,decltype(del)> ha(make_host_session(std::move(a)),del),hb(make_host_session(std::move(b)),del);
    auto*h=ha.get();auto*k=hb.get();nm_host_state_v1 sa{sizeof(sa)},sb{sizeof(sb)};
    check(api->state(h,&sa)==0&&api->state(k,&sb)==0&&sa.guest_us==1000&&sb.guest_us==0,"instance clock isolation");
    nm_host_state_v1 invalid{};check(api->state(h,&invalid)==NM_HOST_INVALID_ARGUMENT,"state size rejection");char err[8];check(api->last_error(h,err,sizeof(err))>sizeof(err)&&err[7]==0,"bounded error text");
    std::vector<std::uint8_t> frame(NM_HOST_RGBA_BYTES,0x7f);check(api->capture_rgba(h,frame.data(),1)==NM_HOST_BUFFER_TOO_SMALL&&frame[0]==0x7f,"small framebuffer rejection");
    check(api->capture_rgba(h,frame.data(),frame.size())==0&&frame[0]==0x56&&frame[1]==0x34&&frame[2]==0x12&&frame[3]==255,"first framebuffer");
    check(api->capture_rgba(k,frame.data(),frame.size())==0&&frame[0]==0xef&&frame[1]==0xcd&&frame[2]==0xab,"isolated framebuffer");
    std::vector<std::int16_t> samples(128,99);uint32_t written=0;check(api->drain_pcm(h,samples.data(),1,&written)==0&&written==1&&samples[0]==1000&&samples[1]==-2000,"partial PCM read");
    check(api->drain_pcm(h,samples.data(),63,&written)==0&&written==43 ,"remaining PCM count");
    for(unsigned i=0;i<43;++i)check(samples[2*i]==1001+int(i)&&samples[2*i+1]==-2001-int(i),"remaining PCM retained in order");
    check(api->drain_pcm(k,samples.data(),1,&written)==0&&written==0,"isolated PCM history");
    check(api->run(h,0)==NM_HOST_INVALID_ARGUMENT&&api->set_input(h,0xffffffff,128,128)==NM_HOST_INVALID_ARGUMENT,"invalid controls");
    check(api->set_input(h,0x4000,10,240)==0&&api->run(h,100)==0&&api->state(h,&sa)==0&&sa.result==NM_HOST_COMPLETE&&sa.v0==15,"real native execution through C ABI");
    check(api->state(k,&sb)==0&&sb.result==NM_HOST_BUDGET&&api->run(k,100)==0&&api->state(k,&sb)==0&&sb.result==NM_HOST_COMPLETE&&sb.v0==15,"second native execution");
    check(api->run(h,1)==NM_HOST_NOT_RUNNABLE&&api->set_input(h,0,128,128)==NM_HOST_NOT_RUNNABLE,"terminal guard");
    check(api->state(nullptr,&sa)==NM_HOST_INVALID_ARGUMENT,"null handle rejection");
    std::cout<<"host ABI v1: two native sessions, version/size rejection, isolated frames/PCM, terminal guards passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
