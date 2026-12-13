#include "psp_nativemaker/gl_compute_raster.hpp"
#include "psp_nativemaker/gl_attachment_cache.hpp"
#include <stdexcept>
#include <vector>
#include <mutex>
#include <limits>
#include <iostream>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <array>
#include <bit>
#include <bitset>
#include <chrono>
#if defined(__linux__)
#include <dlfcn.h>
namespace psp_nativemaker {
namespace {
// Load the stable EGL/GL C ABI at runtime; no development SDK or mandatory
// graphics dependency for the software-only build. Linux EGL OpenGL 4.3.
using P=void*; using I=int; using U=unsigned; using B=unsigned; using Size=std::ptrdiff_t;
constexpr U EGL_NONE=0x3038, EGL_OPENGL_API=0x30a2, EGL_PLATFORM_SURFACELESS_MESA=0x31dd;
using HostClock=std::chrono::steady_clock;
struct HostPhase {
    std::uint64_t& total;HostClock::time_point start=HostClock::now();bool active=true;
    void stop()noexcept{if(active){total+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(HostClock::now()-start).count());active=false;}}
    ~HostPhase(){stop();}
};
constexpr U SSBO=0x90d2, DYNAMIC_DRAW=0x88e8, COMPUTE=0x91b9;
std::mutex context_mutex; bool context_in_use=false;
const char *shader=R"GLSL(#version 430 core
layout(local_size_x=8,local_size_y=8) in;
layout(std430,binding=0) readonly buffer Vert { double v[]; };
layout(std430,binding=1) buffer Col { uint color[]; };
layout(std430,binding=2) buffer Depth { uint depth[]; };
layout(std430,binding=3) readonly buffer Tex { uint tex[]; };
layout(std430,binding=4) readonly buffer State { uint p[]; };
layout(std430,binding=5) readonly buffer Tiles { uint tiles[]; };
#ifdef PSP_MULTI_STATE
uint state_base=0u;
#define S(i) p[state_base+uint(i)]
#else
#define S(i) p[i]
#endif
// All arithmetic uses the reference order, with no contraction. Pixel ownership
// is one invocation per pixel; triangles are processed in submission order.
double edge(int a,int b,double x,double y) { precise double e=(v[b]-v[a])*(y-v[a+1])-(v[b+1]-v[a+1])*(x-v[a]);return e; }
bool topLeft(int a,int b){return v[b+1]<v[a+1]||(v[b+1]==v[a+1]&&v[b]>v[a]);}
bool cmp(uint f,uint a,uint b){return f==1u||(f==2u&&a==b)||(f==3u&&a!=b)||(f==4u&&a<b)||(f==5u&&a<=b)||(f==6u&&a>b)||(f==7u&&a>=b);}
uint rnd(double x){double f=floor(x);return uint(clamp(f+(x-f>=0.5?1.0:0.0),0.0,255.0));}
uvec4 unpack4(uint x){return uvec4(x&255u,(x>>8)&255u,(x>>16)&255u,x>>24);}
uint packGuest(uvec4 c){uint f=S(6);if(f==0u)return (c.r>>3)|((c.g>>2)<<5)|((c.b>>3)<<11);if(f==1u)return (c.r>>3)|((c.g>>3)<<5)|((c.b>>3)<<10)|((c.a>>7)<<15);if(f==2u)return (c.r>>4)|((c.g>>4)<<4)|((c.b>>4)<<8)|((c.a>>4)<<12);return c.r|(c.g<<8)|(c.b<<16)|(c.a<<24);}
uint rgba(uvec4 c){return c.r|(c.g<<8)|(c.b<<16)|(c.a<<24);}
uint mul255(uint a,uint b){return (a*b+127u)/255u;}
uint lerp255(uint a,uint b,uint t){return (a*(255u-t)+b*t+127u)/255u;}
int coord(int x,uint n,bool cl){return cl?clamp(x,0,int(n)-1):int(uint(x)&(n-1u));}
uvec4 texel(uint level,int x,int y){uint dims=S(58u+2u*level),width=dims&65535u,height=dims>>16;return unpack4(tex[S(59u+2u*level)+uint(coord(y,height,(S(13)&2u)!=0u))*width+uint(coord(x,width,(S(13)&1u)!=0u))]);}
uvec4 sampleLevel(uint level,double u,double w,bool linear){uint dims=S(58u+2u*level);u*=double(dims&65535u)/double(S(11));w*=double(dims>>16)/double(S(12));if(!linear)return texel(level,int(floor(u)),int(floor(w)));u-=0.5;w-=0.5;int x=int(floor(u)),y=int(floor(w));dvec4 a=dvec4(texel(level,x,y)),b=dvec4(texel(level,x+1,y)),c=dvec4(texel(level,x,y+1)),d=dvec4(texel(level,x+1,y+1));u-=double(x);w-=double(y);precise dvec4 q=(a*(1.0-u)+b*u)*(1.0-w)+(c*(1.0-u)+d*u)*w;return uvec4(rnd(q.r),rnd(q.g),rnd(q.b),rnd(q.a));}
// No portable GLSL FP64 log2 overload: range-reduced odd atanh series.
// Error near rounding ties and across drivers still requires validation.
double log2d(double x){if(isinf(x))return 1024.0;if(x<=0.0)return -1075.0;int e;precise double m=frexp(x,e);m*=2.0;e-=1;if(m>1.4142135623730950488LF){m*=0.5;e+=1;}precise double t=(m-1.0)/(m+1.0),t2=t*t,term=t,sum=t;for(int i=3;i<=25;i+=2){term*=t2;sum+=term/double(i);}precise double outv=double(e)+sum*2.8853900817779268147LF;return outv;}
uvec4 sampleTex(double u,double w,double gradient,double q){if(S(53)==0u)return sampleLevel(0u,u,w,S(14)!=0u);precise double detail=packDouble2x32(uvec2(S(54),S(55)));if(S(52)==0u)detail+=log2d(max(gradient,1e-30LF));else if(S(52)==2u)detail+=1.0+log2d(max(packDouble2x32(uvec2(S(56),S(57))),1e-30LF)/max(q,1e-30LF));bool linear=detail>0.0?(S(51)&1u)!=0u:S(14)!=0u;double level=clamp(detail,0.0,double(S(50)-1u));if((S(51)&2u)==0u)return sampleLevel(uint(floor(level)+(level-floor(level)>=0.5?1.0:0.0)),u,w,linear);uint lo=uint(floor(level));uvec4 c=sampleLevel(lo,u,w,linear);if(lo+1u<S(50)&&level>double(lo)){uvec4 n=sampleLevel(lo+1u,u,w,linear);for(int k=0;k<4;k++){precise double x=double(c[k])+(double(n[k])-double(c[k]))*(level-double(lo));c[k]=rnd(x);}}return c;}
double dx(int a,int b,int c,int k,double area){precise double val=(v[a+k]*(v[b+1]-v[c+1])+v[b+k]*(v[c+1]-v[a+1])+v[c+k]*(v[a+1]-v[b+1]))/area;return val;}
double dy(int a,int b,int c,int k,double area){precise double val=(v[a+k]*(v[c]-v[b])+v[b+k]*(v[a]-v[c])+v[c+k]*(v[b]-v[a]))/area;return val;}
uvec4 combine(uvec4 c,uvec4 t){uint orig=c.a;uvec4 env=unpack4(S(18));for(int k=0;k<3;k++){if(S(15)==0u)c[k]=mul255(c[k],t[k]);else if(S(15)==1u)c[k]=S(16)!=0u?lerp255(c[k],t[k],t.a):t[k];else if(S(15)==2u)c[k]=lerp255(c[k],env[k],t[k]);else if(S(15)==3u)c[k]=t[k];else c[k]=min(255u,c[k]+t[k]);if(S(17)!=0u)c[k]=min(255u,c[k]*2u);}if(S(16)!=0u&&S(15)!=1u)c.a=S(15)==3u?t.a:mul255(orig,t.a);return c;}
uint expandBits(uint x,uint bits){uint m=(1u<<bits)-1u;return (x*255u+m/2u)/m;}
uvec4 unpackGuest(uint x){uint f=S(6);if(f==0u)return uvec4(expandBits(x&31u,5u),expandBits((x>>5)&63u,6u),expandBits((x>>11)&31u,5u),255u);if(f==1u)return uvec4(expandBits(x&31u,5u),expandBits((x>>5)&31u,5u),expandBits((x>>10)&31u,5u),(x&32768u)!=0u?255u:0u);if(f==2u)return uvec4(expandBits(x&15u,4u),expandBits((x>>4)&15u,4u),expandBits((x>>8)&15u,4u),expandBits((x>>12)&15u,4u));return unpack4(x);}
uint stencilNext(uint old,uint op){uint bits=S(40),m=(1u<<bits)-1u,shift=8u-bits,raw=old>>shift;if(op==1u)raw=0u;else if(op==2u)raw=S(35)>>shift;else if(op==3u)raw^=m;else if(op==4u)raw=min(m,raw+1u);else if(op==5u)raw=raw==0u?0u:raw-1u;return expandBits(raw,bits);}
uint stencilOnly(uint old,uint alpha,uint op){if(op==0u)return old;uint keep=S(7)|packGuest(uvec4(255u,255u,255u,0u));return (packGuest(uvec4(0u,0u,0u,stencilNext(alpha,op)))&~keep)|(old&keep);}
uint factor(uint code,bool src,uvec4 s,uvec4 d,int k){if(code==0u)return src?d[k]:s[k];if(code==1u)return 255u-(src?d[k]:s[k]);if(code==2u)return s.a;if(code==3u)return 255u-s.a;if(code==4u)return d.a;if(code==5u)return 255u-d.a;if(code==6u)return 2u*s.a;if(code==7u)return 2u*(255u-s.a);if(code==8u)return 2u*d.a;if(code==9u)return 2u*(255u-d.a);if(code==10u)return unpack4(src?S(31):S(32))[k];return 0u;}
uint logicRgb(uint op,uint s,uint d){switch(op){case 0u:return 0u;case 1u:return s&d;case 2u:return s&~d;case 3u:return s;case 4u:return ~s&d;case 5u:return d;case 6u:return s^d;case 7u:return s|d;case 8u:return ~(s|d);case 9u:return ~(s^d);case 10u:return ~d;case 11u:return s|~d;case 12u:return ~s;case 13u:return ~s|d;case 14u:return ~(s&d);case 15u:return 255u;}return s;}
double interp(int a,int b,int c,int k,double u,double w,double z,double area){precise double q=(u*v[a+k]+w*v[b+k]+z*v[c+k])/area;return q;}
void main(){uvec2 id=gl_GlobalInvocationID.xy;uint begin=0u,end=p[4],at=0u;bool tiled=p[74]!=0u;
 if(tiled){uint group=gl_WorkGroupID.x,header=group*4u;id=uvec2(tiles[header],tiles[header+1u])+gl_LocalInvocationID.xy;begin=tiles[header+2u];end=begin+tiles[header+3u];at=group*64u+gl_LocalInvocationID.y*8u+gl_LocalInvocationID.x;}
 else at=id.y*p[2]+id.x;
 if(id.x>=p[2]||id.y>=p[3])return;
#ifdef PSP_PHYSICAL_COLOR
 at=p[77]+id.y*p[78]+id.x;uint old=color[at],d=0u;
 uint depth_at=p[80]+id.y*p[81]+id.x,depth_word=depth_at>>1u,depth_shift=(depth_at&1u)*16u;
 if(p[8]!=0u||p[9]!=0u)d=(atomicOr(color[depth_word],0u)>>depth_shift)&65535u;
#else
 uint old=color[at],d=depth[at];
#endif
 double x=double(id.x+p[0])+0.5,y=double(id.y+p[1])+0.5;
 for(uint j=begin;j<end;j++){uint i=tiled?tiles[j]:j;
#ifdef PSP_MULTI_STATE
 state_base=80u*(1u+p[80u*(1u+p[75])+i]);
#ifdef PSP_MULTI_SCISSOR
 if(S(79)!=0u){uvec2 pixel=id+uvec2(p[0],p[1]);uint lo=S(77),hi=S(78);if(pixel.x<(lo&65535u)||pixel.y<(lo>>16)||pixel.x>=(hi&65535u)||pixel.y>=(hi>>16))continue;}
#endif
#endif
#ifdef PSP_SPRITES
 int a=int(i)*42;
 if(x<v[a]||y<v[a+1]||x>=v[a+2]||y>=v[a+3])continue;
 uint dz=uint(clamp(v[a+15],0.0,65535.0));if(S(33)==0u&&S(8)!=0u&&!cmp(S(10),dz,d))continue;
 uvec4 col=uvec4(v[a+16],v[a+17],v[a+18],v[a+19]);uvec3 sec=uvec3(v[a+20],v[a+21],v[a+22]);
 if(S(11)!=0u){precise double X=x-v[a+4],Y=y-v[a+5];precise double q=v[a+6]+v[a+9]*X;if(p[76]==2u)q+=v[a+10]*Y;
 precise double U=(v[a+7]+v[a+11]*X+v[a+12]*Y)/q,V=(v[a+8]+v[a+13]*X+v[a+14]*Y)/q;
 precise double gradient=0.0;if(S(53)!=0u&&S(52)==0u){if(p[76]==2u)gradient=max(max(abs(v[a+11]-U*v[a+9]),abs(v[a+12]-U*v[a+10])),max(abs(v[a+13]-V*v[a+9]),abs(v[a+14]-V*v[a+10])))/q;else gradient=max(max(abs(v[a+11]-U*v[a+9]),abs(v[a+12])),max(abs(v[a+13]-V*v[a+9]),abs(v[a+14])))/q;}
 col=combine(col,sampleTex(U,V,gradient,q));}
 col.rgb=min(uvec3(255u),col.rgb+sec);if(S(48)!=0u&&v[a+23]<255.0){uint ff=uint(clamp(v[a+23],0.0,255.0));col.rgb=(col.rgb*ff+unpack4(S(49)).rgb*(255u-ff)+uvec3(255u))/256u;}
#else
 int a=int(i)*42,b=a+14,c=b+14;precise double area=edge(a,b,v[c],v[c+1]);if(area==0.0)continue;if(area<0.0){int t=a;a=b;b=t;area=-area;}
 precise double u=edge(b,c,x,y),w=edge(c,a,x,y),z=edge(a,b,x,y);
 if(u<0.0||w<0.0||z<0.0||(u==0.0&&!topLeft(b,c))||(w==0.0&&!topLeft(c,a))||(z==0.0&&!topLeft(a,b)))continue;
 uint dz=uint(clamp(interp(a,b,c,2,u,w,z,area),0.0,65535.0));if(S(33)==0u&&S(8)!=0u&&!cmp(S(10),dz,d))continue;
 uvec4 col;uvec3 sec;for(int k=0;k<4;k++)col[k]=S(5)!=0u?rnd(interp(a,b,c,6+k,u,w,z,area)):uint(v[c+6+k]);for(int k=0;k<3;k++)sec[k]=S(5)!=0u?rnd(interp(a,b,c,10+k,u,w,z,area)):uint(v[c+10+k]);
 if(S(11)!=0u){precise double den=u*v[a+5]+w*v[b+5]+z*v[c+5];precise double U=(u*v[a+3]+w*v[b+3]+z*v[c+3])/den;precise double V=(u*v[a+4]+w*v[b+4]+z*v[c+4])/den;precise double q=den/area,gradient=0.0;if(S(53)!=0u&&S(52)==0u){precise double ux=dx(a,b,c,3,area),uy=dy(a,b,c,3,area),vx=dx(a,b,c,4,area),vy=dy(a,b,c,4,area),qx=dx(a,b,c,5,area),qy=dy(a,b,c,5,area);gradient=max(max(abs(ux-U*qx),abs(uy-U*qy)),max(abs(vx-V*qx),abs(vy-V*qy)))/q;}col=combine(col,sampleTex(U,V,gradient,q));}
 col.rgb=min(uvec3(255u),col.rgb+sec);if(S(48)!=0u){double f=interp(a,b,c,13,u,w,z,area);if(f<255.0){uint ff=uint(clamp(f,0.0,255.0));col.rgb=(col.rgb*ff+unpack4(S(49)).rgb*(255u-ff)+uvec3(255u))/256u;}}
#endif
 if(S(23)!=0u&&!cmp(S(24),(rgba(col)&0xffffffu)&S(26),S(25)&S(26)))continue;if(S(19)!=0u&&!cmp(S(20),col.a&S(22),S(21)&S(22)))continue;
 uvec4 dst=unpackGuest(old);
 if(S(33)!=0u&&!cmp(S(34),S(35)&S(36),dst.a&S(36))){old=stencilOnly(old,dst.a,S(37));continue;}
 if(S(8)!=0u&&!cmp(S(10),dz,d)){if(S(33)!=0u)old=stencilOnly(old,dst.a,S(38));continue;}
 if(S(9)!=0u)d=dz;int offset=0;if(S(41)!=0u){uint q=(S(42u+((id.y+p[1])&3u))>>(4u*((id.x+p[0])&3u)))&15u;offset=q<8u?int(q):int(q)-16;}
 if(S(27)!=0u){uvec4 source=col;uint eq=S(30);for(int k=0;k<3;k++){int a0=int(source[k]),b0=int(dst[k]),val;if(eq>=3u)val=eq==3u?min(a0,b0):eq==4u?max(a0,b0):abs(a0-b0);else{int aa=int(mul255(source[k],factor(S(28),true,source,dst,k))),bb=int(mul255(dst[k],factor(S(29),false,source,dst,k)));val=eq==0u?aa+bb:eq==1u?aa-bb:bb-aa;}col[k]=uint(clamp(val+offset,0,255));}}
 else if(S(41)!=0u)for(int k=0;k<3;k++)col[k]=uint(clamp(int(col[k])+offset,0,255));
 if(S(46)!=0u)for(int k=0;k<3;k++)col[k]=logicRgb(S(47),col[k],dst[k])&255u;if(S(33)!=0u)col.a=stencilNext(dst.a,S(39));old=(packGuest(col)&~S(7))|(old&S(7));}
 color[at]=old;
#ifndef PSP_PHYSICAL_COLOR
 depth[at]=d;
#else
 // D16 rows may share a physical uint between adjacent invocations. Atomic
 // masked CAS preserves the other halfword, including pixels outside the draw.
 if(p[9]!=0u){uint mask=65535u<<depth_shift,old_word=atomicOr(color[depth_word],0u);
   for(;;){uint desired=(old_word&~mask)|((d&65535u)<<depth_shift);uint seen=atomicCompSwap(color[depth_word],old_word,desired);if(seen==old_word)break;old_word=seen;}}
#endif
}
)GLSL";
}
struct GlComputeRaster::Impl {
    P egl{},display{},context{},surface{}; bool claimed=false; U program{},multi_program{},multi_scissor_program{},sprite_program{},buffers[6]{}; Stats stats{};std::uint64_t multi_scissor_draws=0;std::string name;
    std::vector<std::uint8_t> snapshots[6];
    bool hardware_enabled=false,hardware_failed=false;
    U hardware_program{},hardware_fbo{},hardware_color{},hardware_depth{},hardware_vao{},hardware_vbo{};
    std::unique_ptr<GlAttachmentCache> color_cache,depth_cache;
    static constexpr std::size_t page_size=4096, edram_size=2*1024*1024;
    U page_buffer{},physical_color_program{}; bool page_poisoned=false; std::bitset<edram_size/page_size> seeded;
    PageStoreStats page_stats{};
    static constexpr U copy_read=0x8f36, copy_write=0x8f37;
    void page_check() {
        if (page_poisoned || get_current()!=context) throw std::runtime_error("EDRAM device store unavailable");
        if (error()) {page_poisoned=true;throw std::runtime_error("EDRAM preexisting GL error");}
    }
    void page_result() {if(error()){page_poisoned=true;throw std::runtime_error("EDRAM device operation failed");}}
    void page_init() {
        if(page_buffer)return;
        gl_fn<void(*)(I,U*)>("glGenBuffers")(1,&page_buffer);
        bind_buffer(copy_write,page_buffer);buffer_data(copy_write,edram_size,nullptr,DYNAMIC_DRAW);
        page_result();if(!page_buffer){page_poisoned=true;throw std::runtime_error("EDRAM buffer allocation failed");}
    }
    static bool valid_page(std::uint32_t at,std::size_t n){return n==page_size&&at%page_size==0&&at<=edram_size-page_size;}
    bool covered(std::uint32_t at,std::size_t n)const {
        if(!n||at>=edram_size||n>edram_size-at)return false;
        for(auto p=std::size_t(at)/page_size;p<=(at+n-1)/page_size;++p)if(!seeded.test(p))return false;
        return true;
    }
    std::size_t resident_slots=0;bool resident_depth_dirty=false;
    P (*get_proc)(const char*){}; B (*terminate)(P){};B (*make_current)(P,P,P,P){};B (*destroy_context)(P,P){};B (*destroy_surface)(P,P){};P (*get_current)(){};
    void (*delete_program)(U){};void (*delete_buffers)(I,const U*){};void (*bind_buffer)(U,U){};void (*buffer_data)(U,Size,const void*,U){};void (*bind_base)(U,U,U){};void (*use_program)(U){};void (*dispatch)(U,U,U){};void (*barrier)(U){};void (*get_data)(U,Size,Size,void*){};U (*error)(){};
    template<class T>T egl_fn(const char*n){auto f=reinterpret_cast<T>(dlsym(egl,n));if(!f)throw std::runtime_error(std::string("EGL missing ")+n);return f;}
    template<class T>T gl_fn(const char*n){auto f=reinterpret_cast<T>(get_proc(n));if(!f)throw std::runtime_error(std::string("OpenGL missing ")+n);return f;}
    U compile_program(const char*source){
        auto create_shader=gl_fn<U(*)(U)>("glCreateShader");auto shader_source=gl_fn<void(*)(U,I,const char*const*,const I*)>("glShaderSource");auto compile=gl_fn<void(*)(U)>("glCompileShader");auto shader_iv=gl_fn<void(*)(U,U,I*)>("glGetShaderiv");auto shader_log=gl_fn<void(*)(U,I,I*,char*)>("glGetShaderInfoLog");auto del_shader=gl_fn<void(*)(U)>("glDeleteShader");auto create_program=gl_fn<U(*)()>("glCreateProgram");auto attach=gl_fn<void(*)(U,U)>("glAttachShader");auto link=gl_fn<void(*)(U)>("glLinkProgram");auto program_iv=gl_fn<void(*)(U,U,I*)>("glGetProgramiv");auto program_log=gl_fn<void(*)(U,I,I*,char*)>("glGetProgramInfoLog");delete_program=gl_fn<void(*)(U)>("glDeleteProgram");
        U sh=create_shader(COMPUTE);shader_source(sh,1,&source,nullptr);compile(sh);I ok=0;shader_iv(sh,0x8b81,&ok);if(!ok){char log[4096]{};shader_log(sh,sizeof(log),nullptr,log);del_shader(sh);throw std::runtime_error(std::string("GL compute shader: ")+log);}U result=create_program();attach(result,sh);link(result);del_shader(sh);program_iv(result,0x8b82,&ok);if(!ok){char log[4096]{};program_log(result,sizeof(log),nullptr,log);delete_program(result);throw std::runtime_error(std::string("GL compute link: ")+log);}
        return result;
    }
    // Fixed-size attachments are allocations only: each submission uploads the
    // current guest rectangle and reads it back before returning. No cross-event
    // ownership is assumed. Integer color and D16 match the guest representation.
    void init_hardware(){
        constexpr const char*vs=R"GLSL(#version 430 core
layout(location=0) in vec2 position;
flat out int primitive;
void main(){primitive=gl_VertexID/3;gl_Position=vec4(position,0,1);}
)GLSL";
        std::string fs(shader);const auto main=fs.find("void main(){uvec2");
        const auto first=fs.find(" int a=int(i)*42,b=a+14,c=b+14;");
        const auto last=fs.find(" uvec4 dst=unpackGuest(old);");
        if(main==std::string::npos||first==std::string::npos||last==std::string::npos)throw std::logic_error("GL shared fragment source markers");
        auto body=fs.substr(first,last-first);auto pp=body.find("#endif");body.erase(pp,6);
        const std::string early="if(S(33)==0u&&S(8)!=0u&&!cmp(S(10),dz,d))continue;";
        auto ep=body.find(early);if(ep==std::string::npos)throw std::logic_error("GL shared depth marker");body.erase(ep,early.size());
        for(std::size_t at=0;(at=body.find("continue;",at))!=std::string::npos;)body.replace(at,9,"discard;");
        fs.resize(main);const std::string local="layout(local_size_x=8,local_size_y=8) in;";fs.erase(fs.find(local),local.size());
        fs+=R"GLSL(
flat in int primitive;
layout(location=0) out uvec4 outputColor;
void main(){uint i=uint(primitive);uvec2 id=uvec2(gl_FragCoord.xy)-uvec2(p[0],p[1]);double x=double(id.x+p[0])+0.5,y=double(id.y+p[1])+0.5;
)GLSL"+body+R"GLSL(
 if(S(41)!=0u){uint q=(S(42u+((id.y+p[1])&3u))>>(4u*((id.x+p[0])&3u)))&15u;int offset=q<8u?int(q):int(q)-16;for(int k=0;k<3;k++)col[k]=uint(clamp(int(col[k])+offset,0,255));}
 uint f=S(6);outputColor=f==0u?uvec4(col.r>>3,col.g>>2,col.b>>3,0):f==1u?uvec4(col.r>>3,col.g>>3,col.b>>3,col.a>>7):f==2u?col>>4:col;gl_FragDepth=float(dz)/65535.0;
}
)GLSL";
        auto create=gl_fn<U(*)(U)>("glCreateShader");auto source=gl_fn<void(*)(U,I,const char*const*,const I*)>("glShaderSource");auto compile=gl_fn<void(*)(U)>("glCompileShader");auto iv=gl_fn<void(*)(U,U,I*)>("glGetShaderiv");auto log=gl_fn<void(*)(U,I,I*,char*)>("glGetShaderInfoLog");auto del=gl_fn<void(*)(U)>("glDeleteShader");
        U shaders[2]{};try{for(unsigned j=0;j<2;++j){const char*src=j?fs.c_str():vs;shaders[j]=create(j?0x8b30:0x8b31);source(shaders[j],1,&src,nullptr);compile(shaders[j]);I ok=0;iv(shaders[j],0x8b81,&ok);if(!ok){char msg[4096]{};log(shaders[j],sizeof(msg),nullptr,msg);throw std::runtime_error(std::string("GL hardware shader: ")+msg);}}
            hardware_program=gl_fn<U(*)()>("glCreateProgram")();for(auto sh:shaders)gl_fn<void(*)(U,U)>("glAttachShader")(hardware_program,sh);gl_fn<void(*)(U)>("glLinkProgram")(hardware_program);I ok=0;gl_fn<void(*)(U,U,I*)>("glGetProgramiv")(hardware_program,0x8b82,&ok);if(!ok)throw std::runtime_error("GL hardware link failed");
        }catch(...){for(auto sh:shaders)if(sh)del(sh);throw;}for(auto sh:shaders)del(sh);
        auto gen_tex=gl_fn<void(*)(I,U*)>("glGenTextures");auto bind_tex=gl_fn<void(*)(U,U)>("glBindTexture");auto image=gl_fn<void(*)(U,I,I,I,I,I,U,U,const void*)>("glTexImage2D");auto param=gl_fn<void(*)(U,U,I)>("glTexParameteri");
        gen_tex(1,&hardware_color);gen_tex(1,&hardware_depth);for(unsigned j=0;j<2;++j){bind_tex(0x0de1,j?hardware_depth:hardware_color);param(0x0de1,0x2801,0x2600);param(0x0de1,0x2800,0x2600);image(0x0de1,0,j?0x81a5:0x8d7c,1024,1024,0,j?0x1902:0x8d99,j?0x1403:0x1401,nullptr);}
        gl_fn<void(*)(I,U*)>("glGenFramebuffers")(1,&hardware_fbo);gl_fn<void(*)(U,U)>("glBindFramebuffer")(0x8d40,hardware_fbo);auto attach=gl_fn<void(*)(U,U,U,U,I)>("glFramebufferTexture2D");attach(0x8d40,0x8ce0,0x0de1,hardware_color,0);attach(0x8d40,0x8d00,0x0de1,hardware_depth,0);if(gl_fn<U(*)(U)>("glCheckFramebufferStatus")(0x8d40)!=0x8cd5)throw std::runtime_error("GL hardware FBO incomplete");
        gl_fn<void(*)(I,U*)>("glGenVertexArrays")(1,&hardware_vao);gl_fn<void(*)(I,U*)>("glGenBuffers")(1,&hardware_vbo);gl_fn<void(*)(U)>("glBindVertexArray")(hardware_vao);bind_buffer(0x8892,hardware_vbo);gl_fn<void(*)(U,I,U,unsigned char,I,const void*)>("glVertexAttribPointer")(0,2,0x1406,0,0,nullptr);gl_fn<void(*)(U)>("glEnableVertexAttribArray")(0);if(error())throw std::runtime_error("GL hardware initialization failed");
        color_cache=std::make_unique<GlAttachmentCache>(1024,4);depth_cache=std::make_unique<GlAttachmentCache>(1024,2);
    }
    U program_for(bool multi,bool sprite,bool scissor){if(sprite){if(!sprite_program){std::string source(shader);source.insert(source.find('\n')+1,"#define PSP_SPRITES 1\n");sprite_program=compile_program(source.c_str());}return sprite_program;}if(!multi)return program;if(scissor){if(!multi_scissor_program){std::string source(shader);source.insert(source.find('\n')+1,"#define PSP_MULTI_STATE 1\n#define PSP_MULTI_SCISSOR 1\n");multi_scissor_program=compile_program(source.c_str());}return multi_scissor_program;}if(!multi_program){std::string source(shader);source.insert(source.find('\n')+1,"#define PSP_MULTI_STATE 1\n");multi_program=compile_program(source.c_str());}return multi_program;}
    void init(){
        {std::lock_guard lock(context_mutex);if(context_in_use)throw std::runtime_error("experimental GL supports one active renderer per process");context_in_use=true;claimed=true;}
        egl=dlopen("libEGL.so.1",RTLD_NOW|RTLD_LOCAL);if(!egl)throw GlUnavailable("libEGL.so.1 unavailable");
        get_proc=egl_fn<P(*)(const char*)>("eglGetProcAddress");terminate=egl_fn<B(*)(P)>("eglTerminate");make_current=egl_fn<B(*)(P,P,P,P)>("eglMakeCurrent");destroy_context=egl_fn<B(*)(P,P)>("eglDestroyContext");destroy_surface=egl_fn<B(*)(P,P)>("eglDestroySurface");get_current=egl_fn<P(*)()>("eglGetCurrentContext");
        if(get_current())throw std::runtime_error("experimental GL needs its own host context");
        auto initialize=egl_fn<B(*)(P,I*,I*)>("eglInitialize");auto default_display=egl_fn<P(*)(P)>("eglGetDisplay");auto platform=reinterpret_cast<P(*)(U,P,const I*)>(get_proc("eglGetPlatformDisplayEXT"));I major=0,minor=0;
        if(platform)display=platform(EGL_PLATFORM_SURFACELESS_MESA,nullptr,nullptr);
        if(!display||!initialize(display,&major,&minor)){display=default_display(nullptr);if(!display||!initialize(display,&major,&minor)){display=nullptr;throw GlUnavailable("EGL display initialization failed");}}
        if(!egl_fn<B(*)(U)>("eglBindAPI")(EGL_OPENGL_API))throw GlUnavailable("EGL desktop OpenGL unavailable");
        const I cfg[]={0x3033,1,0x3040,8,0x3024,8,0x3023,8,0x3022,8,EGL_NONE}; P config=nullptr;I n=0;
        if(!egl_fn<B(*)(P,const I*,P*,I,I*)>("eglChooseConfig")(display,cfg,&config,1,&n)||n!=1)throw GlUnavailable("EGL pbuffer config unavailable");
        const I ca[]={0x3098,4,0x30fb,3,0x30fd,1,EGL_NONE};context=egl_fn<P(*)(P,P,P,const I*)>("eglCreateContext")(display,config,nullptr,ca);if(!context)throw GlUnavailable("OpenGL 4.3 context unavailable");
        const I sa[]={0x3057,1,0x3056,1,EGL_NONE};surface=egl_fn<P(*)(P,P,const I*)>("eglCreatePbufferSurface")(display,config,sa);if(!surface||!make_current(display,surface,surface,context))throw GlUnavailable("EGL pbuffer/current failed");
        auto get_string=gl_fn<const unsigned char*(*)(U)>("glGetString");auto s=get_string(0x1f01);name=s?reinterpret_cast<const char*>(s):"unknown";
        program=compile_program(shader);
        delete_buffers=gl_fn<void(*)(I,const U*)>("glDeleteBuffers");gl_fn<void(*)(I,U*)>("glGenBuffers")(6,buffers);bind_buffer=gl_fn<void(*)(U,U)>("glBindBuffer");buffer_data=gl_fn<void(*)(U,Size,const void*,U)>("glBufferData");bind_base=gl_fn<void(*)(U,U,U)>("glBindBufferBase");use_program=gl_fn<void(*)(U)>("glUseProgram");dispatch=gl_fn<void(*)(U,U,U)>("glDispatchCompute");barrier=gl_fn<void(*)(U)>("glMemoryBarrier");get_data=gl_fn<void(*)(U,Size,Size,void*)>("glGetBufferSubData");error=gl_fn<U(*)()>("glGetError");if(error())throw std::runtime_error("GL initialization error");
    }
    ~Impl(){if(context&&get_current&&get_current()==context){if(delete_buffers){delete_buffers(6,buffers);if(page_buffer)delete_buffers(1,&page_buffer);}if(delete_program&&physical_color_program)delete_program(physical_color_program);if(delete_program&&program)delete_program(program);if(delete_program&&multi_program)delete_program(multi_program);if(delete_program&&multi_scissor_program)delete_program(multi_scissor_program);if(delete_program&&sprite_program)delete_program(sprite_program);if(delete_program&&hardware_program)delete_program(hardware_program);make_current(display,nullptr,nullptr,nullptr);}if(surface&&destroy_surface)destroy_surface(display,surface);if(context&&destroy_context)destroy_context(display,context);if(display&&terminate)terminate(display);if(egl)dlclose(egl);if(claimed){std::lock_guard lock(context_mutex);context_in_use=false;}}
    void remember(unsigned i,const void*d,Size bytes){auto&v=snapshots[i];v.resize(bytes);std::memcpy(v.data(),d,bytes);}
    void upload(unsigned i,const void*d,Size bytes){auto&v=snapshots[i];if(v.size()==std::size_t(bytes)&&!std::memcmp(v.data(),d,bytes)){stats.reused_bytes+=bytes;++stats.reuse_uploads;return;}bind_buffer(SSBO,buffers[i]);buffer_data(SSBO,bytes,d,DYNAMIC_DRAW);bind_base(SSBO,i,buffers[i]);remember(i,d,bytes);stats.upload_bytes+=bytes;}
    void invalidate(){for(auto&v:snapshots)v.clear();if(color_cache)color_cache->invalidate();if(depth_cache)depth_cache->invalidate();}
};
GlComputeRaster::GlComputeRaster():impl_(std::make_unique<Impl>()){impl_->init();std::cerr<<"experimental GL compute renderer: "<<impl_->name<<'\n';}
GlComputeRaster::~GlComputeRaster(){auto s=stats();std::cerr<<"GL multi-scissor draws="<<impl_->multi_scissor_draws<<'\n';std::cerr<<"GL compute draws="<<s.draws<<" fallbacks="<<s.fallbacks<<" pixels="<<s.pixels<<" upload_bytes="<<s.upload_bytes<<" download_bytes="<<s.download_bytes<<" reused_bytes="<<s.reused_bytes<<" reused_uploads="<<s.reuse_uploads<<'\n';std::cerr<<"GL tiles draws="<<s.tiled_draws<<" slots="<<s.tiled_pixels<<" candidate_tests="<<s.tile_candidate_tests<<" rectangular_tests="<<s.rectangle_candidate_tests<<'\n';std::cerr<<"GL resident reuses="<<s.resident_reuses<<" commits="<<s.resident_commits<<" avoided_color_readback="<<s.resident_avoided_readback_bytes<<'\n';std::cerr<<"GL multi-state draws="<<s.multistate_draws<<" state_groups="<<s.multistate_groups<<'\n';std::cerr<<"GL sprite draws="<<s.sprite_draws<<'\n';if(impl_->hardware_enabled)std::cerr<<"GL hardware draws="<<s.hardware_draws<<" triangles="<<s.hardware_triangles<<" fallback="<<s.hardware_fallbacks<<" upload="<<s.hardware_upload_bytes<<" readback="<<s.hardware_download_bytes<<" transactions="<<s.hardware_transactions<<" merged_groups="<<s.hardware_merged_groups<<" union_reuse_bytes="<<s.hardware_target_reuse_bytes<<" attachment_avoided_bytes="<<s.hardware_attachment_avoided_bytes<<" attachment_upload_calls="<<s.hardware_attachment_upload_calls<<" attachment_full_skips="<<s.hardware_attachment_full_skips<<" preflight_rejections="<<s.hardware_preflight_rejections<<'\n';std::cerr<<"GL host phases ns compute_upload="<<s.compute_upload_host_ns<<" compute_dispatch="<<s.compute_dispatch_host_ns<<" compute_readback="<<s.compute_readback_host_ns<<" hardware_preflight="<<s.hardware_preflight_host_ns<<" hardware_stage="<<s.hardware_stage_host_ns<<" hardware_attachment="<<s.hardware_attachment_host_ns<<" hardware_draw="<<s.hardware_draw_host_ns<<" hardware_readback="<<s.hardware_readback_host_ns<<" hardware_publish="<<s.hardware_publish_host_ns<<'\n';std::cerr<<"GL reject counts (nontri,count,span,lod,size,small,sparse,other)=";for(auto n:s.rejected)std::cerr<<n<<',';std::cerr<<'\n';}
const std::string& GlComputeRaster::renderer()const noexcept{return impl_->name;}
GlComputeRaster::Stats GlComputeRaster::stats()const noexcept{return impl_->stats;}
void GlComputeRaster::fallback(unsigned reasons,std::uint64_t count)noexcept{impl_->stats.fallbacks+=count;for(unsigned i=0;i<8;++i)if(reasons&(1u<<i))impl_->stats.rejected[i]+=count;}
void GlComputeRaster::enable_hardware() noexcept{impl_->hardware_enabled=true;}
bool GlComputeRaster::hardware_enabled()const noexcept{return impl_->hardware_enabled&&!impl_->hardware_failed;}
bool GlComputeRaster::try_hardware(const std::array<std::uint32_t,80>&p,std::span<const double>v,std::span<std::uint32_t>c,std::span<std::uint32_t>d,std::span<const std::uint32_t>t){
    const HardwareDraw draw{p,v,t};return try_hardware_batch(std::span(&draw,1),c,d);
}
bool GlComputeRaster::try_hardware_batch(std::span<const HardwareDraw> draws,std::span<std::uint32_t>c,std::span<std::uint32_t>d,const std::function<void()>&stage){
    auto&s=*impl_;if(!hardware_enabled())return false;
    HostPhase preflight_time{s.stats.hardware_preflight_host_ns};bool preflight=true;auto reject=[&](){++s.stats.hardware_fallbacks;if(preflight)++s.stats.hardware_preflight_rejections;return false;};
    if(draws.empty()||draws.size()>16||(!stage&&s.resident_slots))return reject();
    const auto p0=draws.front().state;const auto n=std::uint64_t(p0[2])*p0[3];
    if(!n||p0[0]>1023||p0[1]>1023||p0[2]>1024-p0[0]||p0[3]>1024-p0[1]||c.size()!=n||d.size()!=n||p0[6]>3)return reject();
    // Preserve complete guest color fields using hardware channel masks. A
    // partial bit mask cannot be represented by glColorMask and must fall back.
    constexpr std::array<std::array<unsigned,4>,4> masks{{{31,2016,63488,0},{31,992,31744,32768},{15,240,3840,61440},{255,65280,16711680,4278190080u}}};
    const auto& cm=masks[p0[6]];std::array<unsigned,4> shifts{};for(unsigned k=0;k<4;++k)if(cm[k])shifts[k]=std::countr_zero(cm[k]);
    std::vector<std::vector<float>> geometry;geometry.reserve(draws.size());bool depth_needed=false,depth_dirty=false;std::uint64_t triangles=0,vertex_bytes=0,all_texels=0;
    // Validate every group before the first GL draw. No guest bytes can be
    // committed until every group and final readback have succeeded.
    for(const auto&draw:draws){const auto p=draw.state;const auto v=draw.vertices;const auto t=draw.texture;
        if(!std::equal(p.begin(),p.begin()+4,p0.begin())||p[6]!=p0[6]||p[4]==0||p[4]>128||v.size()!=p[4]*42u||p[27]||p[33]||p[46]||p[74]||p[75]||p[76]||p[10]>7||p[8]>1||p[9]>1)return reject();
        triangles+=p[4];if(triangles>512)return reject();depth_needed|=p[8]||p[9];depth_dirty|=p[9]!=0;
        for(auto m:cm)if((p[7]&m)!=0&&(p[7]&m)!=m)return reject();
        if(p[50]>8||p[51]>7||p[51]==2||p[51]==3||p[52]>3||p[53]>1||p[14]>1||(p[11]==0)!=(p[50]==0))return reject();
        std::uint64_t texels=0;for(unsigned j=0;j<p[50];++j){auto w=p[58+2*j]&65535u,h=p[58+2*j]>>16;if(!w||!h||w>512||h>512||(w&(w-1))||(h&(h-1))||p[59+2*j]!=texels||(j==0&&(w!=p[11]||h!=p[12])))return reject();texels+=std::uint64_t(w)*h;}all_texels+=texels;if(all_texels>524288||t.size()!=std::max<std::uint64_t>(1,texels))return reject();
        // Expand each genuine triangle around its centroid by >= one pixel in
        // perpendicular distance. Host rasterization conservatively generates
        // coverage; the guest edge rule is evaluated in the fragment shader.
        auto&xy=geometry.emplace_back();xy.reserve(p[4]*6);
        for(unsigned j=0;j<p[4];++j){const double*a=v.data()+j*42;double x[3],y[3];for(unsigned k=0;k<3;++k){x[k]=a[k*14];y[k]=a[k*14+1];if(!std::isfinite(x[k])||!std::isfinite(y[k])||std::abs(x[k])>4096||std::abs(y[k])>4096)return reject();}double area=std::abs((x[1]-x[0])*(y[2]-y[0])-(y[1]-y[0])*(x[2]-x[0]));double longest=0;for(unsigned k=0;k<3;++k)longest=std::max(longest,std::hypot(x[(k+1)%3]-x[k],y[(k+1)%3]-y[k]));if(!std::isfinite(area))return reject();if(area==0){xy.insert(xy.end(),6,0.f);continue;}double scale=1+3*longest/area;if(scale>8)return reject();double cx=(x[0]+x[1]+x[2])/3,cy=(y[0]+y[1]+y[2])/3;for(unsigned k=0;k<3;++k){double xx=cx+(x[k]-cx)*scale,yy=cy+(y[k]-cy)*scale;if(std::abs(xx)>8192||std::abs(yy)>8192)return reject();xy.push_back(float(2*(xx-p[0])/p[2]-1));xy.push_back(float(2*(yy-p[1])/p[3]-1));}}
        vertex_bytes+=xy.size()*sizeof(float);
    }
    // Commit and stage only after eligibility. Never swallow a commit error.
    preflight_time.stop();preflight=false;{HostPhase phase{s.stats.hardware_stage_host_ns};if(stage)stage();}if(s.resident_slots)return reject();
    try{
        HostPhase attachment_time{s.stats.hardware_attachment_host_ns};
        if(s.get_current()!=s.context&&!s.make_current(s.display,s.surface,s.surface,s.context))throw std::runtime_error("GL hardware context lost");if(!s.hardware_program)s.init_hardware();
        auto bind_fbo=s.gl_fn<void(*)(U,U)>("glBindFramebuffer");bind_fbo(0x8d40,s.hardware_fbo);s.gl_fn<void(*)(U)>("glBindVertexArray")(s.hardware_vao);
        auto bind_tex=s.gl_fn<void(*)(U,U)>("glBindTexture");auto sub=s.gl_fn<void(*)(U,I,I,I,I,I,U,U,const void*)>("glTexSubImage2D");auto pixel=s.gl_fn<void(*)(U,I)>("glPixelStorei");pixel(0x0cf5,1);pixel(0x0d05,1);
        const GlAttachmentCache::Rect region{p0[0],p0[1],p0[2],p0[3]};
        std::uint64_t attachment_up=0,attachment_saved=0,upload_calls=0,full_skips=0;
        auto upload_attachment=[&](GlAttachmentCache&cache,U texture,U format,U type,unsigned bytes,const void*raw){
            const auto data=std::span(static_cast<const std::uint8_t*>(raw),std::size_t(n)*bytes);
            const auto plan=cache.plan(region,data);attachment_up+=plan.pixels*bytes;attachment_saved+=(n-plan.pixels)*bytes;upload_calls+=plan.uploads.size();full_skips+=plan.uploads.empty();
            if(plan.uploads.empty())return;bind_tex(0x0de1,texture);pixel(0x0cf2,I(region.w)); // GL_UNPACK_ROW_LENGTH
            for(auto r:plan.uploads){const auto off=(std::size_t(r.y-region.y)*region.w+r.x-region.x)*bytes;sub(0x0de1,0,I(r.x),I(r.y),I(r.w),I(r.h),format,type,data.data()+off);}
            pixel(0x0cf2,0);
        };
        std::vector<std::uint16_t> depth;if(depth_needed){depth.assign(d.begin(),d.end());upload_attachment(*s.depth_cache,s.hardware_depth,0x1902,0x1403,2,depth.data());}
        std::vector<std::uint8_t> color(n*4);if(p0[6]==3&&std::endian::native==std::endian::little)std::memcpy(color.data(),c.data(),color.size());else for(std::size_t i=0;i<n;++i)for(unsigned k=0;k<4;++k)color[i*4+k]=std::uint8_t((c[i]&cm[k])>>shifts[k]);
        upload_attachment(*s.color_cache,s.hardware_color,0x8d99,0x1401,4,color.data());
        s.gl_fn<void(*)(I,I,I,I)>("glViewport")(I(region.x),I(region.y),I(region.w),I(region.h));auto enable=s.gl_fn<void(*)(U)>("glEnable"),disable=s.gl_fn<void(*)(U)>("glDisable");for(U cap:{0x0be2u,0x0b44u,0x0bd0u,0x0b90u,0x8db9u})disable(cap);
        // Expanded triangles cannot dirty pixels outside the readback region.
        enable(0x0c11);s.gl_fn<void(*)(I,I,I,I)>("glScissor")(I(region.x),I(region.y),I(region.w),I(region.h));
        constexpr U funcs[]={0x0200,0x0207,0x0202,0x0205,0x0201,0x0203,0x0204,0x0206};auto depth_func=s.gl_fn<void(*)(U)>("glDepthFunc");auto depth_mask=s.gl_fn<void(*)(unsigned char)>("glDepthMask");auto color_mask=s.gl_fn<void(*)(unsigned char,unsigned char,unsigned char,unsigned char)>("glColorMask");auto draw_arrays=s.gl_fn<void(*)(U,I,I)>("glDrawArrays");
        attachment_time.stop();HostPhase draw_time{s.stats.hardware_draw_host_ns};
        s.use_program(s.hardware_program);for(std::size_t j=0;j<draws.size();++j){const auto p=draws[j].state;const auto v=draws[j].vertices;const auto t=draws[j].texture;const auto&xy=geometry[j];
            s.upload(0,v.data(),v.size_bytes());s.upload(3,t.data(),t.size_bytes());s.upload(4,p.data(),p.size_bytes());s.bind_buffer(0x8892,s.hardware_vbo);s.buffer_data(0x8892,Size(xy.size()*sizeof(float)),xy.data(),DYNAMIC_DRAW);
            if(p[8]||p[9])enable(0x0b71);else disable(0x0b71);depth_func(p[8]?funcs[p[10]]:0x0207);depth_mask(p[9]?1:0);color_mask(!(p[7]&cm[0]),!(p[7]&cm[1]),!(p[7]&cm[2]),!(p[7]&cm[3]));if(s.error())throw std::runtime_error("GL hardware upload failed");draw_arrays(4,0,I(p[4]*3));
        }
        draw_time.stop();HostPhase read_time{s.stats.hardware_readback_host_ns};
        auto read=s.gl_fn<void(*)(I,I,I,I,U,U,void*)>("glReadPixels");read(I(region.x),I(region.y),I(region.w),I(region.h),0x8d99,0x1401,color.data());if(depth_dirty)read(I(region.x),I(region.y),I(region.w),I(region.h),0x1902,0x1403,depth.data());if(s.error())throw std::runtime_error("GL hardware draw/readback failed");
        read_time.stop();HostPhase publish_time{s.stats.hardware_publish_host_ns};
        s.color_cache->publish(region,color);if(depth_needed)s.depth_cache->publish(region,std::span(reinterpret_cast<const std::uint8_t*>(depth.data()),depth.size()*sizeof(std::uint16_t)));
        if(p0[6]==3&&std::endian::native==std::endian::little)std::memcpy(c.data(),color.data(),color.size());else for(std::size_t i=0;i<n;++i){unsigned packed=0;for(unsigned k=0;k<4;++k)packed|=(unsigned(color[i*4+k])<<shifts[k])&cm[k];c[i]=packed;}if(depth_dirty)std::copy(depth.begin(),depth.end(),d.begin());
        s.stats.hardware_attachment_avoided_bytes+=attachment_saved;s.stats.hardware_attachment_upload_calls+=upload_calls;s.stats.hardware_attachment_full_skips+=full_skips;auto up=attachment_up+vertex_bytes;auto down=c.size_bytes()+(depth_dirty?depth.size()*sizeof(std::uint16_t):0);s.stats.upload_bytes+=up;s.stats.download_bytes+=down;s.stats.hardware_upload_bytes+=up;s.stats.hardware_download_bytes+=down;s.stats.hardware_draws+=draws.size();s.stats.hardware_triangles+=triangles;s.stats.draws+=draws.size();s.stats.pixels+=n;++s.stats.hardware_transactions;if(draws.size()>1){s.stats.hardware_merged_groups+=draws.size();s.stats.hardware_target_reuse_bytes+=(draws.size()-1)*c.size_bytes();}return true;
    }catch(const std::exception&e){std::cerr<<"GL hardware disabled after failure: "<<e.what()<<'\n';s.hardware_failed=true;s.invalidate();for(unsigned i=0;i<16&&s.error&&s.error();++i){}return reject();}
}
void GlComputeRaster::seed_edram_page(std::uint32_t at,std::span<const std::uint8_t> bytes){
    if(!Impl::valid_page(at,bytes.size()))throw std::invalid_argument("invalid EDRAM seed page");
    seed_edram_pages(at,bytes);
}
void GlComputeRaster::seed_edram_pages(std::uint32_t at,std::span<const std::uint8_t> bytes){
    auto&s=*impl_;if(at%s.page_size||bytes.empty()||bytes.size()%s.page_size||at>=s.edram_size||bytes.size()>s.edram_size-at)throw std::invalid_argument("invalid EDRAM seed pages");
    s.page_check();s.page_init();s.bind_buffer(s.copy_write,s.page_buffer);
    s.gl_fn<void(*)(U,Size,Size,const void*)>("glBufferSubData")(s.copy_write,at,bytes.size(),bytes.data());
    s.page_result();for(auto p=at/s.page_size;p<(at+bytes.size())/s.page_size;++p)s.seeded.set(p);
    s.page_stats.uploads+=bytes.size()/s.page_size;++s.page_stats.upload_calls;
}
void GlComputeRaster::read_edram_page(std::uint32_t at,std::span<std::uint8_t> bytes){
    if(!Impl::valid_page(at,bytes.size()))throw std::invalid_argument("invalid EDRAM readback page");
    read_edram_pages(at,bytes);
}
void GlComputeRaster::read_edram_pages(std::uint32_t at,std::span<std::uint8_t> bytes){
    auto&s=*impl_;if(at%s.page_size||bytes.size()%s.page_size||!s.covered(at,bytes.size()))throw std::invalid_argument("unseeded EDRAM readback");
    s.page_check();s.bind_buffer(s.copy_read,s.page_buffer);s.get_data(s.copy_read,at,bytes.size(),bytes.data());
    s.page_result();s.page_stats.readbacks+=bytes.size()/s.page_size;++s.page_stats.readback_calls;
}
void GlComputeRaster::copy_edram_device(std::uint32_t src,std::uint32_t dst,std::size_t n){
    auto&s=*impl_;if(!s.covered(src,n)||!s.covered(dst,n)||(src<dst+n&&dst<src+n))throw std::invalid_argument("invalid or overlapping EDRAM device copy");
    s.page_check();s.bind_buffer(s.copy_read,s.page_buffer);s.bind_buffer(s.copy_write,s.page_buffer);
    s.gl_fn<void(*)(U,U,Size,Size,Size)>("glCopyBufferSubData")(s.copy_read,s.copy_write,src,dst,n);
    s.page_result();++s.page_stats.copies;s.page_stats.copied_bytes+=n;
}
GlComputeRaster::PageStoreStats GlComputeRaster::page_store_stats()const noexcept{return impl_->page_stats;}
// Narrow exact 8888 path: the shader indexes canonical physical words instead
// of compact slots. Optional disjoint D16 via atomic halfword updates. No
// guest target packing or host pixel staging; immutable decoded texture input.
// The friend bridge validates and reserves the same rows before entry, then
// arms immediately before the potentially mutating dispatch.
void GlComputeRaster::run_physical_color(const std::array<std::uint32_t,80>& input,
    std::span<const double> vertices,std::uint32_t offset,std::uint32_t stride,
    std::uint32_t depth_offset,std::uint32_t depth_stride,
    std::span<const std::uint32_t> texture,const std::function<void()>& arm){
    auto& s=*impl_;
    if(s.resident_slots||!arm||!s.page_buffer)throw std::logic_error("physical color target unavailable");
    std::array<std::uint32_t,82> p{};std::copy(input.begin(),input.end(),p.begin());
    for(unsigned y=0;y<p[3];++y){
        if(!s.covered(offset+std::size_t(y)*stride,std::size_t(p[2])*4))
            throw std::logic_error("physical color row not seeded");
        if(p[8]||p[9]){const auto start=depth_offset+std::size_t(y)*depth_stride;
            const auto lo=start&~std::size_t(3),hi=(start+std::size_t(p[2])*2+3)&~std::size_t(3);
            if(!s.covered(lo,hi-lo))throw std::logic_error("physical depth row not seeded");}
    }
    s.page_check();
    bool armed=false;
    try{
        if(!s.physical_color_program){std::string source(shader);source.insert(source.find('\n')+1,"#define PSP_PHYSICAL_COLOR 1\n");s.physical_color_program=s.compile_program(source.c_str());}
        p[77]=offset/4;p[78]=stride/4;p[80]=depth_offset/2;p[81]=depth_stride/2;
        const std::uint32_t dummy=0;
        {HostPhase time{s.stats.compute_upload_host_ns};
         s.upload(0,vertices.data(),vertices.size_bytes());s.upload(3,texture.data(),texture.size_bytes());
         s.upload(4,p.data(),sizeof(p));s.upload(5,&dummy,sizeof(dummy));
         s.bind_base(SSBO,1,s.page_buffer);s.use_program(s.physical_color_program);
         if(s.error())throw std::runtime_error("physical color setup failed");}
        arm();armed=true;
        {HostPhase time{s.stats.compute_dispatch_host_ns};
         s.dispatch((p[2]+7)/8,(p[3]+7)/8,1);s.barrier(0x2000|0x200);s.page_result();}
        // Ordinary slot uploads must never mistake the canonical binding for
        // their own cached SSBO. The next upload re-establishes binding 1.
        s.bind_base(SSBO,1,0);s.snapshots[1].clear();s.page_result();
        ++s.stats.draws;s.stats.pixels+=std::uint64_t(p[2])*p[3];
    }catch(...){
        if(armed)s.page_poisoned=true;
        s.bind_base(SSBO,1,0);s.invalidate();throw;
    }
}

