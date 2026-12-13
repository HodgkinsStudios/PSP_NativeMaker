#include "psprecomp/guest_memory.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
using psprecomp::GuestMemory;
namespace {
constexpr auto B=GuestMemory::kVramPhysicalBase,S=GuestMemory::kVramSize;
constexpr auto P=GuestMemory::kEdramPageSize;
using Range=GuestMemory::EdramRange;
void check(bool yes,const char* why){if(!yes)throw std::runtime_error(why);}
template<class F> void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}check(rejected,"expected rejection");}
}
int main(){try{
 // The same token now supports legacy renderer fast paths without escaping
 // a raw pointer. It declines observed/wrapped spans and blocks attachment.
 GuestMemory legacy;
 {auto l=legacy.borrow_edram(B+7,12);check(l.bytes().size()==12,"unowned direct lease");l.bytes()[0]=0x8b;rejects([&]{legacy.attach_edram_owner([](auto,auto){});});rejects([&]{legacy.set_vram_access_observer([](void*,bool,std::uint32_t,std::size_t)noexcept{},nullptr);});}
 check(!legacy.edram_legacy_escape()&&legacy.load8(B+7)==0x8b,"lease releases without escape");
 {auto l=legacy.borrow_edram(B+S-1,2);check(l.bytes().empty(),"wrapped fast lease declined");}
 legacy.set_vram_access_observer([](void*,bool,std::uint32_t,std::size_t)noexcept{},nullptr);
 {auto l=legacy.borrow_edram(B,1);check(l.bytes().empty(),"observed fast lease declined");}
 legacy.set_vram_access_observer(nullptr,nullptr);legacy.attach_edram_owner([](auto,auto){});legacy.detach_edram_owner();
 GuestMemory m;std::vector<std::uint8_t> gpu(S),expected(S),actual(S);
 bool fail_read=false,fail_seed=false;std::size_t reads=0,seeds=0;
 m.attach_edram_owner([&](auto off,auto bytes){++reads;if(fail_read){bytes[0]=0xee;throw std::runtime_error("device unavailable");}std::copy_n(gpu.begin()+off,P,bytes.begin());});
 auto seed=[&](auto off,auto bytes){++seeds;check(bytes.size()==P&&off%P==0,"complete page seed");check(std::equal(bytes.begin(),bytes.end(),expected.begin()+off),"seed preserves full page");rejects([&]{(void)m.load8(B);});if(fail_seed)throw std::runtime_error("seed failure");std::copy(bytes.begin(),bytes.end(),gpu.begin()+off);};
 m.store8(B+2,0x31);expected[2]=0x31;
 std::array ranges{Range{B+S-2,4},Range{0x44200000,8},Range{B+P+1,3}};
 {auto token=m.reserve_edram_submission(ranges,seed);check(token.page_count()==3,"canonical union incl wrap");rejects([&]{m.store8(B+S/2,1);});rejects([&]{(void)m.raw_pointer(B,1);});rejects([&]{m.synchronize_edram();});rejects([&]{m.detach_edram_owner();});rejects([&]{m.mark_edram_gpu_dirty(B,P);});rejects([&]{(void)m.borrow_edram(B,1);});rejects([&]{(void)m.reserve_edram_submission(ranges,seed);});check(!m.edram_legacy_escape(),"blocked escape");check(!m.edram_dirty_pages(),"no publication before command");}
 check(!m.edram_dirty_pages()&&m.load8(B+2)==0x31,"pre-submit cancellation");
 fail_seed=true;rejects([&]{(void)m.reserve_edram_submission(ranges,seed);});fail_seed=false;check(m.load8(B+2)==0x31,"seed exception releases reservation");
 auto pre=seeds;std::array bad{Range{B,1},Range{B+4*S-1,2}};rejects([&]{(void)m.reserve_edram_submission(bad,seed);});check(seeds==pre,"validate all before seed");
 {auto token=m.reserve_edram_submission(ranges,seed);auto moved=std::move(token);rejects([&]{token.begin_submission();});moved.begin_submission();rejects([&]{moved.begin_submission();});gpu[2]=expected[2]=0x72;gpu[S-1]=expected[S-1]=0x42;}
 check(m.edram_dirty_pages()==3,"all reserved pages dirty after submission");fail_read=true;rejects([&]{(void)m.load8(B+2);});check(m.edram_dirty_pages()==3,"failed read preserves all dirty pages");fail_read=false;
 {auto token=m.reserve_edram_submission(std::span(ranges).subspan(1,1),seed);check(m.edram_dirty_pages()==2,"reseed reads previous dirty page");token.begin_submission();gpu[3]=expected[3]=0x66;}
 try{auto token=m.reserve_edram_submission(std::span(ranges).subspan(2),seed);token.begin_submission();gpu[P+1]=expected[P+1]=0x5a;throw std::runtime_error("partial submission failure");}catch(const std::runtime_error&){}
 check(m.edram_dirty_pages()==3,"unwind publishes possibly modified pages");check(m.load8(B+P+1)==0x5a,"recover partial submission");
 std::mt19937 rng(9701);for(unsigned i=0;i<1500;++i){auto off=rng()%S;auto len=1+rng()%96;auto alias=(rng()%3)*S;std::array r{Range{static_cast<std::uint32_t>(B+alias+off),len}};if(i%5==0){auto token=m.reserve_edram_submission(r,seed);continue;}if(i%7==0){auto v=std::uint8_t(rng());m.store8(B+off,v);expected[off]=v;continue;}{auto token=m.reserve_edram_submission(r,seed);token.begin_submission();for(unsigned j=0;j<len;++j)gpu[(off+j)%S]=expected[(off+j)%S]=std::uint8_t(rng());}if(i%3==0)check(m.load8(B+off)==expected[off],"random alias readback");}
 m.synchronize_edram();m.copy_out(B,actual);check(actual==expected,"whole EDRAM parity");m.detach_edram_owner();
 // Range-capable owner: contiguous seeds, dirty reuse and read-only pages.
 GuestMemory co;std::vector<std::uint8_t> device(S),oracle(S),result(S);
 std::vector<std::pair<unsigned,std::size_t>> up,down;bool fail=false;
 co.attach_edram_owner([&](auto off,auto bytes){down.emplace_back(off,bytes.size());std::copy_n(device.data()+off,bytes.size(),bytes.data());if(fail){bytes[0]^=255;throw std::runtime_error("range readback fault");}});
 auto range_seed=[&](auto off,auto bytes){up.emplace_back(off,bytes.size());check(std::equal(bytes.begin(),bytes.end(),oracle.begin()+off),"range seed preserves exact bytes");std::copy(bytes.begin(),bytes.end(),device.begin()+off);rejects([&]{(void)co.load8(B);});};
 std::array access{Range{B+P,3*P},Range{B+7*P,P}};std::array writes{Range{B+P,2*P}};
 {auto t=co.reserve_edram_submission_coalesced(access,writes,range_seed,GuestMemory::EdramSeedPolicy::ReuseDirty);check(t.page_count()==2,"only write pages reserved dirty");t.begin_submission();device[P+3]=oracle[P+3]=0x75;device[2*P+6]=oracle[2*P+6]=0x97;}
 check(up.size()==2&&up[0].second==3*P&&up[1].second==P&&co.edram_dirty_pages()==2,"two coalesced seeds, read-only clean");
 {auto t=co.reserve_edram_submission_coalesced(access,writes,range_seed,GuestMemory::EdramSeedPolicy::ReuseDirty);t.begin_submission();device[P+4]=oracle[P+4]=0x39;}
 check(up.size()==4&&up[2].first==3*P&&up[2].second==P,"reuse dirty and reseed read-only");
 std::array invalid{Range{B+5*P,1}};auto prior=up.size();rejects([&]{(void)co.reserve_edram_submission_coalesced(access,invalid,range_seed);});check(up.size()==prior,"invalid writes reject before seed");
 fail=true;rejects([&]{co.synchronize_edram_coalesced();});check(co.edram_dirty_pages()==2,"failed coalesced readback retains whole run");fail=false;
 co.synchronize_edram_coalesced();check(down.size()==2&&down[0].second==2*P&&down[1].second==2*P&&!co.edram_dirty_pages(),"successful coalesced readback commits run");co.detach_edram_owner();co.copy_out(B,result);check(result==oracle,"coalesced whole image exact");
 std::cout<<"range transfers: 4 seed calls, 2 readback attempts including fault, read-only and reuse PASS\n";
 std::cout<<"EDRAM submission: 1500 randomized operations, "<<seeds<<" page seeds, "<<reads<<" readback attempts; cancellation, seed/readback failures, partial submission, aliases, overlap, wrap, move, access exclusion and whole-image parity PASS\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
