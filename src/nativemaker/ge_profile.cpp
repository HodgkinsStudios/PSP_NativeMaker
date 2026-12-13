#include "psp_nativemaker/ge_profile.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
void add(std::uint64_t&v,std::uint64_t n)noexcept{v+=std::min(n,std::numeric_limits<std::uint64_t>::max()-v);}
}
ProfiledGe::ProfiledGe(std::shared_ptr<GeBackend> backend):backend_(std::move(backend)){if(!backend_)throw std::invalid_argument("GE profiler requires a backend");}
template<class Fn> void ProfiledGe::measure(GeProfileBucket&b,std::uint64_t count,Fn&&fn){
    add(b.calls,1);add(b.vertices,count);
    struct Timer {GeProfileBucket& b;std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();~Timer(){const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();if(ns>0)add(b.host_ns,static_cast<std::uint64_t>(ns));}} timer{b};
    try{fn();}catch(...){add(b.failures,1);throw;}
}
void ProfiledGe::draw(psprecomp::GuestMemory&m,GeRegisters&r,unsigned prim,unsigned count){measure(stats_.regular[std::min(prim,8u)],count,[&]{backend_->draw(m,r,prim,count);});}
void ProfiledGe::draw_immediate(psprecomp::GuestMemory&m,const GeRegisters&r,unsigned prim,std::uint32_t flags,std::span<const GeImmediateVertex> vertices){measure(stats_.immediate[std::min(prim,8u)],vertices.size(),[&]{backend_->draw_immediate(m,r,prim,flags,vertices);});}
void ProfiledGe::flush_batch(){measure(stats_.batch_flush,0,[&]{backend_->flush_batch();});}
void ProfiledGe::flush_batch(GeFlushReason r){measure(stats_.batch_flush,0,[&]{backend_->flush_batch(r);});}
void ProfiledGe::end_batch(GeFlushReason r){measure(stats_.batch_flush,0,[&]{backend_->end_batch(r);});}
void ProfiledGe::end_batch(){measure(stats_.batch_flush,0,[&]{backend_->end_batch();});}
}