void GlComputeRaster::run(const std::array<std::uint32_t,80>&p,std::span<const double> v,std::span<std::uint32_t> c,std::span<std::uint32_t>d,std::span<const std::uint32_t>t,std::span<const std::uint32_t>tiles,TargetMode mode,std::span<const std::uint32_t>states){
    auto&s=*impl_;const auto n=std::uint64_t(p[2])*p[3];if(p[0]>1023||p[1]>1023||p[2]>1024-p[0]||p[3]>1024-p[1]||p[6]>3||p[11]>512||p[12]>512||(p[11]==0)!=(p[12]==0)||(p[11]&&(p[11]&(p[11]-1)))||(p[12]&&(p[12]&(p[12]-1)))||!n||n>1024u*1024u||p[2]>1024||p[3]>1024||!p[4]||p[4]>128||v.size()!=p[4]*42u)throw std::invalid_argument("GL compute invalid work bounds");
    if(p[76]>2||(p[76]&&(p[75]||p[74]||mode!=TargetMode::Immediate)))throw std::invalid_argument("GL invalid sprite mode");
    const auto groups=p[74];std::uint64_t slots=n,checks=n*p[4];
    if(groups){
        if(groups>16384||tiles.size()<std::size_t(groups)*4||tiles.size()>4u*16384u+131072u)throw std::invalid_argument("GL invalid tile storage");
        slots=std::uint64_t(groups)*64;checks=0;std::size_t next=groups*4u;
        unsigned prior=0;bool first=true;const unsigned cols=(p[2]+7)/8;
        for(unsigned i=0;i<groups;++i){const auto x=tiles[4*i],y=tiles[4*i+1],off=tiles[4*i+2],len=tiles[4*i+3];
            if(x>=p[2]||y>=p[3]||(x&7)||(y&7)||off!=next||!len||len>p[4]||len>tiles.size()-next)throw std::invalid_argument("GL invalid tile record");
            const unsigned tile=y/8*cols+x/8;if(!first&&tile<=prior)throw std::invalid_argument("GL unordered tile record");first=false;prior=tile;
            for(unsigned j=0;j<len;++j)if(tiles[next+j]>=p[4]||(j&&tiles[next+j]<=tiles[next+j-1]))throw std::invalid_argument("GL unordered tile primitives");
            next+=len;checks+=std::uint64_t(len)*64;
        }
        if(next!=tiles.size())throw std::invalid_argument("GL extra tile storage");
    }else if(!tiles.empty())throw std::invalid_argument("GL unexpected tiles");
    if(checks>8u*1024u*1024u||c.size()!=slots||d.size()!=slots)throw std::invalid_argument("GL invalid pixel storage");
    std::uint64_t texels=0;
    auto validate_mips=[&](std::span<const std::uint32_t> st){
        if(st[50]>8||st[51]>7||st[51]==2||st[51]==3||st[52]>3||st[53]>1||st[14]>1||(st[11]==0)!=(st[50]==0))throw std::invalid_argument("GL invalid mip count");
        for(unsigned i=0;i<st[50];++i){const auto w=st[58+2*i]&65535u,h=st[58+2*i]>>16;if(!w||!h||w>512||h>512||(w&(w-1))||(h&(h-1))||st[59+2*i]!=texels||(i==0&&(w!=st[11]||h!=st[12])))throw std::invalid_argument("GL invalid mip layout");texels+=std::uint64_t(w)*h;}
    };
    const auto state_count=p[75];std::vector<std::uint32_t> state_buffer;bool scissor=false;
    if(state_count){
        if(mode!=TargetMode::Immediate||state_count<2||state_count>16||states.size()!=state_count*80u+p[4])throw std::invalid_argument("GL invalid multi-state storage");
        bool depth_dirty=false;
        for(unsigned i=0;i<state_count;++i){auto st=states.subspan(i*80u,80);if(st[6]!=p[6]||st[9]>1)throw std::invalid_argument("GL incompatible multi-state target");depth_dirty|=st[9]!=0;
            if(st[79]>1)throw std::invalid_argument("GL invalid multi-state scissor flag");
            if(st[79]){scissor=true;const unsigned l=st[77]&65535u,t=st[77]>>16,r=st[78]&65535u,b=st[78]>>16;if(l>=r||t>=b||r>1024||b>1024)throw std::invalid_argument("GL invalid multi-state scissor");}
            validate_mips(st);}
        if(depth_dirty!=(p[9]!=0))throw std::invalid_argument("GL inconsistent multi-state depth");
        unsigned previous=0;for(unsigned i=0;i<p[4];++i){auto ix=states[state_count*80u+i];if(ix>=state_count||(i&&ix<previous))throw std::invalid_argument("GL invalid primitive state index");previous=ix;}
        state_buffer.assign(p.begin(),p.end());state_buffer.insert(state_buffer.end(),states.begin(),states.end());
    }else{if(!states.empty())throw std::invalid_argument("GL unexpected multi-state storage");validate_mips(p);}
    if(texels>512u*512u*2u||t.size()!=std::max<std::uint64_t>(1,texels))throw std::invalid_argument("GL invalid mip storage");
    const bool reuse=mode==TargetMode::Reuse, deferred=mode!=TargetMode::Immediate;
    if((reuse&&s.resident_slots!=slots)||(!reuse&&s.resident_slots))throw std::logic_error("GL resident target state mismatch");
    if(s.get_current()!=s.context&&!s.make_current(s.display,s.surface,s.surface,s.context))throw std::runtime_error("GL context lost");
    try {
        HostPhase upload_time{s.stats.compute_upload_host_ns};
        s.upload(0,v.data(),v.size_bytes());if(!reuse){s.upload(1,c.data(),c.size_bytes());s.upload(2,d.data(),d.size_bytes());}s.upload(3,t.data(),t.size_bytes());if(state_count)s.upload(4,state_buffer.data(),state_buffer.size()*sizeof(std::uint32_t));else s.upload(4,p.data(),sizeof(p));const std::uint32_t dummy=0;if(groups)s.upload(5,tiles.data(),tiles.size_bytes());else s.upload(5,&dummy,sizeof(dummy));s.use_program(s.program_for(state_count!=0,p[76]!=0,scissor));if(s.error())throw std::runtime_error("GL compute upload failed");
        upload_time.stop();HostPhase dispatch_time{s.stats.compute_dispatch_host_ns};
        if(groups)s.dispatch(groups,1,1);else s.dispatch((p[2]+7)/8,(p[3]+7)/8,1);s.barrier(0x2000|0x200);dispatch_time.stop();
        if(deferred){
            if(s.error())throw std::runtime_error("GL resident dispatch failed");
            // A dirty GPU buffer no longer matches its input snapshot.
            s.snapshots[1].clear();if(p[9])s.snapshots[2].clear();
            s.resident_slots=slots;s.resident_depth_dirty|=p[9]!=0;
            if(reuse){++s.stats.resident_reuses;s.stats.resident_avoided_readback_bytes+=c.size_bytes();}
        }else{
            HostPhase read_time{s.stats.compute_readback_host_ns};
            s.bind_buffer(SSBO,s.buffers[1]);s.get_data(SSBO,0,c.size_bytes(),c.data());
            if(p[9]){s.bind_buffer(SSBO,s.buffers[2]);s.get_data(SSBO,0,d.size_bytes(),d.data());}
            if(s.error())throw std::runtime_error("GL compute dispatch/readback failed");s.remember(1,c.data(),c.size_bytes());if(p[9])s.remember(2,d.data(),d.size_bytes());
            s.stats.download_bytes+=c.size_bytes()+(p[9]?d.size_bytes():0);
        }++s.stats.draws;if(p[76])++s.stats.sprite_draws;if(state_count){++s.stats.multistate_draws;s.stats.multistate_groups+=state_count;if(scissor)++s.multi_scissor_draws;}s.stats.pixels+=slots;if(groups){++s.stats.tiled_draws;s.stats.tiled_pixels+=slots;s.stats.tile_candidate_tests+=checks;s.stats.rectangle_candidate_tests+=n*p[4];}
    }catch(...){abandon();throw;}

}
void GlComputeRaster::finish(std::span<std::uint32_t>c,std::span<std::uint32_t>d){
    auto&s=*impl_;if(!s.resident_slots||c.size()!=s.resident_slots||d.size()!=s.resident_slots)throw std::logic_error("GL resident finish size mismatch");
    try{
        if(s.get_current()!=s.context&&!s.make_current(s.display,s.surface,s.surface,s.context))throw std::runtime_error("GL context lost at resident finish");
        HostPhase read_time{s.stats.compute_readback_host_ns};
        s.bind_buffer(SSBO,s.buffers[1]);s.get_data(SSBO,0,c.size_bytes(),c.data());
        if(s.resident_depth_dirty){s.bind_buffer(SSBO,s.buffers[2]);s.get_data(SSBO,0,d.size_bytes(),d.data());}
        if(s.error())throw std::runtime_error("GL resident readback failed");
        s.remember(1,c.data(),c.size_bytes());if(s.resident_depth_dirty)s.remember(2,d.data(),d.size_bytes());
        s.stats.download_bytes+=c.size_bytes()+(s.resident_depth_dirty?d.size_bytes():0);++s.stats.resident_commits;
        s.resident_slots=0;s.resident_depth_dirty=false;
    }catch(...){abandon();throw;}
}
void GlComputeRaster::abandon() noexcept{auto&s=*impl_;s.invalidate();s.resident_slots=0;s.resident_depth_dirty=false;}
}
#else
namespace psp_nativemaker {
struct GlComputeRaster::Impl{};
GlComputeRaster::GlComputeRaster(){throw GlUnavailable("experimental GL compute backend requires Linux EGL");}GlComputeRaster::~GlComputeRaster()=default;
const std::string&GlComputeRaster::renderer()const noexcept{static const std::string s;return s;}GlComputeRaster::Stats GlComputeRaster::stats()const noexcept{return {};}void GlComputeRaster::fallback(unsigned,std::uint64_t)noexcept{}
void GlComputeRaster::run(const std::array<std::uint32_t,80>&,std::span<const double>,std::span<std::uint32_t>,std::span<std::uint32_t>,std::span<const std::uint32_t>,std::span<const std::uint32_t>,TargetMode,std::span<const std::uint32_t>){throw std::runtime_error("GL compute unavailable");}
void GlComputeRaster::enable_hardware() noexcept{}
bool GlComputeRaster::hardware_enabled()const noexcept{return false;}
bool GlComputeRaster::try_hardware_batch(std::span<const HardwareDraw>,std::span<std::uint32_t>,std::span<std::uint32_t>,const std::function<void()>&){return false;}
bool GlComputeRaster::try_hardware(const std::array<std::uint32_t,80>&,std::span<const double>,std::span<std::uint32_t>,std::span<std::uint32_t>,std::span<const std::uint32_t>){return false;}
void GlComputeRaster::finish(std::span<std::uint32_t>,std::span<std::uint32_t>){throw std::runtime_error("GL compute unavailable");}
void GlComputeRaster::abandon() noexcept{}
void GlComputeRaster::seed_edram_page(std::uint32_t,std::span<const std::uint8_t>){throw GlUnavailable("GL unavailable");}
void GlComputeRaster::read_edram_page(std::uint32_t,std::span<std::uint8_t>){throw GlUnavailable("GL unavailable");}
void GlComputeRaster::copy_edram_device(std::uint32_t,std::uint32_t,std::size_t){throw GlUnavailable("GL unavailable");}
GlComputeRaster::PageStoreStats GlComputeRaster::page_store_stats()const noexcept{return {};}
void GlComputeRaster::run_physical_color(const std::array<std::uint32_t,80>&,std::span<const double>,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::span<const std::uint32_t>,const std::function<void()>&){throw GlUnavailable("GL unavailable");}

}
#endif
