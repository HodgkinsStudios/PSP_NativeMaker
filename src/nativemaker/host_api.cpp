#include "psp_nativemaker/host_api.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

struct nm_host_session {
    std::unique_ptr<psp_nativemaker::NativeSession> session;
    std::vector<std::int16_t> pending;
    std::size_t offset=0;
    bool poisoned=false;
    // Fixed buffer: recording an exception must not allocate or throw.
    char error[512]{};
};
namespace {
using psp_nativemaker::Scheduler;
void record(nm_host_session* h,const char* msg) noexcept {if(h){auto n=std::min<std::size_t>(std::strlen(msg),sizeof(h->error)-1);std::memcpy(h->error,msg,n);h->error[n]=0;}}
int32_t bad(nm_host_session*h,const char* msg,int32_t code=NM_HOST_INVALID_ARGUMENT) noexcept {record(h,msg);return code;}
template<class F> int32_t safe(nm_host_session*h,F&& f) noexcept {
    if(!h)return NM_HOST_INVALID_ARGUMENT;
    h->error[0]=0;
    try{return f();}catch(const std::exception&e){return bad(h,e.what(),NM_HOST_RUNTIME_ERROR);}catch(...){return bad(h,"Unknown host exception",NM_HOST_RUNTIME_ERROR);}
}
void destroy(nm_host_session*h) noexcept {delete h;}
int32_t run(nm_host_session*h,uint64_t slices) noexcept {return safe(h,[&]()->int32_t{
    if(!slices||slices>10000000)return bad(h,"Invalid slice count");
    if(h->poisoned||h->session->result()!=Scheduler::Result::Budget)return bad(h,"Guest is no longer runnable",NM_HOST_NOT_RUNNABLE);
    try{h->session->run(slices);}catch(...){h->poisoned=true;throw;}
    return NM_HOST_OK;
});}
uint32_t result_code(Scheduler::Result r) noexcept {switch(r){case Scheduler::Result::Complete:return NM_HOST_COMPLETE;case Scheduler::Result::Budget:return NM_HOST_BUDGET;case Scheduler::Result::Deadlock:return NM_HOST_DEADLOCK;case Scheduler::Result::Fault:return NM_HOST_FAULT;}return NM_HOST_FAULT;}
int32_t state(nm_host_session*h,nm_host_state_v1*out) noexcept {return safe(h,[&]()->int32_t{
    if(!out||out->struct_size!=sizeof(nm_host_state_v1))return bad(h,"Incompatible host state layout");
    auto&s=*h->session;*out={sizeof(nm_host_state_v1),h->poisoned?NM_HOST_FAULT:result_code(s.result()),s.clock->now(),s.display->frame_count(),s.audio->dropped_frames(),s.runtime.cpu().pc,s.runtime.cpu().gpr[2]};return NM_HOST_OK;
});}
int32_t input(nm_host_session*h,uint32_t buttons,uint8_t x,uint8_t y) noexcept {return safe(h,[&]()->int32_t{
    if(buttons&~psp_nativemaker::controller_user_buttons)return bad(h,"Invalid controller button bits");
    if(h->poisoned||h->session->result()!=Scheduler::Result::Budget)return bad(h,"Guest is no longer runnable",NM_HOST_NOT_RUNNABLE);
    h->session->controller->set_input({buttons,x,y});return NM_HOST_OK;
});}
int32_t capture(nm_host_session*h,uint8_t*out,uint32_t capacity) noexcept {return safe(h,[&]()->int32_t{
    if(!out)return bad(h,"Missing framebuffer buffer");
    if(capacity<NM_HOST_RGBA_BYTES)return bad(h,"Framebuffer buffer too small",NM_HOST_BUFFER_TOO_SMALL);
    static_assert(psp_nativemaker::Display::rgba_bytes==NM_HOST_RGBA_BYTES);
    h->session->display->capture_rgba(std::span<std::uint8_t>(out,NM_HOST_RGBA_BYTES));return NM_HOST_OK;
});}
int32_t pcm(nm_host_session*h,int16_t*out,uint32_t capacity,uint32_t*written) noexcept {return safe(h,[&]()->int32_t{
    if(!out||!written||!capacity||capacity>psp_nativemaker::Audio::history_frames)return bad(h,"Invalid PCM output capacity");
    *written=0;
    if(h->offset==h->pending.size()){h->pending=h->session->audio->drain_pcm();h->offset=0;}
    auto count=std::min<std::size_t>(capacity,(h->pending.size()-h->offset)/2);
    if(count)std::copy_n(h->pending.data()+h->offset,count*2,out);
    h->offset+=count*2;*written=static_cast<uint32_t>(count);return NM_HOST_OK;
});}
uint32_t last_error(nm_host_session*h,char*out,uint32_t capacity) noexcept {
    const char* msg=!h?"Invalid host session":h->error[0]?h->error:h->session->runtime.stop_reason().c_str();
    const auto n=std::strlen(msg);if(out&&capacity){auto len=std::min<std::size_t>(n,capacity-1);std::memcpy(out,msg,len);out[len]=0;}
    return static_cast<uint32_t>(std::min<std::size_t>(n+1,std::numeric_limits<uint32_t>::max()));
}
const nm_host_api_v1 api={NM_HOST_ABI_V1,sizeof(nm_host_api_v1),destroy,run,state,input,capture,pcm,last_error};
}
extern "C" const nm_host_api_v1* nm_get_host_api(uint32_t version,uint32_t size){return version==NM_HOST_ABI_V1&&size==sizeof(nm_host_api_v1)?&api:nullptr;}
namespace psp_nativemaker {
nm_host_session* make_host_session(std::unique_ptr<NativeSession> session){
    if(!session||!session->started())throw std::invalid_argument("Host session requires a started native session");
    auto handle=std::make_unique<nm_host_session>();handle->session=std::move(session);return handle.release();
}
}
