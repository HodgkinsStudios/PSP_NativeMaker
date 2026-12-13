#include "psprecomp/scheduled_profile.hpp"
#include <iostream>
#include <stdexcept>
using namespace psprecomp;
namespace {
constexpr unsigned A=0x08804000,B=0x08804004,C=0x08804008,L=0x0880400c;
void check(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
void first(Runtime&r,AllegrexContext&c){for(unsigned i=0;i<3;++i)check(r.aot_block_boundary(A,c),"block budget");c.gpr[2]++;c.pc=B;}
void second(Runtime&r,AllegrexContext&c){check(r.aot_block_boundary(B,c),"block budget");c.gpr[2]+=2;c.pc=A;}
void bad(Runtime&,AllegrexContext&){throw std::runtime_error("fault fixture");}
void setup(Runtime&r){r.register_function(A,first,"first");r.register_function(B,second,"second");r.register_function(C,bad,"bad");r.register_function(L,first,"link");r.enable_scheduled_execution();r.set_scheduled_import_links({{L,A}});r.cpu().pc=L;}
void execute(Runtime&r){for(unsigned i=0;i<101;++i)check(r.step_scheduled(4),"scheduled fixture");}
}
int main(){try{
    Runtime ref,profiled;setup(ref);setup(profiled);execute(ref);
    {ScheduledDispatchProfile p(profiled,1);execute(profiled);check(ref.cpu().pc==profiled.cpu().pc&&ref.cpu().gpr==profiled.cpu().gpr,"profile state parity");check(p.dispatches()==100&&p.links()==1,"exact totals");auto b=p.snapshot();check(b.size()==2,"bucket count");for(auto&v:b){check(v.samples==50&&!v.failures,"sample count");check(v.guest_blocks==(v.name=="first"?150:50),"block count");}profiled.cpu().pc=C;try{(void)profiled.step_scheduled(4);throw std::logic_error("no failure");}catch(const std::runtime_error&e){check(std::string(e.what())=="fault fixture","failure propagated");}b=p.snapshot();check(b.size()==3&&p.dispatches()==101,"failure sample");for(auto&v:b)if(v.name=="bad")check(v.failures==1,"fault counter");}
    check(!ScheduledDispatchProfile::for_runtime(profiled),"scope removed");setup(ref);setup(profiled);
    {ScheduledDispatchProfile p(profiled,32);for(unsigned i=0;i<10001;++i){check(profiled.step_scheduled(4),"sampled execution");check(ref.step_scheduled(4),"unprofiled execution");}check(ref.cpu().gpr==profiled.cpu().gpr&&ref.cpu().pc==profiled.cpu().pc,"sampled state parity");std::uint64_t n=0;for(auto&b:p.snapshot())n+=b.samples;check(n>200&&n<450&&p.dispatches()==10000,"sample rate");std::cout<<"scheduled profiling: 10000 dispatches, "<<n<<" samples, exact state parity and exception accounting PASS\n";}
    return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
