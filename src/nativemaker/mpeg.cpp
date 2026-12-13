#include "psp_nativemaker/mpeg.hpp"
#include <algorithm>
#include <bit>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t invalid=0x806101feu,bad_version=0x80610002u,no_mem=0x80610022u,not_init=0x80618009u,already=0x80618005u,bad_addr=0x80610103u,intr=0x80618008u;
constexpr std::uint32_t no_data=0x80618001u,decode_fatal=0x80628002u;
constexpr std::size_t clip_limit=64*1024*1024,unit_limit=600,audio_unit_limit=8192;
constexpr std::uint32_t audio_es_size=2112,audio_pcm_size=8192;
constexpr std::uint32_t packet=2048,overhead=104,memsize=0x10000,ring_size=48,max_packets=4096;
std::uint32_t be32(std::span<const std::uint8_t>b,unsigned p){return (std::uint32_t(b[p])<<24)|(std::uint32_t(b[p+1])<<16)|(std::uint32_t(b[p+2])<<8)|b[p+3];}
std::uint64_t be48(std::span<const std::uint8_t>b,unsigned p){return (std::uint64_t(b[p])<<40)|(std::uint64_t(b[p+1])<<32)|be32(b,p+2);}
bool ptr(psprecomp::Runtime&r,std::uint32_t a,std::size_t n){return a&&!(a&3)&&r.memory().contains(a,n);}
std::uint32_t key(std::uint32_t a){return psprecomp::GuestMemory::canonical(a);}
bool overlap(std::uint32_t a,std::uint32_t n,std::uint32_t b,std::uint32_t m){return std::uint64_t(key(a))<std::uint64_t(key(b))+m&&std::uint64_t(key(b))<std::uint64_t(key(a))+n;}
std::optional<std::uint32_t> arg(psprecomp::Runtime&r,psprecomp::AllegrexContext&c,unsigned n){return r.guest_arg(c,4+n);}
}
std::optional<PsmfHeader> parse_psmf_header(std::span<const std::uint8_t>b){
 if(b.size()<2048||be32(b,0)!=0x50534d46u||be32(b,4)<0x30303132u||be32(b,4)>0x30303135u)return {};
 PsmfHeader h;h.offset=be32(b,8);h.size=be32(b,12);h.first_pts=be48(b,0x54);h.last_pts=be48(b,0x5a);
 if(h.offset<2048||h.offset%2048||!h.size||h.size%2048||std::uint64_t(h.offset)+h.size>0xffffffffu||h.last_pts<h.first_pts)return {};
 auto count=(unsigned(b[0x80])<<8)|b[0x81];if(!count||count>(2048-0x82)/16)return {};
 for(unsigned i=0;i<count;++i){auto p=0x82+i*16;PsmfStream s{b[p],b[p+1]};if((s.id&0xf0)==0xe0){s.width=unsigned(b[p+12])*16;s.height=unsigned(b[p+13])*16;if(!s.width||!s.height)return {};}h.streams.push_back(s);}
 return h;
}
bool Mpeg::firmware_ready()const{return std::none_of(firmware_.begin(),firmware_.end(),[](auto x){return x==Lease::Loaded;});}
bool Mpeg::acquire_firmware(FirmwareRole r){auto&l=firmware_.at(static_cast<unsigned>(r));if((!decoder_&&!stream_decoder_)||initialized_||l!=Lease::Unclaimed)return false;l=Lease::Loaded;return true;}
bool Mpeg::start_firmware(FirmwareRole r){auto&l=firmware_.at(static_cast<unsigned>(r));if((!decoder_&&!stream_decoder_)||l!=Lease::Loaded)return false;l=Lease::Started;return true;}
bool Mpeg::stop_firmware(FirmwareRole r){auto&l=firmware_.at(static_cast<unsigned>(r));if(l!=Lease::Started||initialized_||!contexts_.empty()||!rings_.empty())return false;l=Lease::Loaded;return true;}
bool Mpeg::release_firmware(FirmwareRole r){auto&l=firmware_.at(static_cast<unsigned>(r));if(l!=Lease::Loaded||initialized_)return false;l=Lease::Unclaimed;return true;}
Mpeg::Ring*Mpeg::ring(std::uint32_t a){auto i=rings_.find(key(a));return i==rings_.end()?nullptr:&i->second;}
Mpeg::Context*Mpeg::context(std::uint32_t a){auto i=contexts_.find(key(a));return i!=contexts_.end()&&ptr(rt_,a,4)&&rt_.memory().load32(a)==i->second.handle?&i->second:nullptr;}
void Mpeg::sync(Ring&r){auto&m=rt_.memory();m.store32(r.address+4,r.read);m.store32(r.address+8,r.write);m.store32(r.address+12,static_cast<std::uint32_t>(r.queue.size()));m.store32(r.address+40,r.context);}
std::uint32_t Mpeg::construct(std::uint32_t a,std::uint32_t n,std::uint32_t data,std::uint32_t size,std::uint32_t cb,std::uint32_t common,std::uint32_t gp){
 if(!initialized_)return not_init;
 if(!n||n>max_packets||size<n*(packet+overhead))return invalid;
 if(!ptr(rt_,a,ring_size)||!ptr(rt_,data,n*(packet+overhead))||!rt_.has_function(cb))return bad_addr;
 if(ring(a)||overlap(a,ring_size,data,n*(packet+overhead))||protected_range(a,ring_size)||protected_range(data,n*(packet+overhead)))return invalid;
 for(auto&[_,r]:rings_)if(overlap(a,ring_size,r.address,ring_size)||overlap(data,n*(packet+overhead),r.data,r.capacity*(packet+overhead))||overlap(a,ring_size,r.data,r.capacity*(packet+overhead))||overlap(data,n*(packet+overhead),r.address,ring_size))return invalid;
 for(auto&[other,c]:contexts_)if(overlap(a,ring_size,other,4)||overlap(a,ring_size,c.handle-0x30,memsize)||overlap(data,n*(packet+overhead),other,4)||overlap(data,n*(packet+overhead),c.handle-0x30,memsize))return invalid;
 Ring r;r.address=a;r.data=data;r.capacity=n;r.callback=cb;r.common=common;r.gp=gp;auto&m=rt_.memory();m.store32(a,n);m.store32(a+16,packet);m.store32(a+20,data);m.store32(a+24,cb);m.store32(a+28,common);m.store32(a+32,data+n*packet);m.store32(a+36,0);m.store32(a+44,gp);sync(r);rings_.emplace(key(a),std::move(r));return 0;
}
std::uint32_t Mpeg::create(std::uint32_t a,std::uint32_t data,std::uint32_t size,std::uint32_t ra,std::uint32_t width,std::uint32_t mode){
 if(!initialized_)return not_init;
 if(size<memsize)return no_mem;
 if(!ptr(rt_,a,4)||!ptr(rt_,data,memsize))return bad_addr;
 auto r=ring(ra);if(!r||r->context||r->busy||contexts_.contains(key(a))||mode!=0||width<16||width>512||width%16)return invalid;
 if(protected_range(a,4)||protected_range(data,memsize)||overlap(a,4,data,memsize)||overlap(a,4,r->address,ring_size)||overlap(a,4,r->data,r->capacity*(packet+overhead))||overlap(data,memsize,r->address,ring_size)||overlap(data,memsize,r->data,r->capacity*(packet+overhead)))return invalid;
 for(auto&[_,q]:rings_)if(overlap(a,4,q.address,ring_size)||overlap(a,4,q.data,q.capacity*(packet+overhead))||overlap(data,memsize,q.address,ring_size)||overlap(data,memsize,q.data,q.capacity*(packet+overhead)))return invalid;
 for(auto&[other,c]:contexts_)if(overlap(data,memsize,c.handle-0x30,memsize)||overlap(a,4,c.handle-0x30,memsize)||overlap(data,memsize,other,4))return invalid;
 auto handle=data+0x30;rt_.memory().store32(a,handle);Context context{};context.handle=handle;context.ring=key(ra);context.width=width;contexts_.emplace(key(a),std::move(context));r->context=a;sync(*r);return 0;
}
std::uint32_t Mpeg::put(std::uint32_t a,std::uint32_t requested,std::uint32_t available){
 if(!initialized_)return not_init;
 auto r=ring(a);if(!r||!r->context||r->busy||requested>0x7fffffffu||available>0x7fffffffu)return invalid;
 auto n=std::min({requested,available,r->capacity-static_cast<std::uint32_t>(r->queue.size())});if(!n)return 0;
 if(scheduler_->in_interrupt())return intr;
 struct Job{std::uint32_t left{},offered{},done{};};auto job=std::make_shared<Job>();job->left=n;job->offered=std::min(n,r->capacity-r->write);
 auto invoke=[](const Ring&x,std::uint32_t count){return Scheduler::NativeCall{x.callback,x.gp,{x.data+x.write*packet,count,x.common}};};
 auto weak=weak_from_this();auto k=key(a);r->busy=true;
 bool ok=scheduler_->call_native(invoke(*r,job->offered),[weak,k,job,invoke](std::uint32_t raw)->Scheduler::NativeCallResult{
  auto self=weak.lock();if(!self)return invalid;auto x=self->ring(k);if(!x||!x->busy)return invalid;
  auto result=std::bit_cast<std::int32_t>(raw);
  if(result<0||std::uint32_t(result)>job->offered){x->busy=false;return job->done?job->done:(result<0?raw:invalid);}
  for(unsigned i=0;i<std::uint32_t(result);++i){Packet p{};self->rt_.memory().copy_out(x->data+x->write*packet,p);x->queue.push_back(std::move(p));x->write=(x->write+1)%x->capacity;}
  job->done+=result;job->left-=result;self->sync(*x);
  if(!job->left||std::uint32_t(result)<job->offered){x->busy=false;return job->done;}
  job->offered=std::min(job->left,x->capacity-x->write);return invoke(*x,job->offered);
 },[weak,k]{if(auto self=weak.lock())if(auto x=self->ring(k))x->busy=false;});
 if(!ok){r->busy=false;return invalid;}return 0;
}
std::optional<std::vector<std::uint8_t>> Mpeg::consume_packets(std::uint32_t a,std::uint32_t n){auto r=ring(a);if(!r||r->busy||n>r->queue.size())return {};if(r->context){auto c=context(r->context);if(c&&!c->retained.empty())return {};}std::vector<std::uint8_t> bytes;bytes.reserve(n*packet);while(n--){auto&p=r->queue.front();bytes.insert(bytes.end(),p.begin(),p.end());r->queue.pop_front();++r->read;}sync(*r);return bytes;}
std::optional<std::vector<PesPayload>> Mpeg::demux_packets(std::uint32_t a,std::uint32_t n){auto r=ring(a);if(!r||r->demux.faulted())return {};auto bytes=consume_packets(a,n);if(!bytes)return {};return r->demux.push(*bytes);}
std::uint32_t Mpeg::header(std::uint32_t a,std::uint32_t out,bool offset){if(!ptr(rt_,a,2048)||!ptr(rt_,out,4))return bad_addr;std::array<std::uint8_t,2048>b{};rt_.memory().copy_out(a,b);auto h=parse_psmf_header(b);if(!h)return bad_version;rt_.memory().store32(out,offset?h->offset:h->size);return 0;}
// AU metadata is written as high/low 32-bit words in the PSP structure.
static void au_time(psprecomp::GuestMemory&m,std::uint32_t a,std::uint64_t v){m.store32(a,static_cast<std::uint32_t>(v>>32));m.store32(a+4,static_cast<std::uint32_t>(v));}
bool Mpeg::protected_range(std::uint32_t a,std::uint32_t n,bool aus) const {
 for(const auto&[_,r]:rings_)if(overlap(a,n,r.address,ring_size)||overlap(a,n,r.data,r.capacity*(packet+overhead)))return true;
 for(const auto&[k,c]:contexts_){if(overlap(a,n,k,4)||overlap(a,n,c.handle-0x30,memsize))return true;if(aus)for(auto&[p,slot]:c.aus)if(overlap(a,n,p,24)||(slot.audio&&overlap(a,n,slot.es,audio_es_size)))return true;}
 return false;
}
void Mpeg::retire_packets(Context&c){
 auto r=ring(c.ring);if(!r||r->busy)return;
 bool changed=false;while(!c.retained.empty()){
  const auto &p=c.retained.front();
  if((c.stream&&!c.video_stopped&&p.video_end>c.video_consumed)||(c.audio_stream&&p.audio_end>c.audio_consumed))break;
  r->queue.pop_front();++r->read;c.retained.pop_front();changed=true;
 }
 if(changed)sync(*r);
}
void Mpeg::reset_video(Context&c){decltype(c.video){}.swap(c.video);decltype(c.marks){}.swap(c.marks);decltype(c.units){}.swap(c.units);decltype(c.frames){}.swap(c.frames);c.frame_reader.reset();c.frame_pending.reset();c.cursor=c.video_consumed=0;c.video_stopped=false;c.prepared=c.fault=false;c.pending_au=0;for(auto&[_,a]:c.aus)if(!a.audio)a.pending=false;}
void Mpeg::reset_audio(Context&c){decltype(c.audio){}.swap(c.audio);decltype(c.audio_marks){}.swap(c.audio_marks);decltype(c.audio_units){}.swap(c.audio_units);decltype(c.pcm){}.swap(c.pcm);c.audio_cursor=c.audio_consumed=0;c.audio_prepared=c.audio_fault=false;c.pending_audio=0;for(auto&[_,a]:c.aus)if(a.audio)a.pending=false;}
void Mpeg::reset_clip(Context&c){reset_video(c);reset_audio(c);c.bytes=0;c.retained.clear();c.transport_fault=false;}
// Both registered streams share one transport. A read by either codec must retain
// the other selected stream's PES data; no ring packet can be consumed twice.
std::uint32_t Mpeg::drain_clip(Context&c){
 if(c.transport_fault)return decode_fatal;
 if(!c.header||c.header->size>clip_limit)return invalid;
 auto r=ring(c.ring);if(!r)return invalid;
 if(c.bytes==c.header->size){retire_packets(c);return r->demux.complete()?0u:decode_fatal;}
 if(r->busy)return invalid;
 auto fail=[&](){reset_video(c);reset_audio(c);c.transport_fault=true;return decode_fatal;};
 auto count=std::min<std::size_t>((c.header->size-c.bytes)/packet,r->queue.size());
 const auto batch_start=c.bytes;
 // The pull backend still requires complete compressed input. Release earlier
 // packets once transferred to its bounded staging buffer, but do not recycle
 // the final resident batch before its real selected payload is consumed.
 // This is a staged transport, not hardware-verified streaming MPEG behavior.
 const bool retain=stream_decoder_&&count&&c.bytes+count*packet==c.header->size;
 if(count){std::optional<std::vector<PesPayload>> pes;
  if(retain){std::vector<std::uint8_t> bytes;bytes.reserve(count*packet);for(std::size_t i=0;i<count;++i)bytes.insert(bytes.end(),r->queue[i].begin(),r->queue[i].end());pes=r->demux.push(bytes);if(pes)c.retained.resize(count);}
  else pes=demux_packets(c.ring,static_cast<std::uint32_t>(count));
  if(!pes)return fail();
  c.bytes+=count*packet;
  for(auto&p:*pes){bool video=c.stream&&p.stream==0xe0+c.channel;bool audio=c.audio_stream&&p.stream==0xbd&&p.private_substream&&*p.private_substream==c.audio_channel;
   if(!video&&!audio)continue;
   auto&data=video?c.video:c.audio;auto&marks=video?c.marks:c.audio_marks;
   auto payload=std::span<const std::uint8_t>(p.data);
   // PSMF ATRAC private PES has a four-byte substream header, independent of
   // the eight-byte codec frame header which may straddle PES boundaries.
   if(audio){if(payload.size()<4){c.audio_fault=true;continue;}payload=payload.subspan(4);if(c.audio_fault)continue;}
   if(p.pts||p.dts){if(marks.size()>=65536)return fail();marks.push_back({data.size(),p.pts.value_or(~0ull),p.dts.value_or(~0ull)});}
   if(payload.size()>clip_limit-data.size())return fail();
   if(retain&&!payload.empty()){
    const auto start=p.stream_offset+(audio?4u:0u),end=start+payload.size();
    const auto first=std::max<std::uint64_t>(start,batch_start);
    if(first<end){
     const auto first_packet=(first-batch_start)/packet,last_packet=(end-1-batch_start)/packet;
     if(last_packet>=c.retained.size())return fail();
     for(auto i=first_packet;i<=last_packet;++i){auto &use=c.retained[i];const auto used=data.size()+std::min<std::uint64_t>(end,batch_start+(i+1)*packet)-start;
      auto &watermark=video?use.video_end:use.audio_end;watermark=std::max(watermark,static_cast<std::size_t>(used));}
    }
   }
   data.insert(data.end(),payload.begin(),payload.end());}
 }
 if(c.bytes!=c.header->size)return no_data;
 if(!r->demux.complete())return fail();
 retire_packets(c);return 0;
}
std::uint32_t Mpeg::prepare_video(Context&c){
 if(c.fault)return decode_fatal;
 if(c.video_stopped)return no_data;
 if(c.prepared)return 0;
 if(!c.header||(!decoder_&&!stream_decoder_)||c.header->size>clip_limit)return invalid;
 auto st=std::find_if(c.header->streams.begin(),c.header->streams.end(),[&](auto&s){return s.id==0xe0+c.channel;});
 if(st==c.header->streams.end()||!st->width||!st->height||st->width>480||st->height>272)return invalid;
 auto transport=drain_clip(c);if(transport)return transport;
 auto fail=[&](){c.fault=true;c.video.clear();c.marks.clear();c.units.clear();c.frames.clear();c.frame_reader.reset();c.frame_pending.reset();return decode_fatal;};
 if(c.video.empty())return fail();
 // Deliberately support Annex-B streams with explicit access-unit delimiters.
 // Do not mistake each PES packet or each VCL slice for a complete frame.
 std::vector<std::size_t> boundaries;
 for(std::size_t i=0;i+3<c.video.size();++i){if(c.video[i]||c.video[i+1]||c.video[i+2]!=1)continue;
  if((c.video[i+3]&31)==9){if(boundaries.size()>=(stream_decoder_?8192u:unit_limit))return fail();boundaries.push_back(i&&c.video[i-1]==0?i-1:i);}i+=2;
 }
 if(boundaries.empty())return fail();
 std::size_t mark=0;
 for(std::size_t i=0;i<boundaries.size();++i){auto start=i?boundaries[i]:0;auto end=i+1<boundaries.size()?boundaries[i+1]:c.video.size();
  AccessUnit au{start,end-start};while(mark<c.marks.size()&&c.marks[mark].offset<=boundaries[i]){au.pts=c.marks[mark].pts;au.dts=c.marks[mark].dts;++mark;}c.units.push_back(au);
 }
 if(stream_decoder_){
  try{c.frame_reader=stream_decoder_(c.video,st->width,st->height,static_cast<std::uint32_t>(c.units.size()));}catch(const std::exception&){return fail();}
  if(!c.frame_reader)return fail();
  c.prepared=true;return 0;
 }
 const auto frame_bytes=std::uint64_t(st->width)*st->height*4;
 if(frame_bytes*c.units.size()>clip_limit)return fail();
 std::optional<std::vector<VideoFrame>> frames;try{frames=decoder_(c.video,st->width,st->height,static_cast<std::uint32_t>(c.units.size()));}catch(const std::exception&){return fail();}
 if(!frames||frames->size()!=c.units.size())return fail();
 for(auto&f:*frames)if(f.width!=st->width||f.height!=st->height||f.rgba.size()!=frame_bytes)return fail();
 c.frames=std::move(*frames);c.prepared=true;return 0;
}
std::uint32_t Mpeg::get_avc(Context&c,std::uint32_t stream,std::uint32_t au,std::uint32_t attr){
 if(!stream||stream!=c.stream||c.pending_au)return invalid;
 auto it=c.aus.find(key(au));if(it==c.aus.end()||it->second.audio||!ptr(rt_,au,24)||!it->second.es||it->second.es>2||!c.es[it->second.es-1])return invalid;
 if(attr&&(!ptr(rt_,attr,4)||protected_range(attr,4)||overlap(au,24,attr,4)))return bad_addr;
 auto result=prepare_video(c);if(result)return result;if(c.cursor>=c.units.size())return no_data;
 auto&u=c.units[c.cursor];auto&m=rt_.memory();au_time(m,au,u.pts);au_time(m,au+8,u.dts);m.store32(au+16,it->second.es);m.store32(au+20,static_cast<std::uint32_t>(u.size));if(attr)m.store32(attr,1);
 c.pending_au=key(au);it->second.pending=true;return 0;
}
std::uint32_t Mpeg::decode_avc(Context&c,std::uint32_t au,std::uint32_t stride,std::uint32_t dstptr,std::uint32_t status){
 if(c.fault)return decode_fatal;
 if(!c.prepared||!c.pending_au||c.pending_au!=key(au)||c.cursor>=c.units.size())return invalid;
 if(!ptr(rt_,dstptr,4)||!ptr(rt_,status,4)||protected_range(status,4)||overlap(au,24,status,4)||overlap(dstptr,4,status,4))return bad_addr;
 auto&m=rt_.memory();if(m.load32(au+16)!=c.aus.at(key(au)).es||m.load32(au+20)!=c.units[c.cursor].size)return invalid;auto dst=m.load32(dstptr);if(!stride)stride=c.width;
 if(c.frame_reader&&!c.frame_pending){
  auto fail=[&](){c.fault=true;c.frame_reader.reset();c.frame_pending.reset();return decode_fatal;};
  try{c.frame_pending=c.frame_reader->next();if(!c.frame_pending)return fail();
   auto st=std::find_if(c.header->streams.begin(),c.header->streams.end(),[&](auto&s){return s.id==0xe0+c.channel;});auto&f=*c.frame_pending;
   if(st==c.header->streams.end()||f.width!=st->width||f.height!=st->height||f.rgba.size()!=std::uint64_t(f.width)*f.height*4)return fail();
   if(c.cursor+1==c.units.size()&&!c.frame_reader->finish())return fail();
  }catch(const std::exception&){return fail();}
 }
 auto&f=c.frame_reader?*c.frame_pending:c.frames[c.cursor];
 auto length=(std::uint64_t(f.height-1)*stride+f.width)*4;
 if(stride<f.width||stride>2048||length>0xffffffffu||protected_range(dst,static_cast<std::uint32_t>(length))||overlap(dst,static_cast<std::uint32_t>(length),au,24)||overlap(dst,static_cast<std::uint32_t>(length),dstptr,4)||overlap(dst,static_cast<std::uint32_t>(length),status,4)||!write_video_frame(m,f,dst,stride,3))return bad_addr;
 m.store32(status,1);c.frame_pending.reset();c.aus.at(key(au)).pending=false;c.pending_au=0;const auto &unit=c.units[c.cursor++];c.video_consumed=unit.offset+unit.size;retire_packets(c);return 0;
}
std::uint32_t Mpeg::prepare_audio(Context&c){
 if(c.audio_fault||c.transport_fault)return decode_fatal;
 if(c.audio_prepared)return 0;
 if(!c.header||!audio_decoder_||!c.audio_stream)return invalid;
 auto st=std::find_if(c.header->streams.begin(),c.header->streams.end(),[&](auto&s){return s.id==0xbd&&s.subid==c.audio_channel;});
 if(st==c.header->streams.end())return stream_decoder_?no_data:invalid;
 auto transport=drain_clip(c);if(transport)return transport;
 auto fail=[&](){c.audio_fault=true;c.audio_units.clear();c.pcm.clear();return decode_fatal;};
 if(c.audio_fault||c.audio.empty())return fail();
 unsigned block=0,channels=0;std::vector<std::uint8_t> compressed;std::size_t mark=0;
 for(std::size_t p=0;p<c.audio.size();){
  if(c.audio.size()-p<8||c.audio[p]!=0x0f||c.audio[p+1]!=0xd0||c.audio_units.size()>=audio_unit_limit)return fail();
  auto flags=c.audio[p+2]&0xfc;auto ch=flags==0x28?2u:flags==0x24?1u:0u;
  auto n=(((unsigned(c.audio[p+2])&3)*256+unsigned(c.audio[p+3]))+1)*8;
  if(!ch||n>audio_es_size||n>c.audio.size()-p-8|| (block&&(n!=block||channels!=ch)))return fail();
  block=n;channels=ch;AccessUnit unit{p+8,n};while(mark<c.audio_marks.size()&&c.audio_marks[mark].offset<=p){unit.pts=c.audio_marks[mark].pts;unit.dts=c.audio_marks[mark].dts;++mark;}
  c.audio_units.push_back(unit);compressed.insert(compressed.end(),c.audio.begin()+p+8,c.audio.begin()+p+8+n);p+=8+n;
 }
 if(c.audio_units.empty()||compressed.size()>16*1024*1024||c.audio_units.size()*audio_pcm_size>clip_limit)return fail();
 // Wrap the raw, fixed-block ATRAC3+ sequence in a standard WAVE extensible
 // container for the existing optional host decoder. No codec delay is removed:
 // the MPEG API returns complete 2048-sample stereo frames.
 std::vector<std::uint8_t> wav;auto tag=[&](const char*t){wav.insert(wav.end(),t,t+4);};auto le=[&](std::uint32_t v,unsigned n){for(unsigned i=0;i<n;++i)wav.push_back(static_cast<std::uint8_t>(v>>(i*8)));};
 tag("RIFF");le(static_cast<std::uint32_t>(compressed.size()+60),4);tag("WAVE");tag("fmt ");le(40,4);le(0xfffe,2);le(channels,2);le(44100,4);le(44100*block/2048,4);le(block,2);le(0,2);le(22,2);le(2048,2);le(channels==2?3:4,4);
 constexpr std::array<std::uint8_t,16> guid{0xbf,0xaa,0x23,0xe9,0x58,0xcb,0x71,0x44,0xa1,0x19,0xff,0xfa,1,0xe4,0xce,0x62};wav.insert(wav.end(),guid.begin(),guid.end());tag("data");le(static_cast<std::uint32_t>(compressed.size()),4);wav.insert(wav.end(),compressed.begin(),compressed.end());
 AtracTrack track{};track.bytes_per_frame=block;track.samples_per_frame=2048;track.channels=channels;track.data_offset=68;track.data_size=static_cast<std::uint32_t>(compressed.size());track.file_size=static_cast<std::uint32_t>(wav.size());track.samples=static_cast<std::uint32_t>(c.audio_units.size()*2048);
 std::optional<std::vector<std::int16_t>> decoded;try{decoded=audio_decoder_(wav,track);}catch(const std::exception&){return fail();}
 if(!decoded||decoded->size()!=c.audio_units.size()*4096)return fail();
 c.pcm=std::move(*decoded);c.audio_prepared=true;return 0;
}
std::uint32_t Mpeg::get_atrac(Context&c,std::uint32_t stream,std::uint32_t au,std::uint32_t attr){
 if(!stream||stream!=c.audio_stream||c.pending_audio)return invalid;
 auto it=c.aus.find(key(au));if(it==c.aus.end()||!it->second.audio||!ptr(rt_,au,24)||!ptr(rt_,it->second.es,audio_es_size))return invalid;
 if(attr&&(!ptr(rt_,attr,4)||protected_range(attr,4)))return bad_addr;
 auto result=prepare_audio(c);if(result)return result;if(c.audio_cursor>=c.audio_units.size())return no_data;
 auto&u=c.audio_units[c.audio_cursor];auto&m=rt_.memory();m.copy_in(it->second.es,std::span(c.audio).subspan(u.offset,u.size));au_time(m,au,u.pts);au_time(m,au+8,u.dts);m.store32(au+16,it->second.es);m.store32(au+20,static_cast<std::uint32_t>(u.size));if(attr)m.store32(attr,0);it->second.pending=true;c.pending_audio=key(au);return 0;
}
std::uint32_t Mpeg::decode_atrac(Context&c,std::uint32_t au,std::uint32_t out,std::uint32_t init){
 if(!c.audio_prepared||c.pending_audio!=key(au)||!c.pending_audio||c.audio_cursor>=c.audio_units.size()||init>1)return invalid;
 if(!ptr(rt_,out,audio_pcm_size)||protected_range(out,audio_pcm_size))return bad_addr;
 auto&m=rt_.memory();auto&slot=c.aus.at(key(au));auto&unit=c.audio_units[c.audio_cursor];if(m.load32(au+16)!=slot.es||m.load32(au+20)!=unit.size)return invalid;
 // Cached decode cannot honestly decode a guest-mutated ES block. Reject it.
 std::vector<std::uint8_t> payload(unit.size);m.copy_out(slot.es,payload);if(!std::equal(payload.begin(),payload.end(),c.audio.begin()+unit.offset))return invalid;
 for(unsigned i=0;i<4096;++i)m.store16(out+i*2,static_cast<std::uint16_t>(c.pcm[c.audio_cursor*4096+i]));
 c.audio_consumed=unit.offset+unit.size;++c.audio_cursor;slot.pending=false;c.pending_audio=0;retire_packets(c);return 0;
}
void Mpeg::install_imports(){auto s=shared_from_this();
 // Experimental media service latencies are reference-model estimates, not measured PSP timings.
 // Use normal guest wait scheduling; never change the global clock rate. Calls made by a
 // host-only fixture or from a context that cannot wait keep their immediate result.
 auto delay=[](Mpeg& m,std::uint32_t result,std::uint32_t us){
  if(m.stream_decoder_&&m.scheduler_&&us){auto scheduler=m.scheduler_.get();auto now=scheduler->guest_time();
   if(now<=UINT64_MAX-us){auto when=now+us;(void)scheduler->wait_external(0,[scheduler,when,result]()->std::optional<std::uint32_t>{if(scheduler->guest_time()>=when)return result;return {};},false,when);}}
  return result;
 };
 auto add=[&](auto n,auto fn){rt_.register_hle("sceMpeg",n,[s,fn](auto&r,auto&c){c.set_gpr(2,fn(*s,r,c));});};
 add(0x682a619b,[](auto&s,auto&,auto&){if(s.initialized_)return already;if(!s.firmware_ready())return not_init;s.initialized_=true;return 0u;});
 add(0x874624d6,[](auto&s,auto&,auto&){if(!s.initialized_)return not_init;
 if(!s.rings_.empty()||!s.contexts_.empty())return invalid;
 s.initialized_=false;return 0u;});
 add(0xc132e22f,[](auto&,auto&,auto&c){return c.gpr[4]==0?memsize:invalid;});
 add(0xd7a29f46,[](auto&,auto&,auto&c){auto n=c.gpr[4];return n&&n<=max_packets?n*(packet+overhead):invalid;});
 add(0x37295ed8,[](auto&s,auto&r,auto&c){auto cb=arg(r,c,0),common=arg(r,c,1);return cb&&common?s.construct(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*cb,*common,c.gpr[28]):bad_addr;});
 add(0x13407f13,[](auto&s,auto&r,auto&c){auto a=c.gpr[4];auto x=s.ring(a);if(!x||x->busy||x->context)return invalid;std::array<std::uint8_t,ring_size>z{};r.memory().copy_in(x->address,z);s.rings_.erase(key(a));return 0u;});
 add(0xb240a59e,[](auto&s,auto&,auto&c){return s.put(c.gpr[4],c.gpr[5],c.gpr[6]);});
 add(0xb5f6dc87,[delay](auto&s,auto&,auto&c){auto r=s.ring(c.gpr[4]);if(r&&r->context)if(auto x=s.context(r->context))s.retire_packets(*x);return r?delay(s,r->capacity-static_cast<std::uint32_t>(r->queue.size()),10):invalid;});
 add(0xd8c5f121,[](auto&s,auto&r,auto&c){auto width=arg(r,c,0),mode=arg(r,c,1),top=arg(r,c,2);return width&&mode&&top?s.create(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*width,*mode):bad_addr;});
 add(0x606a4649,[](auto&s,auto&r,auto&c){auto a=c.gpr[4];auto x=s.context(a);if(!x)return invalid;auto q=s.ring(x->ring);if(!q||q->busy)return invalid;q->context=0;q->queue.clear();q->demux.reset();q->read=q->write=0;s.sync(*q);s.contexts_.erase(key(a));r.memory().store32(a,0);return 0u;});
 add(0x21ff80e4,[](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);if(!x)return invalid;
  auto a=c.gpr[5],out=c.gpr[6];if(!ptr(s.rt_,a,2048)||!ptr(s.rt_,out,4)||s.protected_range(out,4))return bad_addr;
  std::array<std::uint8_t,2048>b{};s.rt_.memory().copy_out(a,b);auto h=parse_psmf_header(b);if(!h)return bad_version;
  if(x->bytes||x->prepared||x->fault||x->audio_prepared||x->audio_fault||x->transport_fault)return invalid;
  x->header=std::move(h);s.rt_.memory().store32(out,x->header->offset);return 0u;});
 add(0x611e9e11,[](auto&s,auto&,auto&c){return s.header(c.gpr[4],c.gpr[5],false);});
 // At most one active media context per runtime, with one selected stream of each codec.
 add(0x42560f23,[](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);auto type=c.gpr[5];if(!x||x->bytes||x->transport_fault||(type!=0&&type!=1&&type!=15)||c.gpr[6]>15||s.next_stream_>=0x80000000u)return invalid;for(auto&[_,other]:s.contexts_)if(&other!=x&&(other.stream||other.audio_stream))return no_mem;
  if(type==0){if(x->stream)return invalid;x->channel=c.gpr[6];return x->stream=s.next_stream_++;}if(x->audio_stream)return invalid;x->audio_channel=c.gpr[6];return x->audio_stream=s.next_stream_++;});
 add(0x591a4aa2,[](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);auto id=c.gpr[5];if(!x||!id)return invalid;auto q=s.ring(x->ring);if(!q||q->busy)return invalid;
  if(id==x->stream&&!x->pending_au){x->stream=0;s.reset_video(*x);}else if(id==x->audio_stream&&!x->pending_audio){x->audio_stream=0;s.reset_audio(*x);}else return invalid;
  s.retire_packets(*x);if(!x->stream&&!x->audio_stream){q->queue.clear();q->demux.reset();q->read=q->write=0;s.sync(*q);s.reset_clip(*x);}return 0u;});
 add(0xa780cf7e,[](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);if(!x)return 0u;for(unsigned i=0;i<x->es.size();++i)if(!x->es[i]){x->es[i]=true;return i+1;}return 0u;});
 add(0xceb870b1,[](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);auto es=c.gpr[5];if(!x||!es||es>2||!x->es[es-1])return invalid;for(auto&[_,a]:x->aus)if(a.es==es&&a.pending)return invalid;for(auto it=x->aus.begin();it!=x->aus.end();)if(it->second.es==es)it=x->aus.erase(it);else ++it;x->es[es-1]=false;return 0u;});
 add(0xf8dcb679,[](auto&s,auto&r,auto&c){auto es=c.gpr[5],pcm=c.gpr[6];if(!s.context(c.gpr[4]))return invalid;if(!ptr(r,es,4)||!ptr(r,pcm,4)||s.protected_range(es,4)||s.protected_range(pcm,4)||overlap(es,4,pcm,4))return bad_addr;r.memory().store32(es,audio_es_size);r.memory().store32(pcm,audio_pcm_size);return 0u;});
 add(0x167afd9e,[](auto&s,auto&r,auto&c){auto x=s.context(c.gpr[4]);auto es=c.gpr[5],a=c.gpr[6];if(!x||!es)return invalid;bool audio=es>2;if(!audio&&!x->es[es-1])return invalid;if(!ptr(r,a,24)||s.protected_range(a,24,false))return bad_addr;
  if(audio&&(!ptr(r,es,audio_es_size)||s.protected_range(es,audio_es_size,false)||overlap(es,audio_es_size,a,24)))return bad_addr;
  for(auto&[_,z]:s.contexts_)for(auto&[k,slot]:z.aus){if(&z==x&&key(a)==k){if(slot.pending)return invalid;continue;}if(overlap(a,24,k,24)||(slot.audio&&overlap(a,24,slot.es,audio_es_size))||(audio&&(overlap(es,audio_es_size,k,24)||(slot.audio&&overlap(es,audio_es_size,slot.es,audio_es_size)))))return invalid;}
  if(x->aus.size()>=64&&!x->aus.contains(key(a)))return no_mem;
  x->aus[key(a)]={es,false,audio};au_time(r.memory(),a,0);au_time(r.memory(),a+8,audio?~0ull:0ull);r.memory().store32(a+16,es);r.memory().store32(a+20,0);return 0u;});
 add(0xe1ce83a7,[delay](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);if(!x)return invalid;auto result=s.get_atrac(*x,c.gpr[5],c.gpr[6],c.gpr[7]);return delay(s,result,result==0||result==no_data?100:0);});
 add(0x800c44df,[delay](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);if(!x)return invalid;auto result=s.decode_atrac(*x,c.gpr[5],c.gpr[6],c.gpr[7]);return delay(s,result,result==0?3000:0);});
 add(0xfe246728,[delay](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);if(!x)return invalid;auto result=s.get_avc(*x,c.gpr[5],c.gpr[6],c.gpr[7]);return delay(s,result,result==0||result==no_data?100:0);});
 add(0x0e3c2e9d,[delay](auto&s,auto&r,auto&c){auto x=s.context(c.gpr[4]);auto status=arg(r,c,0);if(!x||!status)return invalid;auto result=s.decode_avc(*x,c.gpr[5],c.gpr[6],c.gpr[7],*status);return delay(s,result,result==0?(x->cursor==1?3600:5400):0);});
 add(0x740fccd1,[](auto&s,auto&r,auto&c){auto x=s.context(c.gpr[4]);auto dst=c.gpr[6],status=c.gpr[7];if(!x||!x->stream)return invalid;if(!ptr(r,dst,4)||!ptr(r,status,4)||s.protected_range(status,4)||overlap(dst,4,status,4))return bad_addr;
  if(s.stream_decoder_){s.reset_video(*x);x->video_stopped=true;s.retire_packets(*x);}else if(!x->prepared||x->pending_au||x->cursor!=x->units.size())return invalid;
  r.memory().store32(status,0);return 0u;});
 add(0x707b7629,[](auto&s,auto&,auto&c){auto x=s.context(c.gpr[4]);if(!x)return invalid;auto r=s.ring(x->ring);if(!r||r->busy)return invalid;r->queue.clear();r->demux.reset();r->read=r->write=0;s.reset_clip(*x);s.sync(*r);return 0u;});
}
std::shared_ptr<Mpeg> install_mpeg(psprecomp::Runtime&r,std::shared_ptr<Scheduler>s,VideoDecoder decoder,AtracDecoder audio_decoder,VideoStreamDecoder stream_decoder){auto m=std::make_shared<Mpeg>(r,std::move(s),std::move(decoder),std::move(audio_decoder),std::move(stream_decoder));m->install_imports();return m;}
}
