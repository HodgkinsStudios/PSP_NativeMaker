#include "psp_nativemaker/partition.hpp"
#include "psp_nativemaker/clock.hpp"
#include <iostream>
#include "psprecomp/sha256.hpp"
#include <stdexcept>
using namespace psp_nativemaker;
void check(bool b,const char *s){if(!b)throw std::runtime_error(s);}
int main(){try {
    {std::vector<std::uint8_t> bytes(0,0x61);check(psprecomp::sha256_bytes(bytes.data(),bytes.size())=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","SHA-256 length 0");}
    {std::vector<std::uint8_t> bytes(55,0x61);check(psprecomp::sha256_bytes(bytes.data(),bytes.size())=="9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318","SHA-256 length 55");}
    {std::vector<std::uint8_t> bytes(56,0x61);check(psprecomp::sha256_bytes(bytes.data(),bytes.size())=="b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a","SHA-256 length 56");}
    {std::vector<std::uint8_t> bytes(64,0x61);check(psprecomp::sha256_bytes(bytes.data(),bytes.size())=="ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb","SHA-256 length 64");}
    {std::vector<std::uint8_t> bytes(1048577,0x61);check(psprecomp::sha256_bytes(bytes.data(),bytes.size())=="4a3f0c0c213adea174f9a3d4c13177315b588bdb2e9c1012d3d0bf0453ca0f6a","SHA-256 length 1048577");}
    // Independent coherence observer ownership, page sets and suppression depth.
    {
        psprecomp::GuestMemory a,b;
        unsigned x=0,y=0;
        auto cb=[](void *u,bool,std::uint32_t,std::size_t) noexcept{++*static_cast<unsigned*>(u);};
        a.set_vram_access_observer(cb,&x); b.set_vram_access_observer(cb,&y);
        a.watch_vram_range(0x04000000,4);b.watch_vram_range(0x04001000,4);
        a.store32(0x04000000,1);b.store32(0x04001000,2);
        check(x==1 && y==1,"independent VRAM observer");
        a.begin_vram_internal_access();a.store32(0x04000000,3);b.store32(0x04001000,4);a.end_vram_internal_access();
        check(x==1 && y==2,"instance-local suppression");
        a.clear_vram_watch_ranges();b.store32(0x04001000,5);a.store32(0x04000000,6);
        check(x==1 && y==3,"instance-local watch clearing");
        b.set_vram_access_observer(nullptr,nullptr);a.watch_vram_range(0x04000000,4);a.store32(0x04000000,7);
        check(x==2 && y==3,"instance-local detach");
    }
    Partition p(0x08810000,0x08820000);
    auto low=p.allocate(1,Allocation::Low);auto high=p.allocate(257,Allocation::High);
    check(low && p.block(*low)->address==0x08810000 && p.block(*low)->size==256,"low");
    check(high && p.block(*high)->address==0x0881fe00,"high");
    auto fixed=p.allocate(512,Allocation::Fixed,0x08818000);check(fixed && !p.allocate(1,Allocation::Fixed,0x08818000),"fixed overlap");
    auto aligned=p.allocate(256,Allocation::LowAligned,4096);check(aligned && p.block(*aligned)->address==0x08811000,"alignment");
    auto ha=p.allocate(256,Allocation::HighAligned,4096);check(ha && p.block(*ha)->address==0x0881f000,"high alignment");
    check(!p.allocate(0xffffffff,Allocation::Low) && !p.allocate(0,Allocation::Low) && !p.allocate(1,Allocation::LowAligned,3),"invalid requests");
    for(auto id:{*low,*high,*fixed,*aligned,*ha})check(p.release(id),"release");
    check(!p.release(*low) && p.max_free()==65536 && p.total_free()==65536,"coalescing");
    psprecomp::Runtime a,b;
    auto clock_a=install_system_clock(a),clock_b=install_system_clock(b);
    clock_a->advance(0x100000001ull);
    a.invoke_import("ThreadManForUser",0x82BC5777u,a.cpu());
    check(a.cpu().gpr[2]==1 && a.cpu().gpr[3]==1 && clock_b->now()==0,"wide clock and isolation");
    a.invoke_import("ThreadManForUser",0x369ED59Du,a.cpu());check(a.cpu().gpr[2]==1,"low clock wrap");
    a.cpu().set_gpr(4,0x08801000);a.invoke_import("ThreadManForUser",0xDB738F35u,a.cpu());
    check(a.cpu().gpr[2]==0 && a.memory().load32(0x08801000)==1 && a.memory().load32(0x08801004)==1,"clock pointer output");
    a.cpu().set_gpr(4,0x08801000);a.cpu().set_gpr(5,0x08801008);a.cpu().set_gpr(6,0x0880100c);
    a.invoke_import("ThreadManForUser",0xBA6B92E2u,a.cpu());
    check(a.memory().load32(0x08801008)==4294 && a.memory().load32(0x0880100c)==967297,"clock conversion");
    a.cpu().set_gpr(4,123);a.cpu().set_gpr(5,0x08801000);a.invoke_import("ThreadManForUser",0x110DEC9Au,a.cpu());
    check(a.memory().load32(0x08801000)==123 && a.memory().load32(0x08801004)==0,"microseconds to clock");
    a.cpu().set_gpr(4,0xffffffffu);a.invoke_import("ThreadManForUser",0xC8CD158Cu,a.cpu());check(a.cpu().gpr[2]==0xffffffffu && a.cpu().gpr[3]==0,"wide unsigned conversion");
    a.cpu().set_gpr(4,0x10000001u);a.cpu().set_gpr(5,1);a.cpu().set_gpr(6,0x08801008);a.cpu().set_gpr(7,0x0880100c);a.invoke_import("ThreadManForUser",0xE1619D7Cu,a.cpu());
    check(a.memory().load32(0x08801008)==4563 && a.memory().load32(0x0880100c)==402753,"wide conversion");
    a.cpu().set_gpr(4,0);a.invoke_import("ThreadManForUser",0xDB738F35u,a.cpu());check(a.cpu().gpr[2]==0x800200D3u,"clock rejects null pointer");
    auto sa=install_user_partition(a,0x08810000,0x08820000); auto sb=install_user_partition(b,0x08810000,0x08820000);
    auto &c=a.cpu();c.set_gpr(4,2);c.set_gpr(6,0);c.set_gpr(7,300);
    a.invoke_import("SysMemUserForUser",0x237DBD4F,c); auto uid=c.gpr[2];
    check(sa->block(uid).has_value() && !sb->block(uid),"runtime state isolation");
    c.set_gpr(4,uid);a.invoke_import("SysMemUserForUser",0x9D9A5BA1,c);check(c.gpr[2]==0x08810000,"head address");
    a.invoke_import("SysMemUserForUser",0xF919F628,c);check(c.gpr[2]==65024,"free memory");
    c.set_gpr(4,uid);a.invoke_import("SysMemUserForUser",0xB6D61D02,c);check(c.gpr[2]==0 && sa->total_free()==65536,"HLE free");
    a.register_hle("ModuleA",1,[](auto &,auto &c){c.set_gpr(2,11);});
    a.register_hle("ModuleB",1,[](auto &,auto &c){c.set_gpr(2,22);});
    a.register_hle("ModuleB",2,[](auto &,auto &c){c.set_gpr(2,33);});
    a.invoke_import_cached(0,"ModuleA",1,c);check(c.gpr[2]==11,"first module slot");
    a.invoke_import_cached(0,"ModuleB",1,c);check(c.gpr[2]==22,"same slot distinct library");
    a.invoke_import_cached(0,"ModuleB",2,c);check(c.gpr[2]==33,"same slot distinct NID");
    a.invoke_import_cached(0,"ModuleA",1,c);check(c.gpr[2]==11,"return to first module");
    a.register_hle("ModuleA",1,[](auto &,auto &c){c.set_gpr(2,44);});
    a.invoke_import_cached(0,"ModuleA",1,c);check(c.gpr[2]==44,"binding replacement");
    b.register_hle("ModuleB",1,[](auto &,auto &c){c.set_gpr(2,55);});
    b.invoke_import_cached(0,"ModuleB",1,b.cpu());check(b.cpu().gpr[2]==55,"cache per instance");
    check(!a.has_hle("Missing",1),"no fallback");a.invoke_import_cached(0,"Missing",1,c);check(a.stopped() && a.stop_reason().find("Missing HLE import")!=std::string::npos,"strict import failure");
    check(!b.stopped(),"runtime stop isolation");
    std::cout<<"NativeMaker partition and import checks passed\n";return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
