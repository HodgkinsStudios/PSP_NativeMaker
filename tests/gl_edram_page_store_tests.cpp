#include "psp_nativemaker/gl_compute_raster.hpp"
#include "psprecomp/guest_memory.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
using psprecomp::GuestMemory;
using psp_nativemaker::GlComputeRaster;
using Range=GuestMemory::EdramRange;
using Policy=GuestMemory::EdramSeedPolicy;
constexpr std::uint32_t B=GuestMemory::kVramPhysicalBase;
constexpr std::size_t P=GuestMemory::kEdramPageSize,S=GuestMemory::kVramSize;
void check(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("expected rejection");}
int main(){try{
 GlComputeRaster gl;
 GuestMemory mem; std::vector<std::uint8_t> image(S),actual(S);
 std::mt19937 rng(9801); for(auto& b:image)b=std::uint8_t(rng());
 bool fail_read=false,fail_seed=false;
 auto read=[&](auto off,auto bytes){if(fail_read)throw std::runtime_error("injected readback failure");gl.read_edram_page(off,bytes);};
 auto seed=[&](auto off,auto bytes){if(fail_seed)throw std::runtime_error("injected seed failure");gl.seed_edram_page(off,bytes);};
 auto compare=[&]{mem.copy_out(B,actual);check(actual==image,"complete EDRAM image parity");};
 auto copy=[&](std::uint32_t src,std::uint32_t dst,std::size_t n,Policy policy){
   const std::array ranges{Range{B+src,n},Range{0x44200000u+dst,n}};
   auto token=mem.reserve_edram_submission(ranges,seed,policy);token.begin_submission();
   gl.copy_edram_device(src,dst,n);std::copy_n(image.begin()+src,n,image.begin()+dst);
 };
 reject([&]{gl.copy_edram_device(0,P,4);});
 // The independent canonical buffer must survive ordinary raster uploads and
 // readbacks on the same GL context while its physical pages remain dirty.
 std::array<std::uint32_t,80> state{1,2,16,16,1};state[6]=3;state[7]=0xff000000u;state[10]=1;
 std::array<double,42> vertices{};for(unsigned i=0;i<3;++i){vertices[i*14]=i==1?14:2;vertices[i*14+1]=i==2?14:3;vertices[i*14+5]=1;vertices[i*14+6]=255;vertices[i*14+9]=255;}
 std::array<std::uint32_t,1> texture{};std::vector<std::uint32_t> ref_color(256,0xab121212),ref_depth(256,0x5555);
 gl.run(state,vertices,ref_color,ref_depth,texture);
 check(std::any_of(ref_color.begin(),ref_color.end(),[](auto c){return c!=0xab121212u;}),"nonempty raster oracle");
 for(auto policy:{Policy::SynchronizeAll,Policy::ReuseDirty}){
   mem.copy_in(B,image);mem.attach_edram_owner(read);auto start=gl.page_store_stats();
   for(unsigned i=0;i<101;++i)copy(16,P+32,256,policy);
   check(mem.edram_dirty_pages()==2,"both pages conservatively dirty");
   compare();mem.detach_edram_owner();auto end=gl.page_store_stats();
   auto count=policy==Policy::SynchronizeAll?202u:2u;
   check(end.uploads-start.uploads==count&&end.readbacks-start.readbacks==count,"exact page transfer count");
   std::cout<<"policy="<<(policy==Policy::SynchronizeAll?"synchronize":"reuse")<<" uploads="<<count<<" readbacks="<<count<<" copies="<<end.copies-start.copies<<'\n';
 }
 mem.attach_edram_owner(read);
 const std::array ranges{Range{B+5,16},Range{B+P+20,16}};
 copy(5,P+20,16,Policy::ReuseDirty);
 auto before=gl.page_store_stats();
 std::vector<std::uint32_t> color(256,0xab121212),depth(256,0x5555);
 gl.run(state,vertices,color,depth,texture);check(color==ref_color&&depth==ref_depth,"ordinary raster parity during dirty page ownership");
 check(mem.edram_dirty_pages()==2&&gl.page_store_stats().uploads==before.uploads&&gl.page_store_stats().readbacks==before.readbacks,"ordinary raster does not touch canonical store");
 reject([&]{(void)mem.reserve_edram_submission(ranges,seed,static_cast<Policy>(999));});
 check(mem.edram_dirty_pages()==2&&gl.page_store_stats().uploads==before.uploads&&gl.page_store_stats().readbacks==before.readbacks,"invalid policy rejected before device access");
 {auto token=mem.reserve_edram_submission(ranges,seed,Policy::ReuseDirty);check(token.page_count()==2,"cancel reuse reservation");reject([&]{(void)mem.load8(B);});}
 check(mem.edram_dirty_pages()==2&&gl.page_store_stats().uploads==before.uploads,"cancel preserves old dirty");
 fail_read=true;reject([&]{(void)mem.load8(B);});check(mem.edram_dirty_pages()==2,"failed readback preserves dirty");fail_read=false;
 const std::array fresh{Range{B+2*P,1}};fail_seed=true;reject([&]{(void)mem.reserve_edram_submission(fresh,seed,Policy::ReuseDirty);});fail_seed=false;
 check(mem.edram_dirty_pages()==2,"failed seed preserves dirty");
 for(unsigned i=0;i<1500;++i){
   std::uint32_t a=(rng()%(S/P))*P,b=(rng()%(S/P))*P;if(a==b)b=(b+P)%S;
   auto n=1u+rng()%256u;
   if(i%7==0){auto v=std::uint8_t(rng());mem.store8(0x44000000u+a+17,v);image[a+17]=v;}
   else if(i%11==0){check(mem.load8(B+b+23)==image[b+23],"alias parity");}
   else copy(a+7,b+23,n,Policy::ReuseDirty);
 }
 // Crossing the physical mirror boundary is a CPU synchronization, not a raw pointer escape.
 mem.store32(B+S-2,0x12345678u);image[S-2]=0x78;image[S-1]=0x56;image[0]=0x34;image[1]=0x12;
 compare();mem.detach_edram_owner();check(!mem.edram_owner_attached(),"detached");
 reject([&]{gl.copy_edram_device(1,2,32);});reject([&]{gl.copy_edram_device(0,S-1,4);});
 std::cout<<"1500 randomized operations, exact full-image parity and failure gates PASS\n";return 0;
 }catch(const psp_nativemaker::GlUnavailable&e){std::cerr<<e.what()<<'\n';return 77;}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
