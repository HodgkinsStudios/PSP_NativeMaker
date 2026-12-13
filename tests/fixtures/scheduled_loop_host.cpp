#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
namespace psprecomp::module_loop {void register_generated_functions(Runtime &);}
int main(int argc,char **argv){if(argc!=2)return 2;try{
    psprecomp::Runtime rt;auto elf=psprecomp::Elf32Image::from_file(argv[1]);psp_nativemaker::ModuleLoader loader(rt);loader.load("loop",elf,psprecomp::sha256_file(argv[1]));psprecomp::module_loop::register_generated_functions(rt);
    auto c=psp_nativemaker::install_system_clock(rt);auto y=psp_nativemaker::install_sync_objects(rt);auto s=psp_nativemaker::install_scheduler(rt,c,y,0x08900000,0x08910000);
    psprecomp::AllegrexContext ctx{};ctx.pc=elf.runtime_entry();auto a=s->adopt(ctx,32),b=s->adopt(ctx,32);using R=psp_nativemaker::Scheduler::Result;
    if(s->run(4,8)!=R::Budget || s->context(a)->gpr[8]!=15 || s->context(b)->gpr[8]!=15 || s->context(a)->pc!=elf.runtime_entry()+4 || s->context(b)->pc!=elf.runtime_entry()+4 || c->now()!=4){std::cerr<<"loop quantum counts "<<s->context(a)->gpr[8]<<' '<<s->context(b)->gpr[8]<<'\n';return 1;}
    std::cout<<"Two infinite generated AOT loops yielded fairly at delay-slot-safe basic block boundaries\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
