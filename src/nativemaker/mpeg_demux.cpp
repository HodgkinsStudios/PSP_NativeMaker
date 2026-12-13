#include "psp_nativemaker/mpeg_demux.hpp"
namespace psp_nativemaker {
namespace {
std::optional<std::uint64_t> timestamp(std::span<const std::uint8_t> b,unsigned prefix){
 if(b.size()<5||(b[0]>>4)!=prefix||!(b[0]&1)||!(b[2]&1)||!(b[4]&1))return {};
 return (std::uint64_t(b[0]&0xe)<<29)|(std::uint64_t(b[1])<<22)|(std::uint64_t(b[2]&0xfe)<<14)|(std::uint64_t(b[3])<<7)|(b[4]>>1);
}
}
std::optional<std::vector<PesPayload>> MpegDemux::push(std::span<const std::uint8_t> bytes){
 constexpr std::size_t input_limit=8*1024*1024,pending_limit=65541;
 auto fail=[&]()->std::optional<std::vector<PesPayload>>{fault_=true;pending_.clear();return {};};
 if(fault_||bytes.size()>input_limit||pending_.size()>pending_limit)return fail();
 pending_.insert(pending_.end(),bytes.begin(),bytes.end());std::vector<PesPayload> output;std::size_t pos=0;
 auto b=std::span<const std::uint8_t>(pending_);
 while(pos<b.size()){
  auto rest=b.subspan(pos);if(ended_){if(rest[0]!=0xff)return fail();++pos;continue;}
  if(rest.size()<4)break;
  if(rest[0]||rest[1]||rest[2]!=1)return fail();
  auto code=rest[3];
  if(code==0xb9){pos+=4;ended_=true;continue;}
  if(code==0xba){if(rest.size()<14)break;if((rest[4]&0xc4)!=0x44||!(rest[6]&4)||!(rest[8]&4)||!(rest[9]&1)||(rest[12]&3)!=3||(rest[13]&0xf8)!=0xf8)return fail();auto length=14u+(rest[13]&7);if(rest.size()<length)break;for(unsigned j=14;j<length;++j)if(rest[j]!=0xff)return fail();pos+=length;continue;}
  if(code<0xbb)return fail();
  if(rest.size()<6)break;
  const auto length=(unsigned(rest[4])<<8)|rest[5];if(!length)return fail();
  if(rest.size()<length+6)break;
  auto payload=rest.subspan(6,length);pos+=length+6;
  // Pack system header, program map, padding and private-2 contain no ordinary PES header.
  if(code==0xbb||code==0xbc||code==0xbe||code==0xbf||code==0xf0||code==0xf1||code==0xff||code==0xf2||code==0xf8)continue;
  if(payload.size()<3||(payload[0]&0xc0)!=0x80)return fail();
  unsigned flags=payload[1]>>6,hlen=payload[2];if(flags==1||hlen>payload.size()-3)return fail();
  PesPayload out;out.stream=code;auto opt=payload.subspan(3,hlen);
  if(flags>=2){out.pts=timestamp(opt,flags==3?3:2);if(!out.pts)return fail();}
  if(flags==3){if(opt.size()<10)return fail();out.dts=timestamp(opt.subspan(5),1);if(!out.dts)return fail();}
  auto data=payload.subspan(3+hlen);if(code==0xbd){if(data.empty())return fail();out.private_substream=data[0];}
  out.stream_offset=offset_+static_cast<std::uint64_t>(data.data()-b.data());
  out.data.assign(data.begin(),data.end());output.push_back(std::move(out));
 }
 offset_+=pos;pending_.erase(pending_.begin(),pending_.begin()+static_cast<std::ptrdiff_t>(pos));if(pending_.size()>pending_limit)return fail();return output;
}
}
