#include <cstdint>
#include <fstream>
#include <vector>
#include <stdexcept>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    constexpr std::uint32_t base = 0x08804000u, file = 0x80u, table = 0x80u;
    std::vector<std::uint8_t> bytes(0x360u, 0u);
    auto put = [&](std::size_t off, std::uint32_t word, unsigned size = 4) {
        for (unsigned j = 0; j < size; ++j) bytes.at(off+j) = static_cast<std::uint8_t>(word >> (8*j));
    };
    bytes[0]=0x7f; bytes[1]='E'; bytes[2]='L'; bytes[3]='F'; bytes[4]=1; bytes[5]=1; bytes[6]=1;
    put(16,2,2); put(18,8,2); put(20,1); put(24,base); put(28,52); put(32,0x180);
    put(40,52,2); put(42,32,2); put(44,1,2); put(46,40,2); put(48,5,2); put(50,4,2);
    put(52,1); put(56,file); put(60,base); put(64,base); put(68,0x90); put(72,0x90); put(76,5); put(80,16);
    put(file,0x3c080880u); // lui t0, 0x0880
    put(file+4,0x8d094080u); // lw t1, 0x4080(t0)
    put(file+8,0x01200008u); // jr t1
    put(file+12,0u);
    std::size_t pc=file+0x20;
    for (const auto fn : {0x1cu,0x1du,0x2eu,0x2fu}) {
        put(pc,0x00850000u|fn);pc+=4; // signed/unsigned multiply add/sub a0,a1
        put(pc,0x00004010);pc+=4; // mfhi t0
        put(pc,0x00004812);pc+=4; // mflo t1
        const auto index=(pc-(file+0x20)-12)/20;
        put(pc,0xacc80000u+static_cast<std::uint32_t>(index*8));pc+=4;
        put(pc,0xacc90004u+static_cast<std::uint32_t>(index*8));pc+=4;
    }
    put(pc,0x03e00008);pc+=4; put(pc,0u);
    // Leaf thunk reached only through a dynamic pointer; no materialized
    // address or direct JAL in the guest text, and no mapped table pointer.
    put(file+0x78,0x03e00008); put(file+0x7c,0x2402002a);
    put(file+0x10,0x00e00008); put(file+0x14,0u); // jr a3
    put(file+table,base+0x20);
    put(file+table+4,base+table); // data address must not become code
    put(file+table+8,base+0x21); // unaligned pointer
    const auto section = [&](std::size_t off,std::uint32_t flags,std::uint32_t addr,std::uint32_t f,std::uint32_t sz){
        put(off+4,1);put(off+8,flags);put(off+12,addr);put(off+16,f);put(off+20,sz);put(off+32,4);
    };
    section(0x1a8,6,base,file,table);
    section(0x1d0,2,base+table,file+table,0x10);
    // Non-loaded GNU .pdr and shstrtab, with 2 valid entry descriptors,
    // one malformed register descriptor and an address in mapped data.
    const auto pdr=0x280u;
    put(pdr,base+0x78); put(pdr+24,29); put(pdr+28,31);
    put(pdr+32,base+0x10); put(pdr+56,29); put(pdr+60,31);
    put(pdr+64,base+0x18); put(pdr+88,32); put(pdr+92,31);
    put(pdr+96,base+table); put(pdr+120,29); put(pdr+124,31);
    section(0x1f8,0,0,pdr,128); put(0x1f8,1); // .pdr
    const char names[]="\0.pdr\0.shstrtab\0";
    for (std::size_t i=0;i<sizeof(names);++i) bytes[0x300+i]=names[i];
    section(0x220,0,0,0x300,sizeof(names)); put(0x220,6); put(0x224,3);
    std::ofstream out(argv[1],std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    return out ? 0 : 1;
}
