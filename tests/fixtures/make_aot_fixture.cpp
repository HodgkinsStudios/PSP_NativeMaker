// Original synthetic ELF, no game data or external SDK required.
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
int main(int argc,char **argv){
    if(argc!=2 && argc!=3)return 2;
    const bool loop=argc==3&&std::string(argv[2])=="--loop";
    const bool callback=argc==3&&std::string(argv[2])=="--callback";
    const bool logical=argc==3&&std::string(argv[2])=="--logical";
    const bool jr_loop=argc==3&&std::string(argv[2])=="--jr-loop";
    const bool vfpu_cross=argc==3&&std::string(argv[2])=="--vfpu-cross";
    const bool vfpu_sign=argc==3&&std::string(argv[2])=="--vfpu-sign";
    const std::uint32_t base=argc==3&&!loop&&!callback&&!logical&&!jr_loop&&!vfpu_cross&&!vfpu_sign?static_cast<std::uint32_t>(std::stoul(argv[2],nullptr,0)):0x08804000u;
    std::array<std::uint8_t,0xa0> bytes{};
    auto put=[&](unsigned pos,std::uint32_t v,unsigned n){for(unsigned i=0;i<n;++i)bytes[pos+i]=static_cast<std::uint8_t>(v>>(8*i));};
    bytes[0]=0x7f;bytes[1]='E';bytes[2]='L';bytes[3]='F';bytes[4]=bytes[5]=bytes[6]=1;
    put(16,2,2);put(18,8,2);put(20,1,4);put(24,base,4);put(28,52,4);put(40,52,2);put(42,32,2);put(44,1,2);put(46,40,2);
    put(52,1,4);put(56,0x80,4);put(60,base,4);put(64,base,4);put(68,32,4);put(72,32,4);put(76,5,4);put(80,16,4);
    // addiu t0,zero,1; beq t0,t0,target; addiu t0,t0,2 (delay);
    // addiu v0,zero,99 (skipped); addu v0,t0,t0; sw v0,0(a0); jr ra; addiu v0,v0,1.
    const std::uint32_t code[]={0x24080001,0x11080002,0x25080002,0x24020063,0x01081021,0xac820000,0x03e00008,0x24420001};
    // Infinite native branch loop increments t0 in the delay slot.
    const std::uint32_t loop_code[]={0x24080000,0x1000ffff,0x25080001,0,0,0,0,0};
    // Callback: record the count, argument and common pointer; clobber s0 and return 0.
    const std::uint32_t cb_code[]={0xacc40000,0xacc50004,0xacc60008,0x24101234,0x24080037,0x44880000,0x03e00008,0x00001021};
    // JAL and JR cross physical segments but remain in a single logical unit.
    // The caller's return PC is 0x0880400c; s0 points to a host exit sentinel.
    const std::uint32_t logical_code[]={0x24080001,0x0e201006,0x25080002,0x24420003,0x02000008,0xac820000,0x03e00008,0x25020004};
    // Both arms are statically discovered; alternate via guest register
    // targets with an increment in each JR delay slot. This stresses the
    // original per-logical-dispatch 2048 local-transfer limit.
    const std::uint32_t jr_loop_code[]={0x10000003,0,0x02400008,0x25080001,0x02200008,0x25080001,0,0};
    const std::uint32_t cross_code[]={0x66848088,0x6704008c,0x03e00008,0,0,0,0,0};
    // Separate Q and P procedures; the direct JAL source identifies the second entry statically.
    const std::uint32_t sign_code[]={0xd04a8084,0x03e00008,0,0xd04a0084,0x03e00008,0,0x0e201003,0};
    for(unsigned i=0;i<8;++i)put(0x80+4*i,vfpu_sign?sign_code[i]:vfpu_cross?cross_code[i]:jr_loop?jr_loop_code[i]:logical?logical_code[i]:callback?cb_code[i]:loop?loop_code[i]:code[i],4);
    std::ofstream out(argv[1],std::ios::binary);out.write(reinterpret_cast<const char *>(bytes.data()),bytes.size());return out?0:1;
}
