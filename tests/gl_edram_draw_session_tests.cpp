#include "psp_nativemaker/gl_edram_draw_session.hpp"
#include "psp_nativemaker/display.hpp"
#include "psp_nativemaker/ge.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
#include <thread>
#include <exception>
using namespace psp_nativemaker;
using namespace psprecomp;
constexpr unsigned B=GuestMemory::kVramPhysicalBase,S=GuestMemory::kVramSize,P=GuestMemory::kEdramPageSize;
void check(bool b,const char*why){if(!b)throw std::runtime_error(why);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("expected fault");}
struct Draw{unsigned at,stride;unsigned z_at=0,z_stride=0;std::array<std::uint32_t,80> p{};std::vector<double> v=std::vector<double>(42);std::vector<std::uint32_t> texture;};
Draw make_draw(unsigned at,unsigned stride,unsigned x,unsigned y,unsigned w,unsigned h,unsigned variant){
    Draw a{at,stride};a.p[0]=x;a.p[1]=y;a.p[2]=w;a.p[3]=h;a.p[4]=1;a.p[5]=variant%2;a.p[6]=3;
    a.p[7]=(variant%3==0?0xff000000u:variant%3==1?0x0000ff00u:0u);a.p[10]=1;
    if(variant%4==1){a.p[27]=1;a.p[28]=2;a.p[29]=3;}
    if(variant%4==2){a.p[33]=1;a.p[34]=1;a.p[35]=0x89;a.p[36]=255;a.p[39]=4;a.p[40]=8;}
    if(variant%4==3){a.p[46]=1;a.p[47]=6;}
    for(unsigned i=0;i<3;++i){auto j=i*14;a.v[j]=x+(i==1?w:0);a.v[j+1]=y+(i==2?h:0);a.v[j+5]=1;
        a.v[j+6]=(variant*13+i*39)%256;a.v[j+7]=(variant*17+i*43)%256;a.v[j+8]=(variant*29+i*53)%256;a.v[j+9]=127+i*32;a.v[j+13]=255;}
    return a;
}
void oracle(GlComputeRaster& gl,const Draw& a,std::vector<std::uint8_t>& image){
    const auto n=std::size_t(a.p[2])*a.p[3];std::vector<std::uint32_t> color(n),depth(n,0x1234);std::array<std::uint32_t,1> tex{};
    for(unsigned y=0;y<a.p[3];++y){std::memcpy(color.data()+y*a.p[2],image.data()+a.at+y*a.stride,a.p[2]*4);
        if(a.p[8]||a.p[9])for(unsigned x=0;x<a.p[2];++x){auto z=a.z_at+y*a.z_stride+x*2;depth[y*a.p[2]+x]=image[z]|(unsigned(image[z+1])<<8);}}
    gl.run(a.p,a.v,color,depth,a.texture.empty()?std::span<const std::uint32_t>(tex):std::span<const std::uint32_t>(a.texture));
    for(unsigned y=0;y<a.p[3];++y){std::memcpy(image.data()+a.at+y*a.stride,color.data()+y*a.p[2],a.p[2]*4);
        if(a.p[9])for(unsigned x=0;x<a.p[2];++x){auto z=a.z_at+y*a.z_stride+x*2;auto v=depth[y*a.p[2]+x];image[z]=std::uint8_t(v);image[z+1]=std::uint8_t(v>>8);}}
}
int main(){try{
    std::mt19937 rng(9901);std::vector<std::uint8_t> initial(S),expected(S),actual(S),after_repeat;for(auto& b:initial)b=std::uint8_t(rng());expected=initial;
    std::vector<Draw> repeat,draws;for(unsigned i=0;i<101;++i)repeat.push_back(make_draw(P+64,64,3,7,16,16,i));
    for(unsigned i=0;i<128;++i){unsigned w=1+rng()%33,h=1+rng()%23,stride=4*(w+1+rng()%32),at=(rng()%(S/P-2))*P+4*(rng()%512);auto a=make_draw(at,stride,rng()%40,rng()%40,w,h,i);
        if(i%8==0){auto second=make_draw(at,stride,a.p[0],a.p[1],w,h,i+97);a.v.insert(a.v.end(),second.v.begin(),second.v.end());a.p[4]=2;}
        draws.push_back(std::move(a));}
    auto lcd=make_draw(0,512*4,0,0,32,16,0);std::vector<std::uint8_t> reads;
    std::vector<Draw> depth_draws;std::vector<std::uint8_t> depth_expected;
    for(unsigned i=0;i<96;++i){unsigned w=1+rng()%31,h=1+rng()%17;auto a=make_draw(0x90000+(i%12)*4096+4,4*(w+1),5,7,w,h,i);
        a.z_at=0x180000+(i%12)*4096+(i%2)*2;a.z_stride=2*(w+i%3);a.p[8]=(i%3!=0);a.p[9]=(i%3!=1);a.p[10]=(i/3)%8;
        for(unsigned j=0;j<3;++j)a.v[j*14+2]=double((i*1973+j*13007)%65536);
        depth_draws.push_back(std::move(a));}
    auto textured=[&](Draw a,unsigned i){a.p[11]=8;a.p[12]=8;a.p[13]=i%4;a.p[14]=i%2;a.p[15]=i%5;a.p[16]=i%2;a.p[17]=(i/2)%2;a.p[18]=0x00603f19;a.p[50]=(i%3?2:1);a.p[51]=std::array<unsigned,6>{0,1,4,5,6,7}[i%6];a.p[52]=i%3;a.p[53]=a.p[50]>1;
        auto bias=std::bit_cast<std::uint64_t>(double(i%5)*.5-1.0),slope=std::bit_cast<std::uint64_t>(2.0);a.p[54]=std::uint32_t(bias);a.p[55]=bias>>32;a.p[56]=std::uint32_t(slope);a.p[57]=slope>>32;a.p[58]=8|(8<<16);a.p[59]=0;a.p[60]=4|(4<<16);a.p[61]=64;
        a.texture.resize(a.p[50]==2?80:64);for(auto& tex:a.texture)tex=rng();for(unsigned j=0;j<3;++j){double q=0.75+j*.25;a.v[j*14+5]=q;a.v[j*14+3]=q*(j==1?20.0:-2.0);a.v[j*14+4]=q*(j==2?19.0:-1.0);}return a;};
    std::vector<Draw> tex_draws;std::vector<std::uint8_t> tex_expected;
    for(unsigned i=0;i<64;++i){auto a=depth_draws[i];if(i%2==0){a.p[8]=a.p[9]=0;a.z_at=a.z_stride=0;}tex_draws.push_back(textured(std::move(a),i));}
    auto feedback_src=make_draw(0x150000,32,0,0,8,8,9);auto feedback_dst=textured(make_draw(0x160000,64,0,0,16,16,11),0);feedback_dst.p[50]=1;feedback_dst.p[53]=0;
    {GlComputeRaster ref;for(auto& a:repeat)oracle(ref,a,expected);after_repeat=expected;
     for(unsigned i=0;i<draws.size();++i){auto& a=draws[i];if(i%5==0)expected[a.at+1]=std::uint8_t(i);oracle(ref,a,expected);if(i%7==0)reads.push_back(expected[a.at+2]);}oracle(ref,lcd,expected);depth_expected=expected;
     for(unsigned i=0;i<depth_draws.size();++i){auto& a=depth_draws[i];if(i%9==0)depth_expected[a.z_at+1]=std::uint8_t(i+31);oracle(ref,a,depth_expected);}tex_expected=depth_expected;
     for(auto& a:tex_draws)oracle(ref,a,tex_expected);
     oracle(ref,feedback_src,tex_expected);std::memcpy(feedback_dst.texture.data(),tex_expected.data()+feedback_src.at,64*4);oracle(ref,feedback_dst,tex_expected);}
    Runtime rt;auto clock=install_system_clock(rt);auto sync=install_sync_objects(rt);auto sched=install_scheduler(rt,clock,sync,0x09e00000,0x09f00000);auto display=install_display(rt,clock,sched);auto ge=install_ge(rt,clock,sched);
    auto& mem=rt.memory();mem.copy_in(B,initial);
    GlEdramDrawSession session(mem);auto sync_start=session.page_stats();
    for(auto& a:repeat){check(session.draw(B+a.at,a.stride,a.p,a.v),"synchronized draw accepted");mem.synchronize_edram();}
    auto sync_end=session.page_stats();check(sync_end.uploads-sync_start.uploads==101&&sync_end.readbacks-sync_start.readbacks==101,"101 synchronized page transfers");
    mem.copy_out(B,actual);check(actual==after_repeat,"synchronized direct draws parity");
    mem.copy_in(B,initial);auto start=session.page_stats();
    for(auto& a:repeat)check(session.draw(B+a.at,a.stride,a.p,a.v),"repeat accepted");
    check(mem.edram_dirty_pages()==1,"repeat one dirty page");
    // Serialized access on a thread without the owning GL context must fault,
    // retain the dirty page, and allow a later correct-thread readback.
    std::exception_ptr wrong_context;
    std::thread t([&]{try{(void)mem.load8(B+repeat[0].at);}catch(...){wrong_context=std::current_exception();}});t.join();
    check(bool(wrong_context)&&mem.edram_dirty_pages()==1,"context mismatch retains dirty data");
    auto mid=session.page_stats();
    check(mid.uploads-start.uploads==1&&mid.readbacks==start.readbacks,"101 draws retained device page");
    mem.copy_out(B,actual);check(actual==after_repeat,"101 direct draws whole EDRAM parity");auto end=session.page_stats();
    check(end.readbacks-start.readbacks==1,"single readback after repeated draws");
    check(session.raster_stats().download_bytes==0,"no compact framebuffer readbacks");
    unsigned r=0;for(unsigned i=0;i<draws.size();++i){auto& a=draws[i];auto alias=0x44600000u+a.at;if(i%5==0)mem.store8(alias+1,std::uint8_t(i));check(session.draw(alias,a.stride,a.p,a.v),"strided alias draw accepted");if(i%7==0)check(mem.load8(B+a.at+2)==reads[r++],"interleaved CPU read");}
    // Reject malformed layouts and unsupported states before reservation/seed.
    auto old=session.page_stats();auto dirty=mem.edram_dirty_pages();auto p=lcd.p;p[8]=1;
    check(!session.draw(B,lcd.stride,p,lcd.v),"depth rejected");p=lcd.p;p[11]=1;check(!session.draw(B,lcd.stride,p,lcd.v),"texture rejected");
    check(!session.draw(B+S-4,lcd.stride,lcd.p,lcd.v),"mirror crossing rejected");check(!session.draw(B,4,lcd.p,lcd.v),"overlap rejected");check(!session.draw(B+1,lcd.stride,lcd.p,lcd.v),"alignment rejected");
    check(!session.draw(0x08800000,lcd.stride,lcd.p,lcd.v),"RAM rejected");check(!session.draw(B,0xfffffffcu,lcd.p,lcd.v),"overflow rejected");
    check(session.page_stats().uploads==old.uploads&&session.page_stats().readbacks==old.readbacks&&mem.edram_dirty_pages()==dirty,"rejection before side effects");
    check(session.draw(B,lcd.stride,lcd.p,lcd.v),"LCD target draw accepted");auto frame=display->capture_rgba();
    for(unsigned y=0;y<272;++y)for(unsigned x=0;x<480;++x){auto i=(y*480+x)*4,j=(y*512+x)*4;for(unsigned k=0;k<3;++k)check(frame[i+k]==expected[j+k],"actual LCD scanout parity");check(frame[i+3]==255,"LCD alpha");}
    mem.copy_out(B,actual);check(actual==expected,"128 strided draws and LCD whole EDRAM parity");
    for(unsigned i=0;i<depth_draws.size();++i){auto& a=depth_draws[i];if(i%9==0)mem.store8(B+a.z_at+1,std::uint8_t(i+31));
        check(session.draw(B+a.at,a.stride,a.p,a.v,GlEdramDrawSession::DepthTarget{0x44400000u+a.z_at,a.z_stride}),"D16 target accepted");}
    mem.copy_out(B,actual);check(actual==depth_expected,"96 D16 draws full image including adjacent halfwords");
    auto& zd=depth_draws[1];old=session.page_stats();dirty=mem.edram_dirty_pages();
    check(!session.draw(B+zd.at,zd.stride,zd.p,zd.v,GlEdramDrawSession::DepthTarget{0x44200000u+zd.at+2,zd.z_stride}),"physical alias color/depth overlap rejected");
    check(!session.draw(B+zd.at,zd.stride,zd.p,zd.v,GlEdramDrawSession::DepthTarget{B+S-2,zd.z_stride}),"D16 mirror crossing rejected");
    check(!session.draw(B+zd.at,zd.stride,zd.p,zd.v,GlEdramDrawSession::DepthTarget{B+zd.z_at+1,zd.z_stride}),"unaligned D16 rejected");
    check(session.page_stats().uploads==old.uploads&&session.page_stats().readbacks==old.readbacks&&mem.edram_dirty_pages()==dirty,"D16 rejection before side effects");
    for(auto& a:tex_draws){std::optional<GlEdramDrawSession::DepthTarget> z;if(a.p[8]||a.p[9])z=GlEdramDrawSession::DepthTarget{B+a.z_at,a.z_stride};check(session.draw(B+a.at,a.stride,a.p,a.v,z,a.texture),"decoded texture draw accepted");}
    check(session.draw(B+feedback_src.at,feedback_src.stride,feedback_src.p,feedback_src.v),"texture source direct draw");
    std::vector<std::uint32_t> decoded(64);auto reads_before=session.page_stats().readbacks;mem.copy_out(B+feedback_src.at,std::span(reinterpret_cast<std::uint8_t*>(decoded.data()),decoded.size()*4));
    check(session.page_stats().readbacks==reads_before+1&&decoded==feedback_dst.texture,"actual dirty texture source synchronization");
    check(session.draw(B+feedback_dst.at,feedback_dst.stride,feedback_dst.p,feedback_dst.v,{},decoded),"synchronized source textured draw");
    mem.copy_out(B,actual);check(actual==tex_expected,"64 textured draws plus real dirty source full image parity");
    auto invalid=feedback_dst.p;invalid[59]=1;old=session.page_stats();check(!session.draw(B+feedback_dst.at,feedback_dst.stride,invalid,feedback_dst.v,{},decoded),"invalid mip offset rejected");
    check(!session.draw(B+feedback_dst.at,feedback_dst.stride,feedback_dst.p,feedback_dst.v,{},std::span<const std::uint32_t>(decoded).first(63)),"invalid texture size rejected");
    auto invalid_v=feedback_dst.v;invalid_v[5]=0;check(!session.draw(B+feedback_dst.at,feedback_dst.stride,feedback_dst.p,invalid_v,{},decoded),"invalid texture perspective rejected");
    check(session.page_stats().uploads==old.uploads&&session.page_stats().readbacks==old.readbacks,"texture rejection before transfers");
    // Real GE transfer and CLUT observe a fresh dirty direct-raster page.
    auto transfer=make_draw(0x101000,64,0,0,16,16,7);check(session.draw(B+transfer.at,transfer.stride,transfer.p,transfer.v),"GE source draw");
    constexpr unsigned list=0x100000,src=0x101000,dst=0x102000;
    const std::array<unsigned,13> commands={0xb0101000,0xb1040000,0xc4000001,0xb2101000,0xb3040008,0xb4102000,0xb5040008,0xeb000000,0xec000000,0xee000001,0xea000001,0x0f000000,0x0c000000};
    for(unsigned i=0;i<commands.size();++i)mem.store32(B+list+i*4,commands[i]);
    auto& c=rt.cpu();c.gpr[4]=B+list;c.gpr[5]=0;c.gpr[6]=0xffffffff;c.gpr[7]=0;rt.invoke_import("sceGe_user",0xAB49E76A,c);check(c.gpr[2]<0x80000000,"GE enqueue");
    check(sched->run(10)!=Scheduler::Result::Fault,"actual GE list reads dirty device page");
    check(ge->registers().palette_loaded==32,"actual CLUT load");for(unsigned i=0;i<32;++i)check(ge->registers().palette[i]==mem.load8(B+src+i),"CLUT exact bytes");for(unsigned i=0;i<8;++i)check(mem.load8(B+dst+i)==mem.load8(B+src+i),"transfer exact bytes");
    // External detach/reattach must not let the old session seed another owner.
    mem.detach_edram_owner();mem.attach_edram_owner([](auto,auto){throw std::runtime_error("foreign callback");});
    reject([&]{session.draw(B,lcd.stride,lcd.p,lcd.v);});session.close();check(mem.edram_owner_attached(),"foreign owner preserved");mem.detach_edram_owner();
    std::cout<<"101 repeated real draws: 101/101 synchronized vs 1/1 persistent page transfers, exact 2 MiB parity; 128 strided/masked/blended/logic/stencil draws (16 overlapping two-triangle groups), alias/CPU/LCD/GE/CLUT/transfer, context-fault and identity gates, 96 D16 test/write draws including shared-word neighbors, 64 textured draws and synchronized dirty texture source PASS\n";
    return 0;
}catch(const GlUnavailable& e){std::cerr<<e.what()<<'\n';return 77;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
