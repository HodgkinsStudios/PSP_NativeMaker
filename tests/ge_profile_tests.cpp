#include "psp_nativemaker/ge_profile.hpp"
#include "psp_nativemaker/software_ge.hpp"
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker;
int main(){try{
    psprecomp::Runtime r;GeRegisters regs;auto&m=r.memory();ProfiledGe p(std::make_shared<SoftwareGe>());
    auto set=[&](unsigned op,unsigned data){regs.command[op]=(op<<24)|data;};
    set(0x12,0x80011c);set(0x9d,512);set(0xd2,3);set(0xd5,1|(1<<10));
    constexpr auto v=0x08809000u;regs.vertex=v;m.store32(v,0xff0000ff);m.store16(v+4,0);m.store16(v+6,0);m.store16(v+8,0);
    p.draw(m,regs,0,1);if(m.load32(0x04000000)!=255||regs.vertex!=v+12)throw std::runtime_error("profiled draw did not forward framebuffer and vertex advance");
    std::array<GeImmediateVertex,1> immediate{{{1,1,0,0,0,1,0xff00ff00,0,0}}};p.draw_immediate(m,regs,0,0,immediate);
    if(m.load32(0x04000000+(512+1)*4)!=0xff00)throw std::runtime_error("profiled immediate draw did not forward");
    bool fault=false;try{p.draw(m,regs,99,1);}catch(const std::runtime_error&){fault=true;}auto s=p.snapshot();
    if(!fault||s.regular[0].calls!=1||s.regular[0].vertices!=1||s.regular[0].failures||s.immediate[0].calls!=1||s.immediate[0].vertices!=1||s.immediate[0].failures||s.regular[8].calls!=1||s.regular[8].failures!=1)throw std::runtime_error("profiled counts or exception forwarding wrong");
    bool invalid=false;try{ProfiledGe bad({});}catch(const std::invalid_argument&){invalid=true;}if(!invalid)throw std::runtime_error("accepted absent backend");
    std::cout<<"GE profiler forwarded regular and immediate pixel writes and failure counts\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
