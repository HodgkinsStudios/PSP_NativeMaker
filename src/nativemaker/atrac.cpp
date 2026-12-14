#include "psp_nativemaker/atrac.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t api_fail=0x80630002,no_id=0x80630003,bad_id=0x80630005,unknown_format=0x80630006,wrong_codec=0x80630007,all_loaded=0x80630009,too_small=0x80630011,bad_alignment=0x80630014,bad_sample=0x80630015,no_loop=0x80630021,no_second=0x80630022,all_decoded=0x80630024,bad_pointer=0x800200d3,add_too_big=0x80630018,buffer_empty=0x80630023;
constexpr std::size_t max_input=16*1024*1024,max_pcm_frames=16*1024*1024;
std::uint32_t le(std::span<const std::uint8_t>b,std::size_t p,unsigned n){std::uint32_t x=0;for(unsigned i=0;i<n;++i)x|=std::uint32_t(b[p+i])<<(i*8);return x;}
bool tag(std::span<const std::uint8_t>b,std::size_t p,const char*t){return p<=b.size()&&b.size()-p>=4&&!std::memcmp(b.data()+p,t,4);}
}
namespace {
std::optional<AtracTrack> parse_wave(std::span<const std::uint8_t>b,bool prefix){
    if(b.size()<12||b.size()>max_input||!tag(b,0,"RIFF")||!tag(b,8,"WAVE"))return {};
    auto end=std::uint64_t(le(b,4,4))+8;if(end<12||end>max_input||(!prefix&&end>b.size()))return {};
    AtracTrack t;t.file_size=static_cast<std::uint32_t>(end);bool fmt=false,data=false,fact=false,loop_seen=false;std::uint32_t fact_samples=0,offset=0,loop_begin=0,loop_end=0;
    constexpr std::array<std::uint8_t,16> atrac_plus_guid{0xbf,0xaa,0x23,0xe9,0x58,0xcb,0x71,0x44,0xa1,0x19,0xff,0xfa,0x01,0xe4,0xce,0x62};
    for(std::uint64_t p=12;p<end;){
        if(end-p<8||p>b.size()||b.size()-p<8)return {};
        const auto chunk=le(b,p+4,4);const auto a=p+8,next=a+chunk+(chunk&1);if(next>end)return {};
        // Only the terminal audio payload can be absent. Never read missing chunk metadata.
        if(next>b.size()&&(!prefix||!tag(b,p,"data")||next!=end))return {};
        if(tag(b,p,"fmt ")){
            if(fmt||chunk<16)return {};
            fmt=true;
            const auto code=le(b,a,2);t.channels=le(b,a+2,2);t.bytes_per_frame=le(b,a+12,2);
            if((t.channels!=1&&t.channels!=2)||le(b,a+4,4)!=44100||!t.bytes_per_frame||t.bytes_per_frame>4096)return {};
            if(code==0x270){if(chunk<32)return {};t.samples_per_frame=1024;}
            else if(code==0xfffe&&chunk>=40&&std::equal(atrac_plus_guid.begin(),atrac_plus_guid.end(),b.begin()+static_cast<std::ptrdiff_t>(a+24)))t.samples_per_frame=2048;
            else return {};
        }else if(tag(b,p,"fact")){
            if(fact||chunk<4)return {};
            fact=true;fact_samples=le(b,a,4);if(chunk>=8)offset=le(b,a+4,4);
        }else if(tag(b,p,"smpl")){
            if(loop_seen||chunk<36)return {};
            loop_seen=true;
            const auto count=le(b,a+28,4);if(count){if(count!=1||chunk<60||le(b,a+40,4)!=0)return {};loop_begin=le(b,a+44,4);loop_end=le(b,a+48,4);}
        }else if(tag(b,p,"data")){
            if(data||!chunk)return {};
            data=true;t.data_offset=static_cast<std::uint32_t>(a);t.data_size=chunk;
        }
        p=next;
    }
    if(!fmt||!data||t.data_size%t.bytes_per_frame)return {};
    const auto total=std::uint64_t(t.data_size/t.bytes_per_frame)*t.samples_per_frame;
    const auto skip=std::uint64_t(offset)+(t.samples_per_frame==2048?368:69);
    if(total>max_pcm_frames||skip>=total)return {};
    t.first_skip=static_cast<std::uint32_t>(skip);t.samples=fact_samples?fact_samples:static_cast<std::uint32_t>(total-skip);
    if(!t.samples||t.samples>total-skip)return {};
    if(loop_end){if(loop_begin<offset||loop_end<loop_begin||loop_end-offset>=t.samples)return {};t.loop=std::array{loop_begin-offset,loop_end-offset};}
    return t;
}
void put32(std::vector<std::uint8_t>&b,std::size_t pos,std::uint32_t value){for(unsigned i=0;i<4;++i)b[pos+i]=static_cast<std::uint8_t>(value>>(8*i));}
}
std::optional<AtracTrack> parse_atrac_wave(std::span<const std::uint8_t>b){return parse_wave(b,false);}
Atrac::Context *Atrac::find(std::uint32_t id){return id<contexts_.size()&&contexts_[id]?&*contexts_[id]:nullptr;}
bool Atrac::pointer(std::uint32_t p)const{return p&&!(p&3)&&rt_.memory().contains(p,4);}
std::uint32_t Atrac::load(std::uint32_t address,std::uint32_t size,std::optional<std::uint32_t> replace){
    if(replace&&!find(*replace))return bad_id;
    if(size<12||size>max_input||!address||!rt_.memory().contains(address,size))return too_small;
    std::vector<std::uint8_t> input(size);rt_.memory().copy_out(address,input);auto track=parse_wave(input,true);if(!track)return unknown_format;
    // Default PSP-like allocation: two AT3+, two AT3 slots; remaining slots unused.
    unsigned begin=track->samples_per_frame==2048?0:2,end=begin+2,id=begin;
    if(replace){id=*replace;if(id<begin||id>=end)return wrong_codec;}
    else{for(;id<end&&contexts_[id];++id){}if(id==end)return no_id;}
    if(!decoder_)return api_fail;
    Context c;c.track=*track;c.guest_buffer=address;
    if(size<track->file_size){
        // Streaming loop/trailer and secondary-buffer support are not implemented.
        // Reject that subset explicitly rather than advertise incorrect loop semantics.
        if(track->loop)return unknown_format;
        if(size<track->data_offset||size-track->data_offset<track->bytes_per_frame)return too_small;
        c.stream_capacity=size;c.compressed=std::move(input);
        c.stream_consumed=std::min(size,track->data_offset+(track->first_skip/track->samples_per_frame)*track->bytes_per_frame);
        if(!refresh_prefix(c))return api_fail;
    }else{
        std::optional<std::vector<std::int16_t>> pcm;try{pcm=decoder_(std::span(input).first(track->file_size),*track);}catch(...){return api_fail;}
        if(!pcm||pcm->size()%2||pcm->size()/2>max_pcm_frames||pcm->size()/2<std::uint64_t(track->first_skip)+track->samples)return api_fail;
        // Trim codec priming and trailing pad, retain logical sample coordinates.
        auto first=pcm->begin()+static_cast<std::ptrdiff_t>(track->first_skip*2);std::move(first,first+track->samples*2,pcm->begin());pcm->resize(track->samples*2);c.pcm=std::move(*pcm);
    }
    contexts_[id]=std::move(c);return replace?0u:id;
}
bool Atrac::refresh_prefix(Context& c){
    const auto &t=c.track;
    const auto received=static_cast<std::uint32_t>(c.compressed.size());
    const auto bytes=std::min(t.data_size,(received-t.data_offset)/t.bytes_per_frame*t.bytes_per_frame);
    if(bytes==c.decoded_bytes)return true;
    const auto raw_frames=std::uint64_t(bytes/t.bytes_per_frame)*t.samples_per_frame;
    if(raw_frames<=t.first_skip){c.decoded_bytes=bytes;return true;}
    // Construct a self-contained RIFF prefix of complete compressed frames for the
    // existing host decoder. Retain the original declared metadata in Context.
    auto prefix=t;prefix.data_size=bytes;prefix.file_size=t.data_offset+bytes+(bytes&1u);
    prefix.samples=static_cast<std::uint32_t>(std::min<std::uint64_t>(t.samples,raw_frames-t.first_skip));
    std::vector<std::uint8_t> input(c.compressed.begin(),c.compressed.begin()+t.data_offset+bytes);
    if(bytes&1u)input.push_back(0);
    put32(input,4,prefix.file_size-8);put32(input,t.data_offset-4,bytes);
    std::optional<std::vector<std::int16_t>> pcm;
    try{pcm=decoder_(input,prefix);}catch(...){return false;}
    if(!pcm||pcm->size()%2||pcm->size()/2!=raw_frames||raw_frames>max_pcm_frames)return false;
    auto first=pcm->begin()+static_cast<std::ptrdiff_t>(t.first_skip*2);
    std::move(first,first+prefix.samples*2,pcm->begin());pcm->resize(prefix.samples*2);
    // A later prefix must not change samples the guest has already consumed.
    const auto used=static_cast<std::size_t>(c.cursor)*2;
    if(used>pcm->size()||used>c.pcm.size()||!std::equal(c.pcm.begin(),c.pcm.begin()+used,pcm->begin()))return false;
    c.pcm=std::move(*pcm);c.decoded_bytes=bytes;return true;
}
std::array<std::uint32_t,3> Atrac::stream_info(const Context&c)const{
    const auto received=static_cast<std::uint32_t>(c.compressed.size());
    if(!c.stream_capacity||received>=c.track.file_size)return {c.guest_buffer,0,0};
    const auto used=received-c.stream_consumed;
    const auto pos=received%c.stream_capacity;
    const auto writable=std::min({c.stream_capacity-used,c.stream_capacity-pos,c.track.file_size-received});
    return {c.guest_buffer+pos,writable,received};
}
std::uint32_t Atrac::add_stream(std::uint32_t id,std::uint32_t bytes){
    auto c=find(id);if(!c)return bad_id;
    if(!c->stream_capacity||c->compressed.size()>=c->track.file_size)return all_loaded;
    const auto info=stream_info(*c);if(bytes>info[1])return add_too_big;
    if(!bytes)return 0;
    if(!rt_.memory().contains(info[0],bytes))return bad_pointer;
    const auto old=c->compressed.size();c->compressed.resize(old+bytes);
    rt_.memory().copy_out(info[0],std::span(c->compressed).subspan(old,bytes));return 0;
}
std::uint32_t Atrac::remaining(const Context&c)const{
    if(!c.stream_capacity)return 0xffffffffu;
    if(c.compressed.size()>=c.track.file_size)return 0xfffffffeu;
    const auto &t=c.track;
    const auto complete=std::min(t.data_size,static_cast<std::uint32_t>(c.compressed.size())-t.data_offset)/t.bytes_per_frame;
    const auto consumed=(c.stream_consumed-t.data_offset)/t.bytes_per_frame;
    return complete>consumed?complete-consumed:0u;
}
void Atrac::consume_stream(Context&c){
    if(!c.stream_capacity)return;
    const auto &t=c.track;
    const auto raw=c.cursor+t.first_skip;
    const auto frames=c.cursor==t.samples?(raw+t.samples_per_frame-1)/t.samples_per_frame:raw/t.samples_per_frame;
    const auto consumed=t.data_offset+std::min(t.data_size,frames*t.bytes_per_frame);
    c.stream_consumed=std::max(c.stream_consumed,std::min(consumed,static_cast<std::uint32_t>(c.compressed.size())));
}
std::uint32_t Atrac::release(std::uint32_t id){if(!find(id))return bad_id;contexts_[id].reset();return 0;}
std::uint32_t Atrac::next(const Context&c)const{
    if(c.cursor>=c.track.samples)return 0;
    const auto frame=c.track.samples_per_frame;auto n=std::min(frame-(c.cursor+c.track.first_skip)%frame,c.track.samples-c.cursor);
    if(c.loops&&c.track.loop&&c.cursor<=(*c.track.loop)[1])n=std::min(n,(*c.track.loop)[1]-c.cursor+1);
    return n;
}
std::uint32_t Atrac::decode(std::uint32_t id,std::uint32_t out,std::uint32_t count,std::uint32_t finish,std::uint32_t remain){
    auto c=find(id);if(!c)return bad_id;
    if(!pointer(count)||!pointer(finish)||!pointer(remain))return bad_pointer;
    if(out&1)return bad_alignment;
    const auto n=next(*c);if(out&&n&&!rt_.memory().contains(out,n*4))return too_small;
    auto &m=rt_.memory();
    if(c->stream_capacity&&n&&std::uint64_t(c->cursor)+n>c->pcm.size()/2){
        if(!refresh_prefix(*c))return api_fail;
        if(std::uint64_t(c->cursor)+n>c->pcm.size()/2){m.store32(count,0);m.store32(finish,0);m.store32(remain,remaining(*c));return buffer_empty;}
    }
    if(out)for(unsigned i=0;i<n*2;++i)m.store16(out+2*i,static_cast<std::uint16_t>(c->pcm[c->cursor*2+i]));
    c->cursor+=n;if(c->loops&&c->track.loop&&c->cursor==(*c->track.loop)[1]+1){c->cursor=(*c->track.loop)[0];if(c->loops>0)--c->loops;}
    consume_stream(*c);m.store32(count,n);m.store32(finish,c->cursor==c->track.samples?1:0);m.store32(remain,remaining(*c));return n?0:all_decoded;
}
std::uint32_t Atrac::query(std::uint32_t id,unsigned kind,std::uint32_t a,std::uint32_t b,std::uint32_t d){
    auto c=find(id);if(!c)return bad_id;if(!pointer(a)||(kind>=3&&!pointer(b))||((kind==3||kind==4)&&!pointer(d)))return bad_pointer;
    auto &m=rt_.memory();switch(kind){
    case 0:m.store32(a,remaining(*c));break;
    case 1:m.store32(a,next(*c));break;
    case 2:m.store32(a,0);break;
    case 3:m.store32(a,c->track.samples-1);m.store32(b,c->track.loop?(*c->track.loop)[0]:0xffffffffu);m.store32(d,c->track.loop?(*c->track.loop)[1]:0xffffffffu);break;
    case 4:{const auto info=stream_info(*c);m.store32(a,info[0]);m.store32(b,info[1]);m.store32(d,info[2]);break;}
    case 5:m.store32(a,0);m.store32(b,0);return no_second;
    }return 0;
}
std::uint32_t Atrac::loops(std::uint32_t id,std::uint32_t raw){auto c=find(id);if(!c)return bad_id;auto n=std::bit_cast<std::int32_t>(raw);if(n< -1)return bad_sample;if(n&&!c->track.loop)return no_loop;c->loops=n;return 0;}
std::uint32_t Atrac::metadata(std::uint32_t id,std::uint32_t out,bool bitrate){
    auto c=find(id);if(!c)return bad_id;
    if(!pointer(out))return bad_pointer;
    const auto &t=c->track;
    // The PSP reports a rounded nominal kilobit rate from codec frame size.
    const auto scaled=t.bytes_per_frame*352800u/1000u;
    const auto rate=t.samples_per_frame==2048?((scaled/2048u+8u)&~15u):(scaled+511u)/1024u;
    rt_.memory().store32(out,bitrate?rate:t.channels);return 0;
}
void Atrac::install_imports(const std::shared_ptr<Atrac>&s){
    auto add=[&](auto nid,auto fn){rt_.register_hle("sceAtrac3plus",nid,[s,fn](auto&r,auto&c){c.set_gpr(2,fn(*s,r,c));});};
    add(0x7a20e7afu,[](auto&s,auto&,auto&c){return s.load(c.gpr[4],c.gpr[5]);});
    add(0x0e2a73abu,[](auto&s,auto&,auto&c){return s.load(c.gpr[5],c.gpr[6],c.gpr[4]);});
    add(0x31668baau,[](auto&s,auto&,auto&c){return s.metadata(c.gpr[4],c.gpr[5],false);});
    add(0xa554a158u,[](auto&s,auto&,auto&c){return s.metadata(c.gpr[4],c.gpr[5],true);});
    add(0x61eb33f5u,[](auto&s,auto&,auto&c){return s.release(c.gpr[4]);});
    add(0x6a8c3cd5u,[](auto&s,auto&r,auto&c){auto a=r.guest_arg(c,4);if(!a)return bad_pointer;return s.decode(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*a);});
    add(0x9ae849a7u,[](auto&s,auto&,auto&c){return s.query(c.gpr[4],0,c.gpr[5]);});
    add(0x36faabfbu,[](auto&s,auto&,auto&c){return s.query(c.gpr[4],1,c.gpr[5]);});
    add(0xe88f759bu,[](auto&s,auto&,auto&c){return s.query(c.gpr[4],2,c.gpr[5]);});
    add(0xa2bba8beu,[](auto&s,auto&,auto&c){return s.query(c.gpr[4],3,c.gpr[5],c.gpr[6],c.gpr[7]);});
    add(0x5d268707u,[](auto&s,auto&,auto&c){return s.query(c.gpr[4],4,c.gpr[5],c.gpr[6],c.gpr[7]);});
    add(0x83e85ea0u,[](auto&s,auto&,auto&c){return s.query(c.gpr[4],5,c.gpr[5],c.gpr[6]);});
    add(0x7db31251u,[](auto&s,auto&,auto&c){return s.add_stream(c.gpr[4],c.gpr[5]);});
    add(0x868120b5u,[](auto&s,auto&,auto&c){return s.loops(c.gpr[4],c.gpr[5]);});
}
std::shared_ptr<Atrac> install_atrac(psprecomp::Runtime&r,AtracDecoder d){auto a=std::make_shared<Atrac>(r,std::move(d));a->install_imports(a);return a;}
}
