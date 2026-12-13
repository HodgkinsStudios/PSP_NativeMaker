#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_prx_importer {void register_generated_functions(Runtime &);}
namespace psprecomp::module_prx_provider {void register_generated_functions(Runtime &);}
using namespace psprecomp;
using namespace psp_nativemaker;
namespace {void check(bool value,const char *what){if(!value)throw std::runtime_error(what);}}
int main(int argc,char **argv){if(argc!=3)return 2;try{
    Runtime rt; ModuleLoader loader(rt);
    auto importer=Elf32Image::from_file(argv[1]),provider=Elf32Image::from_file(argv[2]);
    constexpr std::uint32_t a=0x08804000,b=0x08904000,stack=0x08a20000;
    check(importer.is_psp_prx()&&provider.is_psp_prx(),"PRX type");
    loader.load("importer",importer,sha256_file(argv[1]),a);
    module_prx_importer::register_generated_functions(rt);
    auto clock=install_system_clock(rt);auto sync=install_sync_objects(rt);auto scheduler=install_scheduler(rt,clock,sync,0x08a00000,0x08a10000);
    auto missing=loader.link_imports();check(!missing.installed&&missing.imports.size()==2&&missing.imports[0].status==ImportLinkStatus::Missing,"missing native report");
    loader.load("provider",provider,sha256_file(argv[2]),b);
    auto absent=loader.link_imports();check(!absent.installed&&absent.imports[0].status==ImportLinkStatus::MissingAot,"provider must be generated");
    module_prx_provider::register_generated_functions(rt);
    rt.register_hle("FixtureHle",0xaabbccdd,[](auto &,auto &c){c.set_gpr(2,c.gpr[4]*2);});
    // Native export must win over same-key HLE, not call a host substitution.
    rt.register_hle("FixtureNative",0x1234abcd,[](auto &,auto &c){c.set_gpr(2,0xbad);});
    auto report=loader.link_imports();check(report.installed&&report.imports.size()==3,"install complete link");
    check(report.imports[0].status==ImportLinkStatus::Native&&report.imports[0].target==b&&report.imports[0].provider=="provider","native report");
    check(report.imports[1].status==ImportLinkStatus::Hle&&report.imports[2].status==ImportLinkStatus::Hle,"HLE report");
    // Two simultaneous actual AOT callers cross into provider, block for delay,
    // and resume with independent stacks, arguments, and GP.
    AllegrexContext c{};c.pc=a;c.set_gpr(31,0xfffffff0u);c.set_gpr(4,10);c.set_gpr(29,stack);c.set_gpr(28,0x12345678);
    auto first=scheduler->adopt(c,32);c.set_gpr(4,20);c.set_gpr(29,stack+0x1000);c.set_gpr(28,0x9abcdef0);auto second=scheduler->adopt(c,32);
    auto result=scheduler->run(200,8);if(result!=Scheduler::Result::Complete)std::cerr<<"PRX result "<<int(result)<<" "<<rt.stop_reason()<<"\n";check(result==Scheduler::Result::Complete,"native PRX dispatch");
    auto ca=scheduler->context(first),cb=scheduler->context(second);
    check(ca&&cb&&ca->gpr[2]==54&&cb->gpr[2]==84,"native and HLE returns");
    check(ca->gpr[28]==0x12345678&&cb->gpr[28]==0x9abcdef0&&ca->gpr[29]==stack&&cb->gpr[29]==stack+0x1000,"register and stack preservation");
    check(clock->now()>=5,"delay executed");
    // Competing named provider fails before replacing previous routes.
    loader.load("duplicate",provider,sha256_file(argv[2]),0x08b04000);
    auto conflict=loader.link_imports(true);check(!conflict.installed&&conflict.imports[0].status==ImportLinkStatus::Ambiguous,"duplicate provider rejected");
    std::cout<<"Two relocated PRX modules linked by library/NID, two native threads blocked and returned through guest/HLE imports\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
