#include "psprecomp/runtime.hpp"
#include "psprecomp/elf32.hpp"
#include "psprecomp/decoder.hpp"
#include "psprecomp/program_analysis.hpp"
#include <array>
#include <bit>
#include <iostream>
#include <stdexcept>
namespace psprecomp::module_fixed_table {void register_generated_functions(Runtime &);}
using namespace psprecomp;
int main(int argc,char **argv) {
    if(argc!=2)return 2;
    try {
        const auto elf=Elf32Image::from_file(argv[1]);
        constexpr std::uint32_t output=0x08806000u,ret=0x08807000u;
        struct Case { std::uint32_t a,b; std::uint64_t acc;};
        const std::array cases{
            Case{0xfffffffdu,5,0x0000000200000001ull},
            Case{0xffffffffu,0xffffffffu,0xffffffffffffffffull},
            Case{0x80000000u,0x80000000u,0x7fffffffffffffffull},
            Case{0u,0xffffffffu,0x8123456789abcdefull},
            Case{1u,1u,0xffffffffull}};
        const std::array kinds{OpcodeKind::Madd,OpcodeKind::Maddu,OpcodeKind::Msub,OpcodeKind::Msubu};
        const std::array opcodes{0x1cu,0x1du,0x2eu,0x2fu};
        for(std::size_t i=0;i<opcodes.size();++i)
            if(decode_allegrex(0x00850000u|opcodes[i]).kind!=kinds[i])throw std::runtime_error("MAC decode");
        for(const auto &v:cases) {
            Runtime r; (void)elf.load_and_relocate(r.memory());
            module_fixed_table::register_generated_functions(r);
            r.register_function(ret,[](auto&rt,auto&){rt.stop("synthetic complete");},"sentinel");
            r.cpu().gpr[4]=v.a;r.cpu().gpr[5]=v.b;r.cpu().gpr[6]=output;r.cpu().gpr[31]=ret;
            r.cpu().hi=static_cast<std::uint32_t>(v.acc>>32u);r.cpu().lo=static_cast<std::uint32_t>(v.acc);
            r.run(elf.runtime_entry(),100);
            if(r.stop_reason()!="synthetic complete")throw std::runtime_error(r.stop_reason());
            const auto s=static_cast<std::uint64_t>(static_cast<std::int64_t>(std::bit_cast<std::int32_t>(v.a))*std::bit_cast<std::int32_t>(v.b));
            const auto u=static_cast<std::uint64_t>(v.a)*v.b;
            const std::array expected{v.acc+s,v.acc+s+u,v.acc+u,v.acc};
            for(std::size_t i=0;i<expected.size();++i) {
                const auto value=(static_cast<std::uint64_t>(r.memory().load32(output+static_cast<std::uint32_t>(8*i)))<<32u)
                    |r.memory().load32(output+static_cast<std::uint32_t>(8*i+4));
                if(value!=expected[i])throw std::runtime_error("AOT HI:LO MAC result mismatch");
            }
        }
        Runtime r;
        (void)elf.load_and_relocate(r.memory());
        auto analyzed=analyze_program(elf,r.memory(),kDefaultPspUserLoadBase);
        constexpr auto entry=0x08804010u,thunk=0x08804078u;
        if(analyzed.seeds.at(entry)!="fixed_pdr_entry"||analyzed.seeds.at(thunk)!="fixed_pdr_entry"
           ||analyzed.seeds.contains(0x08804018u)||analyzed.seeds.contains(0x08804080u))
            throw std::runtime_error("PDR seed validation");
        module_fixed_table::register_generated_functions(r);
        r.register_function(ret,[](auto&rt,auto&){rt.stop("synthetic complete");},"sentinel");
        r.cpu().gpr[7]=thunk;r.cpu().gpr[31]=ret;
        r.run(entry,100);
        if(r.stop_reason()!="synthetic complete"||r.cpu().gpr[2]!=42)
            throw std::runtime_error("PDR indirect entry execution");
        std::cout<<"Static fixed-ELF indirect jump table, PDR thunk and four HI:LO MAC operations passed\n";
        return 0;
    }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
