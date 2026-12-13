#include "psp_nativemaker/sas.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
namespace psp_nativemaker {
namespace {
constexpr std::uint32_t invalid_grain=0x80420001,invalid_voices=0x80420002,invalid_mode=0x80420003,invalid_rate=0x80420004,bad_addr=0x80420005,invalid_voice=0x80420010,invalid_noise=0x80420011,invalid_curve=0x80420013,invalid_adsr_rate=0x80420019,invalid_pitch=0x80420012,invalid_parameter=0x80420014,invalid_loop=0x80420015,voice_paused=0x80420016,invalid_volume=0x80420018,invalid_pcm=0x8042001a,busy=0x80420030,not_init=0x80420100,cannot_wait=0x800201a7;
constexpr bool valid_grain(std::uint32_t n){return n>=64&&n<=2048&&!(n&31);}
std::int32_t signed_arg(std::uint32_t n){return std::bit_cast<std::int32_t>(n);}
bool valid_volume(std::uint32_t n){auto v=signed_arg(n);return v>=-4096&&v<=4096;}
std::int16_t sat(std::int64_t n){return static_cast<std::int16_t>(std::clamp<std::int64_t>(n,-32768,32767));}
std::optional<std::uint32_t> stack_arg(psprecomp::Runtime&r,const psprecomp::AllegrexContext&c,unsigned i){return r.guest_arg(c,4+i);}
// Sony four-bit ADPCM standard five predictor pairs. Decode in signed
// integer arithmetic with explicit saturation and arithmetic shifts.
constexpr std::array<std::array<int,2>,5> predictors{{{0,0},{60,0},{115,-52},{98,-55},{122,-60}}};
}
std::optional<std::int16_t> Sas::Voice::fetch(){
    if(source==Source::Noise){
        // Deterministic reference LFSR, frequency control in 64 steps.
        // PSP noise polynomial and rate mapping need hardware validation.
        noise_phase+=noise_freq+1;
        if(noise_phase>=64){noise_phase-=64;const auto bit=(noise_state^(noise_state>>1))&1u;noise_state=(noise_state>>1)|(bit<<14);noise_sample=static_cast<std::int16_t>(static_cast<int>(noise_state)*2-32768);}
        return noise_sample;
    }
    if(source==Source::Pcm){if(offset>=pcm.size()){if(!loop)return {};offset=loop_pos;}return pcm[offset++];}
    if(source!=Source::Vag)return {};
    if(sample_index==decoded.size()){
        if(repeat_block){offset=loop_block;repeat_block=false;end_block=false;}
        else if(end_block)return {};
        if(offset>=vag.size())return {};
        unsigned header=vag[offset],flag=vag[offset+1],filter=header>>4,shift=header&15;
        if(flag==7)return {};
        if(flag&4)loop_block=offset;
        for(unsigned i=0;i<decoded.size();++i){unsigned packed=vag[offset+2+i/2];int nibble=(packed>>(4*(i&1)))&15;if(nibble>=8)nibble-=16;
            const auto prediction=(history1*predictors[filter][0]+history2*predictors[filter][1])>>6;
            auto value=sat((nibble*4096>>shift)+prediction);history2=history1;history1=value;decoded[i]=value;
        }
        offset+=16;sample_index=0;end_block=(flag&1)!=0;repeat_block=end_block&&loop&&(flag&2);
    }
    return decoded[sample_index++];
}
void Sas::Voice::stop(){active=false;keyed=false;height=0;}
void Sas::Voice::start(){
    offset=loop_block=phase=0;sample_index=28;history1=history2=0;end_block=repeat_block=false;
    noise_state=1;noise_phase=64-(noise_freq+1);noise_sample=0;
    stage=Stage::Attack;height=envelope?0:max_height;
    auto a=fetch();active=a.has_value();keyed=active;current=a.value_or(0);
    auto b=active?fetch():std::optional<std::int16_t>{};next_valid=b.has_value();next=b.value_or(0);
}
void Sas::Voice::advance_envelope(){
    if(!envelope)return;
    const auto i=static_cast<unsigned>(stage);const std::int64_t rate=rates[i];
    switch(modes[i]){
    case 0:height+=rate;break;
    case 1:height-=rate;break;
    case 2:height+=height>=3*max_height/4?rate/4:rate;break;
    case 3:height-=rate?std::max<std::int64_t>(1,(height*rate)>>30):0;break;
    case 4:height+=rate?std::max<std::int64_t>(1,((max_height-height)*rate)>>30):0;break;
    case 5:height=rate;break;
    }
    height=std::clamp(height,std::int64_t{0},max_height);
    if(stage==Stage::Attack&&height==max_height)stage=Stage::Decay;
    else if(stage==Stage::Decay&&height<=sustain){height=sustain;stage=Stage::Sustain;}
    else if((stage==Stage::Release||stage==Stage::Sustain)&&height==0)stop();
}
std::int32_t Sas::Voice::step(){
    if(!active||paused)return 0;
    advance_envelope();if(!active)return 0;
    const auto value=((std::int64_t(current)*(4096-phase)+std::int64_t(next)*phase)/4096)*height/max_height;
    phase+=pitch;
    while(phase>=4096&&active){phase-=4096;if(!next_valid){stop();break;}current=next;auto n=fetch();next_valid=n.has_value();next=n.value_or(0);}
    return static_cast<std::int32_t>(value);
}
Sas::Sas(psprecomp::Runtime&r,std::shared_ptr<VirtualClock> c,std::shared_ptr<Scheduler>s):rt_(r),clock_(std::move(c)),scheduler_(s){if(!clock_||!s)throw std::invalid_argument("SAS requires clock and scheduler");}
std::uint32_t Sas::initialize(std::uint32_t core,std::uint32_t g,std::uint32_t n,std::uint32_t mode,std::uint32_t rate){
    if(mixing_)return busy;
    if(!core||(core&63)||!rt_.memory().contains(core,64))return bad_addr;
    if(!valid_grain(g))return invalid_grain;
    if(!n||n>32)return invalid_voices;
    if(mode!=0)return invalid_mode;
    if(rate!=44100)return invalid_rate;
    // One hardware-style SAS instance per runtime. A new init resets it.
    core_=psprecomp::GuestMemory::canonical(core);grain_=g;voices_=n;voice_={};effect_type_=-1;dry_on_=true;wet_on_=false;effect_delay_=effect_feedback_=effect_left_=effect_right_=0;reset_effect();return 0;
}
std::uint32_t Sas::check_core(std::uint32_t core)const{if(!core_)return not_init;if(psprecomp::GuestMemory::canonical(core)!=core_)return bad_addr;return mixing_?busy:0;}
std::uint32_t Sas::check_voice(std::uint32_t id)const{return id<voices_?0:invalid_voice;}
std::uint32_t Sas::set_source(std::uint32_t id,std::uint32_t addr,std::uint32_t count,std::uint32_t loop,bool pcm){
    if(auto e=check_voice(id))return e;
    if(!addr||(addr&1))return bad_addr;
    auto &m=rt_.memory();auto &v=voice_[id];
    if(pcm){if(!count||count>65536)return invalid_pcm;auto lp=signed_arg(loop);if(lp< -1||lp>=static_cast<int>(count))return invalid_loop;if(!m.contains(addr,std::size_t(count)*2))return bad_addr;
        std::vector<std::int16_t> data(count);for(unsigned i=0;i<count;++i)data[i]=std::bit_cast<std::int16_t>(m.load16(addr+2*i));v.pcm=std::move(data);v.vag.clear();v.source=Voice::Source::Pcm;v.loop=lp>=0;v.loop_pos=lp>=0?static_cast<unsigned>(lp):0;
    }else{if(!count||count>4*1024*1024||(count&15))return invalid_parameter;if(loop>1)return invalid_loop;if(!m.contains(addr,count))return bad_addr;
        std::vector<std::uint8_t> data(count);m.copy_out(addr,data);
        for(unsigned i=0;i<count;i+=16){unsigned h=data[i],f=data[i+1];if(f==7)break;if((h>>4)>4||(h&15)>12||f>7||f==5)return invalid_parameter;}
        v.vag=std::move(data);v.pcm.clear();v.source=Voice::Source::Vag;v.loop=loop!=0;v.loop_pos=0;
    }
    if(v.active)v.start();
    return 0;
}
std::uint32_t Sas::key(std::uint32_t id,bool on){
    if(auto e=check_voice(id))return e;
    auto &v=voice_[id];
    if(v.paused||v.keyed==on)return voice_paused;
    if(on){if(v.source==Voice::Source::None)return invalid_parameter;v.start();}
    else{v.keyed=false;if(v.envelope)v.stage=Voice::Stage::Release;else v.stop();}return 0;
}
std::uint32_t Sas::set_envelope(std::uint32_t id,std::uint32_t mask,const std::array<std::uint32_t,4>& values,bool mode){
    if(auto e=check_voice(id))return e;
    if(mask&~15u)return invalid_parameter;
    for(unsigned i=0;i<4;++i)if(mask&(1u<<i)){
        if(mode){auto n=values[i];if(n>5||(i==0&&(n&1))||((i==1||i==3)&&!(n&1)))return invalid_curve;}
        else if(values[i]>0x7fffffff)return invalid_adsr_rate;
    }
    auto &v=voice_[id];if(mask)v.envelope=true;
    for(unsigned i=0;i<4;++i)if(mask&(1u<<i)){if(mode)v.modes[i]=values[i];else v.rates[i]=values[i];}
    return 0;
}
std::uint32_t Sas::set_sustain(std::uint32_t id,std::uint32_t h){
    if(auto e=check_voice(id))return e;
    if(h>Voice::max_height)return invalid_parameter;
    auto &v=voice_[id];v.sustain=h;v.envelope=true;return 0;
}
std::uint32_t Sas::simple_envelope(std::uint32_t id,std::uint32_t a,std::uint32_t b){
    if(auto e=check_voice(id))return e;
    if(b&0x2000)return invalid_curve;
    auto &v=voice_[id];v.envelope=true;
    const auto rate7=[](unsigned n,unsigned scale){return n==127?0u:std::max(1u,((7u-(n&3u))<<scale)>>(n>>2));};
    const unsigned decay=(a>>4)&15,sm=(b>>14)&3,release=b&31;
    v.sustain=std::int64_t((a&15)+1)<<26;
    v.modes={a&0x8000?2u:0u,3u,std::array<unsigned,4>{0,1,2,3}[sm],b&32?3u:1u};
    v.rates[0]=rate7((a>>8)&127,26);v.rates[1]=decay?0x80000000u>>decay:0x7fffffffu;
    v.rates[2]=rate7((b>>6)&127,sm==3?24:26);
    v.rates[3]=release==31?0u:(b&32?(release?0x80000000u>>release:0x7fffffffu):(release==30?0x40000000u:release==29?1u:0x10000000u>>release));
    return 0;
}
std::uint32_t Sas::set_noise(std::uint32_t id,std::uint32_t freq){
    if(auto e=check_voice(id))return e;
    if(freq>63)return invalid_noise;
    auto &v=voice_[id];v.noise_freq=freq;v.source=Voice::Source::Noise;v.pcm.clear();v.vag.clear();if(v.active)v.start();return 0;
}
std::uint32_t Sas::volume(std::uint32_t id,std::uint32_t l,std::uint32_t r,std::uint32_t wl,std::uint32_t wr){if(auto e=check_voice(id))return e;if(!valid_volume(l)||!valid_volume(r)||!valid_volume(wl)||!valid_volume(wr))return invalid_volume;auto &v=voice_[id];v.left=signed_arg(l);v.right=signed_arg(r);v.wet_left=signed_arg(wl);v.wet_right=signed_arg(wr);return 0;}
std::uint32_t Sas::pitch(std::uint32_t id,std::uint32_t p){if(auto e=check_voice(id))return e;if(p>0x4000)return invalid_pitch;voice_[id].pitch=p;return 0;}
std::uint32_t Sas::pause(std::uint32_t mask,std::uint32_t on){if(on>1)return invalid_parameter;for(unsigned i=0;i<voices_;++i)if(mask&(1u<<i))voice_[i].paused=on!=0;return 0;}
std::uint32_t Sas::flags(bool paused)const{std::uint32_t out=0;for(unsigned i=0;i<32;++i)if(paused?voice_[i].paused:!voice_[i].active)out|=1u<<i;return out;}
std::uint32_t Sas::grain(std::uint32_t n){if(!valid_grain(n))return invalid_grain;grain_=n;return 0;}
void Sas::reset_effect(){
    // Reference mapping: one delay unit = one millisecond, minimum one.
    // Hardware PSP presets/tap coefficients are not verified.
    delay_line_.assign(effect_type_>=0?(44100u*(effect_delay_+1)+999)/1000:0,{});delay_cursor_=0;
}
std::uint32_t Sas::effect_type(std::uint32_t raw){
    auto t=signed_arg(raw);if(t!=-1&&t!=6&&t!=7)return 0x80420020;
    if(t!=effect_type_){effect_type_=t;reset_effect();}return 0;
}
std::uint32_t Sas::effect_params(std::uint32_t delay,std::uint32_t feedback){
    if(delay>127)return 0x80420022;
    if(feedback>127)return 0x80420021;
    if(delay!=effect_delay_){effect_delay_=delay;reset_effect();}effect_feedback_=feedback;return 0;
}
std::uint32_t Sas::effect_volume(std::uint32_t l,std::uint32_t r){
    if(l>4096||r>4096)return 0x80420023;
    effect_left_=l;effect_right_=r;return 0;
}
void Sas::render(std::uint32_t out,bool with_mix,std::int32_t lvol,std::int32_t rvol){
    auto &m=rt_.memory();for(unsigned i=0;i<grain_;++i){
        std::int64_t l=0,r=0,wl=0,wr=0;
        for(unsigned j=0;j<voices_;++j){auto &v=voice_[j];auto sample=v.step();l+=std::int64_t(sample)*v.left/4096;r+=std::int64_t(sample)*v.right/4096;wl+=std::int64_t(sample)*v.wet_left/4096;wr+=std::int64_t(sample)*v.wet_right/4096;}
        if(!dry_on_)l=r=0;
        if(!delay_line_.empty()){
            auto &tap=delay_line_[delay_cursor_];auto dl=tap[0],dr=tap[1];
            // Echo uses crossed feedback, delay uses independent stereo feedback.
            const auto fl=effect_type_==6?dr:dl,fr=effect_type_==6?dl:dr;
            tap={sat(wl+std::int64_t(fl)*effect_feedback_/128),sat(wr+std::int64_t(fr)*effect_feedback_/128)};
            if(++delay_cursor_==delay_line_.size())delay_cursor_=0;
            if(wet_on_){l+=std::int64_t(dl)*effect_left_/4096;r+=std::int64_t(dr)*effect_right_/4096;}
        }
        auto p=out+i*4;if(with_mix){l+=std::int64_t(std::bit_cast<std::int16_t>(m.load16(p)))*lvol/4096;r+=std::int64_t(std::bit_cast<std::int16_t>(m.load16(p+2)))*rvol/4096;}
        m.store16(p,static_cast<std::uint16_t>(sat(l)));m.store16(p+2,static_cast<std::uint16_t>(sat(r)));
    }
}
std::uint32_t Sas::mix(std::uint32_t out,bool with_mix,std::int32_t l,std::int32_t r){
    if(!out||(out&1)||!rt_.memory().contains(out,std::size_t(grain_)*4))return bad_addr;
    if(l< -4096||l>4096||r< -4096||r>4096)return invalid_volume;
    auto s=scheduler_.lock();if(!s||s->in_interrupt())return cannot_wait;
    if(!s->current()){render(out,with_mix,l,r);return 0;} // explicit host diagnostic path
    auto done=std::make_shared<bool>(false);auto now=clock_->now();auto cost=std::max<std::uint64_t>(1,std::uint64_t(grain_)*voices_/64);if(now>std::numeric_limits<std::uint64_t>::max()-cost)return cannot_wait;
    auto result=s->wait_external(core_,[done]()->std::optional<std::uint32_t>{if(*done)return 0;return {};},false);if(result)return result;
    mixing_=true;s->schedule_event(now+cost,[self=shared_from_this(),done,out,with_mix,l,r](Scheduler&){self->render(out,with_mix,l,r);self->mixing_=false;*done=true;});return 0;
}
void Sas::install_imports(const std::shared_ptr<Sas>&s){
    rt_.register_hle("sceSasCore",0x42778a9f,[s](auto&r,auto&c){auto rate=stack_arg(r,c,0);c.set_gpr(2,rate?s->initialize(c.gpr[4],c.gpr[5],c.gpr[6],c.gpr[7],*rate):bad_addr);});
    auto add=[&](std::uint32_t nid,auto fn){rt_.register_hle("sceSasCore",nid,[s,fn](auto&r,auto&c){auto e=s->check_core(c.gpr[4]);c.set_gpr(2,e?e:fn(*s,r,c));});};
    add(0xa3589d81,[](auto&s,auto&,auto&c){return s.mix(c.gpr[5],false,0,0);});
    add(0x50a14dfc,[](auto&s,auto&,auto&c){return s.mix(c.gpr[5],true,signed_arg(c.gpr[6]),signed_arg(c.gpr[7]));});
    add(0x68a46b95,[](auto&s,auto&,auto&){return s.flags(false);});
    add(0x2c8e6ab3,[](auto&s,auto&,auto&){return s.flags(true);});
    add(0x787d04d5,[](auto&s,auto&,auto&c){return s.pause(c.gpr[5],c.gpr[6]);});
    add(0x99944089,[](auto&s,auto&r,auto&c){auto lp=stack_arg(r,c,0);return lp?s.set_source(c.gpr[5],c.gpr[6],c.gpr[7],*lp,false):bad_addr;});
    add(0xe1cd9561,[](auto&s,auto&r,auto&c){auto lp=stack_arg(r,c,0);return lp?s.set_source(c.gpr[5],c.gpr[6],c.gpr[7],*lp,true):bad_addr;});
    add(0x440ca7d8,[](auto&s,auto&r,auto&c){auto wl=stack_arg(r,c,0),wr=stack_arg(r,c,1);return wl&&wr?s.volume(c.gpr[5],c.gpr[6],c.gpr[7],*wl,*wr):bad_addr;});
    add(0xad84d37f,[](auto&s,auto&,auto&c){return s.pitch(c.gpr[5],c.gpr[6]);});
    add(0xb7660a23,[](auto&s,auto&,auto&c){return s.set_noise(c.gpr[5],c.gpr[6]);});
    const auto envelope_args=[](auto&s,auto&r,auto&c,bool modes){auto d=stack_arg(r,c,0),sustain=stack_arg(r,c,1),release=stack_arg(r,c,2);return d&&sustain&&release?s.set_envelope(c.gpr[5],c.gpr[6],{c.gpr[7],*d,*sustain,*release},modes):bad_addr;};
    add(0x019b25eb,[envelope_args](auto&s,auto&r,auto&c){return envelope_args(s,r,c,false);});
    add(0x9ec3676a,[envelope_args](auto&s,auto&r,auto&c){return envelope_args(s,r,c,true);});
    add(0x5f9529f6,[](auto&s,auto&,auto&c){return s.set_sustain(c.gpr[5],c.gpr[6]);});
    add(0x74ae582a,[](auto&s,auto&,auto&c){auto e=s.check_voice(c.gpr[5]);return e?e:static_cast<std::uint32_t>(s.voice_[c.gpr[5]].height);});
    add(0xcbcd4f79,[](auto&s,auto&,auto&c){return s.simple_envelope(c.gpr[5],c.gpr[6],c.gpr[7]);});
    add(0xf983b186,[](auto&s,auto&,auto&c){s.dry_on_=c.gpr[5]!=0;s.wet_on_=c.gpr[6]!=0;return 0u;});
    add(0xd5a229c9,[](auto&s,auto&,auto&c){return s.effect_volume(c.gpr[5],c.gpr[6]);});
    add(0x33d4ab37,[](auto&s,auto&,auto&c){return s.effect_type(c.gpr[5]);});
    add(0x267a6dd2,[](auto&s,auto&,auto&c){return s.effect_params(c.gpr[5],c.gpr[6]);});
    add(0x76f01aca,[](auto&s,auto&,auto&c){return s.key(c.gpr[5],true);});
    add(0xa0cf2fa4,[](auto&s,auto&,auto&c){return s.key(c.gpr[5],false);});
    add(0xbd11b7c2,[](auto&s,auto&,auto&){return s.grain_;});
    add(0xd1e0a01e,[](auto&s,auto&,auto&c){return s.grain(c.gpr[5]);});
    add(0xe175ef66,[](auto&,auto&,auto&){return 0u;}); // actual configured mixed-mode only
    add(0xe855bf76,[](auto&,auto&,auto&c){return c.gpr[5]==0?0u:invalid_mode;});
}
std::shared_ptr<Sas> install_sas(psprecomp::Runtime&r,const std::shared_ptr<VirtualClock>&c,const std::shared_ptr<Scheduler>&s){auto service=std::make_shared<Sas>(r,c,s);service->install_imports(service);return service;}
}
