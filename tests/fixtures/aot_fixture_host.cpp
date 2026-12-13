#include "psprecomp/runtime.hpp"
#include "psprecomp/elf32.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psprecomp/sha256.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include <iostream>
namespace psprecomp {void register_generated_functions(Runtime &);}
int main(int argc,char **argv){
    if(argc!=2)return 2;
    try {
        psprecomp::Runtime r;
        auto elf=psprecomp::Elf32Image::from_file(argv[1]);
        psp_nativemaker::ModuleLoader loader(r);
        loader.load("fixture",elf,psprecomp::sha256_file(argv[1]));
        psprecomp::register_generated_functions(r);
        constexpr auto ret=0x08805000u, dest=0x08806000u;
        r.register_function(ret,[](auto &rt,auto &){rt.stop("synthetic complete");},"host sentinel");
        r.cpu().set_gpr(4,dest);r.cpu().set_gpr(31,ret);
        r.run(elf.runtime_entry(),100);
        if(r.stop_reason()!="synthetic complete" || r.cpu().gpr[2]!=7 || r.cpu().gpr[8]!=3 || r.memory().load32(dest)!=6){
            std::cerr<<r.stop_reason()<<" v0="<<r.cpu().gpr[2]<<" t0="<<r.cpu().gpr[8]<<" mem="<<r.memory().load32(dest)<<'\n';return 1;
        }
        psprecomp::Runtime scheduled;
        psp_nativemaker::ModuleLoader loader2(scheduled);
        loader2.load("fixture",elf,psprecomp::sha256_file(argv[1]));
        psprecomp::register_generated_functions(scheduled);
        auto clock=psp_nativemaker::install_system_clock(scheduled);
        auto sync=psp_nativemaker::install_sync_objects(scheduled);
        auto scheduler=psp_nativemaker::install_scheduler(scheduled,clock,sync,0x08900000,0x08910000);
        scheduled.register_function(ret,[](auto &rt,auto &c){c.set_gpr(4,0);rt.invoke_import("ThreadManForUser",0xAA73C935,c);},"thread exit");
        psprecomp::AllegrexContext c{};c.pc=elf.runtime_entry();c.gpr[4]=dest;c.gpr[31]=ret;
        auto a=scheduler->adopt(c,32);c.gpr[4]=dest+4;auto b=scheduler->adopt(c,32);
        using Result=psp_nativemaker::Scheduler::Result;
        if(scheduler->run(2,1)!=Result::Budget || scheduler->context(a)->pc!=elf.runtime_entry()+16 || scheduler->context(b)->pc!=elf.runtime_entry()+16 || scheduler->context(a)->gpr[8]!=3 || scheduler->context(b)->gpr[8]!=3 || scheduled.memory().load32(dest)!=0)throw std::runtime_error("AOT block yield failed");
        if(scheduler->run(20,1)!=Result::Complete || scheduled.memory().load32(dest)!=6 || scheduled.memory().load32(dest+4)!=6)throw std::runtime_error("AOT scheduled resume failed");
        std::cout<<"Generated native AOT executed: correct delay slots, registers, guest-memory writes and two interleaved AOT contexts\n";return 0;
    }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
