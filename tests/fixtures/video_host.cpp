#include "psp_nativemaker/video.hpp"
#include "psp_nativemaker/display.hpp"
#include "psprecomp/sha256.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace psp_nativemaker;using namespace psprecomp;
namespace {void check(bool b,const char*s){if(!b)throw std::runtime_error(s);}}
int main(int argc,char**argv){try{
 Runtime r;constexpr std::uint32_t dst=0x04000000;
 if(argc==3){
#ifdef PSP_NATIVEMAKER_POSIX_IO
 std::ifstream in(argv[1],std::ios::binary);std::vector<std::uint8_t>b((std::istreambuf_iterator<char>(in)),{});auto decoder=ffmpeg_avc_decoder(argv[2]);check(!decode_psmf_clip(b,decoder,1),"bounded actual decode rejects truncation");auto frames=decode_psmf_clip(b,decoder,200);check(frames&&frames->size()==180,"private clip frames");std::vector<std::uint8_t> all;for(auto&f:*frames){check(write_video_frame(r.memory(),f,dst,512,3),"actual frame guest VRAM");for(unsigned y=0;y<f.height;++y){std::vector<std::uint8_t> row(f.width*4);r.memory().copy_out(dst+y*512*4,row);check(std::equal(row.begin(),row.end(),f.rgba.begin()+y*f.width*4),"actual guest pixels");all.insert(all.end(),row.begin(),row.end());}}std::cout<<"Private PMF: "<<frames->size()<<" decoded frames transferred to guest VRAM; SHA-256 "<<sha256_bytes(all.data(),all.size())<<'\n';return 0;
#else
 return 2;
#endif
 }
 VideoFrame f{2,2,{255,0,0,255,0,255,0,255,0,0,255,255,255,255,255,0}};for(unsigned format=0;format<4;++format){auto pixel=format==3?4u:2u;std::vector<std::uint8_t> fill(32,0xaa);r.memory().copy_in(dst,fill);check(write_video_frame(r.memory(),f,dst,4,format),"valid write");check(r.memory().load8(dst+pixel*2)==0xaa,"padding untouched");if(format==0)check(r.memory().load16(dst)==31&&r.memory().load16(dst+2)==0x7e0&&r.memory().load16(dst+8)==0xf800,"565");if(format==1)check(r.memory().load16(dst)==0x801f&&r.memory().load16(dst+10)==0x7fff,"5551");if(format==2)check(r.memory().load16(dst)==0xf00f&&r.memory().load16(dst+10)==0x0fff,"4444");if(format==3)check(r.memory().load32(dst)==0xff0000ff&&r.memory().load32(dst+16)==0xffff0000,"8888");}check(!write_video_frame(r.memory(),f,dst,1,3)&&!write_video_frame(r.memory(),f,dst+1,4,3)&&!write_video_frame(r.memory(),f,0xffffffff,4,3),"bad destination");f.rgba.pop_back();check(!write_video_frame(r.memory(),f,dst,4,3),"bad frame");check(!decode_psmf_clip({}, {}, 1),"missing backend");std::vector<std::uint8_t> clip(4096,0);clip[0]='P';clip[1]='S';clip[2]='M';clip[3]='F';clip[4]='0';clip[5]='0';clip[6]='1';clip[7]='2';clip[10]=8;clip[14]=8;clip[0x81]=1;clip[0x82]=0xe0;clip[0x8e]=1;clip[0x8f]=1;std::vector<std::uint8_t> pes{0,0,1,0xe0,0,6,0x81,0,0,1,2,3,0,0,1,0xbe,7,0xee};std::copy(pes.begin(),pes.end(),clip.begin()+2048);std::fill(clip.begin()+2048+pes.size(),clip.end(),0xff);auto good=[](auto data,auto w,auto h,auto max)->std::optional<std::vector<VideoFrame>>{check(data.size()==3&&data[0]==1&&data[2]==3&&w==16&&h==16&&max==1,"backend arguments");return std::vector<VideoFrame>{{w,h,std::vector<std::uint8_t>(w*h*4,123)}};};check(decode_psmf_clip(clip,good,1).has_value(),"synthetic clip host decoder");auto wrong=[](auto,auto,auto,auto)->std::optional<std::vector<VideoFrame>>{return std::vector<VideoFrame>{{1,1,{1,2,3,4}}};};check(!decode_psmf_clip(clip,wrong,1),"mismatched backend dimensions");std::cout<<"Video framebuffer formats, pitch padding and invalid bounds passed\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
