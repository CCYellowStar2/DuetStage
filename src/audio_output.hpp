#pragma once

#include "sound.hpp"
#include <windows.h>
#include <xaudio2.h>
#include <xapofx.h>
#include <wrl/client.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace duet_stage::sound {

struct Lane {
    IXAudio2SourceVoice* source{};
    const Wave* wave{};
    bool started{};
    float gain{};

    void Clear() {
        if (source) source->DestroyVoice();
        *this={};
    }
    bool Queued() const {
        if (!source) return false;
        XAUDIO2_VOICE_STATE state{};
        source->GetState(&state,XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return state.BuffersQueued!=0;
    }
    void Silence(bool pause=false) {
        if (started) source->Stop();
        started=false;
        if (!pause) {
            if (Queued()) source->FlushSourceBuffers();
            gain=0;
        }
    }
    bool Play(IXAudio2& engine,const Wave& clip,float volume,float rate,bool loop,bool trigger,bool preview=false) {
        if (wave!=&clip) Clear();
        if (!loop && !trigger && !Queued()) return true;
        if (!source) {
            WAVEFORMATEX format{WAVE_FORMAT_PCM,clip.channels,clip.hz,clip.hz*clip.channels*2,
                                static_cast<WORD>(2*clip.channels),16,0};
            if (FAILED(engine.CreateSourceVoice(&source,&format))) return false;
            wave=&clip;
        }
        if (trigger || !Queued()) {
            Silence();
            XAUDIO2_BUFFER buffer{};
            buffer.AudioBytes=static_cast<UINT32>(clip.samples.size()*sizeof(int16_t));
            buffer.pAudioData=reinterpret_cast<const BYTE*>(clip.samples.data());
            buffer.Flags=XAUDIO2_END_OF_STREAM;
            if (loop) buffer.LoopCount=XAUDIO2_LOOP_INFINITE;
            if (preview) {
                buffer.PlayBegin=clip.previewStart;
                buffer.PlayLength=clip.previewLength;
            }
            if (FAILED(source->SubmitSourceBuffer(&buffer))) return false;
        }
        gain=volume;
        if (FAILED(source->SetVolume(volume)) || FAILED(source->SetFrequencyRatio(rate))) return false;
        if (!started) started=SUCCEEDED(source->Start());
        return started;
    }
};

class Mixer {
    Microsoft::WRL::ComPtr<IXAudio2> engine;
    IXAudio2MasteringVoice* master{};
    std::array<Lane,Count> lanes{};
    std::shared_ptr<const Bank> bank;
    Family family{};
    bool sceneActive{};
    Sequencer sequencer;
    uint64_t previewId{},lastUpdate{};
    int preview=-1;

    bool Ready() {
        if (master) return true;
        if (FAILED(XAudio2Create(engine.ReleaseAndGetAddressOf()))) return false;
        if (FAILED(engine->CreateMasteringVoice(&master))) return false;
        // Limit the combined output, including simultaneous previews and stage audio.
        Microsoft::WRL::ComPtr<IUnknown> limiter;
        if (FAILED(CreateFX(CLSID_FXMasteringLimiter,limiter.GetAddressOf()))) return false;
        XAUDIO2_VOICE_DETAILS details{};
        master->GetVoiceDetails(&details);
        XAUDIO2_EFFECT_DESCRIPTOR effect{limiter.Get(),TRUE,details.InputChannels};
        XAUDIO2_EFFECT_CHAIN chain{1,&effect};
        return SUCCEEDED(master->SetEffectChain(&chain));
    }
    void ResetScene() {
        for (size_t i=0;i<Preview;++i) lanes[i].Silence();
        sequencer={};
    }
public:
    ~Mixer() { Close(); }
    void Close() {
        for (auto& lane:lanes) lane.Clear();
        if (master) master->DestroyVoice();
        master=nullptr;
        engine.Reset();
        bank.reset();
        preview=-1;
        sequencer={};
    }
    int Audition() const { return preview; }

