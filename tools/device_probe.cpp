#include "psp_nativemaker/io.hpp"
#include "psprecomp/sha256.hpp"
#include <iostream>
#include <vector>
// Read-only integration diagnostic. No title names, data or paths compiled in.
int main(int argc,char **argv){
    if(argc!=5){std::cerr<<"Usage: psp_device_probe <device> <host-root> <guest-path> <expected-sha256>\n";return 2;}
    try{
        psprecomp::Runtime rt;auto io=psp_nativemaker::install_device_io(rt);io->mount(argv[1],argv[2]);auto &c=rt.cpu();auto &m=rt.memory();
        constexpr std::uint32_t path=0x08800000,buf=0x08801000,chunk=65536;std::string str(argv[3]);if(str.size()>=1024)throw std::runtime_error("path too long");
        for(std::size_t j=0;j<=str.size();++j)m.store8(path+static_cast<std::uint32_t>(j),static_cast<std::uint8_t>(str.c_str()[j]));
        c.set_gpr(4,path);c.set_gpr(5,1);c.set_gpr(6,0);rt.invoke_import("IoFileMgrForUser",0x109F50BC,c);auto fd=c.gpr[2];if(fd>=64)throw std::runtime_error("open failed");
        std::vector<std::uint8_t> bytes;
        for(;;){c.set_gpr(4,fd);c.set_gpr(5,buf);c.set_gpr(6,chunk);rt.invoke_import("IoFileMgrForUser",0x6A638D83,c);auto n=c.gpr[2];if(n>chunk)throw std::runtime_error("read failed");if(!n)break;
            auto at=bytes.size();if(at+n>64u*1024u*1024u)throw std::runtime_error("probe limit 64 MiB");bytes.resize(at+n);m.copy_out(buf,std::span(bytes.data()+at,n));}
        c.set_gpr(4,fd);rt.invoke_import("IoFileMgrForUser",0x810C4BC3,c);if(c.gpr[2])throw std::runtime_error("close failed");
        auto hash=psprecomp::sha256_bytes(bytes.data(),bytes.size());std::cout<<"Read "<<bytes.size()<<" bytes through PSP HLE; SHA-256 "<<hash<<'\n';return hash==argv[4]?0:1;
    }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 2;}
}
