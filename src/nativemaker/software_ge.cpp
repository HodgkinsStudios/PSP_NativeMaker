#include "psp_nativemaker/software_ge.hpp"
#include "raster_row_pool.hpp"
#include "psprecomp/common.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <optional>
#include <memory_resource>
#include <iostream>
#include <tuple>
#include <type_traits>
#include <limits>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <system_error>
#include <exception>
#include <utility>
namespace psp_nativemaker {
namespace {
using Color=std::array<unsigned,4>;
struct Vertex {double x,y,z;Color color;double u{},v{},invw=1;std::array<double,3> normal{};Color secondary{};double fog=255,texq=1;};
unsigned expand(unsigned v,unsigned bits){return (v*255+((1u<<bits)-1)/2)/((1u<<bits)-1);}
Color unpack(std::uint32_t v,unsigned format){switch(format){case 0:return {expand(v&31,5),expand((v>>5)&63,6),expand((v>>11)&31,5),255};case 1:return {expand(v&31,5),expand((v>>5)&31,5),expand((v>>10)&31,5),(v&0x8000)?255u:0u};case 2:return {expand(v&15,4),expand((v>>4)&15,4),expand((v>>8)&15,4),expand((v>>12)&15,4)};default:return {v&255,(v>>8)&255,(v>>16)&255,v>>24};}}
std::uint32_t pack(Color c,unsigned f){switch(f){case 0:return (c[0]>>3)|((c[1]>>2)<<5)|((c[2]>>3)<<11);case 1:return (c[0]>>3)|((c[1]>>3)<<5)|((c[2]>>3)<<10)|((c[3]>>7)<<15);case 2:return (c[0]>>4)|((c[1]>>4)<<4)|((c[2]>>4)<<8)|((c[3]>>4)<<12);default:return c[0]|(c[1]<<8)|(c[2]<<16)|(c[3]<<24);}}
[[noreturn]]void unsupported(const char *why){throw std::runtime_error(std::string("software GE: ")+why);}
// Reference pixel arithmetic, not a claim of bit-exact PSP rounding.
bool compare(unsigned fn,unsigned a,unsigned b){switch(fn){case 0:return false;case 1:return true;case 2:return a==b;case 3:return a!=b;case 4:return a<b;case 5:return a<=b;case 6:return a>b;case 7:return a>=b;default:return false;}}
// Preserve std::round's half-away-from-zero result after clamping to a
// color channel. Do not use x+0.5: it can round a value just below a tie up.
// Channel interpolation is finite by draw validation; retain the old path
// for NaN, which must not be introduced by this optimization.
unsigned round_channel(double x,bool fast){
    if(!fast||std::isnan(x))return static_cast<unsigned>(std::clamp(std::round(x),0.,255.));
    if(x<=0)return 0;if(x>=255)return 255;
    const auto i=static_cast<unsigned>(x);
    return i+unsigned(x-double(i)>=0.5);
}
unsigned mul255(unsigned a,unsigned b){return (a*b+127)/255;}
unsigned lerp255(unsigned a,unsigned b,unsigned t){return (a*(255-t)+b*t+127)/255;}
// Direct renderer spans remain event-local. The lease keeps owner attachment
// and legacy observer changes blocked until the last retained pointer ends.
// An attached owner uses the scalar coherence path for now.
using DirectLease = std::optional<psprecomp::GuestMemory::EdramBorrow>;
std::uint8_t* borrow_direct(psprecomp::GuestMemory&m,std::uint32_t address,std::size_t length,DirectLease&lease){
    if(m.edram_owner_attached())return nullptr;
    lease.emplace(m.borrow_edram(address,length));
    auto bytes=lease->bytes();if(bytes.empty()){lease.reset();return nullptr;}return bytes.data();
}
struct TextureLevel {unsigned base,row_bytes,width,height;const std::uint8_t *direct=nullptr;std::size_t span{};const std::uint32_t *decoded=nullptr;};
struct Texture {
    psprecomp::GuestMemory &m;unsigned width,height,format,bits,func;
    bool clamp_u,clamp_v,use_alpha,double_rgb,swizzled;Color env;
    std::pmr::vector<TextureLevel> levels;unsigned minfilter,magfilter,lodmode;double bias,slope;
    // Decode only the small GE palette snapshot, not the texture itself. The
    // guest texel reads remain live, including VRAM observers. A new snapshot
    // is constructed for each draw, including palette format changes.
    std::pmr::vector<Color> decoded_palette;
    unsigned palette_shift=0,palette_mask=0,palette_start=0;
    bool palette_banked=false;
    // Immutable decoded cache allocation. A queued RAM-only batch may own
    // the exact validated pixels even when its cache slot is later evicted.
    std::shared_ptr<const std::vector<std::uint32_t>> decoded_owner{};
    std::shared_ptr<const std::vector<Color>> palette_owner{};
    const Color* palette_data=nullptr;
    std::size_t palette_count=0;
    bool fast_raster=true;
    void bind_palette()noexcept{const auto entries=palette_owner?std::span<const Color>(*palette_owner):std::span<const Color>(decoded_palette);palette_data=entries.data();palette_count=entries.size();}
    std::span<const Color> palette_entries()const noexcept{return {palette_data,palette_count};}
    void prepare_palette(const GeRegisters&regs,std::shared_ptr<const std::vector<Color>> cached={}){
        const auto config=regs.data(0xc5);
        if(config&~0x1fff7fu)unsupported("invalid CLUT state");
        const auto pf=config&3,pbytes=pf==3?4u:2u;
        palette_shift=(config>>2)&31;palette_mask=(config>>8)&255;
        palette_start=(((config>>16)&31)*16)&(1024/pbytes-1);
        palette_banked=(regs.data(0xc2)&0x100)!=0;
        if(regs.palette_loaded>regs.palette.size())unsupported("invalid CLUT load size");
        if(cached){palette_owner=std::move(cached);bind_palette();return;}
        // The snapshot is a fixed bounded byte range. Decode the RGBA8888
        // entries directly, and specialize the 16-bit formats once per
        // palette instead of rebuilding a packed word and branching per entry.
        decoded_palette.resize(regs.palette_loaded/pbytes);
        auto* out=decoded_palette.data();const auto* in=regs.palette.data();
        if(pf==3){for(std::size_t i=0;i<decoded_palette.size();++i)out[i]={in[i*4],in[i*4+1],in[i*4+2],in[i*4+3]};}
        else {
            auto decode=[&](auto fmt){for(std::size_t i=0;i<decoded_palette.size();++i)out[i]=unpack(unsigned(in[i*2])|(unsigned(in[i*2+1])<<8),decltype(fmt)::value);};
            if(pf==0)decode(std::integral_constant<unsigned,0>{});else if(pf==1)decode(std::integral_constant<unsigned,1>{});else decode(std::integral_constant<unsigned,2>{});
        }
        bind_palette();
    }
    // RAM reads have no VRAM observer side effects. If every possible raw
    // index maps inside the loaded CLUT, a texture-wide validation scan
    // cannot discover an invalid entry. Do not cache any texture data; all
    // sampled indices remain live. VRAM and partially covered domains must
    // still take the original preflight path.
    bool ram_index_domain_covered(unsigned level)const{
        if(psprecomp::GuestMemory::canonical(levels[level].base)<psprecomp::GuestMemory::kPhysicalBase)return false;
        const unsigned max_raw=bits==32?0xffffffffu:(1u<<bits)-1;
        unsigned max_index=((max_raw>>palette_shift)&palette_mask)|palette_start;
        if(palette_banked)max_index+=format==4?level*16:format==5?(level&1)*256:0;
        return max_index<palette_count;
    }
    bool needs_lod()const{return levels.size()>1||(minfilter&1)!=magfilter;}
    unsigned coordinate(int v,unsigned size,bool clamp)const{if(clamp)return static_cast<unsigned>(std::clamp(v,0,static_cast<int>(size)-1));return static_cast<unsigned>(v)&(size-1);}
    // PSP compressed blocks store color selectors first, followed by RGB565
    // endpoints; DXT3/DXT5 alpha follows the color block. The reference uses
    // left-aligned endpoint components and truncated interpolation (hardware
    // rounding is still provisional). Keep every fetch live and observed.
    Color compressed_texel(const TextureLevel &l,unsigned x,unsigned y)const{
        const unsigned block_size=format==8?8:16;
        const auto addr=l.base+(y/4)*l.row_bytes+(x/4)*block_size;
        const auto selector=(m.aot_load8(addr+(y&3))>>(2*(x&3)))&3;
        const unsigned e0=m.aot_load16(addr+4),e1=m.aot_load16(addr+6);
        auto endpoint=[](unsigned e)->Color{return {(e>>11)*8,((e>>5)&63)*4,(e&31)*8,255};};
        const Color a=endpoint(e0),b=endpoint(e1);Color c{};
        if(selector==0)c=a;else if(selector==1)c=b;
        else if(e0>e1){for(unsigned k=0;k<3;++k)c[k]=(selector==2?2*a[k]+b[k]:a[k]+2*b[k])/3;c[3]=255;}
        else if(selector==2){for(unsigned k=0;k<3;++k)c[k]=(a[k]+b[k])/2;c[3]=255;}
        if(format==9)c[3]=((m.aot_load16(addr+8+2*(y&3))>>(4*(x&3)))&15)*16;
        else if(format==10){
            const auto selectors=std::uint64_t(m.aot_load32(addr+8))|(std::uint64_t(m.aot_load16(addr+12))<<32);
            const unsigned i=(selectors>>(3*((y&3)*4+(x&3))))&7;
            const unsigned a0=m.aot_load8(addr+14),a1=m.aot_load8(addr+15);
            if(i==0)c[3]=a0;else if(i==1)c[3]=a1;
            else if(a0<=a1&&i>=6)c[3]=i==6?0:255;
            else{const unsigned d=a0>a1?7:5,n=i-1;c[3]=((a0*(d-n)*256/d)+(a1*n*256/d)+31)>>8;}
        }
        return c;
    }
    Color texel(unsigned level,int u,int v)const{
        const auto &l=levels[level];const auto x=coordinate(u,l.width,clamp_u),y=coordinate(v,l.height,clamp_v);
        if(l.decoded)return unpack(l.decoded[y*l.width+x],3);
        if(format>=8)return compressed_texel(l,x,y);
        const auto byte_x=x*bits/8;
        const auto offset=swizzled?((y/8)*l.row_bytes*8+(byte_x/16)*128+(y%8)*16+byte_x%16):y*l.row_bytes+byte_x;
        const auto addr=l.base+offset;
        unsigned value;
        if(l.direct){
            const auto *p=l.direct+offset;
            // The entire texture level was range-validated before drawing.
            // Byte assembly preserves unaligned little-endian guest reads.
            value=p[0];
            if(bits>=16)value|=unsigned(p[1])<<8;
            if(bits==32)value|=(unsigned(p[2])<<16)|(unsigned(p[3])<<24);
        }else value=bits==32?m.aot_load32(addr):bits==16?m.aot_load16(addr):m.aot_load8(addr);
        if(format<4)return unpack(value,format);
        if(bits==4)value=(value>>((x&1)*4))&15;
        auto index=((value>>palette_shift)&palette_mask)|palette_start;
        // Non-shared palettes use level banks for CLUT4 and CLUT8.
        if(palette_banked)index+=format==4?level*16:format==5?(level&1)*256:0;
        if(index>=palette_count)unsupported("unloaded palette entry");
        return palette_data[index];
    }
    Color sample_level(unsigned level,double u,double v,bool linear)const{
        const auto &l=levels[level];u*=double(l.width)/width;v*=double(l.height)/height;
        if(!linear)return texel(level,static_cast<int>(std::floor(u)),static_cast<int>(std::floor(v)));
        u-=0.5;v-=0.5;auto x=static_cast<int>(std::floor(u)),y=static_cast<int>(std::floor(v));auto a=texel(level,x,y),b=texel(level,x+1,y),c=texel(level,x,y+1),d=texel(level,x+1,y+1);u-=x;v-=y;Color out{};
        for(unsigned k=0;k<4;++k)out[k]=round_channel((a[k]*(1-u)+b[k]*u)*(1-v)+(c[k]*(1-u)+d[k]*u)*v,fast_raster);
        return out;
    }
    Color sample(double u,double v,double gradient,double q)const{
        if(!needs_lod())return sample_level(0,u,v,magfilter!=0);
        // Reference LOD math in base-level texels. Physical GE fixed-point
        // log approximation and span quantization remain unverified.
        double detail=bias;
        if(lodmode==0)detail+=std::log2(std::max(gradient,1e-30));
        else if(lodmode==2)detail+=1+std::log2(std::max(slope,1e-30)/std::max(q,1e-30));
        const bool linear=detail>0?(minfilter&1)!=0:magfilter!=0;
        const auto level=std::clamp(detail,0.,double(levels.size()-1));
        if(!(minfilter&2))return sample_level(static_cast<unsigned>(std::round(level)),u,v,linear);
        const auto lo=static_cast<unsigned>(std::floor(level));auto c=sample_level(lo,u,v,linear);
        if(lo+1<levels.size()&&level>lo){auto next=sample_level(lo+1,u,v,linear);for(unsigned k=0;k<4;++k)c[k]=static_cast<unsigned>(std::round(c[k]+(double(next[k])-c[k])*(level-lo)));}
        return c;
    }
    Color combine(Color c,double u,double v,double gradient,double q)const{auto t=sample(u,v,gradient,q);const auto original_alpha=c[3];for(unsigned k=0;k<3;++k){switch(func){case 0:c[k]=mul255(c[k],t[k]);break;case 1:c[k]=use_alpha?lerp255(c[k],t[k],t[3]):t[k];break;case 2:c[k]=lerp255(c[k],env[k],t[k]);break;case 3:c[k]=t[k];break;case 4:c[k]=std::min(255u,c[k]+t[k]);break;}if(double_rgb)c[k]=std::min(255u,c[k]*2);}
        if(use_alpha&&func!=1)c[3]=func==3?t[3]:mul255(original_alpha,t[3]);
        return c;}
};
struct Blend {
    bool operator==(const Blend&)const=default;
    unsigned src_factor,dst_factor,equation;Color fixed_src,fixed_dst;
    unsigned factor(unsigned code,bool src,Color s,Color d,unsigned k)const{
        switch(code){case 0:return src?d[k]:s[k];case 1:return 255-(src?d[k]:s[k]);case 2:return s[3];case 3:return 255-s[3];case 4:return d[3];case 5:return 255-d[3];case 6:return 2*s[3];case 7:return 2*(255-s[3]);case 8:return 2*d[3];case 9:return 2*(255-d[3]);case 10:return src?fixed_src[k]:fixed_dst[k];default:return 0;}
    }
    Color apply(Color s,Color d,int dither=0)const{Color result=s;for(unsigned k=0;k<3;++k){int v=0;const int a=s[k],b=d[k];
        if(equation>=3){v=equation==3?std::min(a,b):equation==4?std::max(a,b):std::abs(a-b);}else{const int x=static_cast<int>(mul255(s[k],factor(src_factor,true,s,d,k))),y=static_cast<int>(mul255(d[k],factor(dst_factor,false,s,d,k)));v=equation==0?x+y:equation==1?x-y:y-x;}
        result[k]=static_cast<unsigned>(std::clamp(v+dither,0,255));}return result;}
};
struct Stencil {
    bool operator==(const Stencil&)const=default;
    unsigned func,ref,mask,fail,zfail,zpass,bits;
    unsigned next(unsigned old,unsigned op)const{const unsigned max=(1u<<bits)-1,shift=8-bits;auto raw=old>>shift;switch(op){case 1:raw=0;break;case 2:raw=ref>>shift;break;case 3:raw^=max;break;case 4:raw=std::min(max,raw+1);break;case 5:raw=raw?raw-1:0;break;default:break;}return expand(raw,bits);}
};
// Use the existing contiguous-width guest memory fast paths for the hot
// pixel loop. They retain EDRAM observer notifications and the write-watch
// fallback, unlike direct raw pointer writes.
unsigned logic_rgb(unsigned op,unsigned src,unsigned dst){
    // Four-input truth table for each RGB bit; GE encodes the sixteen
    // Boolean functions in the standard clear..set order. Stencil is not
    // passed through this function. Reference semantics from GE definitions.
    switch(op){case 0:return 0;case 1:return src&dst;case 2:return src&~dst;case 3:return src;
    case 4:return ~src&dst;case 5:return dst;case 6:return src^dst;case 7:return src|dst;
    case 8:return ~(src|dst);case 9:return ~(src^dst);case 10:return ~dst;case 11:return src|~dst;
    case 12:return ~src;case 13:return ~src|dst;case 14:return ~(src&dst);case 15:return 255;default:return src;}
}
struct Surface {
    psprecomp::GuestMemory &m;std::uint32_t base,pitch,format,bytes,mask;int left,top,right,bottom;
    std::uint32_t zbase,zpitch,zfunc;bool ztest,zwrite;
    std::optional<Texture> texture;bool alpha_test;unsigned alpha_func,alpha_ref,alpha_mask;
    std::optional<Blend> blend;std::optional<Stencil> stencil;bool color_test;unsigned color_func,color_ref,color_mask;std::optional<Color> fog;
    bool dither_enabled=false;std::array<int,16> dither{};std::optional<unsigned> logic;
    // These spans are established only after full draw bounds validation.
    // An installed observer or write-watch forces the original per-access
    // path, including its exact read/write order. No cached pixel values.
    std::uint8_t *direct_color=nullptr,*direct_depth=nullptr;
    bool early_depth=false;
    bool fast_raster=true;
    SoftwareGe::RowWorkerStats* row_worker_stats=nullptr;
    std::unique_ptr<RasterRowPool>* row_pool=nullptr;
    static unsigned read_pixel(const std::uint8_t*p,unsigned n){
        if(n==2){std::uint16_t v;std::memcpy(&v,p,2);if constexpr(std::endian::native==std::endian::big)v=static_cast<std::uint16_t>((v>>8)|(v<<8));return v;}
        std::uint32_t v;std::memcpy(&v,p,4);if constexpr(std::endian::native==std::endian::big)v=((v&0xff)<<24)|((v&0xff00)<<8)|((v>>8)&0xff00)|(v>>24);return v;
    }
    static void store_pixel(std::uint8_t*p,unsigned n,unsigned v){
        if(n==2){auto w=static_cast<std::uint16_t>(v);if constexpr(std::endian::native==std::endian::big)w=static_cast<std::uint16_t>((w>>8)|(w<<8));std::memcpy(p,&w,2);return;}
        if constexpr(std::endian::native==std::endian::big)v=((v&0xff)<<24)|((v&0xff00)<<8)|((v>>8)&0xff00)|(v>>24);std::memcpy(p,&v,4);
    }
    void write(std::uint32_t addr,std::uint32_t packed,std::uint32_t old,std::uint32_t preserve){packed=(packed&~preserve)|(old&preserve);if(direct_color)store_pixel(direct_color+(addr-base),bytes,packed);else if(bytes==4)m.aot_store32(addr,packed);else m.aot_store16(addr,static_cast<std::uint16_t>(packed));}
    void put(int x,int y,double depth,Color c,double u=0,double v=0,Color secondary={},double gradient=0,double q=1,double fog_factor=255){
        // The draw preflight validates all texture levels and forbids target
        // feedback. With no stencil or active memory observers, a depth-rejected
        // fragment has no visible side effects. Reject before texture sampling.
        // Passing fragments still use the original alpha/color/depth/write order.
        unsigned early_za=0,early_z=0;
        if(early_depth){
            early_za=zbase+(static_cast<unsigned>(y)*zpitch+static_cast<unsigned>(x))*2;
            early_z=static_cast<std::uint16_t>(std::clamp(depth,0.,65535.));
            if(!compare(zfunc,early_z,read_pixel(direct_depth+(early_za-zbase),2)))return;
        }
        if(texture)c=texture->combine(c,u,v,gradient,q);
        for(unsigned k=0;k<3;++k)c[k]=std::min(255u,c[k]+secondary[k]);
        if(fog&&fog_factor<255){const auto f=static_cast<unsigned>(std::clamp(fog_factor,0.,255.));for(unsigned k=0;k<3;++k)c[k]=(c[k]*f+(*fog)[k]*(255-f)+255)/256;}
        if(color_test){auto rgb=pack(c,3)&0xffffff;if(!compare(color_func,rgb&color_mask,color_ref&color_mask))return;}
        if(alpha_test&&!compare(alpha_func,c[3]&alpha_mask,alpha_ref&alpha_mask))return;
        const auto addr=base+(static_cast<unsigned>(y)*pitch+static_cast<unsigned>(x))*bytes;
        // No destination channels are needed for an unblended, unstencilled,
        // non-logic fragment. A direct unobserved write with no preserved
        // bits needs no destination read either. Keep observed accesses.
        const bool needs_dst=bool(blend)||bool(stencil)||bool(logic);
        const auto old=direct_color?((needs_dst||mask)?read_pixel(direct_color+(addr-base),bytes):0u):bytes==4?m.aot_load32(addr):m.aot_load16(addr);
        const auto dst=needs_dst?unpack(old,format):Color{};
        const auto stencil_only=[&](unsigned op){if(op==0)return;auto alpha=stencil->next(dst[3],op);write(addr,pack({0,0,0,alpha},format),old,mask|pack({255,255,255,0},format));};
        if(stencil&&!compare(stencil->func,stencil->ref&stencil->mask,dst[3]&stencil->mask)){stencil_only(stencil->fail);return;}
        if(ztest||zwrite){auto za=early_depth?early_za:zbase+(static_cast<unsigned>(y)*zpitch+static_cast<unsigned>(x))*2;auto z=early_depth?static_cast<std::uint16_t>(early_z):static_cast<std::uint16_t>(std::clamp(depth,0.,65535.));
            if(ztest&&!early_depth&&!compare(zfunc,z,direct_depth?read_pixel(direct_depth+(za-zbase),2):m.aot_load16(za))){if(stencil)stencil_only(stencil->zfail);return;}
            if(zwrite){if(direct_depth)store_pixel(direct_depth+(za-zbase),2,z);else m.aot_store16(za,z);}
        }
        const int offset=dither_enabled?dither[(y&3)*4+(x&3)]:0;
        if(blend)c=blend->apply(c,dst,offset);
        else if(dither_enabled)for(unsigned k=0;k<3;++k)c[k]=static_cast<unsigned>(std::clamp(int(c[k])+offset,0,255));
        if(logic)for(unsigned k=0;k<3;++k)c[k]=logic_rgb(*logic,c[k],dst[k])&255;
        if(stencil)c[3]=stencil->next(dst[3],stencil->zpass);
        write(addr,pack(c,format),old,mask);
    }
};
// Sample at pixel centers. Consistent half-open edge inclusion avoids shared-edge
// double drawing. Physical PSP subpixel rounding still requires validation.
double edge(const Vertex&a,const Vertex&b,double x,double y){return (b.x-a.x)*(y-a.y)-(b.y-a.y)*(x-a.x);}
bool top_left(const Vertex&a,const Vertex&b){return b.y<a.y||(b.y==a.y&&b.x>a.x);}
struct PixelBox {int l,t,r,b;std::uint64_t work()const{return std::uint64_t(std::max(0,r-l))*std::uint64_t(std::max(0,b-t));}};
PixelBox triangle_box(const Surface&s,const Vertex&a,const Vertex&b,const Vertex&c){
    if(edge(a,b,c.x,c.y)==0)return {};
    return {std::max(s.left,static_cast<int>(std::floor(std::min({a.x,b.x,c.x})))),std::max(s.top,static_cast<int>(std::floor(std::min({a.y,b.y,c.y})))),std::min(s.right,static_cast<int>(std::ceil(std::max({a.x,b.x,c.x})))),std::min(s.bottom,static_cast<int>(std::ceil(std::max({a.y,b.y,c.y}))))};
}
PixelBox sprite_box(const Surface&s,const Vertex&a,const Vertex&b){
    return {std::max(s.left,static_cast<int>(std::ceil(std::min(a.x,b.x)-0.5))),std::max(s.top,static_cast<int>(std::ceil(std::min(a.y,b.y)-0.5))),std::min(s.right,static_cast<int>(std::ceil(std::max(a.x,b.x)-0.5))),std::min(s.bottom,static_cast<int>(std::ceil(std::max(a.y,b.y)-0.5)))};
}
// GPU path consumes the same fully validated screen-space triangles. A
// synchronous transaction is intentionally conservative: guest EDRAM is
// authoritative before and after EVERY draw, including intervening raw writes,
// texture fetches, scanout, CPU reads and transfers. Future batching must keep
// these invariants; this first subset is not claimed to accelerate whole games.
// Only live during an external flush of already validated RAM-fed groups.
// The GPU stores packed guest pixels in an exact identical slot mapping.
// Canonical target base/stride/format and every tile coordinate must match;
// any layout or memory identity change forces a complete commit first.
struct ResidentTarget {
    Surface* surface=nullptr;
    std::array<std::uint32_t,80> layout{};
    std::vector<std::uint32_t> coordinates,color,depth;
    bool depth_dirty=false;
    unsigned commits=0;
    bool matches(const Surface&s,const std::array<std::uint32_t,80>&p,std::span<const std::uint32_t> tiles)const noexcept{
        if(!surface)return false;const auto&a=*surface;
        if(&a.m!=&s.m||std::tie(a.base,a.pitch,a.format,a.bytes,a.direct_color,a.zbase,a.zpitch,a.direct_depth)!=std::tie(s.base,s.pitch,s.format,s.bytes,s.direct_color,s.zbase,s.zpitch,s.direct_depth))return false;
        for(unsigned i=0;i<4;++i)if(layout[i]!=p[i])return false;
        if(layout[74]!=p[74])return false;
        for(unsigned i=0;i<p[74];++i)if(coordinates[2*i]!=tiles[4*i]||coordinates[2*i+1]!=tiles[4*i+1])return false;
        return true;
    }
    template<class Visit> static void pixels(const std::array<std::uint32_t,80>&p,std::span<const std::uint32_t> coords,Visit visit){
        const unsigned x0=p[0],y0=p[1],w=p[2],h=p[3];
        if(p[74]){for(unsigned g=0;g<p[74];++g){unsigned tx=coords[g*2],ty=coords[g*2+1];for(unsigned y=ty;y<std::min(ty+8,h);++y)for(unsigned x=tx;x<std::min(tx+8,w);++x)visit(x+x0,y+y0,std::size_t(g)*64+(y-ty)*8+x-tx);}}
        else for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)visit(x+x0,y+y0,std::size_t(y)*w+x);
    }
    void commit(GlComputeRaster&gpu){
        if(!surface)return;
        gpu.finish(color,depth);
        auto&s=*surface;
        pixels(layout,coordinates,[&](unsigned x,unsigned y,std::size_t i){Surface::store_pixel(s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes,s.bytes,color[i]);if(depth_dirty)Surface::store_pixel(s.direct_depth+(std::size_t(y)*s.zpitch+x)*2,2,depth[i]);});
        surface=nullptr;depth_dirty=false;++commits;
    }
};
// Direct spans are already checked for observer, alias and bounds hazards.
// Preserve little-endian guest bytes and row pitch; no access outside the box.
void stage_hardware_target(const Surface&s,const std::array<std::uint32_t,80>&p,std::span<std::uint32_t>c,std::span<std::uint32_t>d,bool depth){
    for(unsigned y=0;y<p[3];++y){const auto at=std::size_t(y)*p[2];auto*src=s.direct_color+(std::size_t(y+p[1])*s.pitch+p[0])*s.bytes;
        if(s.bytes==4&&std::endian::native==std::endian::little)std::memcpy(c.data()+at,src,std::size_t(p[2])*4);
        else for(unsigned x=0;x<p[2];++x)c[at+x]=Surface::read_pixel(src+std::size_t(x)*s.bytes,s.bytes);
        if(depth){auto*z=s.direct_depth+(std::size_t(y+p[1])*s.zpitch+p[0])*2;for(unsigned x=0;x<p[2];++x)d[at+x]=Surface::read_pixel(z+std::size_t(x)*2,2);}
    }
}
void commit_hardware_target(const Surface&s,const std::array<std::uint32_t,80>&p,std::span<const std::uint32_t>c,std::span<const std::uint32_t>d,bool depth){
    for(unsigned y=0;y<p[3];++y){const auto at=std::size_t(y)*p[2];auto*dst=s.direct_color+(std::size_t(y+p[1])*s.pitch+p[0])*s.bytes;
        if(s.bytes==4&&std::endian::native==std::endian::little)std::memcpy(dst,c.data()+at,std::size_t(p[2])*4);
        else for(unsigned x=0;x<p[2];++x)Surface::store_pixel(dst+std::size_t(x)*s.bytes,s.bytes,c[at+x]);
        if(depth){auto*z=s.direct_depth+(std::size_t(y+p[1])*s.zpitch+p[0])*2;for(unsigned x=0;x<p[2];++x)Surface::store_pixel(z+std::size_t(x)*2,2,d[at+x]);}
    }
}
bool plan_gl_tiles(const Surface&s,std::span<const std::array<Vertex,3>> tris,const PixelBox&box,std::uint64_t work,std::vector<std::uint32_t>&tiles,unsigned&tile_groups,std::span<const PixelBox> clipped_boxes={}){
    const auto n=box.work();
    // Compact sparse groups into active 8x8 tiles. Ordered lists preserve
    // stencil/blend/depth submission order. Each tile owns disjoint pixels;
    // no target state survives a synchronous transaction.
    if(n*tris.size()>8u*1024u*1024u||n*tris.size()>4*work){
        const unsigned cols=(box.r-box.l+7)/8,rows=(box.b-box.t+7)/8;
        std::vector<std::uint16_t> counts(cols*rows);
        auto each_tile=[&](std::size_t index,auto visit){const auto&tri=tris[index];auto b=clipped_boxes.empty()?triangle_box(s,tri[0],tri[1],tri[2]):clipped_boxes[index];if(!b.work())return;
            for(int ty=(b.t-box.t)/8;ty<=(b.b-1-box.t)/8;++ty)for(int tx=(b.l-box.l)/8;tx<=(b.r-1-box.l)/8;++tx)visit(unsigned(ty)*cols+unsigned(tx));};
        std::uint64_t refs=0;for(std::size_t i=0;i<tris.size();++i)each_tile(i,[&](unsigned j){++counts[j];++refs;});
        if(refs>131072||refs*64>=n*tris.size()){return false;}
        for(auto c:counts)tile_groups+=c!=0;
        tiles.resize(std::size_t(tile_groups)*4+refs);
        std::vector<std::uint32_t> cursor(counts.size());unsigned header=0,off=tile_groups*4;
        for(unsigned i=0;i<counts.size();++i)if(counts[i]){tiles[header++]=(i%cols)*8;tiles[header++]=(i/cols)*8;tiles[header++]=cursor[i]=off;tiles[header++]=counts[i];off+=counts[i];}
        for(unsigned i=0;i<tris.size();++i)each_tile(i,[&](unsigned t){tiles[cursor[t]++]=i;});
    }
    return true;
}
void append_gl_vertices(std::vector<double>&v,std::span<const std::array<Vertex,3>> tris){
    for(auto&tri:tris)for(auto&a:tri){v.insert(v.end(),{a.x,a.y,a.z,a.u*a.invw,a.v*a.invw,a.texq*a.invw,double(a.color[0]),double(a.color[1]),double(a.color[2]),double(a.color[3]),double(a.secondary[0]),double(a.secondary[1]),double(a.secondary[2]),a.fog});}
}
std::uint64_t gl_texels(const Surface&s){std::uint64_t n=0;if(s.texture)for(const auto&lv:s.texture->levels)n+=std::uint64_t(lv.width)*lv.height;return n;}
void pack_gl_state(const Surface&s,bool smooth,std::array<std::uint32_t,80>&p,std::vector<std::uint32_t>&tex,std::uint64_t texels){
    p[5]=smooth;p[6]=s.format;p[7]=s.mask;p[8]=s.ztest;p[9]=s.zwrite;p[10]=s.zfunc;
    p[19]=s.alpha_test;p[20]=s.alpha_func;p[21]=s.alpha_ref;p[22]=s.alpha_mask;p[23]=s.color_test;p[24]=s.color_func;p[25]=s.color_ref;p[26]=s.color_mask;
    if(s.blend){p[27]=1;p[28]=s.blend->src_factor;p[29]=s.blend->dst_factor;p[30]=s.blend->equation;p[31]=pack(s.blend->fixed_src,3);p[32]=pack(s.blend->fixed_dst,3);}
    if(s.stencil){p[33]=1;p[34]=s.stencil->func;p[35]=s.stencil->ref;p[36]=s.stencil->mask;p[37]=s.stencil->fail;p[38]=s.stencil->zfail;p[39]=s.stencil->zpass;p[40]=s.stencil->bits;}
    if(s.dither_enabled){p[41]=1;for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)p[42+y]|=(unsigned(s.dither[y*4+x])&15u)<<(4*x);}
    if(s.logic){p[46]=1;p[47]=*s.logic;}if(s.fog){p[48]=1;p[49]=pack(*s.fog,3);}
    if(s.texture){const auto&t=*s.texture;p[11]=t.width;p[12]=t.height;p[13]=unsigned(t.clamp_u)|(unsigned(t.clamp_v)<<1);p[14]=t.magfilter;p[15]=t.func;p[16]=t.use_alpha;p[17]=t.double_rgb;p[18]=pack(t.env,3);
        p[50]=unsigned(t.levels.size());p[51]=t.minfilter;p[52]=t.lodmode;p[53]=t.needs_lod();
        const auto bias=std::bit_cast<std::uint64_t>(t.bias),slope=std::bit_cast<std::uint64_t>(t.slope);
        p[54]=std::uint32_t(bias);p[55]=std::uint32_t(bias>>32);p[56]=std::uint32_t(slope);p[57]=std::uint32_t(slope>>32);
        std::size_t offset=tex.size();tex.resize(offset+texels);
        for(unsigned i=0;i<t.levels.size();++i){const auto&lv=t.levels[i];
            p[58+2*i]=lv.width|(lv.height<<16);p[59+2*i]=unsigned(offset);
            if(lv.decoded)std::copy_n(lv.decoded,std::size_t(lv.width)*lv.height,tex.data()+offset);
            else for(unsigned y=0;y<lv.height;++y)for(unsigned x=0;x<lv.width;++x)tex[offset+y*lv.width+x]=pack(t.texel(i,x,y),3);
            offset+=std::size_t(lv.width)*lv.height;
        }
    }
}
// Same geometry/state preparation as synchronous compute, but no target
// pointers or packed color/depth staging. Only eligible physical layouts use
// the canonical bridge. Texture reads complete before the reservation.
struct CanonicalPrepared {
    std::array<std::uint32_t,80> state{};
    std::vector<double> vertices;
    std::vector<std::uint32_t> texture;
    std::uint32_t address{},stride{};
    std::uint64_t work{};
    std::optional<GlEdramDrawSession::DepthTarget> depth;
    std::optional<CanonicalFootprint> footprint()const {std::optional<std::pair<std::uint32_t,std::uint32_t>> d;if(depth)d={{depth->address,depth->stride}};return canonical_footprint(address,stride,state[2],state[3],d,state[9]!=0);}
};
bool prepare_canonical_layout(const Surface&s,std::span<const std::array<Vertex,3>> tris,std::uint64_t minimum,CanonicalPrepared& out){
    if(s.format!=3||tris.empty()||tris.size()>128)return false;
    const auto texels=gl_texels(s);if(texels>512u*512u*2u)return false;
    PixelBox box{s.right,s.bottom,s.left,s.top};std::uint64_t work=0;
    for(const auto& tri:tris){auto b=triangle_box(s,tri[0],tri[1],tri[2]);if(!b.work())continue;box.l=std::min(box.l,b.l);box.t=std::min(box.t,b.t);box.r=std::max(box.r,b.r);box.b=std::max(box.b,b.b);work+=b.work();}
    const auto n=box.work();if(!n||work<minimum||n*tris.size()>8u*1024u*1024u||n*tris.size()>4*work)return false;
    out.state={unsigned(box.l),unsigned(box.t),unsigned(box.r-box.l),unsigned(box.b-box.t),unsigned(tris.size())};
    out.address=s.base+(unsigned(box.t)*s.pitch+unsigned(box.l))*4;out.stride=s.pitch*4;
    if(s.ztest||s.zwrite)out.depth=GlEdramDrawSession::DepthTarget{s.zbase+(unsigned(box.t)*s.zpitch+unsigned(box.l))*2,s.zpitch*2};
    out.state[9]=s.zwrite; // physical write footprint is needed before texture packing
    out.work=work;
    return true;
}
void finish_canonical(const Surface&s,std::span<const std::array<Vertex,3>> tris,bool smooth,CanonicalPrepared& out){
    out.vertices.reserve(tris.size()*42);append_gl_vertices(out.vertices,tris);
    pack_gl_state(s,smooth,out.state,out.texture,gl_texels(s));
}
bool prepare_canonical(Surface&s,std::span<const std::array<Vertex,3>> tris,bool smooth,std::uint64_t minimum,CanonicalPrepared& out){
    if(!prepare_canonical_layout(s,tris,minimum,out))return false;
    finish_canonical(s,tris,smooth,out);
    return true;
}
void bind_cpu_target(Surface&s,DirectLease&color,DirectLease&depth,bool early){
    s.direct_color=borrow_direct(s.m,s.base,std::size_t((s.bottom-1)*s.pitch+s.right)*s.bytes,color);
    if(s.ztest||s.zwrite)s.direct_depth=borrow_direct(s.m,s.zbase,std::size_t((s.bottom-1)*s.zpitch+s.right)*2,depth);
    s.early_depth=early&&s.direct_color&&s.direct_depth&&s.ztest&&s.zfunc!=1&&!s.stencil&&s.texture.has_value();
}
bool gl_triangles(GlComputeRaster&gpu,Surface&s,std::span<const std::array<Vertex,3>> tris,bool smooth,std::uint64_t minimum,unsigned&reasons,ResidentTarget*resident=nullptr){
    if(tris.empty())reasons|=1u;
    if(tris.size()>128)reasons|=2u;
    if(!s.direct_color||((s.ztest||s.zwrite)&&!s.direct_depth))reasons|=4u;
    // Bound the entire mip chain, not just the base level.
    std::uint64_t texels=0;
    if(s.texture)for(const auto&lv:s.texture->levels)texels+=std::uint64_t(lv.width)*lv.height;
    if(texels>512u*512u*2u)reasons|=8u;
    if(s.texture&&(s.texture->width>512||s.texture->height>512))reasons|=16u;
    PixelBox box{s.right,s.bottom,s.left,s.top};std::uint64_t work=0;
    for(const auto&tri:tris){auto b=triangle_box(s,tri[0],tri[1],tri[2]);if(!b.work())continue;box.l=std::min(box.l,b.l);box.t=std::min(box.t,b.t);box.r=std::max(box.r,b.r);box.b=std::max(box.b,b.b);work+=b.work();}
    auto n=box.work();if(!n||work<minimum)reasons|=32u;if(reasons)return false;
    // A synchronous conventional raster transaction may use a different
    // bounding rectangle from the compute resident target. Commit first and
    // never journal a hardware draw whose guest bytes are already visible.
    if(gpu.hardware_enabled()&&!s.blend&&!s.stencil&&!s.logic&&n<=work*2&&texels<=work*2){
        std::vector<double> hv;hv.reserve(tris.size()*42);append_gl_vertices(hv,tris);
        std::array<std::uint32_t,80> hp{unsigned(box.l),unsigned(box.t),unsigned(box.r-box.l),unsigned(box.b-box.t),unsigned(tris.size())};
        std::vector<std::uint32_t> ht;pack_gl_state(s,smooth,hp,ht,texels);if(ht.empty())ht.push_back(0);
        std::vector<std::uint32_t> hc(n),hd(n);
        const GlComputeRaster::HardwareDraw draw{hp,hv,ht};
        auto stage=[&]{if(resident)resident->commit(gpu);stage_hardware_target(s,hp,hc,hd,s.ztest||s.zwrite);};
        if(gpu.try_hardware_batch(std::span(&draw,1),hc,hd,stage)){
            commit_hardware_target(s,hp,hc,hd,s.zwrite);
            return true;
        }
    }
    std::vector<std::uint32_t> tiles;unsigned tile_groups=0;
    if(!plan_gl_tiles(s,tris,box,work,tiles,tile_groups)){reasons|=64u;return false;}
    const auto slots=tile_groups?std::uint64_t(tile_groups)*64:n;
    std::vector<double> v;v.reserve(tris.size()*42);append_gl_vertices(v,tris);
    std::array<std::uint32_t,80> p{unsigned(box.l),unsigned(box.t),unsigned(box.r-box.l),unsigned(box.b-box.t),unsigned(tris.size())};p[74]=tile_groups;
    std::vector<std::uint32_t> tex;pack_gl_state(s,smooth,p,tex,texels);if(tex.empty())tex.push_back(0);
    const bool reuse=resident&&resident->matches(s,p,tiles);
    if(resident&&!reuse)resident->commit(gpu);
    if(reuse){
        gpu.run(p,v,resident->color,resident->depth,tex,tiles,GlComputeRaster::TargetMode::Reuse);
        resident->depth_dirty|=s.zwrite;
        return true;
    }
    std::vector<std::uint32_t> coordinates;coordinates.reserve(tile_groups*2u);
    for(unsigned g=0;g<tile_groups;++g){coordinates.push_back(tiles[4*g]);coordinates.push_back(tiles[4*g+1]);}
    std::vector<std::uint32_t> color(slots),depth(slots);
    ResidentTarget::pixels(p,coordinates,[&](unsigned x,unsigned y,std::size_t i){color[i]=Surface::read_pixel(s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes,s.bytes);if(s.ztest||s.zwrite)depth[i]=Surface::read_pixel(s.direct_depth+(std::size_t(y)*s.zpitch+x)*2,2);});
    if(resident){
        gpu.run(p,v,color,depth,tex,tiles,GlComputeRaster::TargetMode::Begin);
        resident->surface=&s;resident->layout=p;resident->coordinates=std::move(coordinates);resident->color=std::move(color);resident->depth=std::move(depth);resident->depth_dirty=s.zwrite;
    }else{
        gpu.run(p,v,color,depth,tex,tiles);
        ResidentTarget::pixels(p,coordinates,[&](unsigned x,unsigned y,std::size_t i){Surface::store_pixel(s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes,s.bytes,color[i]);if(s.zwrite)Surface::store_pixel(s.direct_depth+(std::size_t(y)*s.zpitch+x)*2,2,depth[i]);});
    }
    return true;
}
// Each state has its own texture/mip offsets and fragment controls. A
// single ordered list covers the union of compatible groups, so tiny draws
// can share a dispatch without changing the reference pixel order.
struct MultiGroup {Surface* surface;std::span<const std::array<Vertex,3>> triangles;bool smooth;};
bool same_storage(const Surface&a,const Surface&b){
    return a.direct_color&&b.direct_color&&&a.m==&b.m&&std::tie(a.base,a.pitch,a.format,a.bytes,a.direct_color,a.zbase,a.zpitch,a.direct_depth)==std::tie(b.base,b.pitch,b.format,b.bytes,b.direct_color,b.zbase,b.zpitch,b.direct_depth);
}
bool same_target(const Surface&a,const Surface&b){
    return same_storage(a,b)&&std::tie(a.left,a.top,a.right,a.bottom)==std::tie(b.left,b.top,b.right,b.bottom);
}
// A union can contain a row/column combination not validated by either
// original scissor. Prove the complete physical span, including holes, and
// reject if the union could alias depth or hit any watched memory.
bool validate_union(const Surface&s,const PixelBox&b,DirectLease&color,DirectLease&depth){
    if(!b.work()||b.l<0||b.t<0||b.r>int(s.pitch)||b.b>1024)return false;
    const auto color_size=std::size_t((b.b-1)*s.pitch+b.r)*s.bytes;
    if(borrow_direct(s.m,s.base,color_size,color)!=s.direct_color)return false;
    if(s.direct_depth){
        if(b.r>int(s.zpitch))return false;
        const auto depth_size=std::size_t((b.b-1)*s.zpitch+b.r)*2;
        if(borrow_direct(s.m,s.zbase,depth_size,depth)!=s.direct_depth)return false;
        if(s.base<std::uint64_t(s.zbase)+depth_size&&s.zbase<std::uint64_t(s.base)+color_size)return false;
    }
    return true;
}
void triangle(Surface&,Vertex,Vertex,Vertex,bool);
// Event-local conventional FBO transaction. The canonical guest surface
// identity is independent of primitive bounding rectangles. All participating
// draws are already RAM-fed, validated and serialized by Ge::process.
bool gl_hardware_group(GlComputeRaster&gpu,std::span<const MultiGroup> groups,std::uint64_t minimum,ResidentTarget&resident){
    if(!gpu.hardware_enabled()||groups.size()<2||groups.size()>16)return false;
    auto&s=*groups.front().surface;PixelBox box{s.right,s.bottom,s.left,s.top};std::uint64_t work=0,texels=0,count=0;bool depth_needed=false,depth_dirty=false;
    for(const auto&g:groups){auto&a=*g.surface;if(!same_target(s,a)||a.blend||a.stencil||a.logic||((a.ztest||a.zwrite)&&!a.direct_depth)||g.triangles.empty())return false;
        count+=g.triangles.size();texels+=gl_texels(a);if(count>512||texels>524288)return false;depth_needed|=a.ztest||a.zwrite;depth_dirty|=a.zwrite;
        for(const auto&tri:g.triangles){auto b=triangle_box(a,tri[0],tri[1],tri[2]);if(!b.work())continue;box.l=std::min(box.l,b.l);box.t=std::min(box.t,b.t);box.r=std::max(box.r,b.r);box.b=std::max(box.b,b.b);work+=b.work();}}
    auto n=box.work();if(!n||work<minimum||n>work*2||texels>work*2)return false;
    // Fixed union layout for this transaction. No target persists across a
    // GE event or the existing memory-observation barriers.
    struct Payload {std::array<std::uint32_t,80> state{};std::vector<double> vertices;std::vector<std::uint32_t> texture;};std::array<Payload,16> payloads;std::vector<GlComputeRaster::HardwareDraw> draws;draws.reserve(groups.size());
    for(std::size_t i=0;i<groups.size();++i){const auto&g=groups[i];auto&x=payloads[i];x.state={unsigned(box.l),unsigned(box.t),unsigned(box.r-box.l),unsigned(box.b-box.t),unsigned(g.triangles.size())};append_gl_vertices(x.vertices,g.triangles);pack_gl_state(*g.surface,g.smooth,x.state,x.texture,gl_texels(*g.surface));if(x.texture.empty())x.texture.push_back(0);draws.push_back({x.state,x.vertices,x.texture});}
    std::vector<std::uint32_t> color(n),depth(n);
    auto stage=[&]{resident.commit(gpu);stage_hardware_target(s,payloads[0].state,color,depth,depth_needed);};
    if(!gpu.try_hardware_batch(draws,color,depth,stage))return false;
    commit_hardware_target(s,payloads[0].state,color,depth,depth_dirty);return true;
}
bool gl_multistate(GlComputeRaster&gpu,std::span<const MultiGroup> groups,std::uint64_t minimum,ResidentTarget&resident){
    if(groups.size()<2||groups.size()>16)return false;
    auto&s=*groups.front().surface;std::uint64_t work=0,texels=0;std::size_t count=0;bool depth_dirty=false,scissor_varies=false;std::array<PixelBox,128> clipped_boxes{};std::size_t box_count=0;
    PixelBox box{1024,1024,0,0};
    for(auto&g:groups){auto&a=*g.surface;if(!same_storage(s,a)||((a.ztest||a.zwrite)&&!a.direct_depth)||g.triangles.empty())return false;
        if(a.texture&&(a.texture->width>512||a.texture->height>512))return false;
        scissor_varies|=!same_target(s,a);count+=g.triangles.size();texels+=gl_texels(a);depth_dirty|=a.zwrite;
        if(count>128||texels>512u*512u*2u)return false;
        for(auto&tri:g.triangles){auto b=triangle_box(a,tri[0],tri[1],tri[2]);clipped_boxes[box_count++]=b;if(!b.work())continue;box.l=std::min(box.l,b.l);box.t=std::min(box.t,b.t);box.r=std::max(box.r,b.r);box.b=std::max(box.b,b.b);work+=b.work();}
    }
    // Avoid bulk decoding disproportionately large textures for tiny batches.
    DirectLease union_color,union_depth;
    if(!box.work()||work<minimum||texels>work*2||(scissor_varies&&!validate_union(s,box,union_color,union_depth)))return false;
    std::vector<std::array<Vertex,3>> triangles;triangles.reserve(count);for(auto&g:groups)triangles.insert(triangles.end(),g.triangles.begin(),g.triangles.end());
    std::vector<std::uint32_t> tiles;unsigned tile_groups=0;if(!plan_gl_tiles(s,triangles,box,work,tiles,tile_groups,std::span(clipped_boxes).first(box_count)))return false;
    const auto slots=tile_groups?std::uint64_t(tile_groups)*64:box.work();
    std::vector<double> v;v.reserve(count*42);append_gl_vertices(v,triangles);
    std::array<std::uint32_t,80> p{unsigned(box.l),unsigned(box.t),unsigned(box.r-box.l),unsigned(box.b-box.t),unsigned(count)};p[6]=s.format;p[9]=depth_dirty;p[74]=tile_groups;p[75]=unsigned(groups.size());
    std::vector<std::uint32_t> tex,states,coordinates;tex.reserve(texels);states.reserve(groups.size()*80+count);coordinates.reserve(tile_groups*2u);
    for(auto&g:groups){std::array<std::uint32_t,80> state{};pack_gl_state(*g.surface,g.smooth,state,tex,gl_texels(*g.surface));
        if(scissor_varies){const auto&a=*g.surface;state[77]=unsigned(a.left)|(unsigned(a.top)<<16);state[78]=unsigned(a.right)|(unsigned(a.bottom)<<16);state[79]=1;}
        states.insert(states.end(),state.begin(),state.end());}
    for(unsigned i=0;i<groups.size();++i)states.insert(states.end(),groups[i].triangles.size(),i);
    if(tex.empty())tex.push_back(0);
    for(unsigned g=0;g<tile_groups;++g){coordinates.push_back(tiles[4*g]);coordinates.push_back(tiles[4*g+1]);}
    std::vector<std::uint32_t> color(slots),depth(slots);
    resident.commit(gpu);
    ResidentTarget::pixels(p,coordinates,[&](unsigned x,unsigned y,std::size_t i){color[i]=Surface::read_pixel(s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes,s.bytes);if(s.direct_depth)depth[i]=Surface::read_pixel(s.direct_depth+(std::size_t(y)*s.zpitch+x)*2,2);});
    try{gpu.run(p,v,color,depth,tex,tiles,GlComputeRaster::TargetMode::Immediate,states);}
    catch(...){for(auto&g:groups)for(auto&t:g.triangles)triangle(*g.surface,t[0],t[1],t[2],g.smooth);throw;}
    ResidentTarget::pixels(p,coordinates,[&](unsigned x,unsigned y,std::size_t i){Surface::store_pixel(s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes,s.bytes,color[i]);if(depth_dirty)Surface::store_pixel(s.direct_depth+(std::size_t(y)*s.zpitch+x)*2,2,depth[i]);});
    return true;
}
// For a fixed row the original edge expression is monotone in x (including
// IEEE rounded evaluation). Find the exact accepted interval by binary search
// using the original predicate, not incremental edge arithmetic. Keep the
// original per-fragment tests and interpolation order inside the interval.
void clip_edge_row(const Vertex&a,const Vertex&b,bool inclusive,double cy,int&lo,int&hi){
    if(lo>=hi)return;
    auto inside=[&](int x){const auto e=edge(a,b,x+0.5,cy);return !(e<0||(e==0&&!inclusive));};
    const bool first=inside(lo),last=inside(hi-1);
    if(first&&last)return;
    if(!first&&!last){hi=lo;return;}
    int left=lo,right=hi;
    while(left<right){const int mid=left+(right-left)/2;if(inside(mid)==first)left=mid+1;else right=mid;}
    if(first)hi=left;else lo=left;
}
// Synchronous, disjoint-row dispatch. RAM reads use the validated contiguous
// AOT fast path; raw EDRAM reads require a retained unobserved span. Feedback
// was converted to an immutable decoded snapshot during draw preflight.
// No guest execution or later primitive is allowed until every row joins.
unsigned raster_row_workers(const Surface&s,const PixelBox&box,bool untextured){
    if(!s.fast_raster||!s.direct_color||((s.ztest||s.zwrite)&&!s.direct_depth)||box.b-box.t<64||box.work()<65536)return 1;
    if(!s.texture&&!untextured)return 1;
    const char* opt=std::getenv(s.texture?"NATIVEMAKER_TEXTURED_RASTER_WORKERS":"NATIVEMAKER_RASTER_WORKERS");
    if(!opt||opt[0]<'2'||opt[0]>'4'||opt[1]!='\0')return 1;
    if(s.texture){
        for(const auto&lv:s.texture->levels){
            if(lv.decoded||lv.direct)continue;
            if(psprecomp::GuestMemory::canonical(lv.base)<psprecomp::GuestMemory::kPhysicalBase||
               !std::as_const(s.m).raw_pointer(lv.base,lv.span))return 1;
        }
    }
    return unsigned(opt[0]-'0');
}
template<class Rows> void dispatch_raster_rows(Surface&s,const PixelBox&box,Rows&&rows,bool untextured){
    const unsigned workers=raster_row_workers(s,box,untextured);
    const int t=box.t,bot=box.b;
    if(workers==1){rows(t,bot);return;}
    // Optional persistent renderer-owned worker pool; keep the original
    // transient implementation available for controlled A/B comparisons.
    const char* persistent=std::getenv("NATIVEMAKER_RASTER_PERSISTENT_WORKERS");
    if(s.row_pool&&persistent&&persistent[0]=='1'&&persistent[1]=='\0'){
        if(!*s.row_pool){try{*s.row_pool=std::make_unique<RasterRowPool>();}catch(const std::bad_alloc&){}}
        if(*s.row_pool){
            auto&pool=**s.row_pool;
            const unsigned jobs=pool.dispatch(workers,t,bot,rows);
            if(s.row_worker_stats){auto&stats=*s.row_worker_stats;stats.pool_threads_started=pool.threads_started();if(jobs>1){++stats.pooled_dispatches;if(s.texture){++stats.textured_dispatches;stats.textured_jobs+=jobs;stats.textured_candidates+=box.work();}}}
            return;
        }
    }
    // Catch unexpected worker errors rather than terminating the process.
    // Preflight is still responsible for excluding invalid texture accesses.
    std::array<std::exception_ptr,4> errors{};
    std::array<std::jthread,3> pool;
    unsigned launched=0;
    for(;launched+1<workers;++launched){
        const int first=t+(bot-t)*int(launched)/int(workers),last=t+(bot-t)*int(launched+1)/int(workers);
        const unsigned job=launched;
        try{pool[launched]=std::jthread([&,first,last,job]{try{rows(first,last);}catch(...){errors[job]=std::current_exception();}});}
        catch(const std::system_error&){break;}
    }
    if(s.texture&&launched&&s.row_worker_stats){auto&stats=*s.row_worker_stats;++stats.textured_dispatches;stats.textured_jobs+=launched+1;stats.textured_candidates+=box.work();}
    try{rows(t+(bot-t)*int(launched)/int(workers),bot);}catch(...){errors[launched]=std::current_exception();}
    for(unsigned i=0;i<launched;++i)pool[i].join();
    for(const auto&error:errors)if(error)std::rethrow_exception(error);
}
// The no-texture, unobserved, simple target path performs exactly the same
// coverage, depth quantization, color interpolation and masked writes. With
// disjoint validated targets and no fragment side effects, depth rejection
// may precede color interpolation. All other draws retain the general path.
void triangle(Surface&s,Vertex a,Vertex b,Vertex c,bool smooth){auto flat=c.color,flat2=c.secondary;double area=edge(a,b,c.x,c.y);if(area==0)return;if(area<0){std::swap(a,b);area=-area;}
    const auto box=triangle_box(s,a,b,c);
    // Ordinary locals are capturable by the row worker on older Clang.
    const int l=box.l,t=box.t,r=box.r,bot=box.b;
    bool e0=top_left(b,c),e1=top_left(c,a),e2=top_left(a,b);
    const bool no_secondary=a.secondary==Color{}&&b.secondary==Color{}&&c.secondary==Color{};
    const bool simple=s.fast_raster&&s.direct_color&&(!(s.ztest||s.zwrite)||s.direct_depth)&&!s.texture&&!s.fog&&!s.stencil&&!s.blend&&!s.logic&&!s.color_test&&!s.alpha_test&&!s.dither_enabled&&no_secondary;
    const bool uv_needed=!s.fast_raster||s.texture.has_value();
    const bool lod=s.texture&&s.texture->needs_lod()&&s.texture->lodmode==0;
    const double au=a.u*a.invw,bu=b.u*b.invw,cu=c.u*c.invw,av=a.v*a.invw,bv=b.v*b.invw,cv=c.v*c.invw,aq=a.texq*a.invw,bq=b.texq*b.invw,cq=c.texq*c.invw;
    const auto dx=[&](double A,double B,double C){return (A*(b.y-c.y)+B*(c.y-a.y)+C*(a.y-b.y))/area;};
    const auto dy=[&](double A,double B,double C){return (A*(c.x-b.x)+B*(a.x-c.x)+C*(b.x-a.x))/area;};
    const double ux=lod?dx(au,bu,cu):0,uy=lod?dy(au,bu,cu):0,vx=lod?dx(av,bv,cv):0,vy=lod?dy(av,bv,cv):0,qx=lod?dx(aq,bq,cq):0,qy=lod?dy(aq,bq,cq):0;
    auto rows=[&](int first,int last){for(int y=first;y<last;++y){int lo=l,hi=r;
        if(s.fast_raster&&r-l>=32){clip_edge_row(b,c,e0,y+0.5,lo,hi);clip_edge_row(c,a,e1,y+0.5,lo,hi);clip_edge_row(a,b,e2,y+0.5,lo,hi);}
        for(int x=lo;x<hi;++x){double u=edge(b,c,x+0.5,y+0.5),v=edge(c,a,x+0.5,y+0.5),w=edge(a,b,x+0.5,y+0.5);if(u<0||v<0||w<0||(u==0&&!e0)||(v==0&&!e1)||(w==0&&!e2))continue;
        if(simple){
            if(s.ztest||s.zwrite){auto* zp=s.direct_depth+(std::size_t(y)*s.zpitch+x)*2;const auto z=static_cast<std::uint16_t>(std::clamp((u*a.z+v*b.z+w*c.z)/area,0.,65535.));if(s.ztest&&!compare(s.zfunc,z,Surface::read_pixel(zp,2)))continue;if(s.zwrite)Surface::store_pixel(zp,2,z);}
            Color col=flat;if(smooth)for(unsigned k=0;k<4;++k)col[k]=round_channel((u*a.color[k]+v*b.color[k]+w*c.color[k])/area,true);
            auto* cp=s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes;const auto packed=pack(col,s.format);const auto old=s.mask?Surface::read_pixel(cp,s.bytes):0u;Surface::store_pixel(cp,s.bytes,(packed&~s.mask)|(old&s.mask));continue;
        }
        Color col=flat;if(smooth)for(unsigned k=0;k<4;++k)col[k]=round_channel((u*a.color[k]+v*b.color[k]+w*c.color[k])/area,s.fast_raster);Color sec=flat2;if(smooth&&(!s.fast_raster||!no_secondary))for(unsigned k=0;k<3;++k)sec[k]=round_channel((u*a.secondary[k]+v*b.secondary[k]+w*c.secondary[k])/area,s.fast_raster);
        double U=0,V=0,q=1,gradient=0;
        if(uv_needed){const auto den=u*aq+v*bq+w*cq;q=den/area;U=(u*au+v*bu+w*cu)/den;V=(u*av+v*bv+w*cv)/den;if(lod)gradient=std::max({std::abs(ux-U*qx),std::abs(uy-U*qy),std::abs(vx-V*qx),std::abs(vy-V*qy)})/q;}
        s.put(x,y,(u*a.z+v*b.z+w*c.z)/area,col,U,V,sec,gradient,q,s.fog?(u*a.fog+v*b.fog+w*c.fog)/area:255.);}}};
    dispatch_raster_rows(s,box,rows,true);
}
// Reference aliased line raster. A pixel is a diamond in screen space; in
// the rotated (x+y,x-y) basis its coverage region is a square. Include a
// segment crossing that region, except the terminal endpoint's diamond.
// Ties on the minor-axis negative edge are inclusive. Physical GE subpixel
// quantization and fixed-point attribute rounding remain unverified.
struct LineSpan {bool xmajor;int first,last;double major0,major1,minor0,minor1;};
LineSpan line_span(const Surface&s,const Vertex&a,const Vertex&b){
    const bool xm=std::abs(b.x-a.x)>std::abs(b.y-a.y);
    const double p=xm?a.x:a.y,q=xm?b.x:b.y;
    const int lo=xm?s.left:s.top,hi=xm?s.right:s.bottom;
    return {xm,std::max(lo,static_cast<int>(std::floor(std::min(p,q)))-1),
        std::min(hi,static_cast<int>(std::floor(std::max(p,q)))+2),p,q,xm?a.y:a.x,xm?b.y:b.x};
}
bool diamond_contains(double x,double y,bool xmajor){
    const double d=std::abs(x)+std::abs(y);
    return d<0.5||(d==0.5&&(xmajor?y:x)<0);
}
bool line_hits(const Vertex&a,const Vertex&b,double cx,double cy,bool xmajor){
    const double ax=a.x-cx,ay=a.y-cy,bx=b.x-cx,by=b.y-cy;
    if(diamond_contains(bx,by,xmajor))return false;
    if(diamond_contains(ax,ay,xmajor))return true;
    double lo=0,hi=1;
    // Intersect the parametric line with two slabs in the rotated basis.
    for(auto pair:{std::pair{ax+ay,bx+by},std::pair{ax-ay,bx-by}}){
        const auto d=pair.second-pair.first;
        if(d==0){if(std::abs(pair.first)>0.5)return false;continue;}
        double t0=(-0.5-pair.first)/d,t1=(0.5-pair.first)/d;if(t0>t1)std::swap(t0,t1);
        lo=std::max(lo,t0);hi=std::min(hi,t1);if(lo>hi)return false;
    }
    const auto t=(lo+hi)*0.5;
    return diamond_contains(ax+(bx-ax)*t,ay+(by-ay)*t,xmajor);
}
void line(Surface&s,const Vertex&a,const Vertex&b,bool smooth){
    const auto span=line_span(s,a,b);const auto delta=span.major1-span.major0;if(delta==0||span.first>=span.last)return;
    const int mlo=span.xmajor?s.top:s.left,mhi=span.xmajor?s.bottom:s.right;
    const bool lod=s.texture&&s.texture->needs_lod()&&s.texture->lodmode==0;
    const double aq=a.texq*a.invw,bq=b.texq*b.invw,au=a.u*a.invw,bu=b.u*b.invw,av=a.v*a.invw,bv=b.v*b.invw;
    // Iterate only the scissor's major axis. A slope no larger than one
    // can intersect diamonds in at most three adjacent minor-axis cells.
    const int dir=delta>0?1:-1;
    for(int i=dir>0?span.first:span.last-1;dir>0?i<span.last:i>=span.first;i+=dir){
        const double t0=(i+0.5-span.major0)/delta;
        const double minor=span.minor0+(span.minor1-span.minor0)*t0;
        if(!std::isfinite(minor)||minor<mlo-2.0||minor>mhi+2.0)continue;
        const int mid=static_cast<int>(std::floor(minor));
        for(int j=std::max(mlo,mid-1);j<std::min(mhi,mid+2);++j){
            const int x=span.xmajor?i:j,y=span.xmajor?j:i;
            if(!line_hits(a,b,x+0.5,y+0.5,span.xmajor))continue;
            const double t=std::clamp(t0,0.,1.),f=1-t;
            Color col=b.color,sec=b.secondary;
            if(smooth){for(unsigned k=0;k<4;++k)col[k]=static_cast<unsigned>(std::clamp(std::round(f*a.color[k]+t*b.color[k]),0.,255.));for(unsigned k=0;k<3;++k)sec[k]=static_cast<unsigned>(std::clamp(std::round(f*a.secondary[k]+t*b.secondary[k]),0.,255.));}
            const auto q=f*aq+t*bq,U=(f*au+t*bu)/q,V=(f*av+t*bv)/q;
            const auto gradient=lod?std::max(std::abs(bu-au-U*(bq-aq)),std::abs(bv-av-V*(bq-aq)))/(q*std::abs(delta)):0.;
            s.put(x,y,f*a.z+t*b.z,col,U,V,sec,gradient,q,s.fog?f*a.fog+t*b.fog:255.);
        }
    }
}
void sprite(Surface&s,const Vertex&a,const Vertex&b){
    const auto box=sprite_box(s,a,b);const int l=box.l,t=box.t,r=box.r,bot=box.b;if(l>=r||t>=bot)return;
    const auto dx=b.x-a.x,dy=b.y-a.y;
    const bool rotated=(dx>0)!=(dy>0);
    const double aq=a.invw,bq=b.invw,au=a.u*aq,bu=b.u*bq,av=a.v*aq,bv=b.v*bq;
    const double qx=(bq-aq)/dx,ux=rotated?0:(bu-au)/dx,uy=rotated?(bu-au)/dy:0,vx=rotated?(bv-av)/dx:0,vy=rotated?0:(bv-av)/dy;
    const bool lod=s.texture&&s.texture->needs_lod()&&s.texture->lodmode==0;
    auto rows=[&](int first,int last){for(int y=first;y<last;++y)for(int x=l;x<r;++x){
        const double X=x+0.5-a.x,Y=y+0.5-a.y,q=aq+qx*X;
        const double U=(au+ux*X+uy*Y)/q,V=(av+vx*X+vy*Y)/q;
        const double gradient=lod?std::max({std::abs(ux-U*qx),std::abs(uy),std::abs(vx-V*qx),std::abs(vy)})/q:0.;
        s.put(x,y,b.z,b.color,U,V,b.secondary,gradient,q,b.fog);
    }};
    dispatch_raster_rows(s,box,rows,false);
}
// Constant fragments need no texture arithmetic or destination unpack.
// Direct spans already exclude observers/watchers and overlapping targets.
// The masked packed write preserves stencil/alpha and per-channel masks.
bool solid_sprite(Surface&s,const Vertex&b,const PixelBox&box){
    if(!s.direct_color||s.texture||s.alpha_test||s.color_test||s.blend||s.stencil||s.fog||s.dither_enabled||s.logic||s.ztest||(s.zwrite&&!s.direct_depth))return false;
    auto c=b.color;for(unsigned k=0;k<3;++k)c[k]=std::min(255u,c[k]+b.secondary[k]);
    const unsigned value=pack(c,s.format)&~s.mask,full=s.bytes==2?0xffffu:0xffffffffu;
    const unsigned preserve=s.mask&full,z=static_cast<std::uint16_t>(std::clamp(b.z,0.,65535.));
    for(int y=box.t;y<box.b;++y){
        auto*row=s.direct_color+(std::size_t(y)*s.pitch+box.l)*s.bytes;
        if(preserve!=full){if(!preserve){for(int x=box.l;x<box.r;++x,row+=s.bytes)Surface::store_pixel(row,s.bytes,value);}
            else for(int x=box.l;x<box.r;++x,row+=s.bytes)Surface::store_pixel(row,s.bytes,value|(Surface::read_pixel(row,s.bytes)&preserve));}
        if(s.zwrite){auto*depth=s.direct_depth+(std::size_t(y)*s.zpitch+box.l)*2;for(int x=box.l;x<box.r;++x,depth+=2)Surface::store_pixel(depth,2,z);}
    }
    return true;
}
// Synchronous rectangle dispatch uses the exact scalar half-open coverage
// and interpolation coefficients, not two approximate triangles. Bounded
// dense group only; no target ownership survives the call.
bool gl_sprites(GlComputeRaster&gpu,Surface&s,std::span<const std::array<Vertex,2>> sprites,bool projective,std::uint64_t minimum,unsigned&reasons){
    if(sprites.empty()||sprites.size()>128){reasons|=2;return false;}
    if(!s.direct_color||((s.ztest||s.zwrite)&&!s.direct_depth)){reasons|=4;return false;}
    const auto texels=gl_texels(s);if(texels>524288){reasons|=8;return false;}
    PixelBox box{s.right,s.bottom,s.left,s.top};std::uint64_t work=0;
    for(auto&pair:sprites){auto b=sprite_box(s,pair[0],pair[1]);box.l=std::min(box.l,b.l);box.t=std::min(box.t,b.t);box.r=std::max(box.r,b.r);box.b=std::max(box.b,b.b);work+=b.work();}
    const auto n=box.work();if(!n||work<minimum||texels>2*work){reasons|=32;return false;}
    if(n*sprites.size()>8u*1024u*1024u||n*sprites.size()>4*work){reasons|=64;return false;}
    std::vector<double> v(sprites.size()*42);
    for(std::size_t i=0;i<sprites.size();++i){const auto&a=sprites[i][0];const auto&b=sprites[i][1];const auto rect=sprite_box(s,a,b);auto*p=v.data()+42*i;
        const double dx=b.x-a.x,dy=b.y-a.y;const bool rot=(dx>0)!=(dy>0);
        p[0]=rect.l;p[1]=rect.t;p[2]=rect.r;p[3]=rect.b;p[4]=a.x;p[5]=a.y;
        const double aq=a.invw,bq=b.invw,au=a.u*aq,av=a.v*aq;
        p[6]=projective?a.texq*aq:aq;p[7]=au;p[8]=av;
        const double ds=projective?(b.u-a.u)*aq:b.u*bq-au,dt=projective?(b.v-a.v)*aq:b.v*bq-av,dq=projective?(b.texq-a.texq)*aq:bq-aq;
        p[9]=projective&&rot?0:dq/dx;p[10]=projective&&rot?dq/dy:0;
        p[11]=rot?0:ds/dx;p[12]=rot?ds/dy:0;p[13]=rot?dt/dx:0;p[14]=rot?0:dt/dy;p[15]=b.z;
        for(unsigned k=0;k<4;++k)p[16+k]=b.color[k];for(unsigned k=0;k<3;++k)p[20+k]=b.secondary[k];p[23]=b.fog;
    }
    std::array<std::uint32_t,80> p{unsigned(box.l),unsigned(box.t),unsigned(box.r-box.l),unsigned(box.b-box.t),unsigned(sprites.size())};p[76]=projective?2:1;
    std::vector<std::uint32_t> tex;pack_gl_state(s,false,p,tex,texels);if(tex.empty())tex.push_back(0);
    std::vector<std::uint32_t> color(n),depth(n);
    ResidentTarget::pixels(p,{},[&](unsigned x,unsigned y,std::size_t i){color[i]=Surface::read_pixel(s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes,s.bytes);if(s.ztest||s.zwrite)depth[i]=Surface::read_pixel(s.direct_depth+(std::size_t(y)*s.zpitch+x)*2,2);});
    gpu.run(p,v,color,depth,tex);
    ResidentTarget::pixels(p,{},[&](unsigned x,unsigned y,std::size_t i){Surface::store_pixel(s.direct_color+(std::size_t(y)*s.pitch+x)*s.bytes,s.bytes,color[i]);if(s.zwrite)Surface::store_pixel(s.direct_depth+(std::size_t(y)*s.zpitch+x)*2,2,depth[i]);});
    return true;
}
// Homogeneous projective rectangle with a common clip W and flat fog.
// Each screen-space corner inherits S and Q from the horizontal texture
// axis and T from the other axis; rotated endpoint pairs exchange axes.
// Keep this separate from ordinary sprites to preserve their arithmetic.
void projective_sprite(Surface&s,const Vertex&a,const Vertex&b){
    const auto box=sprite_box(s,a,b);const int l=box.l,t=box.t,r=box.r,bot=box.b;if(l>=r||t>=bot)return;
    const double dx=b.x-a.x,dy=b.y-a.y;
    const bool rotated=(dx>0)!=(dy>0);
    const double ds=(b.u-a.u)*a.invw,dt=(b.v-a.v)*a.invw,dq=(b.texq-a.texq)*a.invw;
    const double sx=rotated?0:ds/dx,sy=rotated?ds/dy:0;
    const double tx=rotated?dt/dx:0,ty=rotated?0:dt/dy;
    const double qx=rotated?0:dq/dx,qy=rotated?dq/dy:0;
    const bool lod=s.texture->needs_lod()&&s.texture->lodmode==0;
    auto rows=[&](int first,int last){for(int y=first;y<last;++y)for(int x=l;x<r;++x){
        const double X=x+0.5-a.x,Y=y+0.5-a.y;
        const double q=a.texq*a.invw+qx*X+qy*Y;
        const double U=(a.u*a.invw+sx*X+sy*Y)/q,V=(a.v*a.invw+tx*X+ty*Y)/q;
        const double gradient=lod?std::max({std::abs(sx-U*qx),std::abs(sy-U*qy),std::abs(tx-V*qx),std::abs(ty-V*qy)})/q:0.;
        s.put(x,y,b.z,b.color,U,V,b.secondary,gradient,q,b.fog);
    }};
    dispatch_raster_rows(s,box,rows,false);
}
// Original reference transform/clip stage. PSP float24 values are expanded
// exactly into float, then evaluated in double for bounded host arithmetic.
using Vec4=std::array<double,4>;
struct ClipVertex {Vec4 p,color;double u{},v{};Vec4 secondary{};double fog=255,texq=1;};
Vec4 affine(const GeMatrix<12>&m,const Vec4 &p){Vec4 out{0,0,0,1};for(unsigned row=0;row<3;++row)for(unsigned col=0;col<4;++col)out[row]+=m.values[col*3+row]*p[col];return out;}
Vec4 project(const GeMatrix<16>&m,const Vec4&p){Vec4 out{};for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col)out[row]+=m.values[col*4+row]*p[col];return out;}
double float24(const GeRegisters&r,unsigned op){return std::bit_cast<float>(r.data(op)<<8);}
constexpr double clip_epsilon=1e-8;
using Vec3=std::array<double,3>;
Vec3 unit(Vec3 a){double length=std::hypot(a[0],a[1],a[2]);if(!std::isfinite(length))unsupported("nonfinite normal/light");if(length==0)return {};for(auto &x:a)x/=length;return a;}
double dot(const Vec3&a,const Vec3&b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
// Original bounded reference lighting; physical rounding remains unverified.
struct Lighting {
    const GeRegisters &r;
    struct Light {unsigned type,component;Vec3 location,spot,attenuation;double cutoff,exponent;Color ambient,diffuse,specular;};
    std::vector<Light> lights;double power=0;unsigned updates;Vec3 eye;
    explicit Lighting(const GeRegisters &reg,bool has_color):r(reg),updates(has_color?reg.data(0x53)&7:0),eye(unit({reg.view.values[2],reg.view.values[5],reg.view.values[8]})){
        if(dot(eye,eye)==0)eye={0,0,1};
        if(r.data(0x53)>7||r.data(0x5e)>1||r.data(0x51)>1)unsupported("unsupported material update/secondary light state");
        auto vector=[&](unsigned op){Vec3 v{float24(r,op),float24(r,op+1),float24(r,op+2)};for(auto x:v)if(!std::isfinite(x)||std::abs(x)>1e30)unsupported("invalid light vector");return v;};
        for(unsigned i=0;i<4;++i)if(r.data(0x18+i)&1){
            auto kind=r.data(0x5f+i),type=(kind>>8)&3,component=kind&3;
            if((kind&~0x303u)||type>2||component>2)unsupported("unsupported light type/component");
            if(component!=0){power=float24(r,0x5b);if(!std::isfinite(power)||power<0||power>128)unsupported("powered diffuse exponent");}
            Light l{type,component,vector(0x63+3*i),{},{},0,0,unpack(r.data(0x8f+3*i),3),unpack(r.data(0x90+3*i),3),unpack(r.data(0x91+3*i),3)};
            if(type==0)l.location=unit(l.location);else l.attenuation=vector(0x7b+3*i);
            if(type==2){l.spot=unit(vector(0x6f+3*i));l.cutoff=float24(r,0x8b+i);l.exponent=float24(r,0x87+i);if(!std::isfinite(l.cutoff)||l.cutoff<0||l.cutoff>1||!std::isfinite(l.exponent)||l.exponent<0||l.exponent>128)unsupported("spot cutoff/exponent out of reference range");}
            lights.push_back(l);
        }
    }
    void shade(Vertex&v)const{
        Vec3 n{};for(unsigned row=0;row<3;++row)for(unsigned col=0;col<3;++col)n[row]+=r.world.values[col*3+row]*v.normal[col];
        n=unit(n);if(r.data(0x51)&1)for(auto &x:n)x=-x;
        const auto world=affine(r.world,{v.x,v.y,v.z,1});
        Color ma=unpack(r.data(0x55)|(r.data(0x58)&255)<<24,3),md=unpack(r.data(0x56),3),ms=unpack(r.data(0x57),3);
        if(updates&1)ma=v.color;if(updates&2)md=v.color;if(updates&4)ms=v.color;
        const auto ga=unpack(r.data(0x5c)|(r.data(0x5d)&255)<<24,3),em=unpack(r.data(0x54),3);
        Vec3 accum{},spec{};for(unsigned k=0;k<3;++k)accum[k]=em[k]+double(ma[k])*ga[k]/255.;
        for(const auto &light:lights){
            Vec3 dir=light.location;double intensity=1;
            if(light.type!=0){for(unsigned k=0;k<3;++k)dir[k]-=world[k];const auto d=std::hypot(dir[0],dir[1],dir[2]);if(!std::isfinite(d))unsupported("nonfinite light distance");dir=d>0?unit(dir):Vec3{0,0,1};
                auto den=light.attenuation[0]+light.attenuation[1]*d+light.attenuation[2]*d*d;intensity=den>0?std::min(1.,1./den):0.;}
            if(light.type==2){auto cone=std::clamp(dot(dir,light.spot),-1.,1.);intensity*=cone<light.cutoff?0.:std::pow(cone,light.exponent);}
            auto nd=dot(n,dir);auto diffuse=std::clamp(nd,0.,1.);if(light.component==2)diffuse=std::pow(diffuse,power);
            for(unsigned k=0;k<3;++k)accum[k]+=intensity*(double(ma[k])*light.ambient[k]+double(md[k])*light.diffuse[k]*diffuse)/255.;
            if(light.component==1&&nd>=0){auto h=unit({dir[0]+eye[0],dir[1]+eye[1],dir[2]+eye[2]});auto nh=std::clamp(dot(n,h),0.,1.);if(nh>0)for(unsigned k=0;k<3;++k)spec[k]+=intensity*ms[k]*light.specular[k]*std::pow(nh,power)/255.;}
        }
        Color out{};for(unsigned k=0;k<3;++k)out[k]=static_cast<unsigned>(std::clamp(std::round(accum[k]+(r.data(0x5e)?0:spec[k])),0.,255.));out[3]=mul255(ma[3],ga[3]);v.color=out;if(r.data(0x5e))for(unsigned k=0;k<3;++k)v.secondary[k]=static_cast<unsigned>(std::clamp(std::round(spec[k]),0.,255.));
    }
};
struct Transform {
    const GeRegisters&r;double sx,sy,sz,cx,cy,cz,us=1,vs=1,uo=0,vo=0;bool depthclip;double fog_end{},fog_slope{};bool fog_enabled=false;
    struct ShadeAxis {Vec3 location{};bool positional{},specular{};};
    std::array<ShadeAxis,2> shade_axes{};Vec3 shade_eye{};bool shade_mapping=false,projective_mapping=false;unsigned projection_source=0;
    explicit Transform(const GeRegisters&reg,const std::optional<Texture>&tex,bool fog):r(reg),sx(float24(r,0x42)),sy(float24(r,0x43)),sz(float24(r,0x44)),cx(float24(r,0x45)-(r.data(0x4c)&0xffff)/16.0),cy(float24(r,0x46)-(r.data(0x4d)&0xffff)/16.0),cz(float24(r,0x47)),depthclip(r.data(0x1c)&1){
        // Every matrix cell is reset to zero and persists until overwritten.
        // The upload mask is provenance, not a hardware prerequisite to draw.
        // Retain the independent reference backend's nonfinite safety guard.
        auto valid=[](const auto&m){return std::all_of(m.values.begin(),m.values.end(),[](float x){return std::isfinite(x);});};
        if(!valid(r.world)||!valid(r.view)||!valid(r.projection))unsupported("nonfinite transform matrix");
        for(double x:{sx,sy,sz,cx,cy,cz})if(!std::isfinite(x)||std::abs(x)>65536)unsupported("viewport outside reference range");
        fog_enabled=fog;if(fog){fog_end=float24(r,0xcd);fog_slope=float24(r,0xce);if(!std::isfinite(fog_end)||!std::isfinite(fog_slope))unsupported("nonfinite fog parameters");}
        if(tex){
            shade_mapping=(r.data(0xc0)&3)==2;projective_mapping=(r.data(0xc0)&3)==1;
            if(projective_mapping){
                if(!valid(r.texture_matrix))unsupported("nonfinite texture projection matrix");
                projection_source=(r.data(0xc0)>>8)&3;us=tex->width;vs=tex->height;
            }else if(shade_mapping){
                // Shade-map coordinates are normalized dot products, independent
                // of the direct UV scale/offset and lighting enable bits.
                us=tex->width;vs=tex->height;
                const auto select=r.data(0xc1);
                if(select&~0x303u)unsupported("invalid shade-map light selection");
                shade_eye=unit({r.view.values[2],r.view.values[5],r.view.values[8]});
                if(dot(shade_eye,shade_eye)==0)shade_eye={0,0,1};
                for(unsigned axis=0;axis<2;++axis){
                    const unsigned i=(select>>(axis*8))&3,kind=r.data(0x5f+i),type=(kind>>8)&3,component=kind&3;
                    if((kind&~0x303u)||type>2||component>2)unsupported("invalid shade-map light type");
                    Vec3 position{float24(r,0x63+3*i),float24(r,0x64+3*i),float24(r,0x65+3*i)};
                    for(auto x:position)if(!std::isfinite(x)||std::abs(x)>1e30)unsupported("invalid shade-map light vector");
                    shade_axes[axis]={type==0?unit(position):position,type!=0,component==1};
                }
            }else{
                us=float24(r,0x48)*tex->width;vs=float24(r,0x49)*tex->height;uo=float24(r,0x4a)*tex->width;vo=float24(r,0x4b)*tex->height;
                for(double x:{us,vs,uo,vo})if(!std::isfinite(x)||std::abs(x)>1048576)unsupported("invalid texture transform");
            }
        }
    }
    ClipVertex apply(const Vertex &v)const{
        const auto world=affine(r.world,{v.x,v.y,v.z,1});
        const auto eye=affine(r.view,world);auto p=project(r.projection,eye);
        for(double x:p)if(!std::isfinite(x)||std::abs(x)>1e30)unsupported("nonfinite or excessive clip coordinate");
        auto u=v.u*us+uo,vt=v.v*vs+vo,tq=1.;
        if(projective_mapping){
            // Texture matrix operates on model-space source attributes, not world/view position.
            Vec4 source{v.x,v.y,v.z,1};
            if(projection_source==1)source={v.u,v.v,0,1};
            else if(projection_source>=2){auto n=v.normal;if(r.data(0x51)&1)for(auto &a:n)a=-a;if(projection_source==2)n=unit(n);source={n[0],n[1],n[2],1};}
            const auto stq=affine(r.texture_matrix,source);u=stq[0]*us;vt=stq[1]*vs;tq=stq[2];
            if(!std::isfinite(tq)||std::abs(tq)>1048576)unsupported("texture projection Q outside reference range");
        }else if(shade_mapping){
            Vec3 n{};for(unsigned row=0;row<3;++row)for(unsigned col=0;col<3;++col)n[row]+=r.world.values[col*3+row]*v.normal[col];
            n=unit(n);if(r.data(0x51)&1)for(auto &x:n)x=-x;
            auto coordinate=[&](const ShadeAxis&a){
                auto d=a.location;if(a.positional){for(unsigned k=0;k<3;++k)d[k]-=world[k];d=unit(d);}
                if(a.specular){for(unsigned k=0;k<3;++k)d[k]+=shade_eye[k];d=unit(d);}
                return (std::clamp(dot(d,n),-1.,1.)+1.)*0.5;
            };
            u=coordinate(shade_axes[0])*us;vt=coordinate(shade_axes[1])*vs;
        }
        if(!std::isfinite(u)||!std::isfinite(vt)||std::abs(u)>1048576||std::abs(vt)>1048576)unsupported("transformed UV outside reference range");
        return {p,{double(v.color[0]),double(v.color[1]),double(v.color[2]),double(v.color[3])},u,vt,{double(v.secondary[0]),double(v.secondary[1]),double(v.secondary[2]),0},fog_enabled?std::min(255.,std::floor(std::clamp((eye[2]+fog_end)*fog_slope,0.,1.)*256.)):255.,tq};
    }
    double distance(const ClipVertex&v,unsigned plane)const{const auto &p=v.p;switch(plane){case 0:return p[3]-clip_epsilon;case 1:return p[3]+p[0];case 2:return p[3]-p[0];case 3:return p[3]+p[1];case 4:return p[3]-p[1];case 5:return p[3]+p[2];default:return p[3]-p[2];}}
    // Zero means inside. A shared first failed plane proves that every
    // earlier plane copied these three original vertices unchanged.
    unsigned first_outside(const ClipVertex&v)const{for(unsigned plane=0;plane<(depthclip?7u:5u);++plane)if(distance(v,plane)<0)return plane+1;return 0;}
    bool inside(const ClipVertex&v)const{return first_outside(v)==0;}
    static ClipVertex interpolate(const ClipVertex&a,const ClipVertex&b,double t){ClipVertex o{};for(unsigned i=0;i<4;++i){o.p[i]=a.p[i]+(b.p[i]-a.p[i])*t;o.color[i]=a.color[i]+(b.color[i]-a.color[i])*t;o.secondary[i]=a.secondary[i]+(b.secondary[i]-a.secondary[i])*t;}o.u=a.u+(b.u-a.u)*t;o.v=a.v+(b.v-a.v)*t;o.fog=a.fog+(b.fog-a.fog)*t;o.texq=a.texq+(b.texq-a.texq)*t;return o;}
    std::vector<ClipVertex> clip(std::array<ClipVertex,3> tri)const{
        std::vector<ClipVertex> polygon(tri.begin(),tri.end());
        for(unsigned plane=0;plane<(depthclip?7u:5u)&&!polygon.empty();++plane){std::vector<ClipVertex> next;auto a=polygon.back();auto da=distance(a,plane);for(const auto&b:polygon){auto db=distance(b,plane);if((da>=0)!=(db>=0))next.push_back(interpolate(a,b,da/(da-db)));if(db>=0)next.push_back(b);a=b;da=db;}polygon=std::move(next);}
        return polygon;
    }
    // A convex triangle clipped by seven planes normally has at most ten
    // vertices. Keep the original vector clipper for exceptional numerical
    // cases that exceed the bounded scratch capacity, and for the oracle.
    template<class Emit> bool clip_bounded(std::array<ClipVertex,3> tri,Emit emit)const{
        std::array<ClipVertex,16> first,second;
        std::copy(tri.begin(),tri.end(),first.begin());
        auto* in=&first;auto* out=&second;std::size_t size=3;
        for(unsigned plane=0;plane<(depthclip?7u:5u)&&size;++plane){
            std::array<double,16> distances;std::size_t outside=0;
            for(std::size_t i=0;i<size;++i){distances[i]=distance((*in)[i],plane);outside+=!(distances[i]>=0);}
            if(!outside)continue;
            if(outside==size){size=0;break;}
            std::size_t n=0;auto a=(*in)[size-1];auto da=distances[size-1];
            for(std::size_t i=0;i<size;++i){const auto&b=(*in)[i];auto db=distances[i];
                if((da>=0)!=(db>=0)){if(n==out->size())return false;(*out)[n++]=interpolate(a,b,da/(da-db));}
                if(db>=0){if(n==out->size())return false;(*out)[n++]=b;}
                a=b;da=db;
            }
            size=n;std::swap(in,out);
        }
        emit(std::span<const ClipVertex>(in->data(),size));return true;
    }
    std::optional<std::array<ClipVertex,2>> clip_line(ClipVertex a,ClipVertex b)const{
        for(unsigned plane=0;plane<(depthclip?7u:5u);++plane){
            const auto da=distance(a,plane),db=distance(b,plane);
            if(da<0&&db<0)return {};
            if(da<0||db<0){const auto p=interpolate(a,b,da/(da-db));if(da<0)a=p;else b=p;}
        }
        return std::array<ClipVertex,2>{a,b};
    }
    Vertex screen(const ClipVertex&v,bool original_integer_color=false)const{
        if(v.p[3]<clip_epsilon*0.5)unsupported("invalid clipped W");
        const auto iw=1/v.p[3],x=v.p[0]*iw*sx+cx,y=v.p[1]*iw*sy+cy,z=v.p[2]*iw*sz+cz;
        if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z)||std::abs(x)>65536||std::abs(y)>65536)unsupported("viewport coordinate outside reference range");
        Color c{};for(unsigned i=0;i<4;++i)c[i]=original_integer_color?static_cast<unsigned>(v.color[i]):static_cast<unsigned>(std::clamp(std::round(v.color[i]),0.,255.));
        Vertex out{x,y,z,c,v.u,v.v,iw};out.fog=v.fog;out.texq=v.texq;if(projective_mapping&&(v.texq<=clip_epsilon||std::abs(v.u/v.texq)>1048576||std::abs(v.v/v.texq)>1048576))unsupported("nonpositive or excessive projected texture coordinates");for(unsigned i=0;i<3;++i)out.secondary[i]=original_integer_color?static_cast<unsigned>(v.secondary[i]):static_cast<unsigned>(std::clamp(std::round(v.secondary[i]),0.,255.));return out;
    }
};
}
// The batch is scoped to one serialized GE command event. Only triangle
// draws reading RAM, with validated unobserved EDRAM outputs, are retained.
// Source bytes cannot be modified by these draws. EDRAM reads, transfers,
// callbacks and scheduler boundaries flush first. The optional RAM-only
// CLUT gate is safe because each queued Texture owns its palette snapshot.
struct SoftwareGe::BatchState {
    Surface surface;
    std::vector<std::array<Vertex,3>> triangles;
    bool smooth;
    std::uint64_t logical=1;
    // Only framebuffer/depth leases are retained; queued sources are RAM-only.
    // GE event processing always flushes or unwinds the batch before returning.
    DirectLease color_lease,depth_lease;
    BatchState(const Surface&s,std::span<const std::array<Vertex,3>> t,bool sm,DirectLease&&color,DirectLease&&depth):surface(s),triangles(t.begin(),t.end()),smooth(sm),color_lease(std::move(color)),depth_lease(std::move(depth)){
        // Copied pmr metadata and immutable shared cache allocation own
        // all retained data. Only RAM-fed sources enter this event-local
        // group, so later GE writes cannot modify its validated texels.
        if(surface.texture){surface.texture->bind_palette();if(!surface.texture->decoded_owner)for(auto&lv:surface.texture->levels)lv.decoded=nullptr;}
    }
};
namespace {
bool same_texture(const std::optional<Texture>&a,const std::optional<Texture>&b){
    if(bool(a)!=bool(b))return false;if(!a)return true;
    const auto key=[](const Texture&t){return std::tie(t.width,t.height,t.format,t.bits,t.func,t.clamp_u,t.clamp_v,t.use_alpha,t.double_rgb,t.swizzled,t.env,t.minfilter,t.magfilter,t.lodmode,t.bias,t.slope,t.palette_shift,t.palette_mask,t.palette_start,t.palette_banked);};
    if(key(*a)!=key(*b)||a->levels.size()!=b->levels.size())return false;
    if(!a->palette_owner||a->palette_owner!=b->palette_owner){const auto x=a->palette_entries(),y=b->palette_entries();if(!std::equal(x.begin(),x.end(),y.begin(),y.end()))return false;}
    for(std::size_t i=0;i<a->levels.size();++i){const auto&x=a->levels[i];const auto&y=b->levels[i];if(std::tie(x.base,x.row_bytes,x.width,x.height,x.span)!=std::tie(y.base,y.row_bytes,y.width,y.height,y.span))return false;}
    return true;
}
bool same_surface(const Surface&a,const Surface&b){
    const auto key=[](const Surface&s){return std::tie(s.base,s.pitch,s.format,s.bytes,s.mask,s.left,s.top,s.right,s.bottom,s.zbase,s.zpitch,s.zfunc,s.ztest,s.zwrite,s.alpha_test,s.alpha_func,s.alpha_ref,s.alpha_mask,s.blend,s.stencil,s.color_test,s.color_func,s.color_ref,s.color_mask,s.fog,s.dither_enabled,s.dither,s.logic,s.direct_color,s.direct_depth,s.early_depth);};
    return &a.m==&b.m&&key(a)==key(b)&&same_texture(a.texture,b.texture);
}
bool ram_source(std::uint32_t a){return psprecomp::GuestMemory::canonical(a)>=psprecomp::GuestMemory::kPhysicalBase;}
}
SoftwareGe::SoftwareGe(bool fast,bool projection,bool scratch,bool edram,bool tex,bool early,bool fast_geometry,bool fast_raster)noexcept:fast_inside_triangles_(fast),cache_inside_projection_(projection),draw_scratch_(scratch),direct_edram_(edram),direct_texture_(tex),early_depth_(early),fast_geometry_(fast_geometry),fast_raster_(fast_raster){}
bool SoftwareGe::ensure_canonical(psprecomp::GuestMemory&m){
    if(canonical_session_){if(!canonical_session_->owns_memory(m))throw std::logic_error("canonical GE owner changed during batch");return true;}
    // Attachment rejection is an ordinary pre-submission fallback only.
    // Do not catch any reservation or actual device failure here.
    try{canonical_session_=std::make_unique<GlEdramDrawSession>(m,gl_);}
    catch(const psprecomp::Error&){++canonical_stats_.attachment_declined;return false;}
    ++canonical_stats_.sessions;return true;
}
void SoftwareGe::close_canonical(CanonicalBarrier reason){
    if(!canonical_session_)return;
    auto owner=std::move(canonical_session_);++canonical_stats_.barriers;
    switch(reason){case CanonicalBarrier::Fallback:++canonical_stats_.fallback_barriers;break;case CanonicalBarrier::Event:++canonical_stats_.event_barriers;break;case CanonicalBarrier::Immediate:++canonical_stats_.immediate_barriers;break;case CanonicalBarrier::Fault:++canonical_stats_.fault_barriers;break;}
    owner->close();
}
void SoftwareGe::record_canonical(const CanonicalFootprint& f,std::uint64_t uploads){const auto a=f.access.count(),w=f.write.count();canonical_stats_.access_pages+=a;canonical_stats_.write_pages+=w;canonical_stats_.read_only_pages+=a-w;canonical_stats_.dirty_reused_pages+=a-std::min<std::uint64_t>(a,uploads);unsigned bin=a<=1?0:a<=4?1:a<=16?2:a<=64?3:a<=128?4:a<=256?5:6;++canonical_stats_.access_histogram[bin];}
bool SoftwareGe::defer_validated_ram_clut()noexcept{if(!gl_canonical_ram_clut_||!batch_active_)return false;++canonical_stats_.ram_clut_skips;if(batch_||!groups_.empty())++canonical_stats_.ram_clut_pending_skips;return true;}
void SoftwareGe::begin_batch(){if(!wants_batching())return;if(batch_active_||batch_||!groups_.empty())throw std::logic_error("nested GE command batch");batch_active_=true;}
void SoftwareGe::split_group(){
    if(!gl_resident_enabled_&&!gl_canonical_enabled_){flush_batch();return;}
    if(batch_)groups_.push_back(std::move(batch_));
    // Bound the journal and retained texture snapshots independently of
    // the command-event budget; no unbounded target ownership.
    if(groups_.size()>=16)flush_batch(GeFlushReason::GroupLimit);
}
void SoftwareGe::flush_batch(){flush_batch(GeFlushReason::Unspecified);}
void SoftwareGe::flush_batch(GeFlushReason reason){
    if(gl_canonical_enabled_){
        // Metadata-only queued groups retain lease guards, not usable target
        // pointers. Release all guards atomically at the serialized flush
        // before attaching the canonical owner. It can span multiple groups.
        // A fallback group commits dirty pages before taking CPU spans.
        if(batch_)groups_.push_back(std::move(batch_));
        for(auto& g:groups_){g->color_lease.reset();g->depth_lease.reset();}
        struct ClearGroups {std::vector<std::unique_ptr<BatchState>>& groups;~ClearGroups(){groups.clear();}} clear_groups{groups_};
        try{
            // Consecutive groups rejected by canonical preparation are sent
            // through the original resident/hardware/multistate scheduler as
            // a run. Never stage a fallback pointer while canonical owns EDRAM.
            std::size_t i=0;
            std::optional<CanonicalPrepared> next;
            auto prepare=[&](std::size_t j){
                auto&g=*groups_[j];CanonicalPrepared q;
                if(direct_edram_&&prepare_canonical(g.surface,g.triangles,g.smooth,gl_minimum_work_,q))return std::optional<CanonicalPrepared>(std::move(q));
                return std::optional<CanonicalPrepared>{};
            };
            while(i<groups_.size()){
                auto&g=*groups_[i];auto&s=g.surface;
                bool cost_declined=false;
                std::optional<CanonicalPrepared> q;
                if(gl_canonical_adaptive_&&groups_.size()==1&&!canonical_session_&&direct_edram_){
                    // A single queued group is just as cold as an immediate
                    // group: its owner cannot be reused in this flush. Decide
                    // before packing textures or attaching/mutating EDRAM.
                    // Multi-group journals keep the inherited reuse policy.
                    CanonicalPrepared candidate;
                    if(prepare_canonical_layout(s,g.triangles,gl_minimum_work_,candidate)){
                        if(const auto f=candidate.footprint()){
                            const auto n=std::uint64_t(candidate.state[2])*candidate.state[3];
                            std::uint64_t compact=n*(12u+4u*unsigned(s.zwrite));
                            if(gl_->hardware_enabled()&&!s.blend&&!s.stencil&&!s.logic&&n<=candidate.work*2&&gl_texels(s)<=candidate.work*2)
                                compact=std::min(compact,n*(8u+2u*unsigned(s.ztest||s.zwrite)+2u*unsigned(s.zwrite)));
                            // Canonical layout already rejects sparse groups
                            // requiring tile compaction (the same thresholds).
                            ++canonical_stats_.cold_candidates;++canonical_stats_.cold_queued_candidates;
                            canonical_stats_.cold_physical_bytes+=f->transfer_bytes();canonical_stats_.cold_compact_bytes+=compact;
                            cost_declined=!canonical_cold_profitable(*f,compact);
                        }
                        if(!cost_declined){finish_canonical(s,g.triangles,g.smooth,candidate);q=std::move(candidate);}
                    }
                }else q=next?std::move(next):prepare(i);
                next.reset();
                batch_stats_.max_group=std::max(batch_stats_.max_group,g.logical);
                bool accepted=false;
                if(q){if(ensure_canonical(s.m)){
                    const auto before=canonical_page_stats().uploads;
                    accepted=canonical_session_->draw(q->address,q->stride,q->state,q->vertices,q->depth,q->texture);
                    if(accepted){if(auto f=q->footprint())record_canonical(*f,canonical_page_stats().uploads-before);}
                    if(!accepted)++canonical_stats_.layout_declined;
                }}else if(cost_declined){++canonical_stats_.cost_declined;++canonical_stats_.cold_queued_declined;}else ++canonical_stats_.prepare_declined;
                if(accepted){++canonical_stats_.accepted;canonical_stats_.logical_draws+=g.logical;++batch_stats_.gpu_groups;batch_stats_.gpu_logical_draws+=g.logical;++i;continue;}
                ++canonical_stats_.declined;close_canonical(CanonicalBarrier::Fallback);
                const auto first=i++;
                while(i<groups_.size()){
                    next=prepare(i);if(next)break;
                    ++canonical_stats_.prepare_declined;++canonical_stats_.declined;++i;
                }
                ++canonical_stats_.fallback_runs;canonical_stats_.fallback_groups+=i-first;
                auto run=std::span(groups_).subspan(first,i-first);
                for(auto&x:run)if(direct_edram_)bind_cpu_target(x->surface,x->color_lease,x->depth_lease,early_depth_);
                flush_legacy_groups(run);
                for(auto&x:run){x->surface.direct_color=nullptr;x->surface.direct_depth=nullptr;x->color_lease.reset();x->depth_lease.reset();}
            }
        }catch(...){close_canonical(CanonicalBarrier::Fault);throw;}
        if(canonical_session_){auto i=static_cast<unsigned>(reason);++canonical_stats_.flush_reasons[i<canonical_stats_.flush_reasons.size()?i:0];}
        close_canonical(CanonicalBarrier::Event);return;
    }
    if(!batch_&&groups_.empty())return;
    if(!gl_resident_enabled_){
        auto pending=std::move(batch_);unsigned reasons=0;
        batch_stats_.max_group=std::max(batch_stats_.max_group,pending->logical);
        if(gl_triangles(*gl_,pending->surface,pending->triangles,pending->smooth,gl_minimum_work_,reasons)){
            ++batch_stats_.gpu_groups;batch_stats_.gpu_logical_draws+=pending->logical;
        }else{
            ++batch_stats_.cpu_groups;batch_stats_.cpu_logical_draws+=pending->logical;
            gl_->fallback(reasons,pending->logical);
            for(auto&t:pending->triangles)triangle(pending->surface,t[0],t[1],t[2],pending->smooth);
        }
        return;
    }
    if(batch_)groups_.push_back(std::move(batch_));
    // Retain the bounded group-list allocation between GE events. It
    // owns the journal entries until commit or recovery has finished.
    auto& pending=groups_;
    struct ClearGroups {std::vector<std::unique_ptr<BatchState>>& groups;~ClearGroups(){groups.clear();}} clear_groups{pending};
    flush_legacy_groups(pending);
}
void SoftwareGe::flush_legacy_groups(std::span<std::unique_ptr<BatchState>> pending){
    if(!gl_resident_enabled_){
        for(auto&g:pending){unsigned reasons=0;batch_stats_.max_group=std::max(batch_stats_.max_group,g->logical);
            if(gl_triangles(*gl_,g->surface,g->triangles,g->smooth,gl_minimum_work_,reasons)){++batch_stats_.gpu_groups;batch_stats_.gpu_logical_draws+=g->logical;}
            else{++batch_stats_.cpu_groups;batch_stats_.cpu_logical_draws+=g->logical;gl_->fallback(reasons,g->logical);for(auto&t:g->triangles)triangle(g->surface,t[0],t[1],t[2],g->smooth);}}
        return;
    }
    ResidentTarget target;
    // A bounded journal identifies only successful, not yet committed groups.
    // If GL fails, recover preceding valid work using the software oracle,
    // then report the fault rather than letting the guest read stale bytes.
    std::array<BatchState*,17> journal{};unsigned used=0,epoch=0;
    auto reset_if_committed=[&]{if(epoch!=target.commits){used=0;epoch=target.commits;}};
    auto scalar=[](BatchState&g){for(auto&t:g.triangles)triangle(g.surface,t[0],t[1],t[2],g.smooth);};
    try{
        for(std::size_t i=0;i<pending.size();){
            auto&g=pending[i];
            if(gl_->hardware_enabled()&&i+1<pending.size()){
                std::array<MultiGroup,16> candidates{};std::size_t n=0,tri_count=0;std::uint64_t texels=0;
                for(std::size_t j=i;j<pending.size()&&n<candidates.size();++j){auto&x=*pending[j];if(!same_target(g->surface,x.surface)||x.surface.blend||x.surface.stencil||x.surface.logic||tri_count+x.triangles.size()>512||texels+gl_texels(x.surface)>524288)break;tri_count+=x.triangles.size();texels+=gl_texels(x.surface);candidates[n++]={&x.surface,x.triangles,x.smooth};}
                if(n>=2&&gl_hardware_group(*gl_,std::span(candidates).first(n),gl_minimum_work_,target)){
                    reset_if_committed();for(std::size_t j=0;j<n;++j){auto&x=*pending[i+j];++batch_stats_.gpu_groups;batch_stats_.gpu_logical_draws+=x.logical;batch_stats_.max_group=std::max(batch_stats_.max_group,x.logical);}i+=n;continue;
                }
            }
            if(gl_multistate_enabled_&&i+1<pending.size()){
                std::array<MultiGroup,16> candidates{};std::size_t n=0,tri_count=0;std::uint64_t texels=0;
                for(std::size_t j=i;j<pending.size()&&n<candidates.size();++j){auto&x=*pending[j];if(!same_storage(g->surface,x.surface)||tri_count+x.triangles.size()>128||texels+gl_texels(x.surface)>512u*512u*2u)break;tri_count+=x.triangles.size();texels+=gl_texels(x.surface);candidates[n++]={&x.surface,x.triangles,x.smooth};}
                if(n>=2&&gl_multistate(*gl_,std::span(candidates).first(n),gl_minimum_work_,target)){
                    reset_if_committed();for(std::size_t j=0;j<n;++j){auto&x=*pending[i+j];++batch_stats_.gpu_groups;batch_stats_.gpu_logical_draws+=x.logical;batch_stats_.max_group=std::max(batch_stats_.max_group,x.logical);}i+=n;continue;
                }
            }
            ++i;unsigned reasons=0;
            batch_stats_.max_group=std::max(batch_stats_.max_group,g->logical);
            if(gl_triangles(*gl_,g->surface,g->triangles,g->smooth,gl_minimum_work_,reasons,&target)){
                reset_if_committed();if(target.surface)journal[used++]=g.get();
                ++batch_stats_.gpu_groups;batch_stats_.gpu_logical_draws+=g->logical;
            }else{
                target.commit(*gl_);reset_if_committed();
                ++batch_stats_.cpu_groups;batch_stats_.cpu_logical_draws+=g->logical;
                gl_->fallback(reasons,g->logical);
                scalar(*g);
            }
        }
        target.commit(*gl_);
    }catch(...){
        reset_if_committed();gl_->abandon();
        for(unsigned i=0;i<used;++i)scalar(*journal[i]);
        throw;
    }
}
void SoftwareGe::end_batch(){end_batch(GeFlushReason::EventEnd);}
void SoftwareGe::end_batch(GeFlushReason reason){batch_active_=false;flush_batch(reason);}
SoftwareGe::~SoftwareGe(){if(row_worker_stats_.pooled_dispatches)std::cerr<<"persistent_row_workers dispatches="<<row_worker_stats_.pooled_dispatches<<" threads_started="<<row_worker_stats_.pool_threads_started<<'\n';if(row_worker_stats_.textured_dispatches)std::cerr<<"textured_row_workers dispatches="<<row_worker_stats_.textured_dispatches<<" jobs="<<row_worker_stats_.textured_jobs<<" candidates="<<row_worker_stats_.textured_candidates<<'\n';if(gl_canonical_enabled_){const auto p=canonical_page_stats();std::cerr<<"GL canonical accepted="<<canonical_stats_.accepted<<" logical="<<canonical_stats_.logical_draws<<" declined="<<canonical_stats_.declined<<" attachment_declined="<<canonical_stats_.attachment_declined<<" sessions="<<canonical_stats_.sessions<<" barriers="<<canonical_stats_.barriers<<" page_uploads="<<p.uploads<<" page_readbacks="<<p.readbacks<<" upload_calls="<<p.upload_calls<<" readback_calls="<<p.readback_calls<<" prepare_declined="<<canonical_stats_.prepare_declined<<" layout_declined="<<canonical_stats_.layout_declined<<" fallback_barriers="<<canonical_stats_.fallback_barriers<<" event_barriers="<<canonical_stats_.event_barriers<<" immediate_barriers="<<canonical_stats_.immediate_barriers<<" fault_barriers="<<canonical_stats_.fault_barriers<<" fallback_runs="<<canonical_stats_.fallback_runs<<" fallback_groups="<<canonical_stats_.fallback_groups<<" cost_declined="<<canonical_stats_.cost_declined<<" access_pages="<<canonical_stats_.access_pages<<" write_pages="<<canonical_stats_.write_pages<<" read_only_pages="<<canonical_stats_.read_only_pages<<" dirty_reused_pages="<<canonical_stats_.dirty_reused_pages<<" cold_candidates="<<canonical_stats_.cold_candidates<<" cold_physical_bytes="<<canonical_stats_.cold_physical_bytes<<" cold_compact_bytes="<<canonical_stats_.cold_compact_bytes<<" ram_clut_skips="<<canonical_stats_.ram_clut_skips<<" ram_clut_pending_skips="<<canonical_stats_.ram_clut_pending_skips<<'\n';std::cerr<<"GL canonical queued cold candidates="<<canonical_stats_.cold_queued_candidates<<" declined="<<canonical_stats_.cold_queued_declined<<'\n';std::cerr<<"GL canonical access histogram (1,4,16,64,128,256,512)=";for(auto n:canonical_stats_.access_histogram)std::cerr<<n<<',';std::cerr<<"\nGL canonical flush reasons (unspecified,event_end,event_fault,stall,command_fetch,transfer,clut,texture_barrier,immediate_command,end_signal_finish,budget,group_limit,source_hazard,scalar_draw)=";for(auto n:canonical_stats_.flush_reasons)std::cerr<<n<<',';std::cerr<<'\n';}if(gl_){for(unsigned prim=0;prim<7;++prim){const auto&counts=draw_work_stats_.calls[prim];if(std::all_of(counts.begin(),counts.end(),[](auto v){return v==0;}))continue;std::cerr<<"GL work primitive="<<prim<<" calls=";for(auto v:counts)std::cerr<<v<<',';std::cerr<<" candidate_pixels=";for(auto v:draw_work_stats_.candidate_pixels[prim])std::cerr<<v<<',';std::cerr<<'\n';}std::cerr<<"GL geometry first_plane_rejections="<<draw_work_stats_.first_plane_rejections<<'\n';std::cerr<<"GL nonempty state bits(texture,blend,stencil,depth,through)=";for(auto n:draw_work_stats_.nonempty_state)std::cerr<<n<<',';std::cerr<<'\n';}if(gl_batch_enabled_)std::cerr<<"GL batch queued="<<batch_stats_.queued<<" gpu_groups="<<batch_stats_.gpu_groups<<" gpu_logical_draws="<<batch_stats_.gpu_logical_draws<<" cpu_groups="<<batch_stats_.cpu_groups<<" cpu_logical_draws="<<batch_stats_.cpu_logical_draws<<" max_group="<<batch_stats_.max_group<<'\n';if(gl_batch_enabled_)std::cerr<<"GL batch empty_barriers_avoided="<<batch_stats_.empty_barriers_avoided<<'\n';if(texture_cache_enabled_)std::cerr<<"texture_cache hits="<<texture_cache_stats_.hits<<" misses="<<texture_cache_stats_.misses<<" bypasses="<<texture_cache_stats_.bypasses<<" decoded_texels="<<texture_cache_stats_.decoded_texels<<" batch_retained="<<texture_cache_stats_.batch_retained<<" batch_adopted="<<texture_cache_stats_.batch_adopted<<" palette_hits="<<texture_cache_stats_.palette_hits<<" palette_misses="<<texture_cache_stats_.palette_misses<<'\n';}
void SoftwareGe::enable_gl_compute(std::uint64_t minimum_work,bool batching,bool resident,bool multistate,bool hardware,bool canonical,bool canonical_adaptive,bool canonical_ram_clut){if(canonical_ram_clut&&!canonical)throw std::invalid_argument("RAM CLUT overlap requires canonical mode");if(canonical_adaptive&&!canonical)throw std::invalid_argument("adaptive canonical requires canonical mode");if(multistate&&!resident)throw std::invalid_argument("GL multi-state requires residency");if(resident&&!batching)throw std::invalid_argument("GL residency requires batching");if(gl_)throw std::logic_error("GL compute already enabled");gl_=std::make_shared<GlComputeRaster>();gl_canonical_enabled_=canonical;gl_canonical_adaptive_=canonical_adaptive;gl_canonical_ram_clut_=canonical_ram_clut;if(hardware)gl_->enable_hardware();gl_minimum_work_=minimum_work;gl_batch_enabled_=batching;gl_resident_enabled_=resident;gl_multistate_enabled_=multistate;}
void SoftwareGe::draw(psprecomp::GuestMemory&m,GeRegisters&r,unsigned prim,unsigned count){draw_impl(m,r,prim,count,{});}
void SoftwareGe::draw_immediate(psprecomp::GuestMemory&m,const GeRegisters&source,unsigned prim,std::uint32_t flags,std::span<const GeImmediateVertex> v){
    if(flags&0x43f800)unsupported("unsupported immediate clip/AA/fog flags");
    if(!(source.data(0x12)&0x800000)&&source.data(0x5e))unsupported("immediate secondary color unsupported");
    GeRegisters r=source;auto set=[&](unsigned op,unsigned d){r.command[op]=op<<24|d;};
    // Already screen-space vertices, no guest memory stream or pointer advance.
    set(0x12,0x80019f);set(0x50,(flags>>18)&1);set(0x1d,(flags>>19)&1);set(0x9b,(flags>>20)&1);set(0x1e,(flags>>21)&1);set(0x1f,0);set(0x25,0);set(0x20,(flags>>23)&1);
    draw_impl(m,r,prim,static_cast<unsigned>(v.size()),v);
}
void SoftwareGe::draw_impl(psprecomp::GuestMemory&m,GeRegisters&r,unsigned prim,unsigned count,std::span<const GeImmediateVertex> immediate){
    if(!count)return;
    // Before any source read, classify the complete draw. Only RAM-fed
    // triangles can follow pending target writes without a coherence barrier.
    bool batch_candidate=batch_active_&&(prim==3||prim==4||prim==5)&&immediate.empty()&&ram_source(r.vertex);
    if(batch_candidate&&((r.data(0x12)>>11)&3))batch_candidate=ram_source(r.index);
    if(batch_candidate&&(r.data(0x1e)&1)){
        const auto levels=(r.data(0xc6)&4)?((r.data(0xc2)>>16)&7)+1:1;
        for(unsigned i=0;i<levels;++i)if(!ram_source((r.data(0xa0+i)&0xfffff0)|((r.data(0xa8+i)&0xf0000)<<8)))batch_candidate=false;
    }
    if(!batch_candidate)flush_batch(GeFlushReason::SourceHazard);
    // Per-draw scratch, never retained across submissions. Large draws use
    // the original heap allocator; no accumulating temporary clip polygons.
    alignas(std::max_align_t) std::byte scratch[16384];
    std::pmr::monotonic_buffer_resource arena(scratch,sizeof(scratch));
    auto* resource=draw_scratch_&&count<=32?static_cast<std::pmr::memory_resource*>(&arena):std::pmr::new_delete_resource();
    if(prim>6)unsupported("primitive not supported");
    if((prim==3&&count%3)||((prim==1||prim==6)&&count%2))unsupported("incomplete primitive");
    auto vtype=r.data(0x12),ctype=(vtype>>2)&7,position=(vtype>>7)&3,index=(vtype>>11)&3,uvtype=vtype&3,normal=(vtype>>5)&3,weight=(vtype>>9)&3,nweights=weight?((vtype>>14)&7)+1:0,morphs=((vtype>>18)&7)+1;
    constexpr unsigned allowed=(1<<23)|(7<<2)|(3<<7)|(3<<11)|(3<<5)|(3<<9)|(7<<14)|(7<<18)|3;
    const bool through=vtype&(1<<23);
    if((vtype&~allowed)||(ctype>0&&ctype<4)||!position||(through&&(position<2||weight||morphs>1))||index==3||(!weight&&(vtype&(7<<14))))unsupported("unsupported vertex type, through-mode weights or morphs");
    if(r.data(0x25)&1)unsupported("enabled unsupported antialias state");
    auto clear=r.data(0xd3);if(clear && (!(clear&1)||clear&~0x701u||prim!=6||!through))unsupported("only sprite clear supported");
    const bool lit=!through&&!clear&&(r.data(0x17)&1),cull=!clear&&(r.data(0x1d)&1);
    if(cull&&r.data(0x9b)>1)unsupported("invalid cull mode");
    const auto accept_triangle=[&](const Vertex&a,const Vertex&b,const Vertex&c){const auto area=edge(a,b,c.x,c.y);return !cull||(r.data(0x9b)?area>0:area<0);};
    unsigned format=r.data(0xd2);if(format>3)unsupported("framebuffer format");unsigned bytes=format==3?4:2,pitch=r.data(0x9d)&0x7fc;
    auto base=0x04000000u|(r.data(0x9c)&0x1ffff0);
    if(base<0x04000000||base>=0x04200000||!pitch||pitch>1024)unsupported("framebuffer address/pitch");
    auto a=r.data(0xd4),b=r.data(0xd5);int l=a&1023,t=(a>>10)&1023,rr=(b&1023)+1,bb=((b>>10)&1023)+1;
    if(l>=rr||t>=bb||rr>static_cast<int>(pitch)||std::uint64_t(base)+std::uint64_t((bb-1)*pitch+rr)*bytes>0x04200000ull)unsupported("scissor/framebuffer range");
    auto rgb=r.data(0xe8),alpha=r.data(0xe9)&255;
    // Normal un-stencilled rendering preserves the stencil bits of the target.
    const bool stencil_enabled=!clear&&(r.data(0x24)&1);
    if(clear?!(clear&0x200):!stencil_enabled)alpha=255;
    if(clear&&!(clear&0x100))rgb=0xffffff;
    auto mask=pack({rgb&255,(rgb>>8)&255,rgb>>16,alpha},format);
    bool ztest=!clear&&(r.data(0x23)&1),zwrite=clear?(clear&0x400):(ztest&&!(r.data(0xe7)&1));
    auto zbase=0x04000000u|(r.data(0x9e)&0x1ffff0),zpitch=r.data(0x9f)&0x7fc,zfunc=r.data(0xde)&7;
    if(ztest||zwrite){if(!zpitch||zpitch>1024||rr>static_cast<int>(zpitch)||std::uint64_t(zbase)+std::uint64_t((bb-1)*zpitch+rr)*2>0x04200000ull)unsupported("depth buffer range");
        // Reject aliasing color/depth ranges until exact GE ordering is known.
        auto color_end=std::uint64_t(base)+std::uint64_t((bb-1)*pitch+rr)*bytes,z_end=std::uint64_t(zbase)+std::uint64_t((bb-1)*zpitch+rr)*2;
        if(base<z_end&&zbase<color_end)unsupported("overlapping color/depth buffers");}
    Surface surf{m,base,pitch,format,bytes,mask,l,t,rr,bb,zbase,zpitch,zfunc,ztest,zwrite,{},!clear&&((r.data(0x22)&1)!=0),r.data(0xdb)&7,(r.data(0xdb)>>8)&255,r.data(0xdb)>>16,{},{},!clear&&((r.data(0x27)&1)!=0),r.data(0xd8)&3,r.data(0xd9),r.data(0xda),{}};
    surf.fast_raster=fast_raster_;
    surf.row_worker_stats=&row_worker_stats_;
    surf.row_pool=&row_pool_;
    DirectLease color_lease,depth_lease;
    std::array<DirectLease,8> texture_leases{};
    if(direct_edram_&&!gl_canonical_enabled_){
        surf.direct_color=borrow_direct(m,base,std::size_t((bb-1)*pitch+rr)*bytes,color_lease);
        if(ztest||zwrite)surf.direct_depth=borrow_direct(m,zbase,std::size_t((bb-1)*zpitch+rr)*2,depth_lease);
    }
    // Dither matrix stores four signed 4-bit offsets per row, applied
    // after fragment tests and blending, before RGB logic and quantization.
    if(r.data(0x20)&1){surf.dither_enabled=true;for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){auto n=(r.data(0xe2+y)>>(4*x))&15;surf.dither[y*4+x]=n<8?int(n):int(n)-16;}}
    if(!clear&&(r.data(0x28)&1)){if(r.data(0xe6)>15)unsupported("invalid logic operation");surf.logic=r.data(0xe6);}
    if(!clear&&!through&&(r.data(0x1f)&1))surf.fog=unpack(r.data(0xcf),3);
    if(!clear&&(r.data(0x21)&1)){
        const auto mode=r.data(0xdf),sf=mode&15,df=(mode>>4)&15,eq=(mode>>8)&7;
        if(mode&~0x7ffu||sf>10||df>10||eq>5)unsupported("invalid blend state");
        surf.blend=Blend{sf,df,eq,unpack(r.data(0xe0),3),unpack(r.data(0xe1),3)};
    }
    if(stencil_enabled){
        const auto test=r.data(0xdc),ops=r.data(0xdd),sf=ops&255,zf=(ops>>8)&255,zp=ops>>16;
        if(format==0||test&0xf8u||sf>5||zf>5||zp>5)unsupported("invalid/unsupported stencil state");
        surf.stencil=Stencil{test&7,(test>>8)&255,test>>16,sf,zf,zp,format==1?1u:format==2?4u:8u};
    }
    if(surf.color_test&&r.data(0xd8)>3)unsupported("invalid color test state");
    bool texture_feedback=false;
    if(!clear&&(r.data(0x1e)&1)){
        const auto mapping=r.data(0xc0),uvgen=mapping&3;
        if(mapping&~0x303u||(!through&&uvgen==3))unsupported("unsupported texture coordinate generation mode");
        if(!uvtype&&(through||uvgen==0||(uvgen==1&&((mapping>>8)&3)==1)))unsupported("texture coordinates missing");
        const unsigned tf=r.data(0xc3),mode=r.data(0xc2),filter=r.data(0xc6),wrap=r.data(0xc7),func=r.data(0xc9);
        const unsigned minfilter=filter&7,magfilter=(filter>>8)&1,lod=r.data(0xc8),lodmode=lod&3;
        if(tf>10||mode&~0x70101u||(lod&~0xff0003u)||(filter&~0x107u)||minfilter==2||minfilter==3||wrap&~0x101u||func&~0x10107u||(func&7)>4)unsupported("unsupported texture format/mode/filter/function/size");
        constexpr unsigned bpp[]={16,16,16,32,4,8,16,32,4,8,8};const auto bits=bpp[tf];
        const bool swizzled=mode&1;const bool compressed=tf>=8;
        if(compressed&&swizzled)unsupported("swizzled compressed texture unsupported");
        const auto maxlevel=(minfilter&4)?(mode>>16)&7:0;
        const double bias=std::bit_cast<std::int8_t>(static_cast<std::uint8_t>(lod>>16))/16.;
        const double slope=float24(r,0xd0);
        if(lodmode==2&&(maxlevel||(minfilter&1)!=magfilter)&&(!std::isfinite(slope)||slope<0))unsupported("invalid texture LOD slope");
        std::pmr::vector<TextureLevel> levels(resource);
        levels.reserve(maxlevel+1);
        for(unsigned i=0;i<=maxlevel;++i){
            const unsigned sz=r.data(0xb8+i),hi=r.data(0xa8+i);
            if((sz&~0xf0fu)||(sz&15)>9||((sz>>8)&15)>9)unsupported("invalid mip dimensions");
            const unsigned tw=1u<<(sz&15),th=1u<<((sz>>8)&15),tp=hi&0x7ff,ta=(r.data(0xa0+i)&0xfffff0)|((hi&0xf0000)<<8);
            if(tp<tw||tp>1024)unsupported("invalid texture pitch");
            const unsigned block_bytes=tf==8?8:16;
            const unsigned row_bytes=compressed?((tp+3)/4)*block_bytes:(tp*bits+7)/8;
            const unsigned active_bytes=compressed?((tw+3)/4)*block_bytes:(tw*bits+7)/8;
            if(swizzled&&row_bytes%16)unsupported("swizzled texture pitch alignment");
            const std::uint64_t span=compressed?std::uint64_t((th+3)/4-1)*row_bytes+active_bytes:swizzled?std::uint64_t((th+7)/8)*row_bytes*8:std::uint64_t(th-1)*row_bytes+active_bytes;
            if(!m.contains(ta,static_cast<std::size_t>(span)))unsupported("texture memory range");
            auto physical=psprecomp::GuestMemory::canonical(ta);
            if(physical>=0x04000000&&physical<0x04800000){physical=0x04000000+(physical-0x04000000)%0x200000;if(std::uint64_t(physical)+span>0x04200000)unsupported("texture crosses VRAM mirror");}
            const auto overlaps=[&](unsigned b,std::uint64_t end){return physical<end&&b<std::uint64_t(physical)+span;};
            if(overlaps(base,std::uint64_t(base)+std::uint64_t((bb-1)*pitch+rr)*bytes)||((ztest||zwrite)&&overlaps(zbase,std::uint64_t(zbase)+std::uint64_t((bb-1)*zpitch+rr)*2)))texture_feedback=true;
            // Live contiguous EDRAM reads, not a texture cache. Preserve
            // observation and write-watch behavior and compressed fetch order.
            // The RAM candidate did not show repeatable speedup; keep RAM on
            // the original fetch path. The span helper rejects non-EDRAM.
            const std::uint8_t *direct=nullptr;
            if(direct_edram_&&!gl_canonical_enabled_&&direct_texture_&&!compressed&&physical>=0x04000000&&physical<0x04200000)
                direct=borrow_direct(m,ta,static_cast<std::size_t>(span),texture_leases[i]);
            levels.push_back({ta,row_bytes,tw,th,direct,static_cast<std::size_t>(span)});
        }
        const unsigned tw=levels[0].width,th=levels[0].height;
        surf.texture.emplace(Texture{m,tw,th,tf,bits,func&7,static_cast<bool>(wrap&1),static_cast<bool>(wrap&0x100),static_cast<bool>(func&0x100),static_cast<bool>(func&0x10000),swizzled,unpack(r.data(0xca),3),std::move(levels),minfilter,magfilter,lodmode,bias,slope,std::pmr::vector<Color>(resource)});
        surf.texture->fast_raster=fast_raster_;
        // Validate indexed texels at every reachable level before any output writes.
        if(tf>=4&&tf<=7){
            auto&t=*surf.texture;const auto config=r.data(0xc5);
            // Always validate the configuration and loaded length in
            // prepare_palette; only reuse if the exact loaded bytes match.
            const bool cached=texture_cache_enabled_&&palette_cache_&&r.palette_loaded<=r.palette.size()&&r.palette_loaded==palette_cache_loaded_&&config==palette_cache_config_&&std::equal(r.palette.begin(),r.palette.begin()+r.palette_loaded,palette_cache_bytes_.begin());
            t.prepare_palette(r,cached?palette_cache_:nullptr);
            if(texture_cache_enabled_){if(cached)++texture_cache_stats_.palette_hits;else{
                auto decoded=std::make_shared<const std::vector<Color>>(t.decoded_palette.begin(),t.decoded_palette.end());
                std::copy_n(r.palette.begin(),r.palette_loaded,palette_cache_bytes_.begin());palette_cache_loaded_=r.palette_loaded;palette_cache_config_=config;palette_cache_=decoded;t.palette_owner=std::move(decoded);t.decoded_palette.clear();t.bind_palette();++texture_cache_stats_.palette_misses;
            }}
            for(unsigned i=0;i<t.levels.size();++i){if(t.ram_index_domain_covered(i))continue;const auto &l=t.levels[i];for(unsigned y=0;y<l.height;++y)for(unsigned x=0;x<l.width;++x)(void)t.texel(i,x,y);}
        }

    }
    // Require fully validated, unobserved color AND depth spans. Never
    // reorder an observed read, a stencil operation, or an unvalidated draw.
    surf.early_depth=early_depth_&&surf.direct_color&&surf.direct_depth&&surf.ztest&&surf.zfunc!=1&&!surf.stencil&&surf.texture.has_value();
    const unsigned uvbytes=uvtype==3?4:uvtype, colorbytes=ctype==7?4:ctype?2:0,posbytes=position==3?4:position,normalbytes=normal==3?4:normal,weightbytes=weight==3?4:weight,alignment=std::max({uvbytes,colorbytes,posbytes,normalbytes,weightbytes});
    const auto align=[](unsigned n,unsigned a){return a?(n+a-1)&~(a-1):n;};
    const unsigned uvoff=align(nweights*weightbytes,uvbytes),coloroff=align(uvoff+2*uvbytes,colorbytes),normaloff=align(coloroff+colorbytes,normalbytes),posoff=align(normaloff+3*normalbytes,posbytes),onesize=align(posoff+3*posbytes,alignment),stride=onesize*morphs;
    std::array<double,8> morph_weights{};morph_weights[0]=1;
    if(morphs>1)for(unsigned j=0;j<morphs;++j){morph_weights[j]=float24(r,0x2c+j);if(!std::isfinite(morph_weights[j])||std::abs(morph_weights[j])>65536)unsupported("invalid morph weight");}
    unsigned idxbytes=index==1?1:2;if(immediate.empty()&&index&&(!m.contains(r.index,std::size_t(count)*idxbytes)||r.index%idxbytes))unsupported("index range");
    if(immediate.empty()&&r.vertex%alignment)unsupported("vertex alignment");
    // The whole contiguous RAM span proves every sequential vertex range.
    // On failure use the original per-vertex validation in its original order.
    const auto vertex_span=std::uint64_t(count)*stride;
    const bool contiguous_ram=fast_geometry_&&immediate.empty()&&!index&&ram_source(r.vertex)&&
        vertex_span<=std::numeric_limits<std::size_t>::max()&&std::uint64_t(r.vertex)+vertex_span<=0x100000000ull&&
        m.contains(r.vertex,static_cast<std::size_t>(vertex_span));
    std::pmr::vector<Vertex> vertices(resource);vertices.reserve(count);auto carry=normal_carry_;
    if(!immediate.empty()){
        for(auto v:immediate){if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.z)||!std::isfinite(v.u)||!std::isfinite(v.v)||std::abs(v.x)>65536||std::abs(v.y)>65536||std::abs(v.u)>1048576||std::abs(v.v)>1048576)unsupported("immediate vertex outside reference range");vertices.push_back({v.x,v.y,v.z,unpack(v.color,3),v.u,v.v});}
    }else for(unsigned i=0;i<count;++i){
        const bool fast_index=fast_geometry_&&ram_source(r.index);
        auto index8=[&](unsigned a){return fast_index?m.aot_load8(a):m.load8(a);};
        auto index16=[&](unsigned a){return fast_index?m.aot_load16(a):m.load16(a);};
        unsigned n=!index?i:index==1?index8(r.index+i):index16(r.index+2*i);
        auto ptr=std::uint64_t(r.vertex)+std::uint64_t(n)*stride;
        if(!contiguous_ram&&(ptr>0xffffffffull||!m.contains(static_cast<std::uint32_t>(ptr),stride)))unsupported("vertex range");
        auto p=static_cast<std::uint32_t>(ptr);Vertex out{};out.invw=1;
        const bool fast_ram=contiguous_ram||(fast_geometry_&&ram_source(p));
        auto load8=[&](unsigned a){return fast_ram?m.aot_load8(a):m.load8(a);};
        auto load16=[&](unsigned a){return fast_ram?m.aot_load16(a):m.load16(a);};
        auto load32=[&](unsigned a){return fast_ram?m.aot_load32(a):m.load32(a);};
        std::array<double,4> colors{};
        for(unsigned j=0;j<morphs;++j){auto q=p+j*onesize;auto mw=morph_weights[j];
            if(mw==0)continue;
            auto col=ctype?unpack(colorbytes==4?load32(q+coloroff):load16(q+coloroff),ctype-4):unpack(r.data(0x55)|((r.data(0x58)&255)<<24),3);
            auto coord=[&](unsigned k)->double{auto a=q+posoff+k*posbytes;if(position==1)return double(std::bit_cast<std::int8_t>(load8(a)))/128.;if(position==2)return double(std::bit_cast<std::int16_t>(load16(a)))/(through?1.:32768.);return std::bit_cast<float>(load32(a));};
            auto uv=[&](unsigned k)->double{auto a=q+uvoff+k*uvbytes;switch(uvtype){case 1:return double(load8(a))/(through?1.:128.);case 2:return double(load16(a))/(through?1.:32768.);case 3:return std::bit_cast<float>(load32(a));default:return 0;}};
            out.x+=mw*coord(0);out.y+=mw*coord(1);out.z+=mw*(through&&position==2?double(load16(q+posoff+4)):coord(2));out.u+=mw*uv(0);out.v+=mw*uv(1);
            if(fast_geometry_&&morphs==1)out.color=col;else for(unsigned k=0;k<4;++k)colors[k]+=mw*col[k];
            for(unsigned k=0;k<3&&normal;++k){auto a=q+normaloff+k*normalbytes;out.normal[k]+=mw*(normal==1?double(std::bit_cast<std::int8_t>(load8(a)))/128.:normal==2?double(std::bit_cast<std::int16_t>(load16(a)))/32768.:double(std::bit_cast<float>(load32(a))));}
        }
        // Non-vertex material color is not a morphed vertex attribute.
        if(!ctype)out.color=unpack(r.data(0x55)|((r.data(0x58)&255)<<24),3);else if(!fast_geometry_||morphs!=1)for(unsigned k=0;k<4;++k)out.color[k]=static_cast<unsigned>(std::clamp(std::round(colors[k]),0.,255.));
        auto x=out.x,y=out.y,z=out.z;
        if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z)||std::abs(x)>65536||std::abs(y)>65536)unsupported("position out of reference range");
        if(!std::isfinite(out.u)||!std::isfinite(out.v)||std::abs(out.u)>1048576||std::abs(out.v)>1048576)unsupported("texture coordinate out of reference range");
        for(auto v:out.normal)if(!std::isfinite(v))unsupported("nonfinite vertex normal");
        if(weight){
        Vec4 pos{};Vec3 norm{};
        for(unsigned j=0;j<nweights;++j){const auto q=p+j*weightbytes;const double w=weight==1?load8(q)/128.:weight==2?load16(q)/32768.:double(std::bit_cast<float>(load32(q)));
            if(!std::isfinite(w)||std::abs(w)>65536)unsupported("invalid vertex weight");if(w==0)continue;
            const auto &bone=r.bones[j];if(!std::all_of(bone.values.begin(),bone.values.end(),[](float v){return std::isfinite(v);}))unsupported("nonfinite bone matrix");
            const auto transformed=affine(bone,{x,y,z,1});for(unsigned k=0;k<3;++k){pos[k]+=w*transformed[k];for(unsigned col=0;col<3;++col)norm[k]+=w*bone.values[col*3+k]*out.normal[col];}
        }
        for(double v:pos)if(!std::isfinite(v)||std::abs(v)>1e30)unsupported("weighted position out of reference range");
        for(double v:norm)if(!std::isfinite(v)||std::abs(v)>1e30)unsupported("weighted normal out of reference range");
        out.x=pos[0];out.y=pos[1];out.z=pos[2];out.normal=norm;
    }if(normal)carry=out.normal;else out.normal=carry;vertices.push_back(out);}
    // Bound actual pixel-loop iterations before any framebuffer/depth writes.
    // Clipped triangle fans and sprites use the same boxes as rasterization.
    constexpr std::uint64_t pixel_budget=100000000ull;
    std::uint64_t work=0;
    auto charge=[&](std::uint64_t n){if(n>pixel_budget-work)unsupported("reference raster workload limit");work+=n;};
    bool smooth=(r.data(0x50)&1)!=0;
    std::pmr::vector<Vertex> points(resource);std::pmr::vector<std::array<Vertex,3>> triangles(resource);std::pmr::vector<std::array<Vertex,2>> sprites(resource),lines(resource);
    const bool projective_rectangles=!through&&prim==6&&surf.texture&&(r.data(0xc0)&3)==1;
    auto enqueue_sprite=[&](const Vertex&a,const Vertex&b){auto n=sprite_box(surf,a,b).work();if(n){
        if(projective_rectangles){
            // The positive endpoint Q checks run in Transform::screen. Mixed
            // S/T/Q corners must also be bounded before any framebuffer writes.
            // Different clip W or fog still needs independent hardware evidence.
            if(a.invw!=b.invw||a.fog!=b.fog)unsupported("projective rectangle varying clip W or fog");
            if(std::max(std::abs(a.v),std::abs(b.v))/std::min(a.texq,b.texq)>1048576)unsupported("projective rectangle mixed texture coordinate outside reference range");
        }
        charge(n);sprites.push_back({a,b});
    }};
    auto enqueue_tri=[&](const Vertex&a,const Vertex&b,const Vertex&c){if(accept_triangle(a,b,c)){auto n=triangle_box(surf,a,b,c).work();if(n){charge(n);triangles.push_back({a,b,c});}}};
    auto enqueue_line=[&](const Vertex&a,const Vertex&b){auto span=line_span(surf,a,b);if(span.major0!=span.major1&&span.first<span.last){charge(3ull*static_cast<unsigned>(span.last-span.first));lines.push_back({a,b});}};
    auto assemble_lines=[&](auto emit){const unsigned step=prim==1?2:1;for(unsigned i=1;i<count;i+=step)emit(i-1,i);};
    auto enqueue_point=[&](const Vertex&v){auto x=static_cast<int>(std::floor(v.x)),y=static_cast<int>(std::floor(v.y));if(x>=l&&x<rr&&y>=t&&y<bb){charge(1);points.push_back(v);}};
    auto assemble=[&](auto emit){if(prim==3){for(unsigned i=0;i<count;i+=3)emit(i,i+1,i+2);}else{for(unsigned i=2;i<count;++i){auto a=prim==5?0:i-2,b=i-1;if(prim==4&&(i&1))std::swap(a,b);emit(a,b,i);}}};
    if(!through){
        Transform transform(r,surf.texture,surf.fog.has_value());if(lit){Lighting lighting(r,ctype!=0);for(auto &v:vertices)lighting.shade(v);}std::pmr::vector<ClipVertex> clipverts(resource);clipverts.reserve(vertices.size());for(auto &v:vertices)clipverts.push_back(transform.apply(v));
        // A triangle wholly inside every active plane passes through the scalar
        // polygon clipper unchanged, including vertices exactly on a plane.
        // Cache only classification, never guest memory reads or screen values.
        // Store first failed plane, not an arbitrary common mask. Only an
        // identical first failure proves earlier clipping did not interpolate.
        // All mixed cases still use the original clipping arithmetic.
        std::pmr::vector<std::uint8_t> inside(resource);
        if(fast_inside_triangles_&&(prim==3||prim==4||prim==5)){
            inside.reserve(clipverts.size());
            for(const auto &v:clipverts)inside.push_back(fast_geometry_?transform.first_outside(v):unsigned(!transform.inside(v)));
        }
        // Cache only successfully projected original inside vertices, lazily and
        // in the same first-use order as before. Flat shading is applied to
        // a copy per primitive, never stored in the shared projection.
        // No clipped/generated vertex, memory read or draw state is cached.
        std::pmr::vector<Vertex> projected(resource);
        std::pmr::vector<std::uint8_t> projected_valid(resource);
        if(!inside.empty()&&cache_inside_projection_&&prim!=3){projected.resize(count);projected_valid.resize(count);}
        auto emit=[&](unsigned a,unsigned b,unsigned c){
            auto project=[&](const ClipVertex& v){auto out=transform.screen(v);if(!smooth){out.color=vertices[c].color;out.secondary=vertices[c].secondary;}return out;};
            if(!inside.empty()&&fast_geometry_&&inside[a]!=0&&inside[a]==inside[b]&&inside[a]==inside[c]){
                ++draw_work_stats_.first_plane_rejections;return;
            }
            if(!inside.empty()&&!inside[a]&&!inside[b]&&!inside[c]){
                auto project_original=[&](unsigned i){
                    if(projected.empty()){
                        auto out=transform.screen(clipverts[i],fast_geometry_);
                        if(!smooth){out.color=vertices[c].color;out.secondary=vertices[c].secondary;}return out;
                    }
                    if(!projected_valid[i]){projected[i]=transform.screen(clipverts[i],fast_geometry_);projected_valid[i]=1;}
                    auto out=projected[i];if(!smooth){out.color=vertices[c].color;out.secondary=vertices[c].secondary;}return out;
                };
                auto va=project_original(a);auto vb=project_original(b);auto vc=project_original(c);
                enqueue_tri(va,vb,vc);return;
            }
            if(fast_geometry_&&transform.clip_bounded({clipverts[a],clipverts[b],clipverts[c]},[&](auto poly){
                if(poly.size()<3)return;
                // Project all vertices before enqueueing, preserving fault order.
                std::array<Vertex,16> screen;
                for(std::size_t i=0;i<poly.size();++i)screen[i]=project(poly[i]);
                for(std::size_t i=2;i<poly.size();++i)enqueue_tri(screen[0],screen[i-1],screen[i]);
            }))return;
            auto poly=transform.clip({clipverts[a],clipverts[b],clipverts[c]});if(poly.size()<3)return;
            std::vector<Vertex> screen;for(const auto&v:poly)screen.push_back(project(v));
            for(std::size_t i=2;i<screen.size();++i)enqueue_tri(screen[0],screen[i-1],screen[i]);
        };
        if(prim==0){for(auto &v:clipverts)if(transform.inside(v))enqueue_point(transform.screen(v));}
        else if(prim==1||prim==2){assemble_lines([&](unsigned a,unsigned b){auto segment=transform.clip_line(clipverts[a],clipverts[b]);if(!segment)return;auto va=transform.screen((*segment)[0]),vb=transform.screen((*segment)[1]);if(!smooth){vb.color=vertices[b].color;vb.secondary=vertices[b].secondary;}enqueue_line(va,vb);});}
        else if(prim==6){
            // Rectangles are projected endpoint pairs, not clipped triangles.
            // Discard pairs behind the camera or wholly outside a common plane;
            // scissor the resulting screen-space rectangle without shifting UVs.
            for(unsigned i=0;i<count;i+=2){const auto &a=clipverts[i],&b=clipverts[i+1];
                if(a.p[3]<clip_epsilon||b.p[3]<clip_epsilon)continue;
                bool outside=false;for(unsigned plane=1;plane<(transform.depthclip?7u:5u);++plane)if(transform.distance(a,plane)<0&&transform.distance(b,plane)<0){outside=true;break;}
                if(!outside)enqueue_sprite(transform.screen(a),transform.screen(b));
            }
        }else assemble(emit);
    }else if(prim==0){for(auto &v:vertices)enqueue_point(v);}
    else if(prim==1||prim==2)assemble_lines([&](unsigned a,unsigned b){enqueue_line(vertices[a],vertices[b]);});
    else if(prim==6){for(unsigned i=0;i<count;i+=2)enqueue_sprite(vertices[i],vertices[i+1]);}
    else assemble([&](unsigned a,unsigned b,unsigned c){enqueue_tri(vertices[a],vertices[b],vertices[c]);});
    if(gl_){
        const unsigned bin=work==0?0:work<=16?1:work<=64?2:work<=256?3:work<=1024?4:work<=4096?5:work<16384?6:7;
        ++draw_work_stats_.calls[prim][bin];draw_work_stats_.candidate_pixels[prim][bin]+=work;
        if(work){const unsigned state=unsigned(bool(surf.texture))|(unsigned(bool(surf.blend))<<1)|(unsigned(bool(surf.stencil))<<2)|(unsigned(surf.ztest)<<3)|(unsigned(through)<<4);++draw_work_stats_.nonempty_state[state];}
    }
    // Explicit, opt-in diagnostic. Report large scalar/GPU submissions before
    // raster work starts, so a stalled draw can still be identified. No guest
    // state, timing, or work budget is altered by this trace.
    static const bool trace_large_draws=std::getenv("NATIVEMAKER_TRACE_LARGE_DRAWS")!=nullptr;
    struct DrawTrace {bool enabled;std::chrono::steady_clock::time_point start;~DrawTrace(){if(enabled)std::cerr<<"ge_large_draw_end host_us="<<std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count()<<'\n';}} trace{trace_large_draws&&work>=1000000,{}};
    if(trace.enabled){trace.start=std::chrono::steady_clock::now();std::cerr<<"ge_large_draw prim="<<prim<<" vertices="<<count<<" triangles="<<triangles.size()<<" sprites="<<sprites.size()<<" candidates="<<work<<" scissor="<<l<<','<<t<<','<<rr<<','<<bb<<" texture="<<(surf.texture?int(surf.texture->format):-1)<<" texsize="<<(surf.texture?surf.texture->width:0)<<'x'<<(surf.texture?surf.texture->height:0)<<" feedback="<<texture_feedback<<" depth="<<ztest<<" smooth="<<smooth<<" direct="<<bool(surf.direct_color)<<','<<bool(surf.direct_depth)<<" zfunc="<<zfunc<<" zwrite="<<zwrite<<" blend="<<bool(surf.blend)<<" stencil="<<bool(surf.stencil)<<" alpha="<<surf.alpha_test<<" color_test="<<surf.color_test<<" fog="<<bool(surf.fog)<<" dither="<<surf.dither_enabled<<" logic="<<bool(surf.logic)<<'\n';}
    // EDRAM texture/target feedback is modeled as a per-draw immutable
    // source snapshot (experimental; precise PSP texture cache ordering is
    // not verified). Never batch or GPU-reside this path. The prior source
    // hazard flush has committed preceding draws before any texture fetch.
    if(texture_feedback){
        batch_candidate=false;
        flush_batch(GeFlushReason::SourceHazard);
        auto &tex=*surf.texture;std::size_t count=0;
        for(const auto &lv:tex.levels)count+=std::size_t(lv.width)*lv.height;
        auto snapshot=std::make_shared<std::vector<std::uint32_t>>();snapshot->reserve(count);
        for(unsigned level=0;level<tex.levels.size();++level){const auto &lv=tex.levels[level];for(unsigned y=0;y<lv.height;++y)for(unsigned x=0;x<lv.width;++x)snapshot->push_back(pack(tex.texel(level,x,y),3));}
        tex.decoded_owner=std::move(snapshot);std::size_t offset=0;
        for(auto &lv:tex.levels){lv.decoded=tex.decoded_owner->data()+offset;offset+=std::size_t(lv.width)*lv.height;lv.direct=nullptr;}
    }
    // Bounded decoded texture cache. Raw bytes and the complete palette
    // interpretation are compared on every use, including RAM, EDRAM mirrors,
    // swizzled/compressed data, and every mip level. A pointer or address alone
    // never proves freshness. All validation above still happens before writes.
    // No cache reads/writes with an observer or write watch; never cache feedback.
    if(texture_cache_enabled_&&surf.texture&&!texture_feedback){
        auto&t=*surf.texture;DirectLease cache_eligibility;
        // A temporary unobserved span proves the same cache eligibility as
        // before; never retain it or its pointer in metadata-only groups.
        bool cache_safe=surf.direct_color!=nullptr;
        if(gl_canonical_enabled_&&direct_edram_&&work>=128)cache_safe=borrow_direct(m,base,std::size_t((bb-1)*pitch+rr)*bytes,cache_eligibility)!=nullptr;
        bool valid=cache_safe&&work>=128;
        std::size_t raw_bytes=0,texels=0;
        std::array<std::span<const std::uint8_t>,8> spans{};
        std::array<DirectLease,8> cache_leases{};
        for(std::size_t i=0;valid&&i<t.levels.size();++i){const auto&lv=t.levels[i];raw_bytes+=lv.span;texels+=std::size_t(lv.width)*lv.height;if(raw_bytes>131072||texels>65536){valid=false;break;}const auto*ptr=ram_source(lv.base)?m.raw_pointer(lv.base,lv.span):lv.direct?lv.direct:borrow_direct(m,lv.base,lv.span,cache_leases[i]);if(!ptr){valid=false;break;}spans[i]={ptr,lv.span};}
        const bool indexed=t.format>=4&&t.format<=7;
        if(indexed)raw_bytes+=r.palette_loaded;
        if(valid&&raw_bytes<=131072){
            // Bounded metadata: at most eight validated mip levels. Avoid
            // allocating a temporary vector for every cache lookup.
            std::array<std::uint32_t,46> key{t.format,unsigned(t.swizzled),unsigned(t.levels.size()),indexed?r.data(0xc5):0u,indexed?unsigned(r.palette_loaded):0u,unsigned(t.palette_banked)};
            std::size_t key_size=6;for(auto&lv:t.levels){for(auto word:{lv.base,lv.row_bytes,lv.width,lv.height,unsigned(lv.span)})key[key_size++]=word;}
            auto matches=[&](const CachedTexture&e){if(e.key.size()!=key_size||!std::equal(e.key.begin(),e.key.end(),key.begin())||e.bytes.size()!=raw_bytes||(!e.pixels||e.pixels->size()!=texels))return false;std::size_t offset=0;for(std::size_t i=0;i<t.levels.size();++i){auto sp=spans[i];if(std::memcmp(e.bytes.data()+offset,sp.data(),sp.size()))return false;offset+=sp.size();}return !indexed||!std::memcmp(e.bytes.data()+offset,r.palette.data(),r.palette_loaded);};
            CachedTexture*chosen=nullptr;for(auto&e:texture_cache_)if(matches(e)){chosen=&e;++texture_cache_stats_.hits;break;}
            // On a miss avoid decoding a large source for a tiny draw. A hit
            // still needs the exact source byte comparison above.
            if(!chosen&&work>=texels/2){
                chosen=&*std::min_element(texture_cache_.begin(),texture_cache_.end(),[](const auto&a,const auto&b){return a.stamp<b.stamp;});
                // Build transactionally: an allocation or invalid source must
                // not publish a partially filled cache entry.
                CachedTexture fresh;fresh.key.assign(key.begin(),key.begin()+key_size);fresh.bytes.reserve(raw_bytes);auto pixels=std::make_shared<std::vector<std::uint32_t>>();pixels->reserve(texels);
                for(std::size_t i=0;i<t.levels.size();++i){auto sp=spans[i];fresh.bytes.insert(fresh.bytes.end(),sp.begin(),sp.end());const auto&lv=t.levels[i];for(unsigned y=0;y<lv.height;++y)for(unsigned x=0;x<lv.width;++x)pixels->push_back(pack(t.texel(unsigned(i),x,y),3));}
                if(indexed)fresh.bytes.insert(fresh.bytes.end(),r.palette.begin(),r.palette.begin()+r.palette_loaded);
                fresh.pixels=std::move(pixels);*chosen=std::move(fresh);++texture_cache_stats_.misses;texture_cache_stats_.decoded_texels+=texels;
            }
            if(chosen){chosen->stamp=++texture_cache_stamp_;t.decoded_owner=chosen->pixels;std::size_t offset=0;for(auto&lv:t.levels){lv.decoded=t.decoded_owner->data()+offset;offset+=std::size_t(lv.width)*lv.height;}}
            else ++texture_cache_stats_.bypasses;
        }else ++texture_cache_stats_.bypasses;
    }
    bool metadata_safe=false;
    if(!texture_feedback&&gl_canonical_enabled_&&direct_edram_&&(batch_candidate||(!triangles.empty()&&work))){
        DirectLease c,z;
        metadata_safe=borrow_direct(m,base,std::size_t((bb-1)*pitch+rr)*bytes,c)!=nullptr;
        if(metadata_safe&&(ztest||zwrite))metadata_safe=borrow_direct(m,zbase,std::size_t((bb-1)*zpitch+rr)*2,z)!=nullptr;
    }
    // Queue only bounded, nonempty triangles with safe live target spans.
    // Empty/clipped commands have no effects, but maintain stream advancement.
    if(batch_candidate&&points.empty()&&lines.empty()&&sprites.empty()&&(metadata_safe||(surf.direct_color&&(!(surf.ztest||surf.zwrite)||surf.direct_depth)))&&!triangles.empty()&&triangles.size()<=128&&work){
        if(batch_&&(!same_surface(batch_->surface,surf)||batch_->smooth!=smooth||batch_->triangles.size()+triangles.size()>128))split_group();
        if(!batch_){
            // Keep the prior event's attachment/observer exclusion contract,
            // without retaining a usable target pointer in Surface. Acquire
            // after split_group(), which may have flushed the preceding queue.
            if(gl_canonical_enabled_&&metadata_safe){
                if(!borrow_direct(m,base,std::size_t((bb-1)*pitch+rr)*bytes,color_lease)||
                   ((ztest||zwrite)&&!borrow_direct(m,zbase,std::size_t((bb-1)*zpitch+rr)*2,depth_lease)))
                    throw std::logic_error("canonical GE target guard changed");
            }
            batch_=std::make_unique<BatchState>(surf,triangles,smooth,std::move(color_lease),std::move(depth_lease));if(surf.texture&&surf.texture->decoded_owner)++texture_cache_stats_.batch_retained;}
        else {
            // A later, larger draw may have decoded the same immutable RAM
            // texture after the first small draw bypassed the cache. The
            // exact compatible state and serialized RAM-source contract are
            // already established above. Adopt its owned pixels for all.
            if(surf.texture&&surf.texture->decoded_owner&&!batch_->surface.texture->decoded_owner){auto&t=*batch_->surface.texture;t.decoded_owner=surf.texture->decoded_owner;std::size_t offset=0;for(auto&lv:t.levels){lv.decoded=t.decoded_owner->data()+offset;offset+=std::size_t(lv.width)*lv.height;}++texture_cache_stats_.batch_adopted;}
            batch_->triangles.insert(batch_->triangles.end(),triangles.begin(),triangles.end());++batch_->logical;
        }
        ++batch_stats_.queued;
    }else if(batch_candidate&&(metadata_safe||(surf.direct_color&&(!(surf.ztest||surf.zwrite)||surf.direct_depth)))&&points.empty()&&lines.empty()&&sprites.empty()&&triangles.empty()&&!work){
        // The complete draw was validated, all input is RAM, and there are
        // no fragments. No target access or observer event is possible.
        // Keep the existing event boundary and stream/normal advancement;
        // do not split earlier compatible groups merely for an empty strip.
        if(batch_||!groups_.empty())++batch_stats_.empty_barriers_avoided;
        unsigned reasons=0;gl_triangles(*gl_,surf,triangles,smooth,gl_minimum_work_,reasons);gl_->fallback(reasons);
    }else{
        // Any scalar draw (even if its inputs are RAM) observes preceding
        // target writes. No deferred state crosses an unsupported path.
        flush_batch(GeFlushReason::ScalarDraw);
        // Unqueued triangles (including guest EDRAM sources) are prepared
        // only after the previous batch is committed. The session is closed
        // before a CPU fallback or before this immediate call returns.
        if(gl_canonical_enabled_&&metadata_safe&&points.empty()&&lines.empty()&&sprites.empty()&&!triangles.empty()){
            CanonicalPrepared q;bool accepted=false;
            try{
                if(prepare_canonical(surf,triangles,smooth,gl_minimum_work_,q)){
                    const auto footprint=q.footprint();bool profitable=true;
                    if(footprint){
                        // A cold, synchronous owner has no opportunity to reuse
                        // dirty pages. Estimate compact target bytes (excluding
                        // shared texture/vertex inputs); hardware can be cheaper.
                        const auto n=std::uint64_t(q.state[2])*q.state[3];
                        std::uint64_t compact=n*(12u+4u*unsigned(surf.zwrite));
                        if(gl_->hardware_enabled()&&!surf.blend&&!surf.stencil&&!surf.logic&&n<=work*2&&gl_texels(surf)<=work*2)compact=std::min(compact,n*(8u+2u*unsigned(surf.ztest||surf.zwrite)+2u*unsigned(surf.zwrite)));
                        if(gl_canonical_adaptive_){PixelBox box{int(q.state[0]),int(q.state[1]),int(q.state[0]+q.state[2]),int(q.state[1]+q.state[3])};std::vector<std::uint32_t> tiles;unsigned groups=0;if(plan_gl_tiles(surf,triangles,box,work,tiles,groups)&&groups)compact=std::min(compact,std::uint64_t(groups)*64*(12u+4u*unsigned(surf.zwrite)));}
                        ++canonical_stats_.cold_candidates;canonical_stats_.cold_physical_bytes+=footprint->transfer_bytes();canonical_stats_.cold_compact_bytes+=compact;
                        profitable=!gl_canonical_adaptive_||canonical_cold_profitable(*footprint,compact);
                    }
                    if(!profitable)++canonical_stats_.cost_declined;
                    else if(ensure_canonical(m)){const auto before=canonical_page_stats().uploads;accepted=canonical_session_->draw(q.address,q.stride,q.state,q.vertices,q.depth,q.texture);if(!accepted)++canonical_stats_.layout_declined;else if(footprint)record_canonical(*footprint,canonical_page_stats().uploads-before);}
                }else ++canonical_stats_.prepare_declined;
                if(accepted){++canonical_stats_.accepted;++canonical_stats_.logical_draws;}
            }catch(...){close_canonical(CanonicalBarrier::Fault);throw;}
            close_canonical(CanonicalBarrier::Immediate);
            if(accepted){normal_carry_=carry;if(immediate.empty()){if(index)r.index=(r.index+count*idxbytes)&0xfffffff;else r.vertex=(r.vertex+count*stride)&0xfffffff;}return;}
            ++canonical_stats_.declined;
        }
        if(gl_canonical_enabled_&&direct_edram_){
            bind_cpu_target(surf,color_lease,depth_lease,early_depth_);
            if(direct_texture_&&surf.texture&&surf.texture->format<8){auto&t=*surf.texture;for(unsigned i=0;i<t.levels.size();++i){auto&lv=t.levels[i];if(!lv.decoded)lv.direct=borrow_direct(m,lv.base,lv.span,texture_leases[i]);}}
        }
    for(auto &v:points)surf.put(static_cast<int>(std::floor(v.x)),static_cast<int>(std::floor(v.y)),v.z,v.color,v.u/v.texq,v.v/v.texq,v.secondary,0,v.invw*v.texq,v.fog);
    for(auto &segment:lines)line(surf,segment[0],segment[1],smooth);
    unsigned gl_reasons=(!points.empty()||!lines.empty())?1u:0u;
    const bool solid=!sprites.empty()&&!surf.texture&&!surf.alpha_test&&!surf.color_test&&!surf.blend&&!surf.stencil&&!surf.fog&&!surf.dither_enabled&&!surf.logic&&!surf.ztest&&surf.direct_color&&(!surf.zwrite||surf.direct_depth);
    const bool gpu_draw=gl_&&!texture_feedback&&!gl_reasons&&(sprites.empty()?gl_triangles(*gl_,surf,triangles,smooth,gl_minimum_work_,gl_reasons):!solid&&gl_sprites(*gl_,surf,sprites,projective_rectangles,gl_minimum_work_,gl_reasons));
    if(!gpu_draw){if(gl_)gl_->fallback(gl_reasons);for(auto &tri:triangles)triangle(surf,tri[0],tri[1],tri[2],smooth);
        for(auto &pair:sprites){if(solid&&solid_sprite(surf,pair[1],sprite_box(surf,pair[0],pair[1])))continue;if(projective_rectangles)projective_sprite(surf,pair[0],pair[1]);else sprite(surf,pair[0],pair[1]);}}

    }
    normal_carry_=carry;
    if(immediate.empty()){if(index)r.index=(r.index+count*idxbytes)&0xfffffff;else r.vertex=(r.vertex+count*stride)&0xfffffff;}
}
std::shared_ptr<SoftwareGe> install_software_ge(const std::shared_ptr<Ge>&g,bool early_depth,bool gl_compute,bool texture_cache,bool gl_batch,bool gl_resident,bool gl_multistate,bool gl_hardware,bool gl_canonical,bool gl_canonical_adaptive,bool gl_canonical_ram_clut){if(!g)throw std::invalid_argument("software GE needs service");auto s=std::make_shared<SoftwareGe>(true,true,true,true,true,early_depth);if(gl_canonical_ram_clut&&!gl_canonical)throw std::invalid_argument("RAM CLUT overlap requires canonical mode");if(gl_canonical_adaptive&&!gl_canonical)throw std::invalid_argument("adaptive canonical requires canonical mode");if(gl_canonical&&!gl_compute)throw std::invalid_argument("GL canonical requires GL compute");if(gl_hardware&&!gl_compute)throw std::invalid_argument("GL hardware requires GL compute fallback");if(gl_batch&&!gl_compute)throw std::invalid_argument("GL batch requires GL compute");if(gl_multistate&&!gl_resident)throw std::invalid_argument("GL multi-state requires residency");if(gl_resident&&!gl_batch)throw std::invalid_argument("GL residency requires GL batching");if(gl_compute)s->enable_gl_compute(16384,gl_batch,gl_resident,gl_multistate,gl_hardware,gl_canonical,gl_canonical_adaptive,gl_canonical_ram_clut);if(texture_cache)s->enable_texture_cache();g->set_backend(s);return s;}
}
