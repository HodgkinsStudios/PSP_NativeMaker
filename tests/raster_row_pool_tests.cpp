#include "../src/nativemaker/raster_row_pool.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string>
using namespace psp_nativemaker;
void check(bool b,const char*why){if(!b)throw std::runtime_error(why);}
int main(){try{
    RasterRowPool pool;
    check(pool.threads_started()==0,"lazy initialization");
    for(int draw=0;draw<1000;++draw){
        std::array<std::atomic<unsigned>,257> hits{};
        unsigned desired=1+draw%4;
        const int first=draw%13,last=257-draw%17;
        const auto jobs=pool.dispatch(desired,first,last,[&](int a,int b){for(int x=a;x<b;++x)++hits[x];});
        check(jobs==desired,"expected available workers");
        for(int x=0;x<257;++x)check(hits[x]==unsigned(x>=first&&x<last),"exact disjoint coverage");
    }
    check(pool.threads_started()==3,"threads reused across varying job counts");
    const auto old_round=std::fegetround();
    for(int rounding:{FE_DOWNWARD,FE_UPWARD,FE_TONEAREST}){
        check(std::fesetround(rounding)==0,"set host rounding");
        pool.dispatch(4,0,4,[&](int,int){check(std::fegetround()==rounding,"reused worker must inherit current FP environment");});
    }
    check(std::fesetround(old_round)==0,"restore host rounding");
    std::array<std::atomic<unsigned>,4> done{};bool caught=false;
    try{pool.dispatch(4,0,4,[&](int a,int){++done[a];if(a==0||a==3)throw std::runtime_error(std::to_string(a));});}
    catch(const std::runtime_error&e){caught=std::string(e.what())=="0";}
    check(caught,"row-order exception precedence");for(auto&n:done)check(n==1,"all rows joined despite errors");
    unsigned result=0;pool.dispatch(1,0,12,[&](int a,int b){result=b-a;});check(result==12,"serial recovery");
    for(auto&n:done)n=0;
    pool.dispatch(4,0,4,[&](int a,int){++done[a];});for(auto&n:done)check(n==1,"parallel recovery");
    // Independent renderer pools do not share borrowed callbacks or work.
    RasterRowPool second;std::array<std::atomic<unsigned>,8> separate{};
    std::thread other([&]{second.dispatch(4,4,8,[&](int a,int){++separate[a];});});
    pool.dispatch(4,0,4,[&](int a,int){++separate[a];});other.join();
    for(auto&n:separate)check(n==1,"independent pools");
    std::cout<<"Persistent row pool: 1000 variable dispatches, exact coverage, ordered exceptions, recovery and separate pools passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
