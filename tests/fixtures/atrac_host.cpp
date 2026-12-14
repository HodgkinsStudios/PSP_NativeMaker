#include "psp_nativemaker/atrac.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_atrac_fixture {void register_generated_functions(Runtime&);}
using namespace psprecomp;using namespace psp_nativemaker;
namespace {
constexpr std::uint32_t root=0x08804000,buf=0x08810000,out=0x08900000,info=0x08904000,sp=0x08a20000;
void check(bool b,const char*s){if(!b)throw std::runtime_error(s);}
void put(std::vector<std::uint8_t>&v,unsigned n,std::uint32_t value){for(unsigned i=0;i<n;++i)v.push_back(static_cast<std::uint8_t>(value>>(8*i)));}
void tag(std::vector<std::uint8_t>&v,const char*s){v.insert(v.end(),s,s+4);}
std::vector<std::uint8_t> fixture(){std::vector<std::uint8_t> v;tag(v,"RIFF");put(v,4,0);tag(v,"WAVE");tag(v,"fmt ");put(v,4,32);put(v,2,0x270);put(v,2,2);put(v,4,44100);put(v,4,4000);put(v,2,96);put(v,2,0);v.resize(v.size()+16);tag(v,"fact");put(v,4,8);put(v,4,1700);put(v,4,100);tag(v,"smpl");put(v,4,60);auto p=v.size();v.resize(p+60);v[p+28]=1;v[p+44]=200;v[p+48]=0x84;v[p+49]=3;tag(v,"data");put(v,4,192);v.resize(v.size()+192);auto n=v.size()-8;for(unsigned i=0;i<4;++i)v[4+i]=static_cast<std::uint8_t>(n>>(8*i));return v;}
// Four complete compressed frames, no loop, with arbitrary synthetic payload.
std::vector<std::uint8_t> streaming_fixture(){
    std::vector<std::uint8_t> v;tag(v,"RIFF");put(v,4,0);tag(v,"WAVE");tag(v,"fmt ");put(v,4,32);
    put(v,2,0x270);put(v,2,2);put(v,4,44100);put(v,4,4000);put(v,2,96);put(v,2,0);v.resize(v.size()+16);
    tag(v,"fact");put(v,4,8);put(v,4,3800);put(v,4,100);tag(v,"data");put(v,4,384);
    for(unsigned i=0;i<384;++i)v.push_back(static_cast<std::uint8_t>(i*7));
    auto n=v.size()-8;for(unsigned i=0;i<4;++i)v[4+i]=static_cast<std::uint8_t>(n>>(8*i));return v;
}
struct F {Runtime r;std::shared_ptr<VirtualClock> clock=install_system_clock(r);std::shared_ptr<SyncObjects> sync=install_sync_objects(r);std::shared_ptr<Scheduler>s=install_scheduler(r,clock,sync,0x08910000,0x08920000);std::shared_ptr<Atrac>a;explicit F(AtracDecoder d):a(install_atrac(r,std::move(d))){}
std::uint32_t call(std::uint32_t nid,std::uint32_t x=0,std::uint32_t y=0,std::uint32_t z=0,std::uint32_t w=0,std::uint32_t fifth=0){AllegrexContext c{};c.set_gpr(4,x);c.set_gpr(5,y);c.set_gpr(6,z);c.set_gpr(7,w);c.set_gpr(29,sp);r.memory().store32(sp+16,fifth);r.invoke_import("sceAtrac3plus",nid,c);return c.gpr[2];}
std::uint32_t get(unsigned i){return r.memory().load32(info+4*i);}
std::uint32_t load(std::span<const std::uint8_t>v,std::uint32_t address=buf){r.memory().copy_in(address,v);return call(0x7a20e7af,address,static_cast<std::uint32_t>(v.size()));}
};
}
int main(int argc,char**argv){try{
 if(argc!=2&&argc!=4&&argc!=5)return 2;
 if(argc>=4){
#ifdef PSP_NATIVEMAKER_POSIX_IO
  // Optional owner-supplied private file check. Output only counts and hashes.
  std::ifstream in(argv[2],std::ios::binary);std::vector<std::uint8_t> v((std::istreambuf_iterator<char>(in)),{});
  auto t=parse_atrac_wave(v);check(t.has_value(),"private file RIFF parse");
  const auto decode_all=[&](std::size_t capacity){
    constexpr std::uint32_t private_buf=0x08b00000;
    F f(ffmpeg_atrac_decoder(argv[3]));auto id=f.load(std::span(v).first(capacity),private_buf);check(id<6,"private file real decoder");
    check(f.call(0xa2bba8be,id,info,info+4,info+8)==0&&f.get(0)==t->samples-1,"private sample metadata");
    std::uint64_t total=0,nonzero=0,refills=0;std::vector<std::uint8_t> pcm;pcm.reserve(std::size_t(t->samples)*4);
    while(true){
      if(capacity<v.size()){
        check(f.call(0x5d268707,id,info,info+4,info+8)==0,"private stream info");
        const auto address=f.get(0),size=f.get(1),offset=f.get(2);
        if(size){check(address>=private_buf&&std::uint64_t(address)+size<=std::uint64_t(private_buf)+capacity&&std::uint64_t(offset)+size<=v.size(),"private refill bounds");f.r.memory().copy_in(address,std::span(v).subspan(offset,size));check(f.call(0x7db31251,id,size)==0,"private refill");++refills;}
      }
      auto e=f.call(0x6a8c3cd5,id,out,info,info+4,info+8);check(e==0,"private decode");auto n=f.get(0);
      check(n>0&&n<=t->samples_per_frame,"private chunk bounds");total+=n;
      for(unsigned i=0;i<n*2;++i){auto x=f.r.memory().load16(out+i*2);nonzero+=x!=0;pcm.push_back(static_cast<std::uint8_t>(x));pcm.push_back(static_cast<std::uint8_t>(x>>8));}
      if(f.get(1))break;check(total<=t->samples,"private termination");
    }
    check(total==t->samples&&nonzero>0,"actual nonzero decoded PCM");
    auto digest=sha256_bytes(pcm.data(),pcm.size());std::cout<<"Private ATRAC: "<<total<<" stereo frames; "<<nonzero<<" nonzero channel samples; "<<refills<<" refills; SHA-256 "<<digest<<"\n";
    return digest;
  };
  auto full=decode_all(v.size());
  if(argc==5){std::size_t used=0;auto cap=std::stoull(argv[4],&used);check(used==std::string(argv[4]).size()&&cap>t->data_offset&&cap<v.size()&&!t->loop,"private no-loop stream capacity");check(decode_all(cap)==full,"private streaming PCM equals full-file PCM");std::cout<<"Private streaming/full-file PCM exact match\n";}
  return 0;
#else
 return 2;
#endif
 }
 auto v=fixture();auto t=parse_atrac_wave(v);check(t&&t->samples==1700&&t->first_skip==169&&t->loop&&(*t->loop)[0]==100&&(*t->loop)[1]==800,"RIFF metadata");auto bad=v;bad.pop_back();check(!parse_atrac_wave(bad),"truncated RIFF");bad=v;bad[20]=1;check(!parse_atrac_wave(bad),"wrong codec");F absent({});check(absent.load(v)==0x80630002,"backend absent explicit failure");
 // Synthetic backend validates lifecycle independently of compressed codec; real FFmpeg is tested separately.
 AtracDecoder synthetic=[](auto,auto&track)->std::optional<std::vector<std::int16_t>>{std::vector<std::int16_t> samples(track.data_size/track.bytes_per_frame*track.samples_per_frame*2);for(unsigned i=0;i<samples.size()/2;++i){samples[i*2]=static_cast<std::int16_t>(i);samples[i*2+1]=static_cast<std::int16_t>(-static_cast<int>(i));}return samples;};
 // Streaming uses the guest buffer as a finite circular input queue, with a
 // deterministic complete-frame decoder prefix. Verify starvation, refill, wrap,
 // actual PCM continuity, and that strict full-file parsing remains strict.
 {
   auto whole=streaming_fixture();auto st=parse_atrac_wave(whole);check(st&&st->data_offset==76&&st->samples==3800,"stream fixture metadata");
   const auto capacity=st->data_offset+2*st->bytes_per_frame+17;
   std::vector<std::uint8_t> prefix(whole.begin(),whole.begin()+capacity);
   check(!parse_atrac_wave(prefix),"public parser rejects truncated data");
   F stream(synthetic);auto sid=stream.load(prefix);check(sid==2,"accept valid partial stream header");
   check(stream.call(0x9ae849a7,sid,info)==0&&stream.get(0)==2,"initial available frames");
   check(stream.call(0xa2bba8be,sid,info,info+4,info+8)==0&&stream.get(0)==3799,"declared metadata preserved");
   check(stream.call(0x83e85ea0,sid,info,info+4)==0x80630022,"nonloop stream has no second buffer");
   check(stream.call(0x5d268707,sid,info,info+4,info+8)==0&&stream.get(0)==buf&&stream.get(1)==76&&stream.get(2)==capacity,"initial header capacity released");
   check(stream.call(0x7db31251,sid,77)==0x80630018,"oversize refill rejected");
   check(stream.call(0x6a8c3cd5,sid,out,info,info+4,info+8)==0&&stream.get(0)==855&&stream.get(2)==1&&stream.r.memory().load16(out)==169,"stream first PCM frame");
   check(stream.call(0x6a8c3cd5,sid,out,info,info+4,info+8)==0&&stream.get(0)==1024&&stream.get(2)==0&&stream.r.memory().load16(out)==1024,"stream second PCM frame");
   stream.r.memory().store16(out,0x9999);
   check(stream.call(0x6a8c3cd5,sid,out,info,info+4,info+8)==0x80630023&&stream.get(0)==0&&stream.get(1)==0&&stream.r.memory().load16(out)==0x9999,"starvation no fake samples or cursor advance");
   check(stream.call(0x5d268707,sid,info,info+4,info+8)==0&&stream.get(0)==buf&&stream.get(2)==capacity,"refill position");
   auto writable=stream.get(1);check(writable==whole.size()-capacity,"refill bounded by file length");
   // Submit only a partial refill, then check contiguous address and offset.
   stream.r.memory().copy_in(buf,std::span(whole).subspan(capacity,64));check(stream.call(0x7db31251,sid,64)==0,"partial refill");
   check(stream.call(0x5d268707,sid,info,info+4,info+8)==0&&stream.get(0)==buf+64&&stream.get(2)==capacity+64&&stream.get(1)==writable-64,"partial refill offsets");
   check(stream.call(0x6a8c3cd5,sid,out,info,info+4,info+8)==0x80630023,"incomplete compressed frame still starved");
   stream.r.memory().copy_in(buf+64,std::span(whole).subspan(capacity+64));check(stream.call(0x7db31251,sid,writable-64)==0,"last refill");
   check(stream.call(0x9ae849a7,sid,info)==0&&stream.get(0)==0xfffffffe,"all nonloop stream bytes received");
   check(stream.call(0x5d268707,sid,info,info+4,info+8)==0&&stream.get(1)==0&&stream.get(2)==0,"no further refill");
   check(stream.call(0x6a8c3cd5,sid,out,info,info+4,info+8)==0&&stream.get(0)==1024&&stream.r.memory().load16(out)==2048,"PCM continuity after refill");
   check(stream.call(0x6a8c3cd5,sid,out,info,info+4,info+8)==0&&stream.get(0)==897&&stream.get(1)==1&&stream.r.memory().load16(out)==3072,"true stream end");
   check(stream.call(0x6a8c3cd5,sid,out,info,info+4,info+8)==0x80630024,"stream exhausted");
   check(stream.call(0x61eb33f5,sid)==0,"release stream");
   auto header=prefix;header.resize(st->data_offset-1);check(stream.load(header)==0x80630006,"truncated metadata not accepted");
   auto loop_prefix=v;loop_prefix.pop_back();check(stream.load(loop_prefix)==0x80630006,"unsupported partial loop rejected");
 }
 // Replacing an allocated track must be transactional, including on decoder failure.
 {
   bool fail=false;
   F replace([&](auto bytes,auto&track)->std::optional<std::vector<std::int16_t>>{if(fail)return {};return synthetic(bytes,track);});
   auto id=replace.load(v);check(id==2,"replacement fixture ID");
   check(replace.call(0x31668baa,id,info)==0&&replace.get(0)==2,"source channels");
   check(replace.call(0xa554a158,id,info)==0&&replace.get(0)==33,"ATRAC3 nominal bitrate");
   check(replace.call(0x31668baa,99,info)==0x80630005&&replace.get(0)==33,"invalid metadata ID preserves output");
   check(replace.call(0xa554a158,id,0)==0x800200d3,"invalid bitrate pointer");
   check(replace.call(0x6a8c3cd5,id,out,info,info+4,info+8)==0&&replace.get(0)==855,"old track cursor advances");
   auto mono=v;mono[22]=1;replace.r.memory().copy_in(buf,mono);
   fail=true;check(replace.call(0x0e2a73ab,id,buf,mono.size())==0x80630002,"failed replacement");
   check(replace.call(0x31668baa,id,info)==0&&replace.get(0)==2,"failed replacement preserves metadata");
   check(replace.call(0x36faabfb,id,info)==0&&replace.get(0)==845,"failed replacement preserves cursor");
   fail=false;check(replace.call(0x0e2a73ab,id,buf,mono.size())==0,"replace same ID with new source");
   check(replace.call(0x31668baa,id,info)==0&&replace.get(0)==1,"new mono source metadata");
   check(replace.call(0x36faabfb,id,info)==0&&replace.get(0)==855,"replacement resets cursor");
   // Valid ATRAC3+ metadata, incompatible with an allocated ATRAC3 slot.
   std::vector<std::uint8_t> plus;tag(plus,"RIFF");put(plus,4,0);tag(plus,"WAVE");tag(plus,"fmt ");put(plus,4,40);
   put(plus,2,0xfffe);put(plus,2,2);put(plus,4,44100);put(plus,4,12058);put(plus,2,560);put(plus,2,0);plus.resize(44);
   const std::array<std::uint8_t,16> guid{0xbf,0xaa,0x23,0xe9,0x58,0xcb,0x71,0x44,0xa1,0x19,0xff,0xfa,0x01,0xe4,0xce,0x62};
   plus.insert(plus.end(),guid.begin(),guid.end());tag(plus,"data");put(plus,4,560);plus.resize(plus.size()+560);
   for(unsigned i=0;i<4;++i)plus[4+i]=static_cast<std::uint8_t>((plus.size()-8)>>(8*i));
   check(parse_atrac_wave(plus).has_value(),"valid ATRAC3+ metadata fixture");replace.r.memory().copy_in(buf,plus);
   check(replace.call(0x0e2a73ab,id,buf,plus.size())==0x80630007,"cross-codec replacement rejected");
   auto plusid=replace.load(plus);check(plusid==0&&replace.call(0xa554a158,plusid,info)==0&&replace.get(0)==96,"ATRAC3+ nominal bitrate");
   check(replace.call(0x0e2a73ab,99,buf,mono.size())==0x80630005,"replacement requires live ID");
   check(replace.load(v)==3&&replace.load(v)==0x80630003,"replacement does not consume extra ID");
 }
 F f(synthetic);auto id=f.load(v);check(id==2,"ID allocation");check(f.load(v)==3&&f.load(v)==0x80630003,"ID exhaustion");check(f.call(0x61eb33f5,3)==0,"release");check(f.call(0x9ae849a7,id,info)==0&&f.get(0)==0xffffffff,"all loaded");check(f.call(0x36faabfb,id,info)==0&&f.get(0)==855,"partial first frame");check(f.call(0xa2bba8be,id,info,info+4,info+8)==0&&f.get(0)==1699&&f.get(1)==100&&f.get(2)==800,"sample metadata");check(f.call(0x5d268707,id,info,info+4,info+8)==0&&f.get(0)==buf&&f.get(1)==0&&f.get(2)==0,"stream complete");check(f.call(0x7db31251,id,0)==0x80630009&&f.call(0x83e85ea0,id,info,info+4)==0x80630022,"no further buffers");check(f.call(0x868120b5,id,1)==0,"set loop");check(f.call(0x6a8c3cd5,id,out+1,info,info+4,info+8)==0x80630014,"alignment");check(f.call(0x6a8c3cd5,id,out,info,info+4,info+8)==0&&f.get(0)==801&&f.get(1)==0&&f.r.memory().load16(out)==169,"loop boundary");
 ModuleLoader loader(f.r);auto elf=Elf32Image::from_file(argv[1]);loader.load("atrac",elf,sha256_file(argv[1]),root);module_atrac_fixture::register_generated_functions(f.r);check(loader.link_imports().installed,"native ATRAC link");AllegrexContext x{};x.pc=root;x.set_gpr(4,id);x.set_gpr(5,out);x.set_gpr(6,info);x.set_gpr(7,info+4);x.set_gpr(29,sp);x.set_gpr(31,0xfffffff0);f.r.memory().store32(sp+16,info+8);auto tid=f.s->adopt(x,32);check(f.s->run(100,4)==Scheduler::Result::Complete,"native ATRAC completion");check(f.s->context(tid)->gpr[2]==0&&f.get(0)==755&&f.r.memory().load16(out)==269,"native decode ABI after loop");check(f.call(0x6a8c3cd5,id,out,info,info+4,info+8)==0&&f.get(0)==845&&f.get(1)==1,"last frame");check(f.call(0x6a8c3cd5,id,out,info,info+4,info+8)==0x80630024&&f.get(0)==0,"decode exhausted");check(f.call(0x61eb33f5,id)==0&&f.call(0x61eb33f5,id)==0x80630005,"release stale ID");std::cout<<"ATRAC RIFF bounds, synthetic backend, IDs, loop and native decode ABI passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
