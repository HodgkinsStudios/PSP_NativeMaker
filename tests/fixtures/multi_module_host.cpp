#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
namespace psprecomp::module_first {void register_generated_functions(Runtime &);}
namespace psprecomp::module_second {void register_generated_functions(Runtime &);}
int main(int argc,char**argv){
    if(argc!=3)return 2;
    try {
        psprecomp::Runtime rt;
        psp_nativemaker::ModuleLoader loader(rt);
        const auto a=psprecomp::Elf32Image::from_file(argv[1]),b=psprecomp::Elf32Image::from_file(argv[2]);
        const auto ah=psprecomp::sha256_file(argv[1]),bh=psprecomp::sha256_file(argv[2]);
        auto reject=[&](auto f){try{f();}catch(const std::exception &){return true;}return false;};
        if(!reject([&]{loader.load("bad",a,"wrong hash");}) || rt.memory().load32(a.entry())!=0)return 1;
        loader.reserve(0x08810000,0x08820000);
        loader.load("first",a,ah);
        if(!reject([&]{loader.load("overlap",a,ah);}) || !reject([&]{loader.load("first",b,bh);}))return 1;
        loader.load("second",b,bh);
        if(loader.modules().size()!=2 || rt.memory().load32(a.entry())!=0x24080001u || rt.memory().load32(b.entry())!=0x24080001u)return 1;
        psprecomp::module_first::register_generated_functions(rt);
        psprecomp::module_second::register_generated_functions(rt);
        // Chain module A's return directly into module B; final return must be redirected by a host bridge.
        const auto bridge=0x08830000u, done=0x08831000u, dest=0x08832000u;
        rt.register_function(bridge,[](auto &,auto &c){c.set_gpr(31,0x08831000u);c.set_gpr(4,0x08832004u);c.pc=0x08904000u;},"bridge");
        rt.register_function(done,[](auto &r,auto &){r.stop("done");},"done");
        rt.cpu().set_gpr(31,bridge);rt.cpu().set_gpr(4,dest);rt.run(a.entry(),100);
        if(rt.stop_reason()!="done" || rt.memory().load32(dest)!=6 || rt.memory().load32(dest+4)!=6 || rt.cpu().gpr[2]!=7){std::cerr<<rt.stop_reason()<<'\n';return 1;}
        std::cout<<"Two independently generated native modules executed; strict loader hash, overlap and identity checks passed\n";
    }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
