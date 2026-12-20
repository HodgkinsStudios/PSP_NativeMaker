#include "psp_nativemaker/scheduler.hpp"
#include "psp_nativemaker/partition.hpp"
#include <iostream>
#include <stdexcept>
using namespace psprecomp;
using namespace psp_nativemaker;
namespace {
constexpr unsigned entry=0x08804000,name=0x08805000,input=0x08806000,output=0x08807000,
    result=0x08808000,status=0x08808100,uidbuf=0x08808200,stack=0x08809000;
void check(bool b,const char*why){if(!b)throw std::runtime_error(why);}
unsigned call(Runtime&r,AllegrexContext&c,unsigned nid,unsigned a=0,unsigned b=0,unsigned d=0,unsigned e=0,unsigned f=0){
    c.gpr[4]=a;c.gpr[5]=b;c.gpr[6]=d;c.gpr[7]=e;c.gpr[8]=f;r.invoke_import("ThreadManForUser",nid,c);return c.gpr[2];
}
void fixture(Runtime&r,AllegrexContext&c){
    constexpr unsigned create=0x7c0dc2a0,send=0x884c9f90,recv=0xdf52098f,del=0xf0b7da1c,
        cancel=0x349b864d,refer=0x33be4024;
    auto&m=r.memory();m.store8(name,'P');m.store8(name+1,0);
    auto id=call(r,c,create,name,2,0x4000,8,0);
    check(id&&id<0x80000000,"create buffered pipe");
    check(call(r,c,0x57cf62dd,id)==7&&call(r,c,0x94416130,7,uidbuf,1,0)==1&&m.load32(uidbuf)==id,"pipe UID type/enumeration");
    auto free=[&](){m.store32(status,56);check(call(r,c,refer,id,status)==0&&m.load32(status+40)==8&&m.load32(status+36)==0x4000&&m.load8(status+4)=='P',"status ABI");return m.load32(status+44);};
    check(free()==8,"new pipe empty");
    for(unsigned i=0;i<6;++i)m.store8(input+i,i+1);
    check(call(r,c,send,id,input,6,0,result)==0&&m.load32(result)==6&&free()==2,"send bytes");
    check(call(r,c,recv,id,output,4,0,result)==0&&m.load32(result)==4&&free()==6,"receive first bytes");
    for(unsigned i=0;i<4;++i)check(m.load8(output+i)==i+1,"FIFO first bytes");
    for(unsigned i=0;i<6;++i)m.store8(input+i,10+i);
    check(call(r,c,send,id,input,6,0,result)==0&&free()==0,"wrapped send");
    m.store32(result,0x12345678);check(call(r,c,send,id,input,1,0,result)==0x800201b3&&m.load32(result)==0x12345678,"full pipe nonblocking");
    check(call(r,c,recv,id,output,8,0,result)==0&&free()==8&&m.load32(result)==8,"wrapped receive");
    check(m.load8(output)==5&&m.load8(output+1)==6,"ring head");
    for(unsigned i=0;i<6;++i)check(m.load8(output+2+i)==10+i,"ring wrap sequence");
    check(call(r,c,recv,id,output,1,0,result)==0x800201b4,"empty pipe");
    check(call(r,c,send,id,input,9,1,result)==0x800201bc,"oversize invalid");
    check(call(r,c,send,id,input,1,2,result)==0x80020195,"mode invalid");
    check(call(r,c,send,id,0,1,0,result)==0x800200d3&&free()==8,"buffer pointer invalid");
    check(call(r,c,send,id,input,1,0,1)==0x800200d3&&free()==8,"result pointer atomic");
    check(call(r,c,send,id,input,6,0,result)==0&&call(r,c,send,id,input,6,1,result)==0&&m.load32(result)==2&&free()==0,"ASAP partial send");
    check(call(r,c,recv,id,output,6,0,result)==0&&call(r,c,recv,id,output,6,1,result)==0&&m.load32(result)==2&&free()==8,"ASAP partial receive");
    check(call(r,c,send,id,input,2,0,0)==0,"optional result pointer");
    m.store32(result,0x12345678);check(call(r,c,recv,id,output,4,0,result)==0x800201b4&&m.load32(result)==0x12345678&&free()==8,"reference FULL receive partial consumption");
    check(call(r,c,send,id,input,3,0,0)==0&&call(r,c,cancel,id,result,result+4)==0&&m.load32(result)==0&&m.load32(result+4)==0&&free()==8,"cancel buffered bytes");
    check(call(r,c,del,id)==0&&call(r,c,send,id,input,1,0,result)==0x8002019e,"delete and stale id");
    auto direct=call(r,c,create,name,2,0,0,0);
    check(direct!=id&&direct<0x80000000,"zero-buffer pipe has real UID");
    check(call(r,c,send,direct,input,1,0,result)==0x800201b3&&call(r,c,recv,direct,output,1,1,result)==0x800201b4&&m.load32(result)==0,"no waiting peer");
    check(call(r,c,send,direct,0,0,0,result)==0&&m.load32(result)==0&&call(r,c,del,direct)==0,"zero length and delete");
    check(!r.has_hle("ThreadManForUser",0x876DBFADu),"blocking send must not be faked");
    c.pc=0xfffffff0u;
}
}
int main(){
    try{
        Runtime r;r.set_psp_eabi();
        auto partition=install_user_partition(r,0x08900000,0x08910000);
        auto clock=install_system_clock(r);auto sync=install_sync_objects(r);auto s=install_scheduler(r,clock,sync,partition);
        r.register_function(entry,fixture,"synthetic message pipe");
        AllegrexContext c{};c.pc=entry;c.gpr[29]=stack;c.gpr[31]=0xfffffff0;
        auto before=partition->total_free();s->adopt(c,32);
        check(s->run(8,1)==Scheduler::Result::Complete,"scheduled pipe test");
        check(partition->total_free()==before,"partition backing released");
        std::cout<<"Buffered message pipe FIFO, wraparound, poll modes, errors, UID and lifecycle passed\n";return 0;
    }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
