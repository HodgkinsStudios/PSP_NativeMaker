#include "psp_nativemaker/partition.hpp"
#include "psp_nativemaker/clock.hpp"
#include "psp_nativemaker/io.hpp"
#include "psp_nativemaker/sync.hpp"
#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/display.hpp"
#include "psp_nativemaker/controller.hpp"
#include "psp_nativemaker/ge.hpp"
#include "psp_nativemaker/audio.hpp"
#include "psp_nativemaker/sas.hpp"
#include "psp_nativemaker/atrac.hpp"
#include "psp_nativemaker/mpeg.hpp"
#include "psp_nativemaker/umd.hpp"
#include "psp_nativemaker/firmware.hpp"
#include "psp_nativemaker/utility_dialogs.hpp"
#include "psp_nativemaker/network.hpp"
#include "psp_nativemaker/inet.hpp"
#include "psp_nativemaker/apctl.hpp"
#include "psp_nativemaker/interrupts.hpp"
#include "psp_nativemaker/module_loader.hpp"
#include "psp_nativemaker/module_manager.hpp"
#include "psprecomp/sha256.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/common.hpp"
#include <iostream>
#include <set>
int main(int argc,char **argv) {
    if(argc<2 || argc>4) {std::cerr<<"Usage: psp_import_audit <decrypted ELF/PRX> [load_base] [32|64]\n";return 2;}
    try {
        auto base=argc>=3?std::stoul(argv[2],nullptr,0):psprecomp::kDefaultPspUserLoadBase;
        auto ram=argc>=4?std::stoul(argv[3]):32;
        if(base>0xfffffffful || (ram!=32 && ram!=64)) throw std::runtime_error("Invalid load base or RAM model");
        psprecomp::Runtime rt(static_cast<std::uint32_t>(ram*1024*1024));
        // Coverage probe only: never execute this image or allocate from this illustrative range.
        psp_nativemaker::install_user_partition(rt,0x08800000,0x08900000);
        auto clock=psp_nativemaker::install_system_clock(rt);
        auto sync=psp_nativemaker::install_sync_objects(rt);
        auto scheduler=psp_nativemaker::install_scheduler(rt,clock,sync,0x08900000,0x08a00000);
        psp_nativemaker::install_display(rt,clock,scheduler);
        psp_nativemaker::install_controller(rt,clock,scheduler);
        psp_nativemaker::install_ge(rt,clock,scheduler);
        psp_nativemaker::install_audio(rt,clock,scheduler);
        psp_nativemaker::install_sas(rt,clock,scheduler);
        // Report experimental ATRAC API registration; decoding requires explicit host backend.
        psp_nativemaker::install_atrac(rt);
        psp_nativemaker::install_mpeg(rt,scheduler);
        psp_nativemaker::install_umd(rt,clock,scheduler);
        psp_nativemaker::install_firmware(rt,clock);
        psp_nativemaker::install_utility_dialogs(rt,clock);
        psp_nativemaker::install_network(rt,{}, {}, {},scheduler);
        psp_nativemaker::install_inet(rt);
        psp_nativemaker::install_apctl(rt,scheduler);
        psp_nativemaker::install_interrupts(rt,scheduler,true);
#ifdef PSP_NATIVEMAKER_POSIX_IO
        auto io=psp_nativemaker::install_device_io(rt);
        psp_nativemaker::install_async_device_io(rt,io,scheduler,clock);
#endif
        auto elf=psprecomp::Elf32Image::from_file(argv[1]);
        auto loader=std::make_shared<psp_nativemaker::ModuleLoader>(rt);
        psp_nativemaker::install_module_manager(rt,scheduler,loader);
        const auto &module=loader->load("audit",elf,psprecomp::sha256_file(argv[1]),static_cast<std::uint32_t>(base));
        if(!module.has_module_info){std::cerr<<"No PSP module information located; import coverage unknown\n";return 2;}
        std::set<std::pair<std::string,std::uint32_t>> seen;unsigned registered=0,missing=0;
        std::cout<<"status\tlibrary\tnid\tsymbol\n";
        for(auto &i:module.imports) if(seen.emplace(i.library,i.nid).second) {
            bool available=rt.has_hle(i.library,i.nid);available?++registered:++missing;
            std::cout<<(available?"experimental":"missing")<<'\t'<<i.library<<'\t'<<psprecomp::hex32(i.nid)<<'\t'<<rt.nids().resolve(i.library,i.nid).value_or("unknown")<<'\n';
        }
        std::cerr<<registered<<" experimental bindings, "<<missing<<" missing; registered is not hardware-verified\n";
        if(seen.empty()) {std::cerr<<"No imports found; scan completeness not established\n";return 2;}
        return missing?1:0;
    }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 2;}
}
