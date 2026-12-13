#include "psp_nativemaker/display.hpp"
#include "psp_nativemaker/ge.hpp"
#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned B=GuestMemory::kVramPhysicalBase,S=GuestMemory::kVramSize,P=GuestMemory::kEdramPageSize;
void check(bool b,const char*why){if(!b)throw std::runtime_error(why);}
struct Fixture {
    Runtime rt;std::shared_ptr<VirtualClock> clock=install_system_clock(rt);
    std::shared_ptr<SyncObjects> sync=install_sync_objects(rt);
    std::shared_ptr<Scheduler> sched=install_scheduler(rt,clock,sync,0x09e00000,0x09f00000);
    std::shared_ptr<Display> display=install_display(rt,clock,sched);
    std::shared_ptr<Ge> ge=install_ge(rt,clock,sched);
    std::vector<std::uint8_t> gpu=std::vector<std::uint8_t>(S);
    bool fail{};unsigned reads{};
    Fixture(){rt.memory().attach_edram_owner([&](std::uint32_t off,std::span<std::uint8_t> out){++reads;if(fail)throw std::runtime_error("device readback failed");std::copy_n(gpu.begin()+off,out.size(),out.begin());});}
    void word(unsigned off,unsigned value){for(unsigned i=0;i<4;++i)gpu[off+i]=std::uint8_t(value>>(8*i));}
    void publish(unsigned off){rt.memory().mark_edram_gpu_dirty(B+off,P);}
    void enqueue(unsigned off){auto &c=rt.cpu();c.gpr[4]=B+off;c.gpr[5]=0;c.gpr[6]=0xffffffff;c.gpr[7]=0;rt.invoke_import("sceGe_user",0xAB49E76A,c);check(c.gpr[2]<0x80000000,"GE enqueue");}
};
}
int main(){try{
    Fixture f;auto &m=f.rt.memory();
    for(unsigned i=0;i<P;i+=4)f.word(i,0x44332211);
    f.publish(0);f.publish(S-P);auto frame=f.display->capture_rgba();
    check(frame[0]==0x11&&frame[1]==0x22&&frame[2]==0x33&&frame[3]==255&&f.reads==1&&m.edram_dirty_pages()==1,"scanout reads only intersecting page");
    // A real GE list lives in a GPU-dirty physical page, loads a dirty CLUT,
    // transfers from a dirty source to a dirty destination (partial overwrite).
    constexpr unsigned list=0x100000,src=0x101000,dst=0x102000;
    for(unsigned i=0;i<P;++i){f.gpu[src+i]=std::uint8_t(i+13);f.gpu[dst+i]=0xab;}
    const std::array<unsigned,13> commands={0xb0101000,0xb1040000,0xc4000001,
        0xb2101000,0xb3040008,0xb4102000,0xb5040008,0xeb000000,0xec000000,0xee000001,0xea000001,0x0f000000,0x0c000000};
    for(unsigned i=0;i<commands.size();++i)f.word(list+i*4,commands[i]);
    f.publish(list);f.publish(src);f.publish(dst);f.enqueue(list);
    check(f.sched->run(10)!=Scheduler::Result::Fault,"GE list execution");
    check(f.ge->registers().palette_loaded==32&&f.ge->registers().palette[0]==13&&f.ge->registers().palette[31]==44,"dirty CLUT");
    for(unsigned i=0;i<8;++i)check(m.load8(B+dst+i)==i+13,"dirty GE transfer source");
    check(m.load8(B+dst+8)==0xab&&m.edram_dirty_pages()==1,"partial destination write preserves untouched bytes");
    m.detach_edram_owner();check(!m.edram_owner_attached()&&!m.edram_dirty_pages(),"shutdown synchronization");
    Fixture fault;fault.word(list,0x0f000000);fault.word(list+4,0x0c000000);fault.publish(list);fault.fail=true;fault.enqueue(list);
    check(fault.sched->run(10)==Scheduler::Result::Fault&&fault.rt.stop_reason()=="device readback failed"&&fault.rt.memory().edram_dirty_pages()==1,"GE readback fault stops scheduler without discarding dirty data");
    fault.fail=false;fault.rt.memory().detach_edram_owner();
    std::cout<<"EDRAM integration: real LCD scanout, GE command fetch, CLUT, transfer, scheduler fault and detach PASS ("<<f.reads<<" readbacks)\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
