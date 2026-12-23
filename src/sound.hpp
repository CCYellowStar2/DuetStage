#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace duet_stage::sound {

struct Settings {
    bool linked=true, followStage=true, followSpeed=true;
    int voice=1, rate=100;
    std::array<int,4> levels{100,100,100,100};
    static constexpr int maxVolume=400;
    int volume=200;
    bool operator==(const Settings&) const = default;
};

inline constexpr std::array<const wchar_t*,9> files{
    L"papaAudio.wav", L"mouthAudio.wav", L"climaxBubble.wav",
    L"light/moan.wav", L"light/oral.wav", L"light/climax.wav",
    L"deep/moan.wav", L"deep/oral.wav", L"deep/climax.wav"
};

enum Channel : size_t { Hit, Wet, Tail, Normal, Oral, Peak, Preview, Count };

inline size_t Media(size_t channel,int voice) {
    return channel>=Normal && voice==2 ? channel+3 : channel;
}

inline float Level(const Settings& settings,size_t channel) {
    if (channel>=Normal && !settings.voice) return 0;
    const auto level=settings.levels[(std::min)(channel,size_t{3})];
    return (level*.01f)*(settings.volume*.01f);
}

inline float VoiceRate(const Settings& settings,double speed) {
    const auto factor=settings.followSpeed ? std::pow(std::clamp(speed,.5,2.),.2) : 1.;
    return static_cast<float>(std::clamp(settings.rate*.01*factor,.68,1.44));
}

struct Cue {
    float gain=.71f;
    bool oral{}, finish{}, analyze{};
    std::array<float,4> beats{};
    size_t count{};
    bool operator==(const Cue&) const = default;

    static Cue Classify(std::string_view phase,bool oralGroup,bool rhythmicGroup=false) {
        if (phase.starts_with("A_") || phase.starts_with("B_")) phase.remove_prefix(2);
        Cue cue;
        cue.oral=oralGroup || phase.starts_with("Oral_") || phase.starts_with("Drink");
        cue.analyze=rhythmicGroup && (phase.starts_with("WLoop") || phase.starts_with("MLoop") ||
                                      phase.starts_with("SLoop"));
        cue.finish=phase.starts_with("Orgasm") || phase.ends_with("_A");
        if (cue.finish) cue.gain=1.f;
        else if (phase.find("Idle")!=phase.npos || phase=="Pull" || phase=="Drop" ||
                 phase.starts_with("Vomit")) cue.gain=0;
        else if (phase.starts_with("SLoop") || phase.starts_with("SF_") || phase.starts_with("SS_"))
            cue.gain=1.f;
        else if (phase=="OLoop" || phase.find("_Start")!=phase.npos ||
                 phase.find("IN_Loop")!=phase.npos || phase=="OUT_Loop")
            cue.gain=.87f;
        return cue;
    }
    // Distances are in centimetres. Start at a maximum so that a trough
    // spanning the loop seam produces only one event.
    void DetectBeats(const std::array<double,64>& distance) {
        count=0;
        std::array<double,64> smooth{};
        const auto n=distance.size();
        for (size_t i=0;i<n;++i) {
            if (!std::isfinite(distance[i]) || distance[i]<0 || distance[i]>400) return;
            smooth[i]=(distance[(i+n-1)%n]+2*distance[i]+distance[(i+1)%n])*.25;
        }
        const auto [low,high]=std::minmax_element(smooth.begin(),smooth.end());
        if (*high-*low<.6) return;
        const double threshold=std::lerp(*low,*high,.35);
        const size_t start=high-smooth.begin();
        size_t minimum=n;
        for (size_t step=1;step<=n && count<beats.size();++step) {
            const auto i=(start+step)%n;
            if (smooth[i]<=threshold) {
                if (minimum==n || smooth[i]<smooth[minimum]) minimum=i;
            } else if (minimum!=n) {
                beats[count++]=static_cast<float>(minimum)/n;
                minimum=n;
            }
        }
    }
    bool Crossed(double before,double after) const {
        for (size_t i=0;i<count;++i) {
            const auto beat=beats[i];
            if (after<before ? beat>before || beat<=after : beat>before && beat<=after) return true;
        }
        return false;
    }
};

// Read the same 16-bit PCM format as the source library. Keep the PCM storage
// alive until the audio worker has destroyed all voices using it.
struct Wave {
    std::vector<int16_t> samples;
    uint32_t hz{};
    uint16_t channels{};
    uint32_t previewStart{}, previewLength{};

