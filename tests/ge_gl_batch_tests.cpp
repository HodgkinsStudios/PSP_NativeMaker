#include "psp_nativemaker/software_ge.hpp"
#include "psp_nativemaker/ge_profile.hpp"
#include <iostream>
#include <stdexcept>
#include <tuple>
#include <vector>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {
constexpr unsigned V=0x08809000,F=0x04000000,Z=0x04080000,T=0x08810000,L=0x08808000,R=0x08820000;
void check(bool b,const char*m){if(!b)throw std::runtime_error(m);}
void set(GeRegisters&r,unsigned op,unsigned value){r.command[op]=(op<<24)|value;}
GeRegisters regs(){GeRegisters r;r.vertex=V;set(r,0x12,0x80011e);set(r,0x9d,64);set(r,0xd2,3);set(r,0xd5,63|(63<<10));set(r,0x9e,Z&0x1fffff);set(r,0x9f,64);set(r,0x23,1);set(r,0xde,5);set(r,0x1e,1);set(r,0xa0,T&0xffffff);set(r,0xa8,0x80000|32);set(r,0xb8,0x0505);set(r,0xc3,3);set(r,0xc9,0x100);set(r,0x50,1);set(r,0xc6,0x101);set(r,0x21,1);set(r,0xdf,0x32);return r;}
void init(GuestMemory&m){for(unsigned i=0;i<1024;++i)m.store32(T+i*4,0xff000000|(i*0x35121&0xffffff));for(unsigned draw=0;draw<8;++draw)for(unsigned i=0;i<4;++i){auto a=V+(draw*4+i)*16;m.store16(a,(i&1)?31:0);m.store16(a+2,(i&2)?31:0);m.store32(a+4,0x8055aaccu^(draw*0x313131)^(i*0x371913));m.store16(a+8,(i&1)?42:2);m.store16(a+10,(i&2)?42:2);m.store16(a+12,20000-draw*100);}
for(unsigned i=0;i<64*64;++i){m.store32(F+i*4,0x80000000|(i*0x31721&0xffffff));m.store16(Z+i*2,65535);}}
using Event=std::tuple<bool,unsigned,std::size_t>;
void observer(void*u,bool w,unsigned a,std::size_t n)noexcept{static_cast<std::vector<Event>*>(u)->emplace_back(w,a,n);}
struct Harness {Runtime rt;std::shared_ptr<VirtualClock>clock=install_system_clock(rt);std::shared_ptr<SyncObjects>sync=install_sync_objects(rt);std::shared_ptr<Scheduler>scheduler=install_scheduler(rt,clock,sync,0x08900000,0x08910000);std::shared_ptr<Ge>ge=install_ge(rt,clock,scheduler);std::shared_ptr<SoftwareGe>sw;Harness(std::shared_ptr<SoftwareGe>s):sw(std::move(s)){ge->set_backend(sw);init(rt.memory());}
unsigned enqueue(const std::vector<unsigned>&w,unsigned addr=L,unsigned stall=0){auto& m=rt.memory();for(unsigned i=0;i<w.size();++i)m.store32(addr+4*i,w[i]);AllegrexContext c{};c.set_gpr(4,addr);c.set_gpr(5,stall);c.set_gpr(6,0xffffffff);rt.invoke_import("sceGe_user",0xAB49E76A,c);check(c.gpr[2]<0x80000000,"enqueue");return c.gpr[2];}
void update(unsigned id,unsigned stall){AllegrexContext c{};c.set_gpr(4,id);c.set_gpr(5,stall);rt.invoke_import("sceGe_user",0xE0D68148,c);check(c.gpr[2]==0,"stall update");}
};
std::vector<unsigned> commands(){auto r=regs();std::vector<unsigned>w={0x10080000,0x01809000};for(auto op:{0x12,0x9d,0xd2,0xd5,0x9e,0x9f,0x23,0xde,0x1e,0xa0,0xa8,0xb8,0xc3,0xc9,0x50,0xc6,0x21,0xdf})w.push_back(r.command[op]);return w;}
}
int main(int argc,char**argv){try{
    const bool multi=argc==2&&std::string_view(argv[1])=="--multistate";
    const bool resident=multi||(argc==2&&std::string_view(argv[1])=="--resident");
    GuestMemory a,b;SoftwareGe ref;auto gpu=std::make_shared<SoftwareGe>();try{gpu->enable_gl_compute(8000,true,resident,multi);}catch(const GlUnavailable&e){std::cerr<<e.what()<<'\n';return 77;}init(a);init(b);auto ra=regs(),rb=ra;auto initial=a.vram_bytes();
    gpu->begin_batch();for(unsigned i=0;i<4;++i){gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}
    check(a.vram_bytes()==initial,"unexpected mid-group write");gpu->end_batch();check(a.vram_bytes()==b.vram_bytes()&&ra.vertex==rb.vertex,"ordered blend/depth group parity");auto st=gpu->batch_stats();check(st.queued==4&&st.gpu_groups==1&&st.gpu_logical_draws==4&&st.max_group==4,"four logical draws must become one dispatch");
    // Fully validated RAM-fed degenerate strips do not access targets.
    // They must advance the input stream without splitting a pending group.
    init(a);init(b);initial=a.vram_bytes();constexpr unsigned E=V+1024;
    for(auto*m:{&a,&b})for(unsigned i=0;i<4;++i){auto v=E+i*16;m->store16(v,0);m->store16(v+2,0);m->store32(v+4,0xffffffff);m->store16(v+8,12);m->store16(v+10,12);m->store16(v+12,100);}
    const auto before_empty=gpu->batch_stats();const auto before_gl=gpu->gl_stats();
    gpu->begin_batch();for(unsigned i=0;i<4;++i){ra=regs();ra.vertex=V+i*64;rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);ra=regs();ra.vertex=E;rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);check(ra.vertex==rb.vertex&&ra.vertex==E+64,"empty stream advance");check(a.vram_bytes()==initial,"empty RAM strip must not commit");}
    gpu->end_batch();auto after_empty=gpu->batch_stats();auto after_gl=gpu->gl_stats();check(a.vram_bytes()==b.vram_bytes(),"interleaved empty strip parity");check(after_empty.empty_barriers_avoided-before_empty.empty_barriers_avoided==4&&after_gl.draws-before_gl.draws==1&&after_gl.fallbacks-before_gl.fallbacks==4,"empty RAM strips preserve four-to-one batch");
    // Empty EDRAM-fed geometry must still flush before the vertex reads.
    init(a);init(b);constexpr unsigned EV=0x041c0000;for(auto*m:{&a,&b})for(unsigned i=0;i<16;++i)m->store32(EV+i*4,m->load32(E+i*4));
    initial=a.vram_bytes();gpu->begin_batch();ra=regs();rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);ra=regs();ra.vertex=EV;rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);check(a.vram_bytes()!=initial&&a.vram_bytes()==b.vram_bytes(),"EDRAM empty strip flushes earlier target writes");gpu->end_batch();
    std::cout<<"empty RAM strips retained=4 dispatches=1 EDRAM empty barrier exact\n";
    // State/texture changes and software fallback retain ordering; an invalid
    // draw must not discard earlier validated pending draws.
    gpu->begin_batch();for(unsigned i=0;i<6;++i){ra=regs();ra.vertex=V+(i%4)*64;if(i>=2)set(ra,0xdf,0x23);if(i>=4)set(ra,0xc9,0x103);rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}gpu->end_batch();check(a.vram_bytes()==b.vram_bytes(),"state split parity");
    if(resident){auto st=gpu->gl_stats();
        // Multiple individually eligible state groups with the same mapping;
        // depth write disable, changes to the actual target and guest writes
        // between scopes must not reuse incompatible storage.
        for(unsigned trial=0;trial<16;++trial){
            init(a);init(b);gpu->begin_batch();
            for(unsigned g=0;g<4;++g)for(unsigned i=0;i<4;++i){ra=regs();ra.vertex=V+i*64;set(ra,0xdf,g&1?0x23:0x32);set(ra,0xe7,g&1);if(g==2&&(trial&1))set(ra,0x9c,0x10000);if(g==3&&(trial&2))set(ra,0xd2,trial%4);rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}
            gpu->end_batch();check(a.vram_bytes()==b.vram_bytes(),"resident state/depth/target parity");
            a.store32(F+4,0x12345678);b.store32(F+4,0x12345678);
        }
        // Alias writes are visible after an event's final commit.
        a.store32(0x04600000+4,0x87654321);b.store32(0x04600000+4,0x87654321);
        ra=regs();rb=ra;gpu->begin_batch();for(unsigned i=0;i<4;++i){gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}gpu->end_batch();check(a.vram_bytes()==b.vram_bytes(),"resident mirror update parity");
        st=gpu->gl_stats();if(multi)check(st.multistate_draws>0&&st.multistate_groups>st.multistate_draws,"state splits must use multi-state dispatch");else check(st.resident_reuses>=1&&st.resident_commits>=1&&st.resident_avoided_readback_bytes>0,"state splits must reuse resident layout");std::cout<<"resident exact state/target cases=16 reuses="<<st.resident_reuses<<" commits="<<st.resident_commits<<" avoided_color_bytes="<<st.resident_avoided_readback_bytes<<'\n';
    }
    if(multi){
        // Vary rectangles, texture identities/mip offsets, colors and depth
        // writes across four states. Each state alone is too small, but the
        // union admits one compact ordered dispatch. No per-state clipping
        // change is allowed, and all source textures are distinct RAM ranges.
        auto before=gpu->gl_stats();
        for(unsigned trial=0;trial<32;++trial){
            init(a);init(b);for(auto*m:{&a,&b}){
                for(unsigned i=0;i<1280;++i)m->store32(T+8192+i*4,0xff000000u|((i*0x53217+trial*0x13157)&0xffffff));
                for(unsigned d=0;d<8;++d)for(unsigned k=0;k<4;++k){auto p=V+(d*4+k)*16;unsigned x=d%4*60+2,y=d/4*148+2;m->store16(p+8,x+(k&1?24:0));m->store16(p+10,y+(k&2?24:0));}
                for(unsigned i=0;i<256*256;++i){m->store32(F+i*4,0x80000000u|((i*2317+trial*713)&0xffffff));m->store16(Z+i*2,65535);}
            }
            gpu->begin_batch();for(unsigned g=0;g<4;++g){ra=regs();ra.vertex=V+g*128;set(ra,0x9d,256);set(ra,0x9f,256);set(ra,0xd5,255|(255<<10));set(ra,0xd2,trial%4);set(ra,0xde,g&1?5:1);set(ra,0xe7,g&1);set(ra,0xdf,g&1?0x23:0x32);set(ra,0xc9,0x100|(g+trial)%5);set(ra,0xa0,(T+8192*(g&1))&0xffffff);if(g&1){set(ra,0xc2,0x10000);set(ra,0xc6,0x107);set(ra,0xa1,(T+8192+4096)&0xffffff);set(ra,0xa9,0x80000|16);set(ra,0xb9,0x0404);}rb=ra;for(unsigned j=0;j<2;++j){gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}}
            gpu->end_batch();check(a.vram_bytes()==b.vram_bytes(),"multi-state sparse/mip parity");
        }
        auto after=gpu->gl_stats();check(after.multistate_draws-before.multistate_draws==32&&after.multistate_groups-before.multistate_groups==128&&after.tiled_draws-before.tiled_draws==32,"multi-state sparse dispatch count");
        std::cout<<"multi-state exact sparse/mip cases=32 dispatches=32 state_groups=128\n";
        // Different scissors on the same physical surface. Triangles cross
        // the scissor boundaries; each state is smaller than the threshold.
        auto sc_before=gpu->gl_stats();
        for(unsigned trial=0;trial<16;++trial){
            init(a);init(b);gpu->begin_batch();
            for(unsigned g=0;g<4;++g){
                ra=regs();ra.vertex=V;set(ra,0xd2,trial%4);set(ra,0xde,trial&1?5:1);
                set(ra,0xe7,g&1);set(ra,0xdf,g&1?0x23:0x32);
                const unsigned x=(g&1)*8,y=(g>>1)*8;
                set(ra,0xd4,x|(y<<10));set(ra,0xd5,(39+x)|((39+y)<<10));
                rb=ra;for(unsigned j=0;j<2;++j){gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}
            }
            gpu->end_batch();check(a.vram_bytes()==b.vram_bytes(),"varying scissor color/depth parity");
        }
        auto sc_after=gpu->gl_stats();check(sc_after.multistate_draws-sc_before.multistate_draws==16&&sc_after.multistate_groups-sc_before.multistate_groups==64,"varying scissor groups merged");
        std::cout<<"NM095 varying scissor exact cases=16 dispatches=16 state_groups=64\n";
        // Widely separated scissors force sparse tiles. Each primitive's
        // tile candidates must be derived from its own scissor, not state 0.
        sc_before=gpu->gl_stats();
        for(unsigned trial=0;trial<16;++trial){
            init(a);init(b);
            for(auto*m:{&a,&b}){
                for(unsigned i=0;i<256*256;++i){m->store32(F+i*4,0x80000000u|((i*317u+trial)&0xffffff));m->store16(Z+i*2,65535);}
                for(unsigned g=0;g<4;++g)for(unsigned j=0;j<8;++j){auto p=V+(g*8+j)*16;unsigned x=(g&1)*176+8,y=(g>>1)*176+8;m->store16(p+8,x+((j&1)?40:0));m->store16(p+10,y+((j&2)?40:0));}
            }
            gpu->begin_batch();
            for(unsigned g=0;g<4;++g){ra=regs();ra.vertex=V+g*128;set(ra,0x9d,256);set(ra,0x9f,256);set(ra,0xd2,trial%4);set(ra,0xde,trial&1?5:1);set(ra,0xe7,g&1);set(ra,0xdf,g&1?0x23:0x32);
                unsigned x=(g&1)*176+8,y=(g>>1)*176+8;set(ra,0xd4,(x+4)|((y+4)<<10));set(ra,0xd5,(x+35)|((y+35)<<10));rb=ra;
                for(unsigned j=0;j<2;++j){gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}
            }
            gpu->end_batch();check(a.vram_bytes()==b.vram_bytes(),"sparse varying scissor color/depth parity");
        }
        sc_after=gpu->gl_stats();check(sc_after.multistate_draws-sc_before.multistate_draws==16&&sc_after.multistate_groups-sc_before.multistate_groups==64&&sc_after.tiled_draws-sc_before.tiled_draws==16,"sparse varying scissor groups merged");
        std::cout<<"NM095 sparse varying scissor exact cases=16 dispatches=16 state_groups=64\n";
    }
    // A later EDRAM texture input observes the preceding queued render.
    ra=regs();rb=ra;gpu->begin_batch();gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);ra=regs();set(ra,0x9c,0x10000);set(ra,0x1e,1);set(ra,0xa0,0);set(ra,0xa8,0x40000|64);set(ra,0xc3,3);set(ra,0xc9,0x103);set(ra,0x23,0);rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);gpu->end_batch();check(a.vram_bytes()==b.vram_bytes(),"EDRAM source barrier parity");
    // Observer path must remain synchronous and preserve read/write events.
    std::vector<Event> ea,eb;ea.reserve(100000);eb.reserve(100000);for(auto*m:{&a,&b}){m->watch_vram_range(F,64*64*4);m->watch_vram_range(Z,64*64*2);}a.set_vram_access_observer(observer,&ea);b.set_vram_access_observer(observer,&eb);ra=regs();rb=ra;gpu->begin_batch();gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);gpu->end_batch();check(!ea.empty()&&ea==eb&&a.vram_bytes()==b.vram_bytes(),"observed batch parity");a.set_vram_access_observer(nullptr,nullptr);b.set_vram_access_observer(nullptr,nullptr);
    // Scheduler boundary: an actual display list with a stall after four
    // strips must commit all writes before returning to guest execution.
    Harness ha(gpu),hb(std::make_shared<SoftwareGe>());auto w=commands();w.insert(w.end(),4,0x04040004);const auto stall=L+unsigned(w.size()*4);w.insert(w.end(),{0x01809000,0x04040004,0x0f000000,0x0c000000});auto id1=ha.enqueue(w,L,stall),id2=hb.enqueue(w,L,stall);ha.scheduler->run(40,1);hb.scheduler->run(40,1);check(ha.rt.memory().vram_bytes()==hb.rt.memory().vram_bytes(),"stall boundary parity");check(ha.ge->registers().vertex==hb.ge->registers().vertex,"stall stream parity");ha.update(id1,0);hb.update(id2,0);check(ha.scheduler->run(40,1)==Scheduler::Result::Complete&&hb.scheduler->run(40,1)==Scheduler::Result::Complete,"resume complete");check(ha.rt.memory().vram_bytes()==hb.rt.memory().vram_bytes(),"resume parity");
    // A GE transfer and CLUT load must see the completed render, including
    // when the transfer writes RAM used by a future batch.
    for(auto*h:{&ha,&hb}){auto&m=h->rt.memory();init(m);m.store32(R,0xdeadbeef);}
    w=commands();w.insert(w.end(),4,0x04040004);w.insert(w.end(),{0xb2000000,0xb3040040,0xb4820000,0xb5080008,0xeb001004,0xec000000,0xee000000,0xea000001,0xb0000000,0xb1040000,0xc4000001,0x0f000000,0x0c000000});
    ha.enqueue(w);hb.enqueue(w);check(ha.scheduler->run(40,1)==Scheduler::Result::Complete&&hb.scheduler->run(40,1)==Scheduler::Result::Complete,"transfer/CLUT complete");check(ha.rt.memory().vram_bytes()==hb.rt.memory().vram_bytes(),"transfer target parity");check(ha.rt.memory().load32(R)==hb.rt.memory().load32(R)&&ha.rt.memory().load32(R)==ha.rt.memory().load32(F+(4*64+4)*4),"transfer saw queued pixel");check(ha.ge->registers().palette==hb.ge->registers().palette&&ha.ge->registers().palette_loaded==32,"CLUT saw queued target");
    // Display list in EDRAM: each command fetch is a coherence barrier.
    w=commands();w.insert(w.end(),4,0x04040004);w.insert(w.end(),{0x0f000000,0x0c000000});ha.enqueue(w,0x04180000);hb.enqueue(w,0x04180000);check(ha.scheduler->run(40,1)==Scheduler::Result::Complete&&hb.scheduler->run(40,1)==Scheduler::Result::Complete,"EDRAM list complete");check(ha.rt.memory().vram_bytes()==hb.rt.memory().vram_bytes(),"EDRAM list parity");
    // Force a >64-command list so the command-event budget yields while a
    // valid draw is pending. An invalid subsequent command must flush earlier
    // valid writes and preserve the original fault behavior.
    w=commands();w.insert(w.end(),43,0);w.push_back(0x04040004);w.push_back(0x01809000);w.push_back(0x04040004);w.push_back(0x03000000);
    ha.enqueue(w);hb.enqueue(w);check(ha.scheduler->run(40,1)==Scheduler::Result::Fault&&hb.scheduler->run(40,1)==Scheduler::Result::Fault,"explicit invalid command fault");check(ha.rt.memory().vram_bytes()==hb.rt.memory().vram_bytes(),"fault boundary parity");
    // Scoped framebuffer/depth leases survive queued groups but not event
    // boundaries. Use copy_out rather than deliberately escaping vram_bytes.
    GuestMemory leased,oracle;init(leased);init(oracle);std::vector<std::uint8_t> la(GuestMemory::kVramSize),lb(la.size());
    auto eq=[&]{leased.copy_out(F,la);oracle.copy_out(F,lb);check(la==lb,"scoped renderer full EDRAM parity");};
    auto reject=[&](auto f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}check(failed,"outstanding renderer lease excludes observer/owner");};
    ra=regs();rb=ra;gpu->begin_batch();gpu->draw(leased,ra,4,4);ref.draw(oracle,rb,4,4);
    reject([&]{leased.attach_edram_owner([](auto,auto){});});reject([&]{leased.set_vram_access_observer(observer,&ea);});
    gpu->end_batch();eq();check(!leased.edram_legacy_escape(),"queued render does not escape pointers");
    // Texture cache compares EDRAM bytes with an ephemeral scoped lease, not
    // a raw pointer. Draw from a separate physical texture in the same image.
    gpu->enable_texture_cache();ref.enable_texture_cache();
    for(auto*m:{&leased,&oracle})for(unsigned i=0;i<1024;++i)m->store32(0x04100000+i*4,0xff003355u^(i*0x3713));
    ra=regs();set(ra,0xa0,0x100000);set(ra,0xa8,0x40000|32);rb=ra;gpu->draw(leased,ra,4,4);ref.draw(oracle,rb,4,4);eq();check(!leased.edram_legacy_escape(),"texture/cache scopes do not escape pointers");
    // An attached owner deliberately declines the old direct path; actual
    // software rendering consumes authoritative dirty bytes through loads.
    std::vector<std::uint8_t> device=la;unsigned reads=0;
    leased.attach_edram_owner([&](auto off,auto bytes){++reads;std::copy_n(device.begin()+off,bytes.size(),bytes.begin());});
    constexpr unsigned dirty_pixel=(4*64+4)*4;device[dirty_pixel]=0x8d;oracle.store8(F+dirty_pixel,0x8d);leased.mark_edram_gpu_dirty(F,4096);
    ra=regs();rb=ra;auto before_owner=gpu->gl_stats().draws;gpu->begin_batch();gpu->draw(leased,ra,4,4);gpu->end_batch();ref.draw(oracle,rb,4,4);
    check(reads==1&&gpu->gl_stats().draws==before_owner&&!leased.edram_legacy_escape(),"attached owner scalar fallback and readback");eq();leased.detach_edram_owner();
    std::cout<<"NM097 scoped direct/cache/batch leases and attached-owner scalar parity PASS\n";
    auto bs=gpu->batch_stats();std::cout<<"batch exact: ordered group, state split, EDRAM source, "<<ea.size()<<" observer events, stall/resume, transfer/CLUT, EDRAM list, budget/fault; queued="<<bs.queued<<" gpu groups="<<bs.gpu_groups<<" gpu logical="<<bs.gpu_logical_draws<<" cpu groups="<<bs.cpu_groups<<" max group="<<bs.max_group<<'\n';return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
