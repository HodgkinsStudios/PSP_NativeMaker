#include "psprecomp/runtime.hpp"
#include "psprecomp/elf32.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
namespace psprecomp {void register_generated_functions(Runtime &);}
int main(int argc,char **argv){
 if(argc!=2)return 2;
 try {
  for(bool prefix:{false,true}){
   psprecomp::Runtime r;auto elf=psprecomp::Elf32Image::from_file(argv[1]);
   psp_nativemaker::ModuleLoader loader(r);loader.load("cross",elf,psprecomp::sha256_file(argv[1]));
   psprecomp::register_generated_functions(r);
   constexpr auto ret=0x08805000u;
   r.register_function(ret,[](auto &rt,auto &){rt.stop("complete");},"sentinel");
   auto &c=r.cpu(); c.set_gpr(31,ret);
   float s[]={2,3,5},t[]={7,11,13},old[]={99,99,99};
   c.write_vfpu_vector(s,0,3);c.write_vfpu_vector(t,4,3);c.write_vfpu_vector(old,8,3);
   if(prefix){c.vfpu_ctrl[0]=0x10000|0xff;c.vfpu_ctrl[1]=0xff;c.vfpu_ctrl[2]=(1<<9)|(1<<4);}
   r.run(elf.runtime_entry(),100);
   float v[4]{},det[1]{}; c.read_vfpu_vector(v,8,3);c.read_vfpu_vector(det,12,1);
   if(r.stop_reason()!="complete"||v[0]!=(prefix?-39.f:39.f)||v[1]!=(prefix?99.f:35.f)||v[2]!=(prefix?1.f:22.f)||det[0]!=1.f||c.vfpu_ctrl[0]!=0xe4||c.vfpu_ctrl[1]!=0xe4||c.vfpu_ctrl[2]!=0){
    std::cerr<<r.stop_reason()<<" cross="<<v[0]<<','<<v[1]<<','<<v[2]<<" det="<<det[0]<<'\n';return 1;
   }
  }
  std::cout<<"VCRS/VDET native AOT: forced swizzles, negation, masking, saturation, prefix consumption passed\n";
  return 0;
 }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
