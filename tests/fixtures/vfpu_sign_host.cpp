#include "psprecomp/runtime.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/decoder.hpp"
#include <array>
#include <bit>
#include <iostream>
#include <stdexcept>
namespace psprecomp {void register_generated_functions(Runtime &);}
int main(int argc,char **argv){
 if(argc!=2)return 2;
 try {
  using namespace psprecomp;
  const auto elf=Elf32Image::from_file(argv[1]);
  if(decode_allegrex(0xd04a0084).mnemonic!="vsgn"||decode_allegrex(0xd00a0084).mnemonic=="vsgn")throw std::runtime_error("VSGN decode");
  const auto run=[&](unsigned n,std::array<std::uint32_t,4> in,unsigned sp,unsigned tp,unsigned dp,std::array<float,4> expected){
   Runtime r;(void)elf.load_and_relocate(r.memory());register_generated_functions(r);
   constexpr auto ret=0x08805000u;r.register_function(ret,[](auto&rt,auto&){rt.stop("complete");},"sentinel");
   auto &c=r.cpu();c.gpr[31]=ret;float s[4]{},old[4]{99,99,99,99};
   for(unsigned i=0;i<4;++i)s[i]=std::bit_cast<float>(in[i]);
   c.write_vfpu_vector(s,0,n);c.write_vfpu_vector(old,4,n);
   c.vfpu_ctrl[0]=sp;c.vfpu_ctrl[1]=tp;c.vfpu_ctrl[2]=dp;
   r.run(elf.runtime_entry()+(n==2?12:0),100);
   float actual[4]{};c.read_vfpu_vector(actual,4,n);
   if(r.stop_reason()!="complete")throw std::runtime_error(r.stop_reason());
   for(unsigned i=0;i<n;++i)if(std::bit_cast<std::uint32_t>(actual[i])!=std::bit_cast<std::uint32_t>(expected[i]))throw std::runtime_error("VSGN output lane "+std::to_string(i));
   if(c.vfpu_ctrl[0]!=0xe4||c.vfpu_ctrl[1]!=0xe4||c.vfpu_ctrl[2]!=0)throw std::runtime_error("VSGN prefixes");
  };
  run(4,{0xc0000000,0x40000000,0x80000000,0x80000001},0xe4,0xe4,0,{-1,1,0,0});
  run(4,{0xffc00001,0x7fc00001,0xff800000,0x7f800000},0xe4,0xe4,0,{-1,1,-1,1});
  // T abs forces +3, negated abs forces -3. Mask and saturation still act.
  run(4,{0x40000000,0xc0000000,0xc0000000,0x40800000},0xe4,0xe4|(7u<<8)|(1u<<17),1u|(1u<<10),{0,1,99,1});
  // Pair with source swizzle selecting inactive lane 2 (forced T value).
  run(2,{0x3f800000,0xbf800000,0,0},0xe6,0xe4,0,{0,-1,0,0});
  run(2,{0x3f800000,0xbf800000,0,0},0xe4,0xe4,0,{1,-1,0,0});
  std::cout<<"VSGN native AOT: pair/quad, signed NaN, zero/subnormal, forced target, prefix masks passed\n";
  return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
