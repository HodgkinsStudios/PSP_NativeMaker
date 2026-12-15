#pragma once
#include <array>
#include <condition_variable>
#include <cfenv>
#include <stdexcept>
#include <cstdint>
#include <exception>
#include <mutex>
#include <new>
#include <system_error>
#include <utility>
#include <thread>
#include <type_traits>

namespace psp_nativemaker {
// Owned by one renderer, called by its sole render thread. The borrowed
// callback and draw memory remain live until every worker has completed.
// Never executes guest code, never queues another draw, never detaches.
class RasterRowPool {
public:
    RasterRowPool()=default;
    RasterRowPool(const RasterRowPool&)=delete;
    RasterRowPool& operator=(const RasterRowPool&)=delete;
    ~RasterRowPool(){
        {std::lock_guard lock(mutex_);stopping_=true;}
        start_.notify_all();
        for(unsigned i=0;i<started_;++i)threads_[i].join();
    }
    unsigned threads_started()const noexcept{return started_;}
    template<class Rows>
    unsigned dispatch(unsigned desired,int first,int last,Rows&& rows){
        desired=desired<1?1:desired>4?4:desired;
        // Lazy creation: if host resources are constrained, fewer workers
        // cover a complete disjoint partition. A later draw can retry.
        while(started_+1<desired){
            try{const auto id=started_;threads_[id]=std::thread([this,id]{worker(id);});++started_;}
            catch(const std::system_error&){break;}
            catch(const std::bad_alloc&){break;}
        }
        const unsigned jobs=desired<started_+1?desired:started_+1;
        std::fenv_t environment{};
        if(jobs==1||std::fegetenv(&environment)!=0){rows(first,last);return 1;}
        using Function=std::remove_reference_t<Rows>;
        // Type-erased, non-owning thunk; no heap allocation per draw.
        struct Invocation{Function* function;};Invocation call{&rows};
        {
            std::lock_guard lock(mutex_);
            context_=&call;invoke_=[](void*p,int a,int b){(*static_cast<Invocation*>(p)->function)(a,b);};
            first_=first;last_=last;active_=jobs-1;pending_=active_;jobs_=jobs;environment_=environment;
            for(auto&e:errors_)e=nullptr;
            ++generation_;
        }
        start_.notify_all();
        try{rows(first+(last-first)*int(jobs-1)/int(jobs),last);}
        catch(...){errors_[jobs-1]=std::current_exception();}
        {
            std::unique_lock lock(mutex_);done_.wait(lock,[this]{return pending_==0;});
            context_=nullptr;invoke_=nullptr;active_=0;
        }
        // Match the transient path's first-row exception precedence, but
        // only after all borrowed spans/callbacks are safe to release.
        for(const auto&e:errors_)if(e)std::rethrow_exception(e);
        return jobs;
    }
private:
    void worker(unsigned id){
        std::uint64_t seen=0;
        std::unique_lock lock(mutex_);
        for(;;){
            start_.wait(lock,[&]{return stopping_||(id<active_&&seen!=generation_);});
            if(stopping_)return;
            seen=generation_;const auto first=first_+(last_-first_)*int(id)/int(jobs_);
            const auto last=first_+(last_-first_)*int(id+1)/int(jobs_);
            auto context=context_;auto invoke=invoke_;auto environment=environment_;
            lock.unlock();
            std::exception_ptr error;
            try{
                // Transient workers inherit the caller's FP environment at
                // creation. Restore that environment for every reused worker.
                if(std::fesetenv(&environment)!=0)throw std::runtime_error("Cannot restore raster worker floating-point environment");
                invoke(context,first,last);
            }catch(...){error=std::current_exception();}
            lock.lock();errors_[id]=std::move(error);if(--pending_==0)done_.notify_one();
        }
    }
    std::mutex mutex_;std::condition_variable start_,done_;
    std::array<std::thread,3> threads_{};
    std::array<std::exception_ptr,4> errors_{};
    void* context_=nullptr;void(*invoke_)(void*,int,int)=nullptr;
    std::fenv_t environment_{};
    std::uint64_t generation_=0;
    unsigned started_=0,active_=0,pending_=0,jobs_=0;
    int first_=0,last_=0;bool stopping_=false;
};
}
