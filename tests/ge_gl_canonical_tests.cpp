#include "psp_nativemaker/software_ge.hpp"
#include "psp_nativemaker/ge_profile.hpp"
#include "psp_nativemaker/display.hpp"
#include <thread>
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
namespace {
std::vector<std::uint8_t> image(GuestMemory&m){std::vector<std::uint8_t>b(GuestMemory::kVramSize);m.copy_out(F,b);return b;}
void eq(GuestMemory&a,GuestMemory&b){check(!a.edram_owner_attached()&&!a.edram_dirty_pages(),"event must release canonical owner");check(image(a)==image(b),"full EDRAM parity");}
}
int main(){try{
    // One context, exclusive canonical device identity even after failed
    // destructor synchronization on a foreign thread.
    {
        std::shared_ptr<GlComputeRaster> device;
        try{device=std::make_shared<GlComputeRaster>();}catch(const GlUnavailable&e){std::cerr<<e.what()<<'\n';return 77;}
        GuestMemory a,b;auto one=std::make_unique<GlEdramDrawSession>(a,device);
        bool rejected=false;try{GlEdramDrawSession two(b,device);}catch(const std::logic_error&){rejected=true;}check(rejected&&!b.edram_owner_attached(),"device shared-owner conflict");
        std::array<std::uint32_t,80> p{};p[2]=p[3]=8;p[4]=1;p[6]=3;
        std::array<double,42> v{};v[14]=8;v[29]=8;for(unsigned i=0;i<3;++i){v[i*14+5]=1;v[i*14+6]=255;v[i*14+9]=255;v[i*14+13]=255;}
        check(one->draw(F,32,p,v),"shared-context direct draw");
        std::thread t([o=std::move(one)]()mutable{o.reset();});t.join();check(a.edram_owner_attached()&&a.edram_dirty_pages()==1,"failed close retains owner");
        rejected=false;try{GlEdramDrawSession two(b,device);}catch(const std::logic_error&){rejected=true;}check(rejected,"failed close retains exclusive device token");
        a.detach_edram_owner();check(a.load32(F)==0xff0000ffu,"right-thread recovery");
        GlEdramDrawSession two(b,device);two.close();
    }
    // Physical union: wide stride holes, page alias, read-only depth and
    // bounded mirror crossing; no memory access or device required.
    {auto f=canonical_footprint(F+4092,8192,2,3,{{Z+4094,8192}},false);check(f&&f->access.count()==12&&f->write.count()==6,"strided exact page footprint");check(f->transfer_bytes()==18*4096,"cold transfer estimate");check(!canonical_cold_profitable(*f,18*4096)&&canonical_cold_profitable(*f,18*4096+1),"strict cold policy");check(!canonical_footprint(F+GuestMemory::kVramSize-4,4,2,1,{},false),"physical mirror crossing");}
    // The adaptive option declines expensive isolated targets before owner
    // attachment but leaves event-local reuse enabled. Full EDRAM parity.
    {
        SoftwareGe adaptive,oracle;adaptive.enable_gl_compute(1,true,true,true,true,true,true);GuestMemory a,b;init(a);init(b);
        auto x=regs(),y=x;adaptive.draw(a,x,4,4);oracle.draw(b,y,4,4);eq(a,b);auto q=adaptive.canonical_stats();check(q.cost_declined==1&&q.sessions==0&&q.cold_candidates==1,"isolated page amplification declined before attachment");
        adaptive.begin_batch();x=regs();y=x;adaptive.draw(a,x,4,4);oracle.draw(b,y,4,4);adaptive.end_batch(GeFlushReason::Stall);eq(a,b);q=adaptive.canonical_stats();check(q.cost_declined==2&&q.cold_queued_candidates==1&&q.cold_queued_declined==1&&q.sessions==0&&q.prepare_declined==0&&q.fallback_groups==1,"isolated queued cold group declines before attachment and uses legacy fallback");
        adaptive.begin_batch();for(unsigned i=0;i<6;++i){x=regs();x.vertex=V+(i%4)*64;set(x,0xdf,i&1?0x23:0x32);y=x;adaptive.draw(a,x,4,4);oracle.draw(b,y,4,4);}adaptive.end_batch(GeFlushReason::Stall);eq(a,b);q=adaptive.canonical_stats();check(q.accepted==6&&q.sessions==1&&q.dirty_reused_pages>0&&q.flush_reasons[static_cast<unsigned>(GeFlushReason::Stall)]==1,"adaptive preserves canonical queued reuse and reason");check(q.access_pages==q.write_pages+q.read_only_pages&&q.access_pages==adaptive.canonical_page_stats().uploads+q.dirty_reused_pages,"accepted page counters exact");
        // A dense full-target blend can amortize the cold page transfer.
        // Both cases use the same depth-write state, including page accounting.
        for(auto*m:{&a,&b})for(unsigned i=0;i<4;++i){m->store16(V+i*16+8,(i&1)?64:0);m->store16(V+i*16+10,(i&2)?64:0);}
        adaptive.begin_batch();x=regs();y=x;adaptive.draw(a,x,4,4);oracle.draw(b,y,4,4);adaptive.end_batch(GeFlushReason::Stall);eq(a,b);auto dense=adaptive.canonical_stats();check(dense.cold_queued_candidates==2&&dense.cold_queued_declined==1&&dense.accepted==q.accepted+1&&dense.sessions==q.sessions+1&&dense.write_pages==q.write_pages+6,"profitable queued cold target accepted with exact depth-write footprint");
    }
    // Validated RAM CLUT copies may pass a pending draw only when each
    // queued draw owns its palette. Exercise both deep-copy and shared-cache
    // snapshots, with different nonoverlapping targets and a final EDRAM CLUT.
    for(bool cache:{false,true}){
        auto clut_gpu=std::make_shared<SoftwareGe>();clut_gpu->enable_gl_compute(1,true,true,true,true,true,false,true);if(cache)clut_gpu->enable_texture_cache();
        Harness ca(clut_gpu),cb(std::make_shared<SoftwareGe>());
        auto populate=[&](Harness&h){auto&m=h.rt.memory();for(unsigned i=0;i<1024;++i)m.store8(T+i,i&7);for(unsigned i=0;i<8;++i){m.store32(R+i*4,0xff0000ffu+(i<<8));m.store32(R+32+i*4,0xffff0000u+(i<<8));}for(unsigned draw=0;draw<2;++draw)for(unsigned i=0;i<4;++i){auto v=V+(draw*4+i)*16;m.store16(v+8,(draw?34:2)+((i&1)?28:0));m.store16(v+10,(i&2)?42:2);}};populate(ca);populate(cb);
        auto list=commands();list.insert(list.end(),{0xc3000005,0xc5000703,0x23000000,0xe7000001,0x21000000,0xb0820000,0xb1080000,0xc4000001,0x04040004,0xb0820020,0xc4000001,0x04040004,0xb0000000,0xb1040000,0xc4000001,0x0f000000,0x0c000000});
        ca.enqueue(list);cb.enqueue(list);check(ca.scheduler->run(40,1)==Scheduler::Result::Complete&&cb.scheduler->run(40,1)==Scheduler::Result::Complete,"RAM CLUT list complete");eq(ca.rt.memory(),cb.rt.memory());check(ca.ge->registers().palette==cb.ge->registers().palette,"EDRAM CLUT retains required flush");auto q=clut_gpu->canonical_stats();check(q.ram_clut_skips==2&&q.ram_clut_pending_skips==1&&q.accepted==2&&q.sessions==1&&q.dirty_reused_pages>0&&q.flush_reasons[static_cast<unsigned>(GeFlushReason::Clut)]==1,"RAM-only CLUT snapshots share canonical owner");
        // Invalid CLUT count retains historical barrier and fault behavior.
        auto invalid=commands();invalid.insert(invalid.end(),{0xc3000005,0xc5000703,0x23000000,0xe7000001,0x21000000,0xb0820000,0xb1080000,0xc4000001,0x04040004,0xc4000021});ca.enqueue(invalid);cb.enqueue(invalid);check(ca.scheduler->run(40,1)==Scheduler::Result::Fault&&cb.scheduler->run(40,1)==Scheduler::Result::Fault,"invalid CLUT fault parity");eq(ca.rt.memory(),cb.rt.memory());auto after=clut_gpu->canonical_stats();check(after.ram_clut_skips==q.ram_clut_skips+1&&after.flush_reasons[static_cast<unsigned>(GeFlushReason::Clut)]==q.flush_reasons[static_cast<unsigned>(GeFlushReason::Clut)]+1,"invalid CLUT not deferred");
    }
    auto gpu=std::make_shared<SoftwareGe>();gpu->enable_gl_compute(1,true,true,true,true,true);gpu->enable_texture_cache();
    GuestMemory a,b;SoftwareGe ref;init(a);init(b);
    auto ra=regs(),rb=ra;auto old=gpu->canonical_stats();auto page=gpu->canonical_page_stats();
    // Six distinct state groups, all with the same physical targets.
    gpu->begin_batch();for(unsigned i=0;i<6;++i){ra=regs();ra.vertex=V+(i%4)*64;set(ra,0xdf,i&1?0x23:0x32);rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);check(ra.vertex==rb.vertex,"stream advancement");if(i==0){
        bool rejected=false;try{a.attach_edram_owner([](auto,auto){});}catch(const std::exception&){rejected=true;}check(rejected,"queued target guard rejects owner attachment");
        rejected=false;std::vector<Event> events;try{a.set_vram_access_observer(observer,&events);}catch(const std::exception&){rejected=true;}check(rejected,"queued target guard rejects observer attachment");
    }}gpu->end_batch();eq(a,b);
    auto st=gpu->canonical_stats();auto ps=gpu->canonical_page_stats();check(st.accepted-old.accepted==6&&st.sessions-old.sessions==1&&st.barriers-old.barriers==1,"six state groups share one owner");
    check(ps.uploads-page.uploads==ps.readbacks-page.readbacks&&ps.uploads-page.uploads>0&&ps.uploads-page.uploads<6*5,"page reuse across real GE groups");
    std::cout<<"six groups page uploads="<<ps.uploads-page.uploads<<" readbacks="<<ps.readbacks-page.readbacks<<"\n";
    // Packed color rejection must close canonical storage and use the old
    // backend; then a later 8888 group can reacquire the same GL device.
    old=gpu->canonical_stats();gpu->begin_batch();for(unsigned i=0;i<6;++i){ra=regs();ra.vertex=V+(i%4)*64;set(ra,0xd2,i%3==1?1:3);set(ra,0xdf,i&1?0x23:0x32);rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}gpu->end_batch();eq(a,b);st=gpu->canonical_stats();check(st.accepted-old.accepted>=3&&st.declined-old.declined==2,"packed fallback interleaved");
    // Adjacent packed groups must recover the inherited union/multistate
    // scheduler; a later canonical draw must safely reacquire EDRAM.
    old=gpu->canonical_stats();auto fallback_before=gpu->gl_stats();gpu->begin_batch();
    for(unsigned i=0;i<4;++i){ra=regs();ra.vertex=V+(i%4)*64;set(ra,0xd2,1);set(ra,0xde,1+i);set(ra,0x21,0);rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);}
    ra=regs();rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);gpu->end_batch();eq(a,b);
    st=gpu->canonical_stats();auto fallback_after=gpu->gl_stats();check(st.fallback_runs-old.fallback_runs==1&&st.fallback_groups-old.fallback_groups==4&&st.accepted-old.accepted==1,"packed fallback run then canonical reacquisition");
    check(fallback_after.hardware_merged_groups-fallback_before.hardware_merged_groups==4||fallback_after.multistate_groups-fallback_before.multistate_groups==4,"packed groups recover legacy batching");
    // Read-only depth does not require writeback. Full color/depth/neighbor
    // parity plus page versus transfer-call accounting are independently checked.
    page=gpu->canonical_page_stats();ra=regs();set(ra,0xe7,1);rb=ra;gpu->begin_batch();gpu->draw(a,ra,4,4);gpu->end_batch();ref.draw(b,rb,4,4);eq(a,b);
    ps=gpu->canonical_page_stats();check(ps.uploads-page.uploads>ps.readbacks-page.readbacks&&ps.readbacks>page.readbacks,"read-only depth pages stay clean");check(ps.upload_calls-page.upload_calls<ps.uploads-page.uploads&&ps.readback_calls-page.readback_calls<ps.readbacks-page.readbacks,"coalesced actual GL transfer calls");
    std::cout<<"packed fallback merged hardware="<<fallback_after.hardware_merged_groups-fallback_before.hardware_merged_groups<<" multistate="<<fallback_after.multistate_groups-fallback_before.multistate_groups<<" read-only depth pages up/down="<<ps.uploads-page.uploads<<'/'<<ps.readbacks-page.readbacks<<" calls="<<ps.upload_calls-page.upload_calls<<'/'<<ps.readback_calls-page.readback_calls<<"\n";
    // Render target becomes a texture on a disjoint target; prior dirty
    // source must be committed before decoding the new texture.
    ra=regs();rb=ra;gpu->begin_batch();gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);ra=regs();set(ra,0x9c,0x10000);set(ra,0xa0,0);set(ra,0xa8,0x40000|64);set(ra,0x23,0);rb=ra;gpu->draw(a,ra,4,4);ref.draw(b,rb,4,4);gpu->end_batch();eq(a,b);
    // Observer and external owner: do not perform additional speculative
    // texture reads, do not steal attachment, preserve exact scalar events.
    std::vector<Event> ea,eb;ea.reserve(100000);eb.reserve(100000);
    for(auto*m:{&a,&b}){m->watch_vram_range(F,64*64*4);m->watch_vram_range(Z,64*64*2);m->watch_vram_range(F+0x10000,64*64*4);}
    a.set_vram_access_observer(observer,&ea);b.set_vram_access_observer(observer,&eb);old=gpu->canonical_stats();ra=regs();set(ra,0x9c,0x10000);set(ra,0xa0,0);set(ra,0xa8,0x40000|64);set(ra,0x23,0);rb=ra;gpu->begin_batch();gpu->draw(a,ra,4,4);gpu->end_batch();ref.draw(b,rb,4,4);check(ea==eb&&!ea.empty()&&gpu->canonical_stats().accepted==old.accepted,"observed EDRAM source and target parity");a.set_vram_access_observer(nullptr,nullptr);b.set_vram_access_observer(nullptr,nullptr);eq(a,b);
    auto backing=image(a);unsigned reads=0;a.attach_edram_owner([&](auto off,auto bytes){++reads;std::copy_n(backing.begin()+off,bytes.size(),bytes.begin());});a.mark_edram_gpu_dirty(F,4096);ra=regs();rb=ra;gpu->begin_batch();gpu->draw(a,ra,4,4);gpu->end_batch();ref.draw(b,rb,4,4);check(a.edram_owner_attached()&&reads==1,"foreign owner preserved");a.detach_edram_owner();eq(a,b);
    // Legacy raw escape refuses new ownership, but remains compatible with
    // the synchronous GL fallback.
    (void)a.vram_bytes();old=gpu->canonical_stats();ra=regs();rb=ra;gpu->begin_batch();gpu->draw(a,ra,4,4);gpu->end_batch();ref.draw(b,rb,4,4);eq(a,b);check(gpu->canonical_stats().attachment_declined==old.attachment_declined+1,"legacy escaped pointer rejects attachment");
    // Real scheduler/GE list boundaries, including stall, transfer and CLUT.
    Harness ha(gpu),hb(std::make_shared<SoftwareGe>());auto w=commands();w.insert(w.end(),4,0x04040004);const auto stall=L+unsigned(w.size()*4);w.insert(w.end(),{0x01809000,0x04040004,0x0f000000,0x0c000000});auto id1=ha.enqueue(w,L,stall),id2=hb.enqueue(w,L,stall);old=gpu->canonical_stats();ha.scheduler->run(40,1);hb.scheduler->run(40,1);eq(ha.rt.memory(),hb.rt.memory());check(ha.ge->registers().vertex==hb.ge->registers().vertex&&gpu->canonical_stats().accepted>old.accepted,"actual list canonical draw before stall");ha.update(id1,0);hb.update(id2,0);check(ha.scheduler->run(40,1)==Scheduler::Result::Complete&&hb.scheduler->run(40,1)==Scheduler::Result::Complete,"resume complete");eq(ha.rt.memory(),hb.rt.memory());
    auto da=install_display(ha.rt,ha.clock,ha.scheduler),db=install_display(hb.rt,hb.clock,hb.scheduler);check(da->capture_rgba()==db->capture_rgba(),"LCD parity after canonical list");
    for(auto*h:{&ha,&hb}){auto&m=h->rt.memory();init(m);m.store32(R,0xdeadbeef);}
    w=commands();w.insert(w.end(),4,0x04040004);w.insert(w.end(),{0xb2000000,0xb3040040,0xb4820000,0xb5080008,0xeb001004,0xec000000,0xee000000,0xea000001,0xb0000000,0xb1040000,0xc4000001,0x0f000000,0x0c000000});ha.enqueue(w);hb.enqueue(w);check(ha.scheduler->run(40,1)==Scheduler::Result::Complete&&hb.scheduler->run(40,1)==Scheduler::Result::Complete,"transfer/CLUT complete");eq(ha.rt.memory(),hb.rt.memory());check(ha.rt.memory().load32(R)==hb.rt.memory().load32(R)&&ha.rt.memory().load32(R)==ha.rt.memory().load32(F+(4*64+4)*4),"transfer source parity");check(ha.ge->registers().palette==hb.ge->registers().palette&&ha.ge->registers().palette_loaded==32,"CLUT source parity");
    w=commands();w.insert(w.end(),4,0x04040004);w.insert(w.end(),{0x0f000000,0x0c000000});ha.enqueue(w,0x04180000);hb.enqueue(w,0x04180000);check(ha.scheduler->run(40,1)==Scheduler::Result::Complete&&hb.scheduler->run(40,1)==Scheduler::Result::Complete,"EDRAM list complete");eq(ha.rt.memory(),hb.rt.memory());
    w=commands();w.insert(w.end(),43,0);w.push_back(0x04040004);w.push_back(0x01809000);w.push_back(0x04040004);w.push_back(0x03000000);ha.enqueue(w);hb.enqueue(w);check(ha.scheduler->run(40,1)==Scheduler::Result::Fault&&hb.scheduler->run(40,1)==Scheduler::Result::Fault,"invalid command faults");eq(ha.rt.memory(),hb.rt.memory());
    st=gpu->canonical_stats();ps=gpu->canonical_page_stats();std::cout<<"production GE canonical groups="<<st.accepted<<" logical="<<st.logical_draws<<" declined="<<st.declined<<" sessions="<<st.sessions<<" page_uploads="<<ps.uploads<<" page_readbacks="<<ps.readbacks<<" observer_events="<<ea.size()<<" PASS\n";
    return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