    static Wave Load(const std::filesystem::path& path,size_t budget) {
        std::ifstream input(path,std::ios::binary|std::ios::ate);
        const auto length=input.tellg();
        if (length<44 || length>24*1024*1024) return {};
        std::vector<uint8_t> bytes(static_cast<size_t>(length));
        input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(bytes.data()),length)) return {};
        auto tag=[&](size_t pos,const char* text){return std::memcmp(bytes.data()+pos,text,4)==0;};
        auto u32=[&](size_t pos){uint32_t v; std::memcpy(&v,bytes.data()+pos,4); return v;};
        auto u16=[&](size_t pos){uint16_t v; std::memcpy(&v,bytes.data()+pos,2); return v;};
        const size_t end=size_t(u32(4))+8;
        if (!tag(0,"RIFF") || !tag(8,"WAVE") || end>bytes.size()) return {};
        Wave wave;
        size_t offset=0,size=0;
        for (size_t pos=12;pos<end;) {
            if (end-pos<8) return {};
            const size_t chunk=u32(pos+4), start=pos+8;
            const size_t next=start+chunk+(chunk&1);
            if (next>end) return {};
            if (tag(pos,"fmt ")) {
                if (chunk<16 || wave.hz || u16(start)!=1) return {};
                wave.channels=u16(start+2);
                wave.hz=u32(start+4);
                if ((wave.channels!=1 && wave.channels!=2) || wave.hz<8000 || wave.hz>96000 ||
                    u16(start+14)!=16 || u16(start+12)!=wave.channels*2 ||
                    u32(start+8)!=wave.hz*wave.channels*2) return {};
            } else if (tag(pos,"data")) {
                if (offset || chunk>budget) return {};
                offset=start;
                size=chunk;
            }
            pos=next;
        }
        if (!size || !wave.hz || size%(wave.channels*2)) return {};
        wave.samples.resize(size/2);
        std::memcpy(wave.samples.data(),bytes.data()+offset,size);
        const auto frames=static_cast<uint32_t>(wave.samples.size()/wave.channels);
        // Pick a short, audible preview even when the recording begins with silence.
        wave.previewLength=(std::min)(frames,wave.hz*5/2);
        const auto limit=(std::min)(frames-wave.previewLength,wave.hz*4);
        double best=-1;
        for (uint32_t start=0;start<=limit;start+=wave.hz/4) {
            double energy=0;
            for (uint32_t j=0;j<wave.previewLength;j+=23) {
                const double v=wave.samples[(start+j)*wave.channels];
                energy+=v*v;
            }
            if (energy>best) {
                best=energy;
                wave.previewStart=start;
            }
        }
        return wave;
    }
};

struct Bank {
    std::array<Wave,files.size()> waves;
    size_t loaded{};
    static std::shared_ptr<const Bank> Load(const std::filesystem::path& folder) {
        auto bank=std::make_shared<Bank>();
        size_t remaining=96*1024*1024;
        for (size_t i=0;i<files.size();++i) {
            auto& wave=bank->waves[i];
            wave=Wave::Load(folder/files[i],remaining);
            if (wave.samples.empty()) continue;
            remaining-=wave.samples.size()*sizeof(int16_t);
            ++bank->loaded;
        }
        return bank;
    }
};

struct Family {
    size_t group{};
    std::string size;
    uint64_t lead{},partner{};
    bool operator==(const Family&) const = default;
};

struct Frame {
    Family family;
    std::shared_ptr<const Bank> bank;
    Settings settings;
    Cue cue;
    std::array<uint64_t,2> tracks{};
    double seconds{},duration{},speed=1;
    bool playing{};
    uint64_t discontinuity{},previewId{};
    int preview=-1;
    bool operator==(const Frame&) const = default;
};

struct Mix {
    std::array<float,Preview> gain{};
    std::array<float,Preview> rate{1,1,1,1,1,1};
    bool hit{},peak{},tail{};
};

// Use the reported timeline rather than a separate timer for transient sounds.
// Never replay skipped beats after a seek, pause or clip replacement.
struct Sequencer {
    bool playing{},finished{},initialized{},voiced{};
    int voice{};
    std::array<uint64_t,2> tracks{};
    double phase{};
    uint64_t lastHit{}, discontinuity{};

    Mix Step(const Frame& frame,uint64_t now) {
        Mix out;
        const auto& settings=frame.settings;
        const auto& cue=frame.cue;
        if (!settings.linked) {
            *this={};
            return out;
        }
        const bool changed=tracks!=frame.tracks;
        tracks=frame.tracks;
        if (changed) lastHit=0;
        const bool ending=settings.followStage && cue.finish;
        const double position=frame.duration>0 ? std::clamp(frame.seconds/frame.duration,0.,1.) : 0.;
        const double advance=position-phase+(position<phase?1.:0.);
        if (!frame.playing) {
            if (!initialized || changed) finished=ending;
            playing=false;
            initialized=true;
            phase=position;
            discontinuity=frame.discontinuity;
            return out;
        }

        const float gain=settings.followStage ? cue.gain : 1.f;
        out.gain[Hit]=Level(settings,Hit)*gain;
        out.gain[Tail]=Level(settings,Tail);
        if (settings.followStage && !ending && out.gain[Hit]>0 && playing && !changed &&
            frame.discontinuity==discontinuity && advance>0 && advance*frame.duration<.16 &&
            (!lastHit || now-lastHit>=130) && cue.Crossed(phase,position)) {
            out.hit=true;
            lastHit=now;
        }

        // Voice changes can start a fresh vocal, but never duplicate the tail.
        const bool enabled=Level(settings,Peak)>0;
        const bool entry=!initialized || playing || changed;
        out.peak=ending && enabled && entry && (!finished || !voiced || settings.voice!=voice);
        out.tail=out.gain[Tail]>0 && ((ending && !finished && entry) ||
                 (!ending && finished && playing && !changed));
        if (ending) {
            out.gain[Peak]=Level(settings,Peak);
        } else if (settings.followStage && gain>0) {
            if (cue.oral) {
                out.gain[Wet]=Level(settings,Wet)*gain;
                out.gain[Oral]=Level(settings,Oral)*(std::max)(gain,.60f);
            } else out.gain[Normal]=Level(settings,Normal)*(std::max)(gain,.45f);
        }
        initialized=playing=true;
        finished=ending;
        voiced=enabled;
        voice=settings.voice;
        phase=position;
        discontinuity=frame.discontinuity;
        for (size_t channel=Normal;channel<=Peak;++channel)
            out.rate[channel]=VoiceRate(settings,frame.speed);
        if (settings.followSpeed)
            out.rate[Wet]=std::clamp(.88f+.12f*static_cast<float>(frame.speed),.92f,1.12f);
        return out;
    }
};
} // namespace duet_stage::sound
