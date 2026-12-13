#include "psp_nativemaker/video.hpp"
#include "psp_nativemaker/mpeg.hpp"
#include <algorithm>
namespace psp_nativemaker {
namespace {
constexpr std::uint64_t max_bytes=64*1024*1024;
bool valid(const VideoFrame&f){return f.width&&f.height&&f.width<=480&&f.height<=272&&f.rgba.size()==std::uint64_t(f.width)*f.height*4;}
}
std::optional<std::vector<VideoFrame>> decode_psmf_clip(std::span<const std::uint8_t>b,const VideoDecoder&decoder,std::uint32_t max_frames){
 if(!decoder||!max_frames||max_frames>600||b.size()>max_bytes)return {};
 auto h=parse_psmf_header(b);if(!h||std::uint64_t(h->offset)+h->size>b.size())return {};
 auto st=std::find_if(h->streams.begin(),h->streams.end(),[](const auto&s){return (s.id&0xf0)==0xe0;});if(st==h->streams.end()||!st->width||!st->height||st->width>480||st->height>272||std::uint64_t(st->width)*st->height*4*max_frames>max_bytes)return {};
 MpegDemux demux;std::vector<std::uint8_t> es;auto stream=b.subspan(h->offset,h->size);for(std::size_t i=0;i<stream.size();i+=2048){auto packets=demux.push(stream.subspan(i,2048));if(!packets)return {};for(auto&p:*packets)if(p.stream==st->id)es.insert(es.end(),p.data.begin(),p.data.end());}
 if(!demux.complete()||es.empty())return {};
 auto frames=decoder(es,st->width,st->height,max_frames);if(!frames||frames->empty()||frames->size()>max_frames)return {};for(auto&f:*frames)if(!valid(f)||f.width!=st->width||f.height!=st->height)return {};return frames;
}
bool write_video_frame(psprecomp::GuestMemory&m,const VideoFrame&f,std::uint32_t address,std::uint32_t stride,std::uint32_t format){
 if(!valid(f)||!address||format>3||stride<f.width||stride>2048||address%(format==3?4:2))return false;
 auto pixel=format==3?4u:2u;auto length=(std::uint64_t(f.height-1)*stride+f.width)*pixel;if(std::uint64_t(address)+length>0x100000000ull||!m.contains(address,static_cast<std::size_t>(length)))return false;
 // RGBA8888 already has the guest byte layout. Preserve each row's memory
 // copy/observer behavior and stride padding without a redundant staging copy.
 if(format==3){const auto bytes=std::size_t(f.width)*4;for(unsigned y=0;y<f.height;++y)m.copy_in(address+y*stride*4,std::span(f.rgba).subspan(y*bytes,bytes));return true;}
 std::vector<std::uint8_t> row(f.width*pixel);for(unsigned y=0;y<f.height;++y){for(unsigned x=0;x<f.width;++x){const auto*p=&f.rgba[(y*f.width+x)*4];auto*q=&row[x*pixel];{unsigned v=format==0?(p[0]>>3)|((p[1]>>2)<<5)|((p[2]>>3)<<11):format==1?(p[0]>>3)|((p[1]>>3)<<5)|((p[2]>>3)<<10)|((p[3]>>7)<<15):(p[0]>>4)|((p[1]>>4)<<4)|((p[2]>>4)<<8)|((p[3]>>4)<<12);q[0]=static_cast<std::uint8_t>(v);q[1]=static_cast<std::uint8_t>(v>>8);}}m.copy_in(address+y*stride*pixel,row);}return true;
}
}
