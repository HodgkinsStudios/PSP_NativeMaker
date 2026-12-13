#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
namespace nm_host_tools {
// Native byte-order 32-bit XImage conversion. All pixel masks are already
// converted to the X11 visual's lookup table. No guest memory changes.
using X11ColorLut=std::array<std::array<unsigned long,256>,3>;
inline std::uint32_t x11_color(const std::uint8_t *p,const X11ColorLut&lut){return static_cast<std::uint32_t>(lut[0][p[0]]|lut[1][p[1]]|lut[2][p[2]]);}
template<unsigned Scale> inline void x11_integer_scale(const std::uint8_t *source,char* dest,std::size_t stride,const X11ColorLut&lut){
    static_assert(Scale>=1&&Scale<=4);
    constexpr unsigned width=480*Scale;
    for(unsigned y=0;y<272;++y){auto* row=dest+std::size_t(y*Scale)*stride;
        for(unsigned x=0;x<480;++x){const auto color=x11_color(source+4*(y*480+x),lut);for(unsigned i=0;i<Scale;++i)std::memcpy(row+4*(x*Scale+i),&color,4);}
        for(unsigned i=1;i<Scale;++i)std::memcpy(row+i*stride,row,width*4);
    }
}
// Return false for non-integer scaling; caller retains general mapping.
inline bool x11_try_integer_scale(const std::uint8_t* source,char*dest,std::size_t stride,unsigned w,unsigned h,const X11ColorLut&lut){
    if(!w||w%480||h%272||w/480!=h/272||stride<std::size_t(w)*4)return false;
    switch(w/480){case 1:x11_integer_scale<1>(source,dest,stride,lut);return true;case 2:x11_integer_scale<2>(source,dest,stride,lut);return true;case 3:x11_integer_scale<3>(source,dest,stride,lut);return true;case 4:x11_integer_scale<4>(source,dest,stride,lut);return true;default:return false;}
}
}
