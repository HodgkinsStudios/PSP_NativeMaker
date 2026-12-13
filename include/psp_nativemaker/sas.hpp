#pragma once
#include "psp_nativemaker/scheduler.hpp"
#include <vector>
namespace psp_nativemaker {
// Serialized SAS reference synthesizer. Voice sample buffers are private
// snapshots; native grain calls write guest memory at a scheduler deadline.
class Sas : public std::enable_shared_from_this<Sas> {
public:
    Sas(psprecomp::Runtime &,std::shared_ptr<VirtualClock>,std::shared_ptr<Scheduler>);
    void install_imports(const std::shared_ptr<Sas>&);
private:
    struct Voice {
        enum class Source {None,Pcm,Vag,Noise};
        Source source=Source::None;
        std::vector<std::int16_t> pcm;
        std::vector<std::uint8_t> vag;
        std::uint32_t loop_pos=0,offset=0,loop_block=0,phase=0,pitch=0x1000;
        std::int32_t left=0x1000,right=0x1000,wet_left=0,wet_right=0;
        bool loop=false,active=false,paused=false,end_block=false,repeat_block=false;
        enum class Stage {Attack,Decay,Sustain,Release};
        static constexpr std::int64_t max_height=0x40000000;
        std::array<std::uint32_t,4> rates{0x40000000,0x40000000,0,0x40000000};
        std::array<unsigned,4> modes{0,1,1,1};
        std::int64_t height=0,sustain=max_height;
        Stage stage=Stage::Attack;
        bool envelope=false,keyed=false;
        std::uint32_t noise_state=1,noise_freq=0,noise_phase=0;
        std::int16_t noise_sample=0;
        std::array<std::int16_t,28> decoded{};
        unsigned sample_index=28;
        std::int32_t history1=0,history2=0;
        std::int16_t current{},next{};bool next_valid=false;
        std::optional<std::int16_t> fetch();
        void start();
        void advance_envelope();
        void stop();
        std::int32_t step();
    };
    psprecomp::Runtime &rt_;
    std::shared_ptr<VirtualClock> clock_;
    std::weak_ptr<Scheduler> scheduler_;
    std::uint32_t core_=0,grain_=0,voices_=0;bool mixing_=false;
    std::array<Voice,32> voice_{};
    // Experimental stereo feedback-delay effect, bounded to 128 ms.
    std::int32_t effect_type_=-1;
    bool dry_on_=true,wet_on_=false;
    unsigned effect_delay_=0,effect_feedback_=0,effect_left_=0,effect_right_=0;
    std::vector<std::array<std::int32_t,2>> delay_line_;
    std::size_t delay_cursor_=0;
    void reset_effect();
    std::uint32_t effect_type(std::uint32_t);
    std::uint32_t effect_params(std::uint32_t,std::uint32_t);
    std::uint32_t effect_volume(std::uint32_t,std::uint32_t);
    std::uint32_t initialize(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t check_core(std::uint32_t)const;
    std::uint32_t check_voice(std::uint32_t)const;
    std::uint32_t set_source(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,bool);
    std::uint32_t key(std::uint32_t,bool);
    std::uint32_t set_envelope(std::uint32_t,std::uint32_t,const std::array<std::uint32_t,4>&,bool);
    std::uint32_t set_sustain(std::uint32_t,std::uint32_t);
    std::uint32_t simple_envelope(std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t set_noise(std::uint32_t,std::uint32_t);
    std::uint32_t volume(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t);
    std::uint32_t pitch(std::uint32_t,std::uint32_t);
    std::uint32_t pause(std::uint32_t,std::uint32_t);
    std::uint32_t flags(bool)const;
    std::uint32_t grain(std::uint32_t);
    std::uint32_t mix(std::uint32_t,bool,std::int32_t,std::int32_t);
    void render(std::uint32_t,bool,std::int32_t,std::int32_t);
};
std::shared_ptr<Sas> install_sas(psprecomp::Runtime &,const std::shared_ptr<VirtualClock>&,const std::shared_ptr<Scheduler>&);
}