    bool Render(const Frame& frame,bool foreground,uint64_t now) {
        if (frame.bank!=bank) {
            for (auto& lane:lanes) lane.Clear();
            bank=frame.bank;
            preview=-1;
            sequencer={};
        }
        // Track receipts change on every handoff. Only a new family, cast,
        // size or explicit stop should rewind the looping voices.
        const bool active=frame.settings.linked && frame.tracks[0] && frame.tracks[1];
        if (sceneActive && (!active || family!=frame.family)) ResetScene();
        sceneActive=active;
        if (active) family=frame.family;
        if (!bank || !bank->loaded) return true;
        const auto& settings=frame.settings;
        const bool requested=frame.previewId!=previewId;
        if (requested) {
            previewId=frame.previewId;
            preview=frame.preview;
            lanes[Preview].Silence();
        }
        if (preview>=0) {
            auto& lane=lanes[Preview];
            const auto channel=static_cast<size_t>(preview);
            const auto& wave=bank->waves[Media(channel,settings.voice)];
            const float level=Level(settings,channel);
            if (!foreground || !level || wave.samples.empty() ||
                (!requested && (!lane.Queued() || lane.wave!=&wave))) {
                lane.Silence();
                preview=-1;
            } else if (!Ready() || !lane.Play(*engine.Get(),wave,level,
                       channel>=Normal?VoiceRate(settings,1):1.f,false,requested,true)) return false;
        }
        if (!active) return true;
        if (!foreground || !frame.playing) {
            for (size_t i=0;i<Preview;++i) lanes[i].Silence(i!=Hit && i!=Tail);
            auto paused=frame;
            paused.playing=false;
            sequencer.Step(paused,now);
            return true;
        }

        const auto mix=sequencer.Step(frame,now);
        const float ramp=(std::min)(1.f,float(now-lastUpdate)/85.f);
        lastUpdate=now;
        for (size_t i=0;i<Preview;++i) {
            auto& lane=lanes[i];
            const auto& wave=bank->waves[Media(i,settings.voice)];
            const bool loop=i==Normal || i==Oral || i==Wet;
            const bool trigger=(i==Hit && mix.hit) || (i==Peak && mix.peak) || (i==Tail && mix.tail);
            float target=mix.gain[i]*(preview>=0?.24f:.82f);
            if (loop && Level(settings,i)>0) {
                if (lane.started && lane.wave==&wave)
                    target=std::clamp(target,lane.gain-ramp,lane.gain+ramp);
                else if (!lane.Queued()) target=(std::min)(target,.22f);
            }
            if (target<=0 || wave.samples.empty()) {
                lane.Silence();
                continue;
            }
            if (!loop && !trigger && !lane.Queued()) continue;
            if (!Ready() || !lane.Play(*engine.Get(),wave,target,mix.rate[i],loop,trigger)) return false;
        }
        return true;
    }
};

// All device calls and buffer lifetime changes belong to this worker. The panel
// submits the latest transport snapshot, never a queue of stale beat events.
class Output {
    std::mutex mutex;
    std::condition_variable changed;
    Frame pending;
    bool dirty{},closing{};
    std::thread worker;

    void Run() noexcept {
        const HRESULT apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try {
            Mixer mixer;
            Frame frame;
            uint64_t retry=0;
            for (;;) {
                {
                    std::unique_lock lock(mutex);
                    const auto ready=[&]{return dirty || closing;};
                    if (mixer.Audition()>=0 || (frame.playing && frame.settings.linked))
                        changed.wait_for(lock,std::chrono::milliseconds(20),ready);
                    else changed.wait(lock,ready);
                    if (closing) break;
                    if (dirty) {
                        frame=pending;
                        dirty=false;
                    }
                }
                const auto now=GetTickCount64();
                if (now<retry) continue;
                DWORD pid{};
                GetWindowThreadProcessId(GetForegroundWindow(),&pid);
                if (!mixer.Render(frame,pid==GetCurrentProcessId(),now)) {
                    mixer.Close();
                    retry=now+3000;
                    failed=true;
                } else failed=false;
                audition=mixer.Audition();
            }
        } catch (...) { failed=true; }
        if (SUCCEEDED(apartment)) CoUninitialize();
    }
public:
    std::atomic<int> audition{-1};
    std::atomic<bool> failed{};
    ~Output() { Stop(); }
    void Start() { worker=std::thread([this]{Run();}); }
    void Publish(const Frame& frame) {
        std::lock_guard lock(mutex);
        if (frame==pending) return;
        pending=frame;
        dirty=true;
        changed.notify_one();
    }
    void Stop() {
        if (!worker.joinable()) return;
        {
            std::lock_guard lock(mutex);
            closing=true;
        }
        changed.notify_one();
        worker.join();
    }
};
} // namespace duet_stage::sound
