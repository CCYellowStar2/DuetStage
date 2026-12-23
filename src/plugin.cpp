#include "library.hpp"
#include "panel_frame.hpp"
#include "wardrobe.hpp"
#include "../common/outfit_labels.hpp"
#include "audio_output.hpp"
#include "../CameraDirector/file_picker.hpp"
#include <anomaly/sdk/localization.hpp>
#include <chrono>
#include <format>
#include <memory>
#include <optional>
#include <utility>

namespace duet_stage {
namespace face = anomaly::plugins::face;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Handle = AnomalyGenerationHandleV1;
using FilePicker = camera_director::FilePicker;
enum class LibraryTab { All, Recent, Favorites };
enum class Job {
    idle, clearing, stopForClear, pickingFile, loadingLibrary, stopForLibrary, files, stopForChange, checkCast, stopForCast, catalog, models, restore, fashions, parts, spawn, spawned, anchor, origin, place, verify,
    handoff, actor, select, import, poll, ground, faceMode, tuning, timeline, playback, playbackStatus, status
};
struct Reply {
    uint32_t code{};
    std::array<uint8_t,sizeof(ipc::CatalogPage)> bytes{};
    size_t length{};
    std::unique_ptr<Pair> pair;
    std::unique_ptr<Library> library;
    LibraryError libraryError{};
    std::string badBank;
    Selection selection{};
    template<class T> T As() const {
        T value{};
        if (!ipc::Read({bytes.data(),length}, value)) throw std::runtime_error("Invalid IPC reply");
        return value;
    }
};

struct Stage {
    anomaly::sdk::Localizer localizer;
    Settings settings;
    sound::Output audioOutput;
    sound::Frame lastSound;
    camera::Camera stageCamera;
    surface::Runtime surfaces;
    wardrobe::Runtime wardrobe;
    Handle surfaceCall{};
    ipc::ModelRef surfaceModel{};
    size_t surfaceRole{};
    std::optional<ipc::Actor> surfaceReply;
    std::array<Clock::time_point,2> nextSurfaceQuery{};
    camera::Camera::Anchor placementAnchor{},pendingAnchor{};
    uint64_t inPlaceLead{};
    bool recenter{};
    bool cameraPage{},surfacePage{},stageActive{};
    AnomalyInputSnapshotV1 lastCameraInput{};
    bool audioPage{},audioStopped=true,watchSeeking{};
    int preview=-1;
    uint64_t previewId{},audioSeek{};
    const AnomalyIpcServiceV1* ipc_service{};
    const AnomalySchedulerServiceV1* scheduler{};
    PanelExchange panel;
    uint64_t panelRevision{};
    std::mutex mutex;
    using Action=ipc::TimelineAction;
    Handle watchCall{}, tuningCall{};
    struct ProviderProbe {
        Handle call{};
        Clock::time_point next{};
        std::atomic<int> result{};
        bool ready{}, unavailable{};
        static void ANOMALY_CALL Complete(void* raw,Handle,AnomalyStatusV1 status,AnomalyByteSpanV1) noexcept {
            // Completion can run on the timeout thread. Game owns the handle.
            static_cast<ProviderProbe*>(raw)->result.store(status.code ? -1 : 1,std::memory_order_release);
        }
        void Check(const AnomalyIpcServiceV1& service,ipc::Endpoint endpoint) {
            if (ready) return;
            if (call.id) {
                const auto outcome=result.exchange(0,std::memory_order_acq_rel);
                if (!outcome) return;
                call={};
                ready=outcome>0;
                unavailable=!ready;
                next=Clock::now()+2s;
                return;
            }
            if (Clock::now()<next) return;
            const auto selector=endpoint.Selector();
            if (!Succeeded(service.invoke_async(service.user,&selector,{},Complete,this,&call))) {
                call={};
                unavailable=true;
                next=Clock::now()+2s;
            }
        }
    } studioProbe, poseProbe;

    bool refreshAfterRecovery{};
    void CheckProviders() {
        studioProbe.Check(*ipc_service,ipc::kClearOwned);
        if (opened && studioProbe.unavailable) refreshAfterRecovery=true;
        poseProbe.Check(*ipc_service,ipc::kMotionStatus);
    }
    std::string ProviderMessage(bool studio) const {
        return studio ? localizer.Text("provider.studio","Enable or update Character Studio to use its IPC controls")
                      : localizer.Text("provider.pose","Enable or update Better Pose to use its IPC controls");
    }
    struct TuningReply {
        ipc::TuningResult result{};
        bool success{};
    };
    std::optional<TuningReply> tuningReply;
    std::array<uint64_t,2> tuningReceipts{};
    ipc::TuningResult feedback{};
    Handle faceCall{};
    std::array<uint64_t,2> faceReceipts{};
    std::array<Handle,2> faceActors{};
    Clock::time_point nextFaceQuery{};
    struct FaceReply {
        ipc::FaceStatus controls{};
        bool success{};
    };
    std::optional<FaceReply> faceReply;
    std::optional<ipc::FaceStatus> faceStatus;
    std::optional<SettingsData::Skin> toggledSkin;
    bool faceModeUnavailable{};
    bool faceUnavailable{};
    Clock::time_point nextAnimationTuning{};
    bool tuningPage{}, expressionPage{}, tuningDirty{};
    size_t editRole{}, part{}, joint{};
    bool translateJoint{};
    Clock::time_point nextFeedback{}, lastEdit{};
    std::string lastControl;
    std::optional<ipc::TimelineResult> watchReply;
    Clock::time_point nextWatch{};
    bool watching{}, discardWatch{}, configure{};
    std::optional<double> seek;
    std::map<uint64_t,std::string> modelCodes, modelFashions;
    bool castPanel{}, refreshingAfterClear{};
    std::optional<size_t> removeCast;
    Cast requestedCast;
    size_t castRole{};
    uint32_t castOffset{};
    std::vector<Layout> history;
    std::optional<Reply> reply;
    std::string loading_path;
    std::optional<Reply> pendingLibrary;
    LibraryError readError{};
    std::string failedBank;
    bool retryLibrary{};
    Library library;
    std::optional<Selection> current;
    Selection loading{};
    size_t group{};
    std::string sizeFilter;
    std::array<char,96> query{};
    LibraryTab libraryTab=LibraryTab::All;
    std::vector<std::string> searchTerms;
    std::vector<Selection> recentMatches;
    bool advanced{}, switchAndPlay{};
    std::vector<size_t> matches;
    std::set<size_t> favoriteGroups;
    FilePicker picker;
    std::string preferredMotion;
    std::unique_ptr<Pair> pair;
    struct Preload {
        std::filesystem::path directory;
        Json skeleton;
        Motion motion;
        Selection selection{};
        std::array<uint64_t,2> source{}, receipts{};
        std::unique_ptr<Pair> clips;
        std::atomic_bool reading{};
        Handle call{};
        std::optional<uint64_t> reply;
        bool failed{};
    } preload;
    std::array<uint64_t,2> preparedRequests{};
    // Retain the outgoing pair until BetterPose confirms both prepared tracks.
    std::unique_ptr<Pair> outgoingPair;
    Selection outgoingSelection{};
    bool restorePlacementForRepeat{}, waitingForNext{};
    Layout outgoingLayout;
    std::string outgoingKey;
    std::vector<Layout> outgoingHistory;
    std::optional<ipc::GroundResult> outgoingGround;
    std::vector<ipc::StudioModel> models, scanning;
    std::vector<ipc::CatalogEntry> catalog;
    uint64_t catalogGeneration{}, lead{}, partner{}, receipt{};
    ipc::SpawnReceipt spawnReceipt{};
    size_t restoring{};
    ipc::Actor actor{};
    std::optional<size_t> picking, dressing, partEditor;
    struct Outfit {
        ipc::ModelRef model{};
        std::string body;
        std::vector<ipc::PartEntry> entries;
        std::vector<std::string> labels;
        bool failed{};
    };
    std::array<Outfit,2> outfits;
    ipc::PartsRequest partsRequest{};
    size_t partsRole{};
    bool editingParts{}, restoringParts{};
    std::array<bool,2> changeFashion{}, changeCharacter{};
    uint64_t retiredId{};
    std::vector<std::string> options;
    std::string fashionCharacter, currentFashion;
    std::array<char,96> filter{};
    bool automatic{};
    ipc::StudioPlacement expected{};
    ipc::MotionStatus status{};
    Job job{};
    Handle call{};
    Clock::time_point next{}, deadline{};
    bool sized{}, opened{};
    std::array<bool,2> imported{};
    std::array<uint64_t,2> trackRequests{};
    std::array<std::string,2> importedMotions;
    Action timelineAction{};
    std::optional<ipc::GroundResult> ground;
    bool startAfterGround{};
    size_t role{};
    bool confirmReplace{}, replaceRequested{}, playAfterImport{};
    ipc::PlaybackAction requestedAction{};
    std::string message;

    void Deliver(Reply result) {
        std::scoped_lock lock(mutex);
        reply.emplace(std::move(result));
    }
    static void ANOMALY_CALL Read(void* raw, Handle) noexcept {
        auto& c = *static_cast<Stage*>(raw);
        Reply result;
        try {
            result.pair=std::make_unique<Pair>(c.library.Read(c.loading));
        }
        catch (LibraryError error) { result.libraryError=error; }
        catch (...) { result.libraryError=LibraryError::corrupt; }
        c.Deliver(std::move(result));
    }
    static void ANOMALY_CALL ReadLibrary(void* raw, Handle) noexcept {
        auto& c=*static_cast<Stage*>(raw);
        Reply result;
        try {
            result.library=std::make_unique<Library>(Library::Load(c.loading_path));
            result.pair=result.library->Open(c.preferredMotion,result.selection);
        } catch (LibraryError error) {
            result.libraryError=error;
            if (result.library) result.badBank=result.library->firstBadBank;
        } catch (...) { result.libraryError=LibraryError::invalid; }
        c.Deliver(std::move(result));
    }
    static void ANOMALY_CALL Done(void* raw, Handle, AnomalyStatusV1 code, AnomalyByteSpanV1 data) noexcept {
        Reply result;
        result.code = code.code;
        if (data.size > result.bytes.size() || (data.size && !data.data))
            result.code = ANOMALY_STATUS_V1_FAILED;
        else if (data.size) {
            std::memcpy(result.bytes.data(), data.data, data.size);
            result.length = data.size;
        }
        static_cast<Stage*>(raw)->Deliver(std::move(result));
    }
    void RestoreSelection() {
        pair=std::move(outgoingPair);
        current=outgoingSelection;
        settings.motion=library.Get(*current).id;
        settings.layout=std::move(outgoingLayout);
        settings.layoutKey=std::move(outgoingKey);
        history=std::move(outgoingHistory);
        ground=outgoingGround;
        settings.switching=false;
        ++panelRevision;
        group=current->group;
        sizeFilter=library.Get(*current).size;
    }
    bool CommitSelection() {
        if (!settings.switching) return true;
        settings.switching=false;
        outgoingPair.reset();
        outgoingHistory.clear();
        return settings.Save();
    }
    void Finish(std::string text) {
        if (outgoingPair) {
            RestoreSelection();
            // A fallback import may have already replaced one role.
            if (importedMotions[0]!=settings.motion || importedMotions[1]!=settings.motion)
                ClearProgress();
        }
        if (call.id && ipc_service && ipc_service->cancel)
            static_cast<void>(ipc_service->cancel(ipc_service->user,call));
        call = {};
        job = Job::idle;
        refreshingAfterClear=false;
        recenter=false;
        preparedRequests={};
        outgoingPair.reset();
        restorePlacementForRepeat=false;
        if (!confirmReplace) automatic=false;
        message = std::move(text);
        receipt = 0;
    }
    bool RetryAvailable() const {
        const std::array keys{
            "error.spawn","error.import","error.timeline","error.target","error.timeout",
            "error.skeleton","error.play","error.reply","parts.error"
        };
        for (const auto key:keys)
            if (message==localizer.Text(key,"")) return true;
        return false;
    }
    void RetryLastError() {
        const auto parts_error=localizer.Text("parts.error","Could not update accessories. Refresh the model and retry.");
        if (message==parts_error) {
            RequestParts(partsRole);
            return;
        }
        const auto timeline_error=localizer.Text("error.timeline","Timeline unavailable. Reload the duet");
        const auto play_error=localizer.Text("error.play","Playback did not start. Retry Play duet");
        if (message==timeline_error || message==play_error) {
            if (HasPair()) Timeline(Action::restart);
            else PreparePair();
            return;
        }
        if (HasPair() && current) {
            automatic=true;
            PreparePair();
        } else RefreshModels();
    }
    void Send(Job task, ipc::Endpoint endpoint, AnomalyByteSpanV1 data = {}) {
        const auto selector = endpoint.Selector();
        job = task;
        const auto result=ipc_service->invoke_async(ipc_service->user,&selector,data,Done,this,&call);
        if (!Succeeded(result)) {
            const bool missing=result.reserved==ANOMALY_IPC_ERROR_V1_PROVIDER_MISSING ||
                result.reserved==ANOMALY_IPC_ERROR_V1_VERSION_MISMATCH ||
                result.reserved==ANOMALY_IPC_ERROR_V1_SCHEMA_MISMATCH;
            Finish(missing ? ProviderMessage(std::string_view(endpoint.id).starts_with("anomaly.character-studio."))
                           : localizer.Text("error.provider","Check that the corresponding plugin is enabled and supports IPC"));
        }
    }
    template<class T> void Submit(Job task, ipc::Endpoint endpoint, const T& value) {
        Send(task,endpoint,{reinterpret_cast<const uint8_t*>(&value),sizeof(value)});
    }
    ipc::StudioModel* Find(uint64_t id) {
        for (auto& m : models) if (m.id==id) return &m;
        return nullptr;
    }
    std::string CharacterCode(size_t index) const {
        const auto& selected=settings.codes[index];
        if (!selected.empty()) return selected;
        const auto it=modelCodes.find(index ? partner : lead);
        return it==modelCodes.end() ? std::string{} : it->second;
    }
    Expression CharacterExpression(size_t index) const {
        const auto it=settings.characterExpressions.find(CharacterCode(index));
        return it==settings.characterExpressions.end() ? Expression{} : it->second;
    }
    bool HasExpressionOverride(size_t index) const {
        const auto it=settings.placements.find(settings.layoutKey);
        return it!=settings.placements.end() && it->second.expressionOverrides[index];
    }
    std::string PlacementKey(const Library& source, Selection selection) const {
        const std::array codes{CharacterCode(0),CharacterCode(1)};
        if (codes[0].empty() || codes[1].empty()) return {};
        const auto& row=source.groups.at(selection.group);
        // Use a stable entry id. Different groups can have identical display names.
        const auto key=Json::array({codes[0],codes[1],row.items.front().id,source.Get(selection).size}).dump();
        return key.size()<=256?key:"";
    }
    Layout SavedLayout(const Layout& source) const {
        const auto it=settings.placements.find(settings.layoutKey);
        auto layout=source;
        if (it!=settings.placements.end()) {
            layout=it->second;
            layout.forward+=source.forward;
        }
        for (size_t i=0;i<2;++i) {
            if (!layout.expressionOverrides[i]) layout.SetExpression(i,CharacterExpression(i));
        }
        layout.expressionOverrides={};
        return layout;
    }
    void SwitchLayout(const Library& source,Selection selection,const Layout& initial,bool keepDraft=false) {
        const auto key=PlacementKey(source,selection);
        if (!key.empty() && settings.layoutKey==key && pair) {
            const double difference=initial.forward-pair->layout.forward;
            settings.layout.forward+=difference;
            for (auto& previous:history) previous.forward+=difference;
            return;
        }
        history.clear();
        lastControl.clear();
        const bool resume=keepDraft && (settings.layoutKey.empty() || settings.layoutKey==key);
        const bool resolvingCodes=settings.layoutKey.empty() && !key.empty();
        settings.layoutKey=key;
        if (!resume) settings.layout=SavedLayout(initial);
        else if (resolvingCodes) {
            const auto saved=SavedLayout(initial);
            for (size_t i=0;i<2;++i)
                if (HasExpressionOverride(i) || settings.layout.GetExpression(i)==Expression{})
                    settings.layout.SetExpression(i,saved.GetExpression(i));
        }
    }
    void Record(const Layout& before,const std::string& control={}) {
        if (before==settings.layout) return;
        const auto now=Clock::now();
        if (control.empty() || history.empty() || control!=lastControl || now-lastEdit>350ms) {
            if (history.size()>=32) history.erase(history.begin());
            history.push_back(before);
        }
        lastEdit=now;
        lastControl=control;
        if (!before.SamePlacement(settings.layout)) ground.reset();
    }
    void Remember() {
        if (settings.layoutKey.empty()) return;
        if (!settings.placements.contains(settings.layoutKey) && settings.placements.size()>=1024) {
            message=localizer.Text("placement.full","Up to 1024 placements can be saved");
            return;
        }
        auto offset=settings.layout;
        offset.forward-=pair->layout.forward;
        for (size_t i=0;i<2;++i) {
            offset.expressionOverrides[i]=HasExpressionOverride(i) || offset.GetExpression(i)!=CharacterExpression(i);
            if (!offset.expressionOverrides[i]) offset.SetExpression(i,{});
        }
        SavePlacement(offset,localizer.Text("placement.saved","Saved placement and pose for this cast, group and size"));
    }
    bool SavePlacement(Layout offset,const std::string& success) {
        auto [it,inserted]=settings.placements.try_emplace(settings.layoutKey);
        std::swap(it->second,offset);
        if (settings.Save()) {
            lastControl.clear();
            message=success;
            return true;
        } else {
            if (inserted) settings.placements.erase(it);
            else it->second=offset;
            message=localizer.Text("error.save","Could not queue settings");
            return false;
        }
    }
    bool HasPair() const {
        return trackRequests[0] && trackRequests[1] && !Pending(0) && !Pending(1) && current && pair;
    }
    bool HasAnimation() const {
        const auto& animations=settings.layout.animations;
        return animations[0].sequence || animations[1].sequence;
    }
    bool FacesReady() const {
        // Morph support belongs to the two models, even when both motion ids change.
        return faceStatus && faceActors[0].id && faceActors[1].id &&
               camera_director::Same(faceActors[0],stageCamera.actors[0]) &&
               camera_director::Same(faceActors[1],stageCamera.actors[1]);
    }
    double BodyPhase() const {
        return status.duration>0 ? std::clamp(status.seconds/status.duration,0.0,1.0) : 0.0;
    }
    bool FollowingBody() const {
        return std::any_of(settings.layout.animations.begin(),settings.layout.animations.end(),
            [](const auto& animation) { return animation.Running() && animation.followBody; });
    }
    void SetBodyPosition(double seconds,double duration) {
        const auto previous=BodyPhase();
        status.seconds=seconds;
        status.duration=duration;
        if (FollowingBody() && BodyPhase()!=previous) tuningDirty=true;
    }
    ipc::PairTuning ActiveTuning(Clock::time_point now) const {
        auto result=settings.layout.tuning;
        // Scale only the outgoing sample so edits, frozen frames and saved presets
        // keep their original weights even if the strength is zero or clipped.
        for (size_t i=0;i<result.size();++i) {
            auto& values=result[i].expressions;
            const auto& animation=settings.layout.animations[i];
            if (animation.sequence && FacesReady())
                values=animation.Sample(faceStatus->supported[i],now,BodyPhase());
            const float scale=settings.layout.expressionStrength[i]/100.f;
            if (scale!=1.f)
                for (auto& value:values) value=std::clamp(value*scale,0.f,100.f);
        }
        return result;
    }
    ipc::TimelineRequest TimelineCommand(Action action) const {
        uint32_t passes=settings.mode==Mode::loop?0:1;
        if (settings.mode==Mode::chain) {
            const auto route=library.groups[current->group].Next(current->item);
            passes=route.next ? (waitingForNext ? 1u : route.repeats) : 0;
        }
        return {trackRequests,action,passes,settings.speed,seek.value_or(0)};
    }
    void StopWatching() {
        if (watchCall.id && ipc_service)
            static_cast<void>(ipc_service->cancel(ipc_service->user,watchCall));
        watchCall={};
        watching=false;
        discardWatch=true;
        configure=false;
        seek.reset();
    }
    void Timeline(Action action) {
        StopWatching();
        if (action==Action::stop || action==Action::restart) waitingForNext=false;
        if (action==Action::stop) stageActive=false;
        if (action==Action::stop || action==Action::restart) audioStopped=true;
        timelineAction=action;
        Submit(Job::timeline,ipc::kTimeline,TimelineCommand(action));
    }
    static void ANOMALY_CALL Watched(void* raw,Handle,AnomalyStatusV1 result,AnomalyByteSpanV1 bytes) noexcept {
        auto& stage=*static_cast<Stage*>(raw);
        ipc::TimelineResult state{};
        if (result.code || !ipc::Read(bytes,state)) state={};
        std::scoped_lock lock(stage.mutex);
        stage.watchReply=state;
    }
    void SyncTimeline(const ipc::TimelineResult& state) {
        SetBodyPosition(state.seconds,state.duration);
        status.external_target=status.loaded=1;
        status.playing=state.playing;
        watching=state.playing!=0;
        if (watching) {
            stageActive=true;
            audioStopped=false;
        } else if (state.ended) {
            stageActive=false;
            audioStopped=true;
        }
    }
    // Keep progress requests independent of the foreground job. Coalesce drag
    // events and ignore an older reply after a command or a target change.
    void Watch() {
        if (job!=Job::idle || !HasPair() || confirmReplace) return;
        if (watchCall.id) {
            std::optional<ipc::TimelineResult> result;
            {
                std::scoped_lock lock(mutex);
                result.swap(watchReply);
            }
            if (!result) return;
            watchCall={};
            if (!discardWatch && !seek && !configure) {
                if (!(result->duration>0)) {
                    StopWatching();
                    stageActive=false;
                    message=localizer.Text("error.timeline","Timeline unavailable. Reload the duet");
                    return;
                }
                const bool wasPlaying=watching;
                if (watchSeeking) ++audioSeek;
                SyncTimeline(*result);
                if (wasPlaying && result->ended) {
                    const auto route=library.groups[current->group].Next(current->item);
                    if (settings.mode==Mode::chain && route.next) {
                        stageActive=true;
                        AdvanceChain({current->group,*route.next});
                        return;
                    }
                    message=localizer.Text("status.ended","Playback finished");
                }
            }
        }
        if (!seek && !configure && (!watching || Clock::now()<nextWatch)) return;
        watchSeeking=seek.has_value();
        const auto request=TimelineCommand(seek?Action::seek:configure?Action::configure:Action::query);
        const auto selector=ipc::kTimeline.Selector();
        discardWatch=false;
        if (!Succeeded(ipc_service->invoke_async(ipc_service->user,&selector,
                {reinterpret_cast<const uint8_t*>(&request),sizeof(request)},Watched,this,&watchCall))) {
            StopWatching();
            stageActive=false;
            message=localizer.Text("error.timeline","Timeline unavailable. Reload the duet");
            return;
        }
        seek.reset();
        configure=false;
        const bool rhythm=settings.audio.linked && settings.audio.followStage && pair->audio.count;
        nextWatch=Clock::now()+(settings.mode==Mode::chain || FollowingBody() || rhythm ? 16ms : 40ms);
    }
    static void ANOMALY_CALL Tuned(void* raw,Handle,AnomalyStatusV1 status,AnomalyByteSpanV1 data) noexcept {
        auto& stage=*static_cast<Stage*>(raw);
        TuningReply result{};
        result.success=!status.code && ipc::Read(data,result.result);
        std::lock_guard lock(stage.mutex);
        stage.tuningReply=result;
    }
    static void ANOMALY_CALL FaceRead(void* raw,Handle,AnomalyStatusV1 status,AnomalyByteSpanV1 data) noexcept {
        auto& stage=*static_cast<Stage*>(raw);
        FaceReply result{};
        result.success=!status.code && ipc::Read(data,result.controls);
        std::lock_guard lock(stage.mutex);
        stage.faceReply=result;
    }
    SettingsData::Skin FaceSkin(size_t index) const {
        const auto id=index?partner:lead;
        const auto code=modelCodes.find(id);
        const auto fashion=modelFashions.find(id);
        if (code==modelCodes.end() || fashion==modelFashions.end()) return {};
        return {code->second,fashion->second};
    }
    void BeginTuning() {
        Submit(Job::tuning,ipc::kTuning,ipc::TuningRequest{trackRequests,ActiveTuning(Clock::now())});
    }
    void SetFaceMode(std::optional<SettingsData::Skin> toggle={}) {
        ipc::FaceModeRequest request{trackRequests};
        for (size_t i=0;i<2;++i) {
            const auto skin=FaceSkin(i);
            bool enabled=settings.boneFaces.contains(skin);
            if (toggle && *toggle==skin) enabled=!enabled;
            request.bones_only[i]=enabled;
        }
        if (!toggle && !request.bones_only[0] && !request.bones_only[1]) {
            faceModeUnavailable=false;
            BeginTuning();
            return;
        }
        toggledSkin=std::move(toggle);
        faceReceipts={}; // Ignore status responses sent before this change.
        job=Job::faceMode;
        const auto selector=ipc::kFaceMode.Selector();
        if (!Succeeded(ipc_service->invoke_async(ipc_service->user,&selector,
                {reinterpret_cast<const uint8_t*>(&request),sizeof(request)},Done,this,&call)))
            CompleteFaceMode(nullptr);
    }
    void CompleteFaceMode(const ipc::FaceStatus* result) {
        faceModeUnavailable=!result;
        if (result) {
            faceActors=stageCamera.actors;
            faceStatus=*result;
            faceUnavailable=false;
            nextFaceQuery={};
        }
        if (!toggledSkin) {
            // Older providers can still play with their native-first routing.
            BeginTuning();
            return;
        }
        const auto skin=*toggledSkin;
        toggledSkin.reset();
        if (!result) {
            Finish(ProviderMessage(false));
            return;
        }
        if (!settings.boneFaces.erase(skin)) settings.boneFaces.insert(skin);
        tuningDirty=true;
        Finish(settings.Save()?std::string{}:localizer.Text("error.save","Could not queue settings"));
    }
    void CheckFaces() {
        if (faceCall.id) {
            std::lock_guard lock(mutex);
            if (!faceReply) return;
            if (faceReceipts==trackRequests) {
                if (faceReply->success && HasAnimation() &&
                    (!FacesReady() || faceStatus->supported!=faceReply->controls.supported))
                    tuningDirty=true;
                if (faceReply->success) {
                    faceActors=stageCamera.actors;
                    faceStatus=faceReply->controls;
                }
                faceUnavailable=!faceReply->success && !FacesReady();
            }
            faceReply.reset();
            faceCall={};
        }
        if ((!expressionPage && !HasAnimation()) || job!=Job::idle || !HasPair() || confirmReplace ||
            Clock::now()<nextFaceQuery) return;
        if (!FacesReady()) faceStatus.reset();
        faceReceipts=trackRequests;
        const ipc::FaceQuery request{trackRequests};
        const auto selector=ipc::kFaceStatus.Selector();
        nextFaceQuery=Clock::now()+500ms;
        if (!Succeeded(ipc_service->invoke_async(ipc_service->user,&selector,
                {reinterpret_cast<const uint8_t*>(&request),sizeof(request)},FaceRead,this,&faceCall)))
            faceUnavailable=!FacesReady();
    }
    void TuneLive() {
        if (tuningCall.id) {
            std::optional<TuningReply> result;
            {
                std::lock_guard lock(mutex);
                result.swap(tuningReply);
            }
            if (!result) return;
            tuningCall={};
            if (trackRequests==tuningReceipts && HasPair() && !tuningDirty) {
                if (!result->success) {
                    message=localizer.Text("error.tuning","Tracks changed. Play the duet again to apply adjustments");
                    nextFeedback=Clock::time_point::max();
                    nextAnimationTuning=Clock::now()+500ms;
                    return;
                }
                // The response includes the previous frame's reach even on writes.
                feedback=result->result;
            }
        }
        if (!HasPair() || job!=Job::idle || confirmReplace) return;
        const auto now=Clock::now();
        const auto& animations=settings.layout.animations;
        const bool animationDue=FacesReady() && now>=nextAnimationTuning &&
            std::any_of(animations.begin(),animations.end(),
                [](const auto& animation) { return animation.Running() && !animation.followBody; });
        if (!tuningDirty && !animationDue && (!tuningPage || part>=4 || joint!=0 || now<nextFeedback ||
            settings.layout.tuning[editRole].targets[part]==std::array<float,3>{})) return;

        const auto selector=ipc::kTuning.Selector();
        const bool queryingTuning=!tuningDirty && !animationDue;
        tuningReceipts=trackRequests;
        const ipc::TuningRequest request{trackRequests,ActiveTuning(now),queryingTuning?1u:0u};
        nextFeedback=now+(queryingTuning?220ms:40ms);
        if (!queryingTuning) nextAnimationTuning=now+16ms;
        tuningDirty=false;
        if (!Succeeded(ipc_service->invoke_async(ipc_service->user,&selector,
                {reinterpret_cast<const uint8_t*>(&request),sizeof(request)},Tuned,this,&tuningCall))) {
            message=localizer.Text("error.tuning","Tracks changed. Play the duet again to apply adjustments");
            nextFeedback=Clock::time_point::max();
            nextAnimationTuning=Clock::now()+500ms;
        }
    }
    static void ANOMALY_CALL ReadAhead(void* raw,Handle) noexcept {
        auto& cache=*static_cast<Preload*>(raw);
        try {
            cache.clips=std::make_unique<Pair>(Library::ReadMotion(cache.directory,cache.skeleton,cache.motion));
        } catch (...) { cache.failed=true; }
        cache.reading.store(false,std::memory_order_release);
    }
    static void ANOMALY_CALL Prepared(void* raw,Handle,AnomalyStatusV1 status,AnomalyByteSpanV1 bytes) noexcept {
        auto& stage=*static_cast<Stage*>(raw);
        ipc::ImportReceipt prepared{};
        std::scoped_lock lock(stage.mutex);
        stage.preload.reply=!status.code && ipc::Read(bytes,prepared) ? prepared.request_id : 0;
    }
    bool MatchesPreload(Selection selection) const {
        return preload.source==trackRequests && preload.selection==selection &&
               preload.directory==library.directory && preload.motion.id==library.Get(selection).id;
    }
    void PrefetchMotion() {
        auto& cache=preload;
        if (cache.reading.load(std::memory_order_acquire)) return;
        if (cache.call.id) {
            std::scoped_lock lock(mutex);
            if (!cache.reply) return;
            if (!*cache.reply) cache.failed=true;
            else cache.receipts[cache.receipts[0]?1:0]=*cache.reply;
            cache.reply.reset();
            cache.call={};
        }
        if (job!=Job::idle || !watching) return;
        if (settings.mode!=Mode::chain || !HasPair() || !scheduler) return;
        const auto route=library.groups[current->group].Next(current->item);
        if (!route.next) return;
        const Selection selection{current->group,*route.next};
        if (!MatchesPreload(selection)) {
            // A worker uses only its own snapshot. Opening another library cannot
            // invalidate the file path, skeleton or bank metadata under it.
            cache.directory=library.directory;
            cache.motion=library.Get(selection);
            cache.skeleton=library.skeleton;
            cache.selection=selection;
            cache.source=trackRequests;
            cache.receipts={};
            cache.clips.reset();
            cache.failed=false;
            cache.reading.store(true,std::memory_order_release);
            Handle task{};
            if (!Succeeded(scheduler->schedule(scheduler->user,0,ReadAhead,&cache,&task))) {
                cache.reading=false;
                cache.failed=true;
            }
            return;
        }
        if (cache.failed || !cache.clips || cache.receipts[1]) return;
        const size_t index=cache.receipts[0]?1:0;
        const auto& clip=cache.clips->clips[index];
        const ipc::PrepareClip header{trackRequests[index],index};
        std::vector<uint8_t> payload(sizeof(header)+clip.size());
        std::memcpy(payload.data(),&header,sizeof(header));
        std::memcpy(payload.data()+sizeof(header),clip.data(),clip.size());
        const auto selector=ipc::kPrepareClip.Selector();
        if (!Succeeded(ipc_service->invoke_async(ipc_service->user,&selector,
                {payload.data(),payload.size()},Prepared,this,&cache.call))) cache.failed=true;
    }
    void RepeatUntilReady() {
        // The original repeat budget already elapsed. Retry at the next
        // boundary, keeping pause, stop and live adjustments available.
        StopWatching();
        stageActive=true;
        audioStopped=true;
        timelineAction=Action::restart;
        waitingForNext=true;
        Submit(Job::timeline,ipc::kTimeline,TimelineCommand(Action::restart));
    }
    void AdvanceChain(Selection selection) {
        const bool reading=preload.reading.load(std::memory_order_acquire);
        const bool samePreload=MatchesPreload(selection);
        if (reading || (scheduler && !samePreload) ||
            (samePreload && !preload.failed && !preload.receipts[1])) {
            RepeatUntilReady();
            return;
        }
        if (!samePreload || !preload.clips) {
            OpenMotion(selection,true);
            return;
        }
        loading=selection;
        switchAndPlay=true;
        readError=LibraryError::none;
        if (preload.receipts[1]) preparedRequests=preload.receipts;
        Reply ready;
        ready.pair=std::move(preload.clips);
        job=Job::files;
        Receive(std::move(ready));
    }
    void StartHandoff() {
        auto command=TimelineCommand(Action::restart);
        command.requests=preparedRequests;
        SetBodyPosition(0,pair->duration);
        const ipc::Handoff handoff{{trackRequests,settings.layout.height,settings.groundTrim,settings.autoGround?1u:0u},
                                   command,ActiveTuning(Clock::now())};
        Submit(Job::handoff,ipc::kHandoff,handoff);
    }
    void OpenMotion(Selection selection, bool play=false) {
        readError=LibraryError::none;
        loading=selection;
        switchAndPlay=play;
        ScheduleRead(Job::files,Read);
    }
    void ScheduleRead(Job taskKind,AnomalyTaskCallbackV1 callback) {
        job=taskKind;
        Handle task{};
        if (!Succeeded(scheduler->schedule(scheduler->user,0,callback,this,&task)))
            Finish(localizer.Text("error.schedule","Could not schedule file loading"));
    }
    void PickLibrary() {
        const auto title=localizer.Text("pick.library","Choose a motion library (library.json)");
        std::string initial=settings.library.empty()?"library.json":settings.library;
        try {
            picker.Open(FilePicker::Kind::import_route,std::move(initial),title,
                        localizer.Text("pick.filter","JSON files"));
            job=Job::pickingFile;
            SyncSound();
        } catch (...) {
            Finish(localizer.Text("error.picker","Could not open the Windows file picker"));
        }
    }
    void FileChosen(FilePicker::Result result) {
        if (result.failed) {
            Finish(localizer.Text("error.picker","Could not open the Windows file picker"));
            return;
        }
        if (result.path.empty()) {
            job=Job::idle;
            return;
        }
        if (result.path.size()>1023) {
            Finish(localizer.Text("error.path_length","Choose a shorter file path"));
            return;
        }
        OpenLibrary(std::move(result.path));
    }
    void OpenLibrary(std::string path) {
        readError=LibraryError::none;
        loading_path=std::move(path);
        preferredMotion=settings.motion;
        ScheduleRead(Job::loadingLibrary,ReadLibrary);
    }
    std::string ReadFailure() const {
        if (retryLibrary && readError==LibraryError::missing)
            return localizer.Text("library.missing","Library index not found. Restore the file or select another library.");
        if (readError==LibraryError::version)
            return localizer.Text("library.version","Unsupported library or skeleton version. Use version 1.");
        if (readError==LibraryError::invalid)
            return localizer.Text("library.invalid","Invalid library index or skeleton. Check library.json.");
        if (readError==LibraryError::unavailable)
            return localizer.Format("library.unavailable","No motion can be opened. Check {0} first.",
                std::array<std::string_view,1>{failedBank});
        const auto& item=library.Get(loading);
        const auto file=std::to_string(item.bank)+".bin";
        const auto reason=readError==LibraryError::missing?localizer.Text("bank.missing","missing or unreadable"):
            readError==LibraryError::incomplete?localizer.Text("bank.short","incomplete"):
            localizer.Text("bank.corrupt","invalid frame data");
        return localizer.Format("bank.failed","{0} / {1} ({2})  {3}",
            std::array<std::string_view,4>{library.groups[loading.group].name,item.name,file,reason});
    }
    void ApplyLibrary(Reply result) {
        const auto& item=result.library->Get(result.selection);
        auto oldPath=std::exchange(settings.library,loading_path);
        auto oldMotion=std::exchange(settings.motion,item.id);
        const auto oldLayout=settings.layout;
        const auto oldKey=settings.layoutKey;
        SwitchLayout(*result.library,result.selection,result.pair->layout,oldMotion==item.id);
        if ((oldPath!=settings.library || oldMotion!=item.id) && !settings.Save()) {
            settings.library=std::move(oldPath);
            settings.motion=std::move(oldMotion);
            settings.layout=oldLayout;
            settings.layoutKey=oldKey;
            Finish(localizer.Text("error.save","Could not queue settings"));
            return;
        }
        Preview(-1);
        ++panelRevision;
        library=std::move(*result.library);
        pair=std::move(result.pair);
        current=result.selection;
        group=current->group;
        sizeFilter=library.Get(*current).size;
        query.fill(0);
        libraryTab=LibraryTab::All;
        FilterGroups();
        advanced=tuningPage=expressionPage=audioPage=cameraPage=surfacePage=false;
        ClearProgress();
        const auto count=std::to_string(library.count);
        Finish(localizer.Format("library.loaded","Loaded {0} motion entries",std::array<std::string_view,1>{count}));
        if (catalog.empty()) RefreshModels();
    }
    void ClearStage() {
        castPanel=false;
        removeCast.reset();
        picking.reset();
        dressing.reset();
        partEditor.reset();
        confirmReplace=false;
        automatic=false;
        StopWatching();
        stageActive=false;
        lastCameraInput={};
        audioStopped=true;
        Preview(-1);
        SyncSound();
        // Only stop tracks identified by both stage receipts. A stale timeline
        // must not prevent Studio from removing its stage-owned models.
        if (trackRequests[0] && trackRequests[1] && pair && current) {
            Submit(Job::stopForClear,ipc::kTimeline,TimelineCommand(Action::stop));
            if (job==Job::stopForClear) return;
        }
        Send(Job::clearing,ipc::kClearOwned);
    }
    void RefreshModels() {
        picking.reset();
        dressing.reset();
        partEditor.reset();
        outfits={};
        confirmReplace=false;
        catalog.clear();
        scanning.clear();
        Submit(Job::catalog,ipc::kCatalog,uint32_t{});
    }
    void ReadCatalog(const ipc::CatalogPage& page) {
        if (page.count>page.entries.size() || (page.more && !page.count) ||
            (!catalog.empty() && page.generation!=catalogGeneration))
            throw std::runtime_error("Invalid catalog page");
        catalogGeneration=page.generation;
        for (size_t i=0; i<page.count; ++i) {
            const auto& entry=page.entries[i];
            if (entry.code.back() || entry.name.back() || !entry.code[0])
                throw std::runtime_error("Invalid character");
            catalog.push_back(entry);
        }
        if (page.more) Submit(Job::catalog,ipc::kCatalog,static_cast<uint32_t>(catalog.size()));
        else Submit(Job::models,ipc::kStudioModel,ipc::StudioModelQuery{});
    }
    const ipc::CatalogEntry* CatalogCharacter(const std::string& code) const {
        for (const auto& entry:catalog)
            if (code==entry.code.data()) return &entry;
        return nullptr;
    }
    const ipc::CatalogEntry* Choice(size_t index) const {
        return CatalogCharacter(settings.codes[index]);
    }
    std::string CharacterLabel(std::string_view code,std::string_view name) const {
        // Character Studio adds these labels in its UI, after exporting the raw IPC catalog.
        if (name.empty()) name=code;
        const std::array arguments{name};
        if (code.find("046")!=code.npos)
            return localizer.Format("label.protagonist_male","{0} (male protagonist)",arguments);
        if (code.find("051")!=code.npos)
            return localizer.Format("label.protagonist_female","{0} (female protagonist)",arguments);
        return std::string(name);
    }
    std::string ModelLabel(const ipc::StudioModel& model) const {
        const std::string_view label=model.label.data();
        const auto it=modelCodes.find(model.id);
        if (it==modelCodes.end()) return std::string(label);
        const auto& code=it->second;
        const auto suffix=" ["+code+"]";
        if (label.ends_with(suffix))
            return CharacterLabel(code,label.substr(0,label.size()-suffix.size()))+suffix;
        return CharacterLabel(code,label);
    }
    Cast SelectedCast() const {
        Cast cast{settings.codes,settings.fashions};
        for (size_t i=0;i<2;++i) {
            const auto id=i?partner:lead;
            if (!id || Pending(i)) continue;
            const auto code=modelCodes.find(id);
            const auto fashion=modelFashions.find(id);
            if (code==modelCodes.end() || fashion==modelFashions.end()) return {};
            cast.codes[i]=code->second;
            cast.fashions[i]=fashion->second;
        }
        return cast;
    }
    std::string CastLabel(const Cast& cast) const {
        std::string label;
        for (size_t i=0;i<2;++i) {
            const auto* entry=CatalogCharacter(cast.codes[i]);
            if (i) label+="  ×  ";
            label+=CharacterLabel(cast.codes[i],entry?entry->name.data():"");
            const auto& skin=cast.fashions[i];
            if (!skin.empty()) {
                const auto prefix="Fashion_"+cast.codes[i]+"_";
                label+=" ("+(skin.starts_with(prefix)?skin.substr(prefix.size()):skin)+")";
            }
        }
        return label;
    }
    void SaveCast(const Cast& cast) {
        auto& list=settings.casts;
        if (!cast.Valid() || std::find(list.begin(),list.end(),cast)!=list.end()) return;
        if (list.size()>=128) {
            message=localizer.Text("casts.full","Up to 128 casts can be saved");
            return;
        }
        removeCast.reset();
        list.insert(list.begin(),cast);
        if (!settings.Save()) {
            list.erase(list.begin());
            message=localizer.Text("error.save","Could not queue settings");
        } else message.clear();
    }
    void RemoveCast(size_t index) {
        auto& list=settings.casts;
        auto removed=std::move(list.at(index));
        list.erase(list.begin()+index);
        removeCast.reset();
        if (!settings.Save()) {
            list.insert(list.begin()+index,std::move(removed));
            message=localizer.Text("error.save","Could not queue settings");
        } else message.clear();
    }
    void ApplyCast() {
        const auto previousCodes=settings.codes;
        const auto previousFashions=settings.fashions;
        const auto previousLayout=settings.layout;
        const auto previousKey=settings.layoutKey;
        auto previousHistory=std::move(history);
        settings.codes=requestedCast.codes;
        settings.fashions=requestedCast.fashions;
        if (pair && current) SwitchLayout(library,*current,pair->layout);
        if (!settings.Save()) {
            settings.codes=previousCodes;
            settings.fashions=previousFashions;
            settings.layout=previousLayout;
            settings.layoutKey=previousKey;
            history=std::move(previousHistory);
            Finish(localizer.Text("error.save","Could not queue settings"));
            return;
        }
        if (previousKey==settings.layoutKey) history=std::move(previousHistory);
        for (size_t i=0;i<2;++i) {
            const auto id=i?partner:lead;
            // Recast only stage-owned models. Studio models can be borrowed
            // by a cast, but must survive a switch even for a skin-only change.
            changeCharacter[i]=id && (!modelCodes.contains(id) || !modelFashions.contains(id) ||
                modelCodes.at(id)!=settings.codes[i] || modelFashions.at(id)!=settings.fashions[i]);
            changeFashion[i]=false;
        }
        castPanel=false;
        ground.reset();
        if (!pair || !current) {
            Finish(localizer.Text("hint.path","Choose a motion library in Placement and files"));
            return;
        }
        automatic=true;
        PreparePair();
    }
    void CheckCast() {
        // Check both skins before stopping playback or replacing either model.
        while (castRole<2 && requestedCast.fashions[castRole].empty()) ++castRole;
        if (castRole<2) {
            ipc::FashionQuery request{};
            request.character={catalogGeneration,CatalogCharacter(requestedCast.codes[castRole])->code};
            request.offset=castOffset;
            Submit(Job::checkCast,ipc::kFashions,request);
        } else if (current && pair && trackRequests[0] && trackRequests[1]) {
            Submit(Job::stopForCast,ipc::kTimeline,TimelineCommand(Action::stop));
        } else ApplyCast();
    }
    void SwitchCast(const Cast& cast) {
        removeCast.reset();
        if (!cast.Valid() || !CatalogCharacter(cast.codes[0]) || !CatalogCharacter(cast.codes[1])) {
            message=localizer.Text("casts.unavailable","Character or skin unavailable. Refresh the characters.");
            return;
        }
        requestedCast=cast;
        castRole=0;
        castOffset=0;
        CheckCast();
    }
    void CheckCastPage(const ipc::FashionPage& page) {
        if (page.code.back() || page.code.data()!=requestedCast.codes[castRole] ||
            page.count>page.options.size() || (page.more && !page.count))
            throw std::runtime_error("Invalid cast appearance page");
        for (size_t i=0;i<page.count;++i) {
            if (page.options[i].back()) throw std::runtime_error("Invalid cast appearance");
            if (page.options[i].data()==requestedCast.fashions[castRole]) {
                ++castRole;
                castOffset=0;
                CheckCast();
                return;
            }
        }
        if (page.more) {
            castOffset+=page.count;
            CheckCast();
        } else Finish(localizer.Text("casts.unavailable","Character or skin unavailable. Refresh the characters."));
    }
    void RestoreCast() {
        if (restoring<models.size()) {
            const auto& model=models[restoring];
            ipc::FashionQuery request{};
            request.character.generation=catalogGeneration;
            request.model_id=model.id;
            Submit(Job::restore,ipc::kFashions,request);
            return;
        }
        if (refreshingAfterClear) {
            Finish(localizer.Text("clear.done","Stage cleared. Manually spawned models are preserved."));
            return;
        }
        if (pair && current) SwitchLayout(library,*current,pair->layout,true);
        Finish({});
    }
    std::string PartKey(size_t index, const ipc::PartEntry& entry) const {
        return std::to_string(index)+"/"+outfits[index].body+"/"+entry.asset.data();
    }
    void RequestParts(size_t index,bool restore=false) {
        const auto* model=Find(index?partner:lead);
        if (!model || Pending(index)) return;
        partsRole=index;
        editingParts=false;
        restoringParts=restore;
        auto& outfit=outfits[index];
        outfit={};
        outfit.model={model->generation,model->id};
        partsRequest={outfit.model};
        Submit(Job::parts,ipc::kParts,partsRequest);
        if (job!=Job::parts) outfit.failed=true;
    }
    void RestoreParts() {
        if (job!=Job::idle || confirmReplace) return;
        for (size_t index=0;index<2;++index) {
            const auto* model=Find(index?partner:lead);
            const auto& ref=outfits[index].model;
            if (!model || Pending(index)) {
                if (partEditor==index) partEditor.reset();
                if (!model) outfits[index]={};
                continue;
            }
            if (ref.id!=model->id || ref.generation!=model->generation) {
                RequestParts(index,true);
                return;
            }
        }
    }
    void ReadParts(const ipc::PartsPage& page) {
        auto& outfit=outfits[partsRole];
        const auto offset=partsRequest.offset;
        if (page.count>page.parts.size() || (page.more && page.count!=page.parts.size()) || page.body.back() ||
            !page.body[0] || offset>outfit.entries.size() ||
            (partsRequest.count && partsRequest.count!=page.count) ||
            (!outfit.body.empty() && outfit.body!=page.body.data()))
            throw std::runtime_error("Invalid outfit page");
        if (editingParts && offset+page.count>outfit.entries.size())
            throw std::runtime_error("Stale outfit");
        outfit.body=page.body.data();
        bool apply=false;
        for (size_t i=0;i<page.count;++i) {
            const auto& entry=page.parts[i];
            if (entry.asset.back() || !entry.asset[0] || entry.mode>ipc::PartMode::hide)
                throw std::runtime_error("Invalid outfit entry");
            if (partsRequest.count && partsRequest.modes[i]!=ipc::PartMode::keep &&
                entry.mode!=partsRequest.modes[i])
                throw std::runtime_error("Accessory mode mismatch");
        }
        for (size_t i=0;i<page.count;++i) {
            const auto& entry=page.parts[i];
            const auto key=PartKey(partsRole,entry);
            if (editingParts) {
                if (partsRequest.modes[i]==ipc::PartMode::keep) continue;
                if (entry.mode==ipc::PartMode::automatic) settings.parts.erase(key);
                else settings.parts[key]=entry.mode==ipc::PartMode::show;
            } else if (restoringParts && !partsRequest.count) {
                const auto saved=settings.parts.find(key);
                auto mode=entry.mode;
                if (saved!=settings.parts.end()) mode=saved->second?ipc::PartMode::show:ipc::PartMode::hide;
                partsRequest.modes[i]=mode;
                apply|=mode!=entry.mode;
            }
        }
        if (apply) {
            partsRequest.count=page.count;
            Submit(Job::parts,ipc::kParts,partsRequest);
            if (job!=Job::parts) outfit.failed=true;
            return;
        }
        if (editingParts) {
            std::copy_n(page.parts.begin(),page.count,outfit.entries.begin()+offset);
            outfit.failed=false;
            Finish(settings.Save()?std::string{}:localizer.Text("error.save","Could not queue settings"));
            return;
        }
        outfit.entries.insert(outfit.entries.end(),page.parts.begin(),page.parts.begin()+page.count);
        if (page.more) {
            partsRequest={outfit.model,offset+page.count};
            Submit(Job::parts,ipc::kParts,partsRequest);
            if (job!=Job::parts) outfit.failed=true;
            return;
        }
        std::map<std::string,size_t> counts;
        for (const auto& entry:outfit.entries) {
            outfit.labels.push_back(anomaly::plugins::outfit::PartLabel(localizer,entry.asset.data()));
            ++counts[outfit.labels.back()];
        }
        for (size_t i=0;i<outfit.labels.size();++i) {
            if (counts.at(outfit.labels[i])>1) outfit.labels[i]=outfit.entries[i].asset.data();
        }
        outfit.failed=false;
        job=Job::idle;
    }
    void SetPart(size_t index,size_t position,ipc::PartMode mode) {
        const auto& outfit=outfits[index];
        const size_t capacity=partsRequest.modes.size();
        const size_t offset=position-position%capacity;
        partsRequest={outfit.model,static_cast<uint32_t>(offset),
                      static_cast<uint32_t>((std::min)(capacity,outfit.entries.size()-offset))};
        // The Studio editor may have changed a different part since this page was read.
        partsRequest.modes.fill(ipc::PartMode::keep);
        partsRequest.modes[position-offset]=mode;
        partsRole=index;
        editingParts=true;
        Submit(Job::parts,ipc::kParts,partsRequest);
    }
    void RequestFashions(size_t index) {
        ipc::FashionQuery request{};
        request.character.generation=catalogGeneration;
        if (!changeCharacter[index]) request.model_id=index?partner:lead;
        if (const auto* choice=Choice(index)) request.character.code=choice->code;
        request.offset=static_cast<uint32_t>(options.size());
        role=index;
        Submit(Job::fashions,ipc::kFashions,request);
    }
    void ReadFashions(const ipc::FashionPage& page) {
        if (!page.code[0] || page.code.back() || page.current.back() ||
            page.count>page.options.size() || (page.more && !page.count))
            throw std::runtime_error("Invalid fashion page");
        fashionCharacter=page.code.data();
        currentFashion=page.current.data();
        for (size_t i=0;i<page.count;++i) {
            const auto& option=page.options[i];
            if (option.back() || !option[0]) throw std::runtime_error("Invalid fashion");
            options.emplace_back(option.data());
        }
        if (page.more) RequestFashions(role);
        else {
            dressing=role;
            Finish({});
        }
    }
    void ChooseFashion(size_t index,const std::string& fashion) {
        settings.codes[index]=fashionCharacter;
        if (pair && current) SwitchLayout(library,*current,pair->layout);
        settings.fashions[index]=fashion;
        changeFashion[index]=!changeCharacter[index] && (index?partner:lead) && fashion!=currentFashion;
        if (Pending(index)) {
            stageActive=false;
            StopWatching();
        }
        dressing.reset();
        message.clear();
        if (!settings.Save()) message=localizer.Text("error.save","Could not queue settings");
    }
    bool Pending(size_t index) const {
        return changeCharacter[index] || changeFashion[index];
    }
    // Only the Game callback reads the local player's mesh.
    void AnchorLead() {
        const auto* model=Find(lead);
        try {
            if (model && stageCamera.ReadAnchor(settings.spawnInPlace,pendingAnchor)) {
                expected={model->generation,lead,pendingAnchor.position,pendingAnchor.yaw};
                Submit(Job::place,ipc::kStudioPlacement,expected);
                return;
            }
        } catch (...) {}
        Finish(localizer.Text("spawn.error","Player placement unavailable. Return to the game and retry Play duet"));
    }
    void PreparePair() {
        if (studioProbe.unavailable || poseProbe.unavailable || studioProbe.call.id) {
            Finish(ProviderMessage(studioProbe.unavailable || studioProbe.call.id));
            return;
        }
        if (lead && partner && !Pending(0) && !Pending(1)) {
            if (settings.spawnInPlace ? (recenter || inPlaceLead!=lead) : inPlaceLead==lead) {
                Await(Job::anchor);
                return;
            }
            Submit(Job::origin,ipc::kStudioModel,ipc::StudioModelQuery{lead-1});
            return;
        }
        role=lead && !Pending(0)?1:0;
        const auto* choice=Choice(role);
        if (!choice) {
            Finish(localizer.Text("hint.roles","Choose a lead and partner from the catalog or existing models"));
            return;
        }
        const auto& fashion=settings.fashions[role];
        const ipc::SpawnRequest character{catalogGeneration,choice->code};
        retiredId=0;
        if (fashion.empty() && !Pending(role)) {
            Submit(Job::spawn,ipc::kSpawn,character);
            return;
        }
        ipc::FashionSpawn spawn{character};
        std::memcpy(spawn.fashion.data(),fashion.data(),fashion.size());
        spawn.replace_id=role?partner:lead;
        Submit(Job::spawn,changeCharacter[role]?ipc::kRecast:ipc::kSpawnFashion,spawn);
    }
    void Await(Job task) {
        job=task;
        next=Clock::now();
        deadline=Clock::now()+15s;
    }
    void ClearProgress() {
        waitingForNext=false;
        stageActive=false;
        StopWatching();
        audioStopped=true;
        imported={};
        trackRequests={};
        importedMotions={};
        faceStatus.reset();
        tuningDirty=false;
        nextAnimationTuning={};
        feedback={};
        ground.reset();
        automatic=false;
        confirmReplace=false;
        status={};
    }
    void Select(uint64_t first, uint64_t second) {
        // A free camera is independent of playback and model ownership.
        if (first!=lead) stageCamera.UnbindRole(0);
        if (second!=partner) stageCamera.UnbindRole(1);
        if (first!=lead || second!=partner) {
            ++panelRevision;
            ClearProgress();
        }
        if (!first) changeCharacter[0]=changeFashion[0]=false;
        if (!second) changeCharacter[1]=changeFashion[1]=false;
        lead=first;
        partner=second;
    }
    void StepFrame(int direction) {
        if (!HasPair() || status.duration<=0 || !current || job!=Job::idle) return;
        const auto& motion=library.Get(*current);
        const double frameDuration=motion.frames>1
            ? motion.duration/static_cast<double>(motion.frames-1) : 1.0/30.0;
        const double target=std::clamp(status.seconds+direction*frameDuration,0.0,status.duration);
        seek=target;
        ++audioSeek;
        SetBodyPosition(target,status.duration);
    }
    void Playback(ipc::PlaybackAction action, double seconds=0) {
        if (action==ipc::PlaybackAction::stop) stageActive=false;
        if (HasPair()) {
            switch (action) {
            case ipc::PlaybackAction::play: Timeline(Action::play); break;
            case ipc::PlaybackAction::pause: Timeline(Action::pause); break;
            case ipc::PlaybackAction::stop: Timeline(Action::stop); break;
            case ipc::PlaybackAction::seek: seek=seconds; break;
            }
            return;
        }
        requestedAction=action;
        Submit(Job::playback,ipc::kMotionPlayback,ipc::PlaybackRequest{action,0,seconds});
    }
    void BeginImport(size_t index, bool replace=false) {
        StopWatching();
        replaceRequested=replace;
        confirmReplace=false;
        role=index;
        playAfterImport=index==1 && imported[0] && !imported[1];
        const auto* model=Find(index?partner:lead);
        if (!model) {
            Finish(localizer.Text("error.target","Refresh the models and choose the two roles again"));
            return;
        }
        Submit(Job::actor,ipc::kActor,ipc::ModelRef{model->generation,model->id});
    }
    void SendClip() {
        const auto& clip=pair->clips[role];
        if (clip.size()>ipc::kMaximumMotionBytes-sizeof(actor)) {
            Finish(localizer.Text("error.size","The clip exceeds the targeted import limit of 4194288 bytes"));
            return;
        }
        std::vector<uint8_t> payload(sizeof(actor)+clip.size());
        std::memcpy(payload.data(),&actor,sizeof(actor));
        std::memcpy(payload.data()+sizeof(actor),clip.data(),clip.size());
        Send(Job::import,ipc::kBoundImport,{payload.data(),payload.size()});
    }
    void Calibrate(bool start) {
        startAfterGround=start;
        const auto* first=Find(lead);
        const auto* second=Find(partner);
        if (!first || !second) {
            Finish(localizer.Text("error.target","Refresh the models and choose the two roles again"));
            return;
        }
        const double height=second->position_cm[2]-first->position_cm[2];
        Submit(Job::ground,ipc::kGround,ipc::GroundRequest{
            trackRequests,height,settings.groundTrim,settings.autoGround?1u:0u});
    }
    void ImportComplete() {
        stageCamera.actors[role]=actor;
        imported[role]=true;
        trackRequests[role]=receipt;
        importedMotions[role]=library.Get(*current).id;
        ground.reset();
        if (automatic && role==0) BeginImport(1);
        else if (trackRequests[0] && trackRequests[1]) Calibrate(automatic || playAfterImport);
        else Finish(localizer.Text("status.loaded","Motion imported"));
    }
    void Receive(Reply result) {
        call = {};
        if (job==Job::faceMode) {
            ipc::FaceStatus controls{};
            const bool ok=!result.code && ipc::Read({result.bytes.data(),result.length},controls);
            CompleteFaceMode(ok?&controls:nullptr);
            return;
        }
        if (job==Job::stopForClear) {
            if (!result.code) status.playing=0;
            Send(Job::clearing,ipc::kClearOwned);
            return;
        }
        if (job==Job::clearing) {
            if (result.code) {
                Finish(localizer.Text("clear.failed","Could not clear the stage. Check Character Studio and try again."));
                return;
            }
            stageCamera.UnbindRole(0);
            stageCamera.UnbindRole(1);
            ClearProgress();
            actor={};
            retiredId=0;
            spawnReceipt={};
            playAfterImport=false;
            replaceRequested=false;
            refreshingAfterClear=true;
            RefreshModels();
            return;
        }
        if (job==Job::checkCast) {
            if (result.code) Finish(localizer.Text("casts.unavailable","Character or skin unavailable. Refresh the characters."));
            else CheckCastPage(result.As<ipc::FashionPage>());
            return;
        }
        if (job==Job::stopForCast) {
            if (result.code) Finish(localizer.Text("error.timeline","Timeline unavailable. Reload the duet"));
            else {
                StopWatching();
                audioStopped=true;
                stageActive=false;
                status.playing=0;
                ApplyCast();
            }
            return;
        }
        if (job==Job::parts) {
            outfits[partsRole].failed=true;
            if (result.code) {
                Finish(localizer.Text("parts.error","Could not update accessories. Refresh the model and retry."));
            } else {
                ReadParts(result.As<ipc::PartsPage>());
            }
            return;
        }
        if ((job==Job::loadingLibrary || job==Job::files) && !result.pair) {
            retryLibrary=job==Job::loadingLibrary;
            readError=result.libraryError;
            failedBank=std::move(result.badBank);
            Finish({});
            if (catalog.empty() && library.groups.empty()) RefreshModels();
            return;
        }
        if (job==Job::loadingLibrary) {
            if (pair && current && trackRequests[0] && trackRequests[1]) {
                pendingLibrary.emplace(std::move(result));
                Submit(Job::stopForLibrary,ipc::kTimeline,TimelineCommand(Action::stop));
                if (job!=Job::stopForLibrary) pendingLibrary.reset();
            } else ApplyLibrary(std::move(result));
            return;
        }
        if (job==Job::stopForLibrary) {
            auto pending=std::move(*pendingLibrary);
            pendingLibrary.reset();
            if (result.code && result.code!=ANOMALY_STATUS_V1_NOT_FOUND)
                Finish(localizer.Text("error.timeline","Timeline unavailable. Reload the duet"));
            else ApplyLibrary(std::move(pending));
            return;
        }
        if (job==Job::handoff) {
            if (result.code==ANOMALY_STATUS_V1_CONFLICT && outgoingPair) {
                // An import receipt acknowledges queued work. Conversion can
                // still be running, in which case neither track was changed.
                const auto attempted=settings.layout;
                preload.clips=std::move(pair);
                RestoreSelection();
                preparedRequests={};
                if (!attempted.SamePlacement(settings.layout)) {
                    restorePlacementForRepeat=true;
                    Submit(Job::origin,ipc::kStudioModel,ipc::StudioModelQuery{lead-1});
                } else RepeatUntilReady();
                return;
            }
            if (result.code) {
                preparedRequests={};
                PreparePair();
                return;
            }
            const auto completed=result.As<ipc::HandoffResult>();
            trackRequests=preparedRequests;
            nextFaceQuery={};
            nextAnimationTuning={};
            if (stageCamera.core && stageCamera.core->log)
                stageCamera.core->log(stageCamera.core->user,ANOMALY_CORE_LOG_LEVEL_V1_INFO,
                    StringView("Duet Stage: switched both preloaded tracks"));
            importedMotions.fill(settings.motion);
            ground=completed.ground;
            feedback={};
            tuningDirty=true;
            nextFeedback={};
            SyncTimeline(completed.timeline);
            const bool saved=CommitSelection();
            Finish(localizer.Text("status.playing","Shared timeline playing"));
            RememberPlayed(settings.motion);
            if (!saved) message=localizer.Text("error.save","Could not queue settings");
            return;
        }
        if (job==Job::files) {
            const bool switching=pair!=nullptr;
            const auto& id=library.Get(loading).id;
            const bool changed=settings.motion!=id;
            const auto previousLayout=settings.layout;
            const auto previousKey=settings.layoutKey;
            const auto previousMotion=settings.motion;
            const bool deferSave=switching && switchAndPlay && current;
            if (deferSave) {
                outgoingSelection=*current;
                outgoingLayout=previousLayout;
                outgoingKey=previousKey;
                outgoingHistory=history;
                outgoingGround=ground;
            }
            SwitchLayout(library,loading,result.pair->layout,!switching && !changed);
            settings.motion=id;
            if (changed && !deferSave && !settings.Save()) {
                settings.layout=previousLayout;
                settings.layoutKey=previousKey;
                settings.motion=previousMotion;
                history.clear();
                Finish(localizer.Text("error.save","Could not queue settings"));
                return;
            }
            StopWatching();
            if (!preparedRequests[1]) stageActive=false;
            audioStopped=true;
            waitingForNext=false;
            if (deferSave) {
                outgoingPair=std::move(pair);
                settings.switching=true;
            }
            ++panelRevision;
            current=loading;
            pair=std::move(result.pair);
            ground.reset();
            if (switching) {
                if (switchAndPlay) {
                    automatic=true;
                    if (preparedRequests[1] && previousLayout.SamePlacement(settings.layout)) StartHandoff();
                    else if (HasPair()) PreparePair();
                    else Submit(Job::stopForChange,ipc::kMotionPlayback,ipc::PlaybackRequest{ipc::PlaybackAction::stop});
                } else Finish({});
                return;
            }
            RefreshModels();
            return;
        }
        if (job==Job::models && result.code==ANOMALY_STATUS_V1_NOT_FOUND) {
            if (models.empty() || scanning.empty() || models.front().generation!=scanning.front().generation)
                Select(0,0);
            models.swap(scanning);
            Select(Find(lead)?lead:0, Find(partner)?partner:0);
            if (!refreshingAfterClear && models.size()==2 && settings.codes[0].empty() && settings.codes[1].empty()) {
                const auto first=models[0].id, second=models[1].id;
                if (lead==second || partner==first) Select(second,first);
                else Select(first,second);
            }
            modelCodes.clear();
            modelFashions.clear();
            restoring=0;
            RestoreCast();
            return;
        }
        if (job==Job::restore) {
            const auto id=models[restoring++].id;
            if (!result.code) {
                const auto look=result.As<ipc::FashionPage>();
                if (look.code.back() || look.current.back()) throw std::runtime_error("Invalid model appearance");
                modelCodes[id]=look.code.data();
                modelFashions[id]=look.current.data();
                for (size_t i=0;!refreshingAfterClear && i<2 && id!=lead && id!=partner;++i) {
                    auto& selected=i?partner:lead;
                    if (!selected && settings.codes[i]==look.code.data() && settings.fashions[i]==look.current.data()) {
                        selected=id;
                        break;
                    }
                }
            }
            RestoreCast();
            return;
        }
        if (result.code) {
            if (job==Job::timeline || job==Job::stopForChange || job==Job::actor || job==Job::import) {
                stageActive=false;
            }
            if (job==Job::tuning)
                Finish(localizer.Text("error.tuning","Tracks changed. Play the duet again to apply adjustments"));
            else if (job==Job::timeline || job==Job::stopForChange)
                Finish(localizer.Text("error.timeline","Timeline unavailable. Reload the duet"));
            else if (job==Job::ground)
                Finish(localizer.Text("error.ground","Tracks changed. Use Play duet to reload and calibrate both models"));
            else if (result.code==ANOMALY_STATUS_V1_CONFLICT)
                Finish(localizer.Text("error.busy","Check model following, pending imports and player tracks in Better Pose"));
            else if (job==Job::fashions || ((job==Job::spawn || job==Job::spawned) &&
                     (changeFashion[role] || !settings.fashions[role].empty())))
                Finish(localizer.Text("error.fashion","Refresh the characters and choose an available skin or Default"));
            else if (job==Job::spawn || job==Job::spawned)
                Finish(localizer.Text("error.spawn","Could not spawn the selected character. Wait for the world to load and refresh"));
            else if (job==Job::models || job==Job::catalog || job==Job::origin ||
                     job==Job::place || job==Job::verify || job==Job::actor)
                Finish(localizer.Text("error.target","Refresh the models and choose the two roles again"));
            else if (job==Job::import && result.code==ANOMALY_STATUS_V1_NOT_FOUND)
                Finish(localizer.Text("error.changed","Target changed. Refresh the models and try again"));
            else if (job==Job::import)
                Finish(localizer.Text("error.skeleton","Keep the selected model visible and wait for its skeleton before importing again"));
            else
                Finish(localizer.Text("error.select","Choose both roles and click Play duet"));
            return;
        }
        if (job==Job::fashions) {
            ReadFashions(result.As<ipc::FashionPage>());
            return;
        }
        if (job==Job::stopForChange) {
            PreparePair();
            return;
        }
        if (job==Job::catalog) {
            ReadCatalog(result.As<ipc::CatalogPage>());
            return;
        }
        if (job==Job::spawn) {
            if (changeCharacter[role]) {
                const auto resultIds=result.As<ipc::RecastReceipt>();
                spawnReceipt=resultIds.spawn;
                retiredId=resultIds.retired_id;
                if (retiredId && retiredId!=(role?partner:lead))
                    throw std::runtime_error("Unexpected replacement id");
            } else {
                spawnReceipt=result.As<ipc::SpawnReceipt>();
                if (changeFashion[role]) retiredId=role?partner:lead;
            }
            Await(Job::spawned);
            return;
        }
        if (job==Job::spawned) {
            const auto model=result.As<ipc::StudioModel>();
            if (!model.id) {
                next=Clock::now()+100ms;
                return;
            }
            if (model.generation!=catalogGeneration || model.label.back() || Find(model.id))
                throw std::runtime_error("Unexpected spawn result");
            auto& selected=role?partner:lead;
            if (auto* previous=Find(retiredId)) *previous=model;
            else models.push_back(model);
            modelCodes.erase(retiredId);
            modelFashions.erase(retiredId);
            modelFashions[model.id]=settings.fashions[role];
            modelCodes[model.id]=settings.codes[role];
            if (!role && inPlaceLead && inPlaceLead==retiredId) inPlaceLead=model.id;
            stageCamera.UnbindRole(role);
            ++panelRevision;
            selected=model.id;
            changeCharacter[role]=changeFashion[role]=false;
            imported[role]=false;
            trackRequests[role]=0;
            ground.reset();
            PreparePair();
            return;
        }
        if (job==Job::models) {
            const auto model = result.As<ipc::StudioModel>();
            if (!model.id || model.label.back() || model.generation!=catalogGeneration || (!scanning.empty() && (scanning.back().id>=model.id ||
                scanning.back().generation!=model.generation))) throw std::runtime_error("Stale list");
            scanning.push_back(model);
            Submit(Job::models,ipc::kStudioModel,ipc::StudioModelQuery{model.id});
            return;
        }
        if (job==Job::origin) {
            const auto snapshot=result.As<ipc::StudioModel>();
            auto* anchor=Find(lead);
            const auto* other=Find(partner);
            if (!anchor || !other || snapshot.id!=lead || snapshot.generation!=anchor->generation) {
                Finish(localizer.Text("error.target","Refresh the models and choose the two roles again"));
                return;
            }
            *anchor=snapshot;
            expected=settings.layout.Place(snapshot,*other);
            Submit(Job::place,ipc::kStudioPlacement,expected);
            return;
        }
        if (job==Job::place || job==Job::import) {
            if (job==Job::import) {
                receipt=result.As<ipc::ImportReceipt>().request_id;
                trackRequests[role]=0;
                ground.reset();
            }
            Await(job==Job::place ? Job::verify : Job::poll);
            return;
        }
        if (job==Job::verify) {
            const auto snapshot=result.As<ipc::StudioModel>();
            bool verified=snapshot.id==expected.id && snapshot.generation==expected.generation &&
                std::abs(std::remainder(snapshot.yaw_degrees-expected.yaw_degrees,360.0))<0.1;
            for (size_t i=0;i<3;i++)
                verified=verified && std::abs(snapshot.position_cm[i]-expected.position_cm[i])<0.5;
            if (!verified) { next=Clock::now()+50ms; return; }
            for (auto& model : models) if (model.id==snapshot.id) model=snapshot;
            if (expected.id==lead) {
                inPlaceLead=settings.spawnInPlace ? lead : 0;
                placementAnchor=pendingAnchor;
                recenter=false;
                Submit(Job::origin,ipc::kStudioModel,ipc::StudioModelQuery{lead-1});
                return;
            }
            if (restorePlacementForRepeat) {
                restorePlacementForRepeat=false;
                RepeatUntilReady();
            } else if (preparedRequests[1]) StartHandoff();
            else if (automatic) BeginImport(0);
            else if (trackRequests[0] && trackRequests[1]) Calibrate(false);
            else Finish(localizer.Text("status.placed","Partner position and facing confirmed"));
            return;
        }
        if (job==Job::actor) {
            actor=result.As<ipc::Actor>();
            if (!actor.id || !actor.generation) throw std::runtime_error("Invalid actor handle");
            Await(Job::select);
            return;
        }
        if (job==Job::ground) {
            ground=result.As<ipc::GroundResult>();
            if (!FacesReady()) faceStatus.reset();
            faceUnavailable=false;
            nextFaceQuery={};
            nextAnimationTuning={};
            if (startAfterGround && pair) SetBodyPosition(0,pair->duration);
            feedback={};
            tuningDirty=false;
            nextFeedback=Clock::now()+60ms;
            SetFaceMode();
            return;
        }
        if (job==Job::tuning) {
            if (startAfterGround) Timeline(Action::restart);
            else {
                configure=true;
                Finish(localizer.Text("status.height","Shared height applied"));
            }
            return;
        }
        if (job==Job::timeline) {
            SyncTimeline(result.As<ipc::TimelineResult>());
            const bool saved=!status.playing || CommitSelection();
            Finish(status.playing?localizer.Text("status.playing","Shared timeline playing"):
                                  localizer.Text("status.read","Selected model has a motion, timeline paused"));
            if (status.playing && (timelineAction==Action::restart || timelineAction==Action::play) &&
                importedMotions[0]==importedMotions[1])
                RememberPlayed(importedMotions[0]);
            if (!saved) message=localizer.Text("error.save","Could not queue settings");
            return;
        }
        if (job==Job::playback) {
            Send(Job::playbackStatus,ipc::kMotionStatus);
            return;
        }
        status=result.As<ipc::MotionStatus>();
        if (job==Job::select) {
            if (!status.external_target) {
                next=Clock::now()+30ms;
                return;
            }
            if (status.loaded && !replaceRequested && !imported[role]) {
                confirmReplace=true;
                Finish(localizer.Text("warning.replace","The selected model already has a track. Confirm replacement or cancel"));
                return;
            }
            SendClip();
            return;
        }
        if (job==Job::poll) {
            if (status.import_request==receipt && status.import_state==ipc::ImportState::pending) {
                if (Clock::now()>deadline) {
                    Finish(localizer.Text("error.timeout","Operation not confirmed. Refresh before retrying"));
                    return;
                }
                next=Clock::now()+30ms;
                return;
            }
            if (status.import_request!=receipt || status.import_state!=ipc::ImportState::loaded ||
                !status.external_target || !status.loaded) {
                Finish(localizer.Text("error.import","Import failed or target changed. Retry Play duet"));
                return;
            }
            ImportComplete();
            return;
        }
        if (!status.external_target)
            Finish(localizer.Text("error.select","Choose both roles and click Play duet"));
        else if (job==Job::playbackStatus && requestedAction==ipc::PlaybackAction::play && !status.playing)
            Finish(localizer.Text("error.play","Playback did not start. Retry Play duet"));
        else if (status.playing) {
            const bool started=job==Job::playbackStatus && requestedAction==ipc::PlaybackAction::play;
            Finish(localizer.Text("status.playing","Shared timeline playing"));
            if (started && status.loaded && status.import_request) {
                for (size_t i=0;i<trackRequests.size();++i)
                    if (trackRequests[i]==status.import_request) RememberPlayed(importedMotions[i]);
            }
        }
        else if (status.loaded)
            Finish(localizer.Text("status.read","Selected model has a motion, timeline paused"));
        else
            Finish(localizer.Text("status.blank","Selected model has no motion"));
    }
    void Pump() {
        if (job==Job::pickingFile) {
            if (auto selected=picker.Take()) FileChosen(std::move(*selected));
            return;
        }
        std::optional<Reply> result;
        {
            std::scoped_lock lock(mutex);
            result.swap(reply);
        }
        if (result) { Receive(std::move(*result)); return; }
        if (call.id || Clock::now()<next || job==Job::idle || job==Job::files || job==Job::loadingLibrary) return;
        if (job!=Job::poll && Clock::now()>deadline) {
            Finish(localizer.Text("error.timeout","Operation not confirmed. Refresh before retrying"));
            return;
        }
        switch (job) {
        case Job::spawned: Submit(job,ipc::kSpawnResult,spawnReceipt); break;
        case Job::verify: Submit(job,ipc::kStudioModel,ipc::StudioModelQuery{expected.id-1}); break;
        case Job::select: Submit(job,ipc::kSelect,actor); break;
        case Job::poll: Send(job,ipc::kMotionStatus); break;
        default: break;
        }
    }
    std::string Progress() const {
        if (job==Job::clearing || job==Job::stopForClear || refreshingAfterClear)
            return localizer.Text("clear.progress","Clearing stage models...");
        if (job==Job::checkCast || job==Job::stopForCast)
            return localizer.Text("casts.checking","Checking characters and skins...");
        if (job==Job::parts) return localizer.Text("parts.progress","Updating accessories...");
        if (job==Job::pickingFile) return localizer.Text("progress.pick","Choose a file in the Windows dialog");
        if (job==Job::loadingLibrary || job==Job::stopForLibrary) return localizer.Text("progress.library","Checking the motion library...");
        if (job==Job::ground) return localizer.Text("progress.ground","Calibrating both models...");
        if (job==Job::handoff || job==Job::files)
            return localizer.Text("progress.motion","Loading both motion tracks...");
        if (job==Job::spawn || job==Job::spawned)
            return localizer.Text("progress.spawn","Spawning the selected model...");
        if (job==Job::anchor || job==Job::origin || job==Job::place || job==Job::verify)
            return localizer.Text("progress.place","Aligning the models...");
        if (job==Job::actor || job==Job::select || job==Job::import || job==Job::poll)
            return role?localizer.Text("progress.partner","Binding and importing the partner clip..."):
                        localizer.Text("progress.lead","Binding and importing the lead clip...");
        return localizer.Text("waiting","Waiting for confirmation...");
    }
    std::string RoleName(size_t index) {
        if (const auto* model=Find(index?partner:lead); model && !changeCharacter[index])
            return "#"+std::to_string(model->id)+" "+ModelLabel(*model);
        if (const auto* choice=Choice(index)) return CharacterLabel(choice->code.data(),choice->name.data());
        return localizer.Text("choose","Choose character");
    }
    void Choose(size_t index,uint64_t id,std::string code) {
        if (id && id==(index?lead:partner)) {
            std::swap(settings.codes[0],settings.codes[1]);
            std::swap(settings.fashions[0],settings.fashions[1]);
            std::swap(changeFashion[0],changeFashion[1]);
            std::swap(changeCharacter[0],changeCharacter[1]);
            Select(partner,lead);
        } else if (id) {
            if (id!=(index?partner:lead) || Pending(index)) {
                if (index) Select(lead,id);
                else Select(id,partner);
                changeCharacter[index]=changeFashion[index]=false;
                settings.fashions[index].clear();
                settings.codes[index].clear();
            }
        } else if (settings.codes[index]!=code) {
            // Keep the actual model bound until the new one has a successful receipt.
            changeCharacter[index]=(index?partner:lead)!=0;
            changeFashion[index]=false;
            settings.fashions[index].clear();
            settings.codes[index]=std::move(code);
        }
        if (Pending(index)) {
            stageActive=false;
            StopWatching();
        }
        if (pair && current) SwitchLayout(library,*current,pair->layout);
        picking.reset();
        message.clear();
        if (!settings.Save()) message=localizer.Text("error.save","Could not queue settings");
    }
    void RememberPlayed(const std::string& id) {
        auto& recent=settings.recent;
        if (!recent.empty() && recent.front()==id) return;
        const auto played=library.Locate(id);
        if (!played) return;
        auto previous=recent;
        // Keep the last successful variant for each group, including its size and phase.
        std::erase_if(recent,[&](const std::string& old) {
            const auto entry=library.Locate(old);
            return entry && entry->group==played->group;
        });
        recent.insert(recent.begin(),id);
        if (recent.size()>32) recent.resize(32);
        if (!settings.Save()) {
            recent.swap(previous);
            message=localizer.Text("error.save","Could not queue settings");
        }
        if (libraryTab==LibraryTab::Recent) FilterGroups();
    }
    bool Matches(const MotionGroup& row,const Motion& motion) const {
        return library.Matches(row,motion,searchTerms);
    }
    void FilterGroups() {
        matches.clear();
        recentMatches.clear();
        // Older favorites can point to any size or phase in a group.
        favoriteGroups.clear();
        for (const auto& id:settings.favorites)
            if (const auto entry=library.Locate(id)) favoriteGroups.insert(entry->group);
        searchTerms=SearchTerms(query.data());
        if (libraryTab==LibraryTab::Recent) {
            for (const auto& id:settings.recent) {
                const auto entry=library.Locate(id);
                if (entry && Matches(library.groups[entry->group],library.Get(*entry)))
                    recentMatches.push_back(*entry);
            }
            return;
        }
        for (size_t i=0;i<library.groups.size();++i) {
            if (libraryTab==LibraryTab::Favorites && !favoriteGroups.contains(i)) continue;
            const auto& row=library.groups[i];
            if (std::any_of(row.items.begin(),row.items.end(),[&](const Motion& item){return Matches(row,item);}))
                matches.push_back(i);
        }
        if (matches.empty()) return;
        if (std::find(matches.begin(),matches.end(),group)==matches.end()) group=matches.front();
        SelectSize();
    }
    void SelectSize() {
        const auto& row=library.groups[group];
        const Motion* first=nullptr;
        for (const auto& item:row.items) {
            if (!Matches(row,item)) continue;
            if (item.size==sizeFilter) return;
            if (!first) first=&item;
        }
        if (first) sizeFilter=first->size;
    }
    void ToggleFavoriteGroup(size_t index) {
        auto& list=settings.favorites;
        auto previous=list;
        const bool remove=favoriteGroups.contains(index);
        // Keep one stable motion ID per group and preserve IDs from other libraries.
        std::set<size_t> seen;
        std::erase_if(list,[&](const std::string& id) {
            const auto entry=library.Locate(id);
            return entry && ((remove && entry->group==index) || !seen.insert(entry->group).second);
        });
        if (!remove) {
            if (list.size()>=512) {
                list.swap(previous);
                message=localizer.Text("favorites.full","Up to 512 motion groups can be saved");
                return;
            }
            list.push_back(library.groups.at(index).items.front().id);
        }
        if (!settings.Save()) {
            list.swap(previous);
            message=localizer.Text("error.save","Could not queue settings");
        }
        FilterGroups();
    }
    void ChangeMotion(Selection choice) {
        group=choice.group;
        sizeFilter=library.Get(choice).size;
        picking.reset();
        dressing.reset();
        OpenMotion(choice,lead && partner && imported[0] && imported[1] &&
                        !Pending(0) && !Pending(1));
    }
    void StepMotion(int step) {
        const auto& row=library.groups[current->group];
        size_t index=current->item;
        do {
            index=(index+row.items.size()+step)%row.items.size();
        } while (row.items[index].size!=library.Get(*current).size);
        group=current->group;
        sizeFilter=row.items[index].size;
        query.fill(0);
        libraryTab=LibraryTab::All;
        FilterGroups();
        ChangeMotion({group,index});
    }
    void Preview(int channel) {
        preview=channel;
        ++previewId;
    }
    void SyncSound() {
        sound::Frame frame;
        frame.bank=library.audio;
        frame.settings=settings.audio;
        frame.preview=preview;
        frame.previewId=previewId;
        if (HasPair() && !audioStopped) {
            frame.family={current->group,library.Get(*current).size,lead,partner};
            frame.cue=pair->audio;
            frame.tracks=trackRequests;
            frame.seconds=status.seconds;
            frame.duration=status.duration;
            frame.speed=settings.speed;
            frame.playing=watching && !confirmReplace && job!=Job::pickingFile && job!=Job::loadingLibrary;
            frame.discontinuity=audioSeek;
        } else if (current && lastSound.playing && lastSound.bank==library.audio &&
                   (settings.switching || waitingForNext || (job==Job::files && switchAndPlay)) &&
                   job!=Job::idle && !confirmReplace) {
            const auto target=job==Job::files ? loading : *current;
            const sound::Family nextFamily{target.group,library.Get(target).size,lead,partner};
            if (nextFamily==lastSound.family) {
                // Keep the last cursor stationary during asynchronous conversion.
                // Looping audio continues without firing queued beats again.
                frame.family=lastSound.family;
                frame.cue=lastSound.cue;
                frame.tracks=lastSound.tracks;
                frame.seconds=lastSound.seconds;
                frame.duration=lastSound.duration;
                frame.speed=lastSound.speed;
                frame.playing=true;
                frame.discontinuity=lastSound.discontinuity;
            }
        }
        lastSound=frame;
        audioOutput.Publish(frame);
    }
    void Tick() {
        try {
            Pump();
            RestoreParts();
            PrefetchMotion();
            Watch();
            CheckFaces();
            TuneLive();
            SyncSound();
        }
        catch (...) { Finish(localizer.Text("error.reply","Unexpected IPC reply. Refresh the model list")); }
    }
    void ApplyEdits(const Layout& before, bool forcePlacement=false) {
        if (!settings.Save()) message=localizer.Text("error.save","Could not queue settings");
        if (forcePlacement || !before.SamePlacement(settings.layout)) {
            ground.reset();
            if (lead && partner && !Pending(0) && !Pending(1))
                Submit(Job::origin,ipc::kStudioModel,ipc::StudioModelQuery{lead-1});
        } else if (before.tuning!=settings.layout.tuning || before.animations!=settings.layout.animations ||
                   before.expressionStrength!=settings.layout.expressionStrength) {
            feedback={};
            tuningDirty=HasPair();
        }
    }
    void ProfileButtons(float width,auto& button,auto& same) {
        if (button(localizer.Text("placement.remember","Remember placement"),!settings.layoutKey.empty()))
            Remember();
        same();
        const bool undo=button(localizer.Text("placement.undo","Undo"),!history.empty());
        same();
        const bool restore=button(localizer.Text("placement.restore","Restore saved"),
                                  settings.placements.contains(settings.layoutKey) ||
                                  settings.characterExpressions.contains(CharacterCode(0)) ||
                                  settings.characterExpressions.contains(CharacterCode(1)));
        if (width>670) same();
        const bool reset=button(localizer.Text("reset","Use source layout"));
        if (!undo && !restore && !reset) return;
        const auto before=settings.layout;
        if (undo) {
            settings.layout=history.back();
            history.pop_back();
            lastControl.clear();
        } else {
            settings.layout=restore?SavedLayout(pair->layout):pair->layout;
            Record(before);
        }
        ApplyEdits(before,reset || restore);
    }
    void EditRoleButtons(float width,auto& choice,auto& same) {
        for (size_t i=0;i<2;++i) {
            if (i) same();
            const auto name=RoleName(i);
            const std::array<std::string_view,1> args{name};
            const auto label=i?localizer.Format("edit.partner","Edit partner  {0}",args):
                               localizer.Format("edit.lead","Edit lead  {0}",args);
            if (choice(label+(i?"###tunePartner":"###tuneLead"),editRole==i,(width-44)/2,32) &&
                editRole!=i) {
                editRole=i;
                lastControl.clear();
            }
        }
    }
    void TuningPanel(float width,auto& choice,auto& button,auto& slider,auto& text,auto& same,auto& line) {
        if (!HasPair()) text(localizer.Text("tune.preview","Play the duet to preview adjustments, then pause to refine a frame"));
        auto& pose=settings.layout.tuning[editRole];
        const std::array parts{
            localizer.Text("tune.leftarm","Left arm"),localizer.Text("tune.rightarm","Right arm"),
            localizer.Text("tune.leftleg","Left leg"),localizer.Text("tune.rightleg","Right leg"),
            localizer.Text("tune.torso","Torso"),localizer.Text("tune.body","Whole body")};
        auto row=[&](const auto& names,size_t& selected) {
            const size_t columns=(std::min)(names.size(),width>=640?size_t{6}:size_t{3});
            for (size_t i=0;i<names.size();++i) {
                if (i%columns) same();
                if (choice(names[i],selected==i,(width-32)/columns-8,28) && selected!=i) {
                    selected=i;
                    translateJoint=false;
                    lastControl.clear();
                }
            }
        };
        const auto previousPart=part;
        row(parts,part);
        if (part!=previousPart) joint=0;
        if (part<2) {
            const std::array arm{localizer.Text("tune.handtarget","Hand target"),
                localizer.Text("tune.shoulder","Shoulder"),localizer.Text("tune.upperarm","Upper arm"),
                localizer.Text("tune.elbow","Elbow"),localizer.Text("tune.wrist","Wrist")};
            row(arm,joint);
        } else if (part<4) {
            const std::array leg{localizer.Text("tune.foottarget","Foot target"),
                localizer.Text("tune.thigh","Thigh"),localizer.Text("tune.knee","Knee"),
                localizer.Text("tune.ankle","Ankle"),localizer.Text("tune.toe","Toes")};
            row(leg,joint);
        } else if (part==4) {
            const std::array torso{localizer.Text("tune.pelvis","Pelvis"),localizer.Text("tune.waist","Waist"),
                localizer.Text("tune.spine","Spine"),localizer.Text("tune.chest","Chest"),
                localizer.Text("tune.neck","Neck"),localizer.Text("tune.head","Head")};
            row(torso,joint);
        }
        line();
        const auto before=settings.layout;
        const auto id=std::format("##tune-{}-{}-{}-",editRole,part,joint);
        std::string control;
        auto adjust=[&](const std::string& label,float& value,float limit,int index,float base=0.f) {
            const auto key=id+std::to_string(index);
            float shown=value+base;
            if (slider(label+key,shown,base-limit,base+limit,(std::max)(120.f,width-258.f))) {
                value=std::clamp(std::round((shown-base)*10.f)/10.f,-limit,limit);
                control=key;
            }
        };
        if (part==5) {
            adjust(localizer.Text("tune.forward","Forward (cm)"),pose.body[0],150,0);
            adjust(localizer.Text("tune.right","Right (cm)"),pose.body[1],150,1);
            adjust(localizer.Text("tune.up","Up (cm)"),pose.body[2],150,2);
            adjust(localizer.Text("tune.pitch","Pitch (deg)"),pose.body[3],180,3);
            adjust(localizer.Text("tune.yaw","Yaw (deg)"),pose.body[4],180,4);
            adjust(localizer.Text("tune.roll","Roll (deg)"),pose.body[5],180,5);
            if (button(localizer.Text("tune.resetbody","Reset body transform"))) pose.body={};
        } else if (part<4 && joint==0) {
            auto& target=pose.targets[part];
            adjust(localizer.Text("tune.left","Left (cm)"),target[0],50,0);
            adjust(localizer.Text("tune.up","Up (cm)"),target[1],50,1);
            adjust(localizer.Text("tune.forward","Forward (cm)"),target[2],50,2);
            if (button(localizer.Text("tune.resettarget","Reset target"))) target={};
            same();
            const auto reach=feedback.reach[editRole][part];
            if (reach==2) text(localizer.Text("tune.clamped","Target beyond reach, using the closest pose"));
            else if (reach<0) text(localizer.Text("tune.missing","This model lacks the required bones"));
            else text(localizer.Text("tune.axis","Relative to the body. Negative moves right, down or back"));
            line();
        } else {
            const size_t bone=part==4?16+joint:4*part+joint-1;
            auto& values=pose.joints[bone];
            if (choice(localizer.Text("tune.rotate","Rotation"),!translateJoint,116)) translateJoint=false;
            same();
            if (choice(localizer.Text("tune.move","Local position"),translateJoint,126)) translateJoint=true;
            if (translateJoint) {
                adjust(localizer.Text("tune.tx","Local X (cm)"),values[3],15,3);
                adjust(localizer.Text("tune.ty","Local Y (cm)"),values[4],15,4);
                adjust(localizer.Text("tune.tz","Local Z (cm)"),values[5],15,5);
            } else {
                adjust(localizer.Text("tune.rx","X rotation (deg)"),values[0],180,0);
                adjust(localizer.Text("tune.ry","Y rotation (deg)"),values[1],180,1);
                adjust(localizer.Text("tune.rz","Z rotation (deg)"),values[2],180,2);
            }
            adjust(localizer.Text("tune.ratio","Joint amplitude (%)"),values[6],100,6,100.f);
            if (button(localizer.Text("tune.resetjoint","Reset joint"))) values={};
        }
        if (part<4) {
            if (joint!=0) same();
            if (button(localizer.Text("tune.resetlimb","Reset limb"))) {
                pose.targets[part]={};
                for (size_t i=0;i<4;++i) pose.joints[4*part+i]={};
            }
        }
        same();
        if (button(localizer.Text("tune.resetrole","Reset this role"))) {
            pose={};
            settings.layout.animations[editRole]={};
            settings.layout.expressionStrength[editRole]=100.f;
        }
        if (before!=settings.layout) {
            Record(before,control);
            message.clear();
            ApplyEdits(before);
        }
        line();
        ProfileButtons(width,button,same);
    }
    void SaveCharacterExpression() {
        const auto code=CharacterCode(editRole);
        if (code.empty()) return;
        const auto before=settings.layout;
        auto [it,inserted]=settings.characterExpressions.try_emplace(code);
        const auto old=it->second;
        it->second=before.GetExpression(editRole);
        for (size_t i=0;i<2;++i) {
            if (CharacterCode(i)!=code) continue;
            if (HasExpressionOverride(i)) {
                settings.layout.SetExpression(i,settings.placements.at(settings.layoutKey).GetExpression(i));
            } else if (i==editRole || before.GetExpression(i)==old) {
                settings.layout.SetExpression(i,it->second);
            }
        }
        if (!settings.Save()) {
            if (inserted) settings.characterExpressions.erase(it);
            else it->second=old;
            settings.layout=before;
            message=localizer.Text("error.save","Could not queue settings");
            return;
        }
        tuningDirty=true;
        message=HasExpressionOverride(editRole)
            ?localizer.Text("expression.global.local","Character default saved. This group uses its own expression.")
            :localizer.Text("expression.global.saved","Character default saved");
    }
    void SaveGroupExpression(bool inherit) {
        if (inherit && !HasExpressionOverride(editRole)) {
            const auto before=settings.layout;
            settings.layout.SetExpression(editRole,CharacterExpression(editRole));
            if (settings.Save()) {
                tuningDirty=true;
                message=localizer.Text("expression.inherited","Now using the character default");
            } else {
                settings.layout=before;
                message=localizer.Text("error.save","Could not queue settings");
            }
            return;
        }
        if (settings.layoutKey.empty()) return;
        const auto it=settings.placements.find(settings.layoutKey);
        if (it==settings.placements.end() && settings.placements.size()>=1024) {
            message=localizer.Text("placement.full","Up to 1024 placements can be saved");
            return;
        }
        Layout saved=it==settings.placements.end()?Layout{0,0,0,180}:it->second;
        const auto before=settings.layout;
        saved.expressionOverrides[editRole]=!inherit;
        saved.SetExpression(editRole,inherit?Expression{}:before.GetExpression(editRole));
        if (inherit) settings.layout.SetExpression(editRole,CharacterExpression(editRole));
        const auto success=inherit ? localizer.Text("expression.inherited","Now using the character default")
                                   : localizer.Text("expression.local.saved","Expression saved for this group");
        if (!SavePlacement(std::move(saved),success)) settings.layout=before;
        else if (inherit) tuningDirty=true;
    }
    void ExpressionPanel(float width,auto& choice,auto& button,auto& slider,auto& text,auto& same,auto& line) {
        if (!HasPair() || faceUnavailable) {
            text(localizer.Text("expression.preview","Click Play duet to connect both tracks for expression editing"));
            return;
        }
        if (!FacesReady()) {
            text(localizer.Text("expression.checking","Checking this model's facial controls..."));
            return;
        }
        const auto code=CharacterCode(editRole);
        const auto skin=FaceSkin(editRole);
        const bool forced=settings.boneFaces.contains(skin);
        const auto mode=forced ? localizer.Text("expression.bones.on","Force bone simulation (on)")
                               : localizer.Text("expression.bones.off","Force bone simulation (off)");
        if (choice(mode+"###bone-mode",forced,220,28,!skin[0].empty() && (forced || settings.boneFaces.size()<1024))) {
            SetFaceMode(skin);
            return;
        }
        if (faceModeUnavailable)
            text(localizer.Text("expression.bones.unavailable","Bone mode unavailable. Update Better Pose and reload the duet."));
        else if (forced)
            text(localizer.Text("expression.bones.scope","This outfit uses bone controls only"));
        const bool local=HasExpressionOverride(editRole);
        const bool global=settings.characterExpressions.contains(code);
        if (button(localizer.Text("expression.global","Save character default"),!code.empty()))
            SaveCharacterExpression();
        if (width>=410) same();
        if (button(localizer.Text("expression.local","Save for this group"),!settings.layoutKey.empty()))
            SaveGroupExpression(false);
        if (width>=610) same();
        if (button(localizer.Text("expression.inherit","Use character default"),local || global))
            SaveGroupExpression(true);
        if (local) text(localizer.Text("expression.scope.local","This group has its own expression"));
        else if (global) text(localizer.Text("expression.scope.global","This group inherits the character default"));
        line();
        const auto supported=faceStatus->supported[editRole];
        if (faceStatus->failed[editRole])
            text(localizer.Text("expression.failed","Could not apply the expression. Reload the duet to retry"));
        else if (!supported)
            text(localizer.Text("expression.none","No matching facial controls on this model. Try a different skin or character"));
        auto& values=settings.layout.tuning[editRole].expressions;
        auto& animation=settings.layout.animations[editRole];
        auto& strength=settings.layout.expressionStrength[editRole];
        const auto now=Clock::now();
        if (supported) {
            const auto previous=settings.layout;
            const auto strengthId="##expr-strength-"+std::to_string(editRole);
            float percent=strength;
            const auto strengthLabel=localizer.Text("expression.strength","Overall strength (%)");
            if (slider(strengthLabel+strengthId,percent,0,200,(std::max)(100.f,width-275.f)))
                strength=std::clamp(std::round(percent),0.f,200.f);
            if (width>=430) same();
            const bool resetStrength=button(localizer.Text("expression.strength.reset","100%"),strength!=100.f,68);
            if (resetStrength) strength=100.f;
            text(localizer.Text("expression.dynamic","Dynamic expressions"));
            const auto dynamicColumns=width>=490 ? 3u : 2u;
            const float dynamicTile=(width-36.f-8.f*(dynamicColumns-1))/dynamicColumns;
            for (size_t i=0;i<face_animation::sequences.size();++i) {
                if (i%dynamicColumns) same();
                const auto& sequence=face_animation::sequences[i];
                const bool selected=animation.sequence==i+1;
                const auto label=localizer.Label(sequence.key,sequence.label,sequence.key);
                if (choice(label,selected,dynamicTile,27)) animation.Start(i,now);
            }
            if (animation.sequence) {
                const auto toggle=animation.paused ? localizer.Text("expression.dynamic.resume","Resume expression")
                                                   : localizer.Text("expression.dynamic.pause","Pause expression");
                const auto sync=animation.followBody ?
                    localizer.Text("expression.dynamic.follow.on","Follow body (on)") :
                    localizer.Text("expression.dynamic.follow.off","Follow body (off)");
                if (choice(sync+"###follow-body",animation.followBody,144,27))
                    animation.ToggleFollow(now,BodyPhase());
                if (width>=500) same();
                if (button(toggle)) animation.Toggle(now,BodyPhase());
                same();
                if (button(localizer.Text("expression.dynamic.stop","Stop dynamic"))) animation={};
            }
            const bool strengthChanged=previous.expressionStrength[editRole]!=strength;
            if (strengthChanged || previous.animations!=settings.layout.animations) {
                Record(previous,strengthChanged && !resetStrength ? strengthId : "");
                ApplyEdits(previous);
            }
            line();
            text(localizer.Text("look.title","Expression presets"));
            const auto columns=width>=490 ? 4u : 2u;
            const float tile=(width-36.f-8.f*(columns-1))/columns;
            for (size_t i=0;i<face::presets.size();++i) {
                if (i%columns) same();
                const auto& preset=face::presets[i];
                const auto target=preset.look.Resolve(supported);
                const bool available=i==0 || target!=face::Values{};
                const bool selected=!animation.sequence && target==values;
                if (choice(localizer.Text(preset.key,preset.label),available && selected,tile,27,available)
                    && !selected) {
                    const auto oldLayout=settings.layout;
                    animation={};
                    values=target;
                    Record(oldLayout);
                    ApplyEdits(oldLayout);
                }
            }
            line();
        }
        const std::array labels{
            localizer.Text("expression.blink","Blink"),localizer.Text("expression.eyes","Eyes"),
            localizer.Text("expression.brows","Brows"),localizer.Text("expression.smile","Smile"),
            localizer.Text("expression.mouth","Mouth open"),localizer.Text("expression.pucker","Lip pucker"),
            localizer.Text("expression.gaze.left","Look left"),localizer.Text("expression.gaze.right","Look right"),
            localizer.Text("expression.gaze.up","Look up"),localizer.Text("expression.gaze.down","Look down"),
            localizer.Text("expression.raised","Raise brows"),localizer.Text("expression.pressed","Lower brows"),
            localizer.Text("expression.angry","Furrow"),localizer.Text("expression.sad","Sad brows"),
            localizer.Text("expression.frown","Frown"),localizer.Text("expression.blush","Blush"),
            localizer.Text("expression.u","U vowel"),localizer.Text("expression.o","O vowel"),
            localizer.Text("expression.wide","Wide eyes"),localizer.Text("expression.stretch","Lip stretch")};
        static_assert(labels.size()==face::Count);
        const auto displayed=animation.sequence ? animation.Sample(supported,now,BodyPhase()) : values;
        const bool twoColumns=width>=600;
        const float sliderWidth=twoColumns ? width/2-144.f : (std::max)(120.f,width-210.f);
        size_t visible=0;
        const auto before=settings.layout;
        std::string missing;
        for (size_t i=0;i<labels.size();++i) {
            if (!(supported & (1u<<i))) {
                if (!missing.empty()) missing+=", ";
                missing+=labels[i];
                continue;
            }
            if (twoColumns && visible%2) same();
            ++visible;
            float value=displayed[i];
            if (slider(labels[i]+"##expr-"+std::to_string(editRole)+"-"+std::to_string(i),
                       value,0,100,sliderWidth)) {
                if (animation.sequence) {
                    values=displayed;
                    animation={};
                }
                values[i]=std::clamp(value,0.f,100.f);
                Record(before,"expr-"+std::to_string(editRole)+"-"+std::to_string(i));
                ApplyEdits(before);
            }
        }
        if (supported && !missing.empty())
            text(localizer.Format("expression.unsupported","Unavailable on this model: {0}",std::array<std::string_view,1>{missing}));
        if (button(localizer.Text("expression.reset","Reset expression"))) {
            const auto previous=settings.layout;
            animation={};
            strength=100.f;
            values={};
            Record(previous);
            ApplyEdits(previous);
        }
        same();
        if (button(localizer.Text("expression.reset_role","Reset this role’s pose and expression"))) {
            const auto previous=settings.layout;
            animation={};
            strength=100.f;
            settings.layout.tuning[editRole]={};
            Record(previous);
            ApplyEdits(previous);
        }
        line();
        ProfileButtons(width,button,same);
    }
    std::string SurfaceKey(size_t index) const {
        const auto code=CharacterCode(index);
        // Two copies of one character may have different settings.
        return code.empty() ? std::string{} : (index ? "partner/" : "lead/")+code;
    }
    int DropletAmount(size_t index) const {
        const auto it=settings.droplets.find(SurfaceKey(index));
        return it==settings.droplets.end() ? 0 : it->second;
    }
    static void ANOMALY_CALL SurfaceActorReady(void* raw,Handle,AnomalyStatusV1 result,AnomalyByteSpanV1 bytes) noexcept {
        auto& stage=*static_cast<Stage*>(raw);
        ipc::Actor target{};
        if (result.code || !ipc::Read(bytes,target) || !target.generation) target={};
        std::scoped_lock lock(stage.mutex);
        stage.surfaceReply=target;
    }
    std::array<int,2> SurfaceAmounts() {
        std::array<int,2> amounts{};
        const bool clearing=job==Job::stopForClear || job==Job::clearing || refreshingAfterClear;
        if (surfaceCall.id) {
            std::optional<ipc::Actor> target;
            {
                std::scoped_lock lock(mutex);
                target.swap(surfaceReply);
            }
            if (target) {
                surfaceCall={};
                const auto* model=Find(surfaceRole ? partner : lead);
                if (!clearing && model && model->generation==surfaceModel.generation &&
                    model->id==surfaceModel.id && !Pending(surfaceRole) && target->id)
                    stageCamera.actors[surfaceRole]=*target;
            }
        }
        const bool wantSync=wardrobe.roles[0].pendingSync || wardrobe.roles[1].pendingSync;
        if (clearing || (settings.droplets.empty() && !wantSync)) return amounts;
        const auto now=Clock::now();
        for (size_t i=0;i<amounts.size();++i) {
            const auto* model=Find(i ? partner : lead);
            if (!model || Pending(i)) continue;
            amounts[i]=DropletAmount(i);
            const bool needActor=amounts[i]!=0 || wardrobe.roles[i].pendingSync;
            // Before the first motion import, resolve the selected Studio model independently.
            if (!needActor || stageCamera.actors[i].id || surfaceCall.id ||
                now<nextSurfaceQuery[i] || !ipc_service) continue;
            nextSurfaceQuery[i]=now+1s;
            surfaceRole=i;
            surfaceModel={model->generation,model->id};
            const auto selector=ipc::kActor.Selector();
            if (!Succeeded(ipc_service->invoke_async(ipc_service->user,&selector,
                    {reinterpret_cast<const uint8_t*>(&surfaceModel),sizeof(surfaceModel)},
                    SurfaceActorReady,this,&surfaceCall))) surfaceCall={};
        }
        return amounts;
    }
    void UpdateSurfaces() {
        surfaces.Update(stageCamera,SurfaceAmounts());
    }
    void UpdateWardrobe() {
        const bool clearing=job==Job::stopForClear || job==Job::clearing || refreshingAfterClear;
        std::array<bool,2> enabled{};
        for (size_t i=0;i<enabled.size();++i) {
            const auto* model=Find(i ? partner : lead);
            enabled[i]=!clearing && model!=nullptr;
        }
        wardrobe.Update(stageCamera,enabled,[&](size_t index,const wardrobe::SyncResult& res) {
            const auto roleName=RoleName(index);
            if (res.status==wardrobe::SyncStatus::Synced) {
                const auto m=std::to_string(res.materials);
                const auto s=std::to_string(res.sections);
                const auto f=std::to_string(res.morphs);
                message=localizer.Format("wardrobe.synced","Synced {0} outfit ({1} materials / {2} sections / {3} morphs)",
                    std::array<std::string_view,4>{roleName,m,s,f});
            } else if (res.status==wardrobe::SyncStatus::Unchanged) {
                message=localizer.Format("wardrobe.unchanged","{0} outfit already matches the active player",
                    std::array<std::string_view,1>{roleName});
            } else if (res.status==wardrobe::SyncStatus::Mismatch) {
                message=localizer.Text("wardrobe.mismatch","No loaded party character matches this outfit; switch to that character once before syncing");
            } else {
                message=localizer.Format("wardrobe.failed","Could not sync outfit: {0}",
                    std::array<std::string_view,1>{res.detail});
            }
        });
    }
    void SurfacePanel(float width,auto& button,auto& slider,auto& text) {
        const auto key=SurfaceKey(editRole);
        if (key.empty()) {
            text(localizer.Text("surface.choose","Select a character to adjust the surface"));
            return;
        }
        const int before=DropletAmount(editRole);
        int amount=before;
        float value=static_cast<float>(before);
        const auto label=localizer.Text("surface.drops","Droplets (%)")+"##surface-"+std::to_string(editRole);
        if (slider(label,value,0,100,(std::max)(120.f,width-185.f)))
            amount=static_cast<int>(std::round(std::clamp(value,0.f,100.f)));
        if (button(localizer.Text("surface.reset","Restore original material"),amount>0)) amount=0;
        if (amount!=before) {
            if (amount) settings.droplets[key]=amount;
            else settings.droplets.erase(key);
            if (!settings.Save()) {
                if (before) settings.droplets[key]=before;
                else settings.droplets.erase(key);
                amount=before;
                message=localizer.Text("error.save","Could not queue settings");
            }
        }
        auto& live=surfaces.roles[editRole];
        using surface::Status;
        if (!surfaces.materials) {
            text(localizer.Text("surface.unavailable","Material controls are unavailable in this session"));
            if (!surfaces.error.empty()) text(surfaces.error);
        } else if (live.status==Status::RestoreFailed) {
            text(localizer.Text("surface.restorefailed","A material could not be restored. Retry after the scene loads"));
        } else if (Pending(editRole) || !Find(editRole ? partner : lead)) {
            text(localizer.Text("surface.wait","The effect applies when the selected model appears on stage"));
        } else if (amount && !stageCamera.actors[editRole].id) {
            text(localizer.Text("surface.loading","Waiting for the model. Refresh models if it has changed."));
        } else if (amount && live.droplets==amount &&
                   camera_director::Same(live.actor,stageCamera.actors[editRole])) {
            if (live.status==Status::Applied) {
                const auto count=std::to_string(live.slots.size());
                text(localizer.Format("surface.applied","Droplet map applied to {0} material slots",
                     std::array<std::string_view,1>{count}));
            } else if (live.status==Status::Unsupported) {
                text(localizer.Text("surface.nomap","No compatible droplet map slot found on this outfit"));
            } else if (live.status==Status::Failed) {
                text(localizer.Text("surface.failed","Material update failed. Refresh models and retry"));
            }
        }
        if ((live.status==Status::Failed || live.status==Status::Unsupported || live.status==Status::RestoreFailed) &&
            button(localizer.Text("surface.retry","Retry material update"))) live.retry=true;
        text(localizer.Text("surface.hint","Set droplets to zero to restore this character's original materials"));
    }
    void ProcessCameraMouse(bool captured) {
        auto& cam=stageCamera;
        if (!cam.input || !cam.input->snapshot || cam.mode==camera::Mode::Game ||
            cam.inputPaused || !camera::Camera::GameFocused()) {
            lastCameraInput={};
            return;
        }
        const auto slot=static_cast<size_t>(cam.mode)-1;
        if (slot>=settings.cameraViews.size()) {
            lastCameraInput={};
            return;
        }
        AnomalyInputSnapshotV1 input{sizeof(input)};
        if (job!=Job::idle || captured ||
            !Succeeded(cam.input->snapshot(cam.input->user,&input)) ||
            !(input.capture_flags&ANOMALY_INPUT_CAPTURE_V1_MOUSE)) {
            lastCameraInput={};
            return;
        }
        if (input.sequence==lastCameraInput.sequence) return;
        const auto previous=settings.cameraViews[slot];
        const auto held=input.mouse_buttons&lastCameraInput.mouse_buttons;
        const float dx=input.mouse_x-lastCameraInput.mouse_x;
        const float dy=input.mouse_y-lastCameraInput.mouse_y;
        auto& view=settings.cameraViews[slot];
        auto& values=view.values;
        if (held&2) {
            values[4]=std::remainder(values[4]+dx*.2f,360.f);
            values[3]=std::clamp(values[3]-dy*.2f,-89.f,89.f);
        }
        if (held&4) camera::Pan(view,cam.mode,cam.freeBase,dx,dy);
        values[6]=std::clamp(values[6]-input.mouse_wheel/60.f,20.f,150.f);
        lastCameraInput=input;
        if (view.Persistent(cam.mode)!=previous.Persistent(cam.mode) && !settings.Save()) {
            view=previous;
            message=localizer.Text("error.save","Could not queue settings");
        }
    }

    void CameraPanel(float width,auto& choice,auto& button,
                     auto& slider,auto& text,auto& same,auto& line) {
        using camera::State;
        auto& cam=stageCamera;
        if (cam.state==State::Unavailable) {
            text(localizer.Text("camera.unavailable","Camera services are unavailable in this session"));
            if (!cam.error.empty()) text(cam.error);
            return;
        }
        const bool bound=HasPair() && cam.actors[0].id && cam.actors[1].id;
        const std::array modes{localizer.Text("camera.game","Game view"),localizer.Text("camera.free","Free camera"),
            localizer.Text("camera.lead","Lead POV"),localizer.Text("camera.partner","Partner POV")};
        const size_t columns=width>=500 ? 4 : 2;
        for (size_t i=0;i<modes.size();++i) {
            if (i%columns) same();
            const auto nextMode=static_cast<camera::Mode>(i);
            if (choice(modes[i],cam.mode==nextMode,(width-32)/columns-8,31,i<2 || bound)) {
                cam.Select(nextMode);
                lastCameraInput={};
            }
        }
        if (cam.state==State::Waiting)
            text(localizer.Text("camera.wait","Waiting for camera control"));
        if (cam.state==State::InputUnavailable)
            text(localizer.Text("camera.input","Could not reserve movement keys. Close conflicting shortcuts and try again"));
        if (cam.state==State::KeysHeld)
            text(localizer.Text("camera.held","Release WASD before entering free camera"));
        if (cam.state==State::NoHead)
            text(localizer.Text("camera.nohead","Head pose unavailable. Play the duet again to reconnect the models"));
        if (cam.state==State::Lost)
            text(localizer.Text("camera.lost","Camera control ended. Check the current scene and other active cameras"));
        if (!cam.error.empty()) text(cam.error);
        if (!bound) text(localizer.Text("camera.pair","Play the duet to enable both first-person views"));
        if (cam.mode==camera::Mode::Game) return;

        const auto slot=static_cast<size_t>(cam.mode)-1;
        auto& view=settings.cameraViews[slot];
        const auto previous=view;
        auto& values=view.values;
        line();
        const std::array labels{localizer.Text("camera.forward","Forward (cm)"),
            localizer.Text("camera.right","Right (cm)"),localizer.Text("camera.up","Up (cm)"),
            localizer.Text("camera.pitch","Pitch (deg)"),localizer.Text("camera.yaw","Yaw (deg)"),
            localizer.Text("camera.roll","Roll (deg)"),localizer.Text("camera.fov","FOV (deg)")};
        const auto length=(std::max)(120.f,width-224.f);
        for (size_t axis=0;axis<values.size();++axis) {
            const float limit=camera::Limit(cam.mode,axis);
            const float low=axis==6 ? 20.f : -limit;
            const float high=axis==6 ? 150.f : limit;
            float value=values[axis];
            if (slider(labels[axis]+std::format("##cam-{}-{}",slot,axis),value,low,high,length))
                values[axis]=std::clamp(std::round(value*10.f)/10.f,low,high);
        }
        if (button(localizer.Text("camera.reset","Reset this view"))) view=camera::defaults[slot];
        if (cam.mode==camera::Mode::Free)
            text(localizer.Text("camera.keys","WASD moves the camera. Hold Shift to speed up. Hiding the interface keeps the current view and pauses camera controls."));
        text(localizer.Text("camera.mouse","Outside the panel, drag right to turn, drag middle to pan, and scroll to change FOV"));
        if (view.Persistent(cam.mode)!=previous.Persistent(cam.mode) && !settings.Save()) {
            view=previous;
            message=localizer.Text("error.save","Could not queue settings");
        }
    }
    void AudioPanel(float width,auto& choice,auto& button,auto& slider,auto& text,auto& same,auto& line) {
        auto& mix=settings.audio;
        const auto previous=mix;
        const auto loaded=library.audio ? library.audio->loaded : 0;
        const auto count=std::to_string(loaded);
        text(localizer.Format("sound.files","Library audio folder · {0}/9 WAV files",
                              std::array<std::string_view,1>{count}));
        if (loaded<sound::files.size())
            text(localizer.Text("sound.missing","Place 16-bit PCM WAV files in the audio folder beside library.json, then reselect the library"));
        if (loaded && library.indexedSounds<library.count)
            text(localizer.Text("sound.index","Missing audio cues use stage labels and automatic beat detection for rhythmic loops"));
        if (audioOutput.failed)
            text(localizer.Text("sound.error","Audio output unavailable. Check the default playback device"));
        const float tile=(width-52.f)/3;
        auto toggle=[&](const std::string& label,bool& enabled) {
            if (choice(label,enabled,tile,28)) enabled=!enabled;
        };
        toggle(mix.linked ? localizer.Text("sound.on","Sound on") : localizer.Text("sound.off","Sound off"),mix.linked);
        same();
        toggle(localizer.Text("sound.stage","Follow stage"),mix.followStage);
        same();
        toggle(localizer.Text("sound.speed","Follow speed"),mix.followSpeed);
        line();
        const std::array channels{
            localizer.Text("sound.hit","Impact"),localizer.Text("sound.wet","Wet sound"),
            localizer.Text("sound.tail","Climax effect"),localizer.Text("sound.voice","Voice")};
        auto adjust=[&](const std::string& label,int& setting,float low,float high) {
            float value=static_cast<float>(setting);
            if (slider(label,value,low,high,(std::max)(120.f,width-210.f)))
                setting=static_cast<int>(std::round(std::clamp(value,low,high)));
        };
        adjust(localizer.Text("sound.volume","Stage volume (%)"),mix.volume,0,sound::Settings::maxVolume);
        for (size_t i=0;i<channels.size();++i) adjust(channels[i],mix.levels[i],0,100);
        const std::array voices{localizer.Text("sound.mute","Mute voice"),localizer.Text("sound.light","Light"),
                                localizer.Text("sound.deep","Deep")};
        for (int i=0;i<3;++i) {
            if (i) same();
            if (choice(voices[i],mix.voice==i,tile,28)) mix.voice=i;
        }
        adjust(localizer.Text("sound.rate","Voice speed (%)"),mix.rate,75,125);
        line();
        text(localizer.Text("sound.preview","Preview"));
        const std::array previews{channels[0],channels[1],channels[2],localizer.Text("sound.normal","Regular voice"),
            localizer.Text("sound.oral","Oral voice"),localizer.Text("sound.peak","Climax voice")};
        const int playing=audioOutput.audition.load();
        for (size_t i=0;i<previews.size();++i) {
            if (i%3) same();
            const auto media=sound::Media(i,mix.voice);
            const bool enabled=library.audio && !library.audio->waves[media].samples.empty() && sound::Level(mix,i)>0;
            const bool selected=playing==static_cast<int>(i);
            if (choice(previews[i]+"##preview"+std::to_string(i),selected,tile,27,enabled))
                Preview(selected?-1:static_cast<int>(i));
        }
        if (button(localizer.Text("sound.stop","Stop preview"),playing>=0)) Preview(-1);
        same();
        if (button(localizer.Text("sound.reset","Reset sound"))) {
            mix={};
            Preview(-1);
        }
        if (mix!=previous && !settings.Save()) {
            mix=previous;
            message=localizer.Text("error.save","Could not queue settings");
        }
    }
    void Panel(PanelBuilder& ui) {
        auto text=[&](const std::string& value){ ui.Add({Widget::text,value}); };
        auto button=[&](const std::string& label,bool enabled=true,float width=0,float height=0){
            return ui.Add({Widget::button,label,width,height,enabled && job==Job::idle});
        };
        auto choice=[&](const std::string& label,bool selected,float width,float height=0.f,bool enabled=true) {
            return ui.Add({Widget::choice,label,width,height,enabled && job==Job::idle,selected});
        };
        const float width=ui.input.width, height=ui.input.height;
        const float columnWidth=(std::max)(135.f,(width-60.f)*0.5f);
        const float browserHeight=(std::max)(190.f,height-454.f);
        auto same=[&]{ui.Add({Widget::same});};
        auto line=[&]{ui.Add({Widget::line});};
        if (settings.recovered) {
            text(localizer.Text("settings.recovered","Could not load the previous settings. Check the library and cast."));
            if (button(localizer.Text("library.dismiss","Dismiss"))) settings.recovered=false;
        }
        if (studioProbe.unavailable) text(ProviderMessage(true));
        if (poseProbe.unavailable) text(ProviderMessage(false));
        if (!opened) {
            opened=true;
            if (!library.groups.empty()) current=library.Locate(settings.motion).value_or(Selection{});
            if (current) {
                group=current->group;
                sizeFilter=library.Get(*current).size;
            }
            FilterGroups();
            advanced=library.groups.empty();
            if (current) OpenMotion(*current);
            else if (!settings.library.empty()) OpenLibrary(settings.library);
            else RefreshModels();
        }
        const bool wasAudio=audioPage;
        if (choice(localizer.Text("page.library","Motion library"),!advanced && !tuningPage && !expressionPage && !audioPage && !cameraPage && !surfacePage,96,30,!library.groups.empty()))
            advanced=tuningPage=expressionPage=audioPage=cameraPage=surfacePage=false;
        same();
        if (choice(localizer.Text("page.tuning","Pose and limbs"),tuningPage,108,30,pair!=nullptr)) {
            tuningPage=true;
            expressionPage=audioPage=cameraPage=surfacePage=false;
            advanced=false;
        }
        same();
        if (choice(localizer.Text("page.expression","Expressions"),expressionPage,72,30,pair!=nullptr)) {
            expressionPage=true;
            audioPage=cameraPage=surfacePage=false;
            nextFaceQuery={};
            tuningPage=false;
            advanced=false;
        }
        same();
        if (choice(localizer.Text("page.sound","Sound"),audioPage,102,30,!library.groups.empty())) {
            audioPage=true;
            advanced=tuningPage=expressionPage=cameraPage=surfacePage=false;
            picking.reset();
            dressing.reset();
        }
        if (width>=625) same();
        if (choice(localizer.Text("page.surface","Surface"),surfacePage,91,30)) {
            surfacePage=true;
            advanced=tuningPage=expressionPage=audioPage=cameraPage=false;
            picking.reset();
            dressing.reset();
        }
        same();
        if (choice(localizer.Text("page.camera","Camera"),cameraPage,82,30,pair!=nullptr)) {
            surfacePage=false;
            cameraPage=true;
            advanced=tuningPage=expressionPage=audioPage=false;
            picking.reset();
            dressing.reset();
            lastCameraInput={};
        }
        if (width>=770 || width<625) same();
        if (choice(localizer.Text("page.placement","Placement and files"),advanced,132,30)) {
            advanced=true;
            tuningPage=expressionPage=audioPage=cameraPage=surfacePage=false;
        }
        if (wasAudio && !audioPage) Preview(-1);
        if (width>=1290 || (width>=700 && width<770)) same();
        if (button(localizer.Text("refresh","Refresh models"),true,98,30)) RefreshModels();
        same();
        if (button(localizer.Text("clear.stage","Clear stage"),true,98,30)) {
            ClearStage();
            return;
        }
        if (width>=360) same();
        if (choice(localizer.Text("casts.title","Saved casts"),castPanel,98,30)) {
            castPanel=!castPanel;
            removeCast.reset();
            picking.reset();
            dressing.reset();
            partEditor.reset();
        }
        same();
        const bool front=choice(localizer.Text("spawn.front","In front"),!settings.spawnInPlace,96,30);
        same();
        const bool here=choice(localizer.Text("spawn.here","In place"),settings.spawnInPlace,96,30);
        if ((front || here) && settings.spawnInPlace!=here) {
            settings.spawnInPlace=here;
            if (!settings.Save()) message=localizer.Text("error.save","Could not queue settings");
        }
        if (pair && current) {
            line();
            const auto& selected=library.Get(*current);
            const auto seconds=std::format("{:.2f}",selected.duration);
            const auto& title=library.groups[current->group].name;
            text(localizer.Format("now","{0}   /   {1}    {2}    {3} s",
                 std::array<std::string_view,4>{title,selected.name,selected.size,seconds}));
        }
        if (job!=Job::idle) text(Progress());
        else if (!message.empty()) {
            text(message);
            if (RetryAvailable()) {
                same();
                if (button(localizer.Text("retry","Retry"))) RetryLastError();
            }
        }
        if (job==Job::idle && readError!=LibraryError::none) {
            text(ReadFailure());
            if (button(localizer.Text("library.retry","Retry loading"))) {
                if (retryLibrary) OpenLibrary(loading_path);
                else OpenMotion(loading,switchAndPlay);
            }
            same();
            if (button(localizer.Text("library.dismiss","Dismiss"))) readError=LibraryError::none;
        }
        if ((library.skipped || library.unavailable) && (advanced || !pair || (!tuningPage &&
            !expressionPage && !cameraPage && !surfacePage && !audioPage))) {
            const auto skipped=std::to_string(library.skipped);
            const auto unavailable=std::to_string(library.unavailable);
            text(localizer.Format("library.partial","At load: {0} invalid entries skipped, {1} unavailable motions.",
                 std::array<std::string_view,2>{skipped,unavailable}));
            if (button(localizer.Text("library.rescan","Rescan library"))) OpenLibrary(settings.library);
        }
        if (!pair && library.groups.empty() && !surfacePage) advanced=true;
        line();
        const bool editing=(tuningPage || expressionPage || surfacePage) && !picking && !dressing;
        if (editing) EditRoleButtons(width,choice,same);
        if (!editing && !audioPage && !cameraPage && !picking && !dressing && !partEditor) {
            text(localizer.Text("section.roles","Roles and outfits"));
            line();
        }
        const auto defaultSkin=localizer.Text("fashion.default","Default");
        for (size_t index=0;index<2 && !editing && !audioPage && !cameraPage;++index) {
            const auto name=RoleName(index);
            const auto label=index?localizer.Format("partner","Partner  {0}",std::array<std::string_view,1>{name}):
                                   localizer.Format("lead","Lead  {0}",std::array<std::string_view,1>{name});
            const float roleWidth=(std::max)(95.f,columnWidth-86.f);
            if (choice(label+(index?"###pickPartner":"###pickLead"),picking==index,roleWidth)) {
                partEditor.reset();
                picking=index;
                dressing.reset();
                filter.fill(0);
                confirmReplace=false;
                automatic=false;
                message.clear();
            }
            const bool live=(index?partner:lead)!=0;
            if (live || Choice(index)) {
                if (width>=700) same();
                else line();
                const auto& fashion=settings.fashions[index];
                const std::string shown=live && settings.codes[index].empty()
                    ?localizer.Text("fashion.current","Current appearance")
                    :(fashion.empty()?defaultSkin:fashion);
                const auto skin=localizer.Format("fashion","Skin  {0}",std::array<std::string_view,1>{shown});
                if (choice(skin+(index?"###pickPartnerSkin":"###pickLeadSkin"),dressing==index,roleWidth)) {
                    partEditor.reset();
                    picking.reset();
                    dressing.reset();
                    confirmReplace=false;
                    automatic=false;
                    options.clear();
                    RequestFashions(index);
                }
                if (width>=700) same();
                else line();
                if (choice(localizer.Text("parts.title","Parts")+(index?"###partnerParts":"###leadParts"),
                           partEditor==index,76,0,live && !Pending(index))) {
                    picking.reset();
                    dressing.reset();
                    if (partEditor==index) partEditor.reset();
                    else {
                        partEditor=index;
                        RequestParts(index);
                    }
                }
                same();
                if (button(localizer.Text("wardrobe.sync","Sync outfit")+(index?"###partnerSyncOutfit":"###leadSyncOutfit"),
                           live && !Pending(index) && wardrobe.ops.has_value(),84)) {
                    wardrobe.RequestSync(index);
                    message=localizer.Text("wardrobe.syncing","Syncing outfit from player...");
                }
            }
        }
        if (editing || cameraPage || audioPage || picking || dressing) partEditor.reset();
        if (picking || dressing || partEditor) castPanel=false;
        if (castPanel) {
            const auto selected=SelectedCast();
            const auto& casts=settings.casts;
            const bool saved=std::find(casts.begin(),casts.end(),selected)!=casts.end();
            line();
            const auto saveLabel=saved?localizer.Text("casts.saved","Cast saved"):
                localizer.Text("casts.save","Save current cast");
            if (button(saveLabel,selected.Valid() && !saved)) SaveCast(selected);
            same();
            if (button(localizer.Text("casts.close","Close"))) castPanel=false;
            if (!selected.Valid()) text(localizer.Text("casts.pick","Choose both characters to save a cast."));
            if (!casts.empty()) {
                text(pair?localizer.Text("casts.play","Select a cast to play the current motion with both saved skins."):
                          localizer.Text("casts.select","Select a cast, then choose a motion library."));
            }
            for (size_t i=0;i<casts.size();++i) {
                const auto suffix="##cast"+std::to_string(i);
                if (choice(CastLabel(casts[i])+suffix,casts[i]==selected,(std::max)(140.f,width-218.f),30)) {
                    SwitchCast(casts[i]);
                    break;
                }
                same();
                if (removeCast==i) {
                    if (button(localizer.Text("casts.confirm","Remove?")+suffix+"yes")) {
                        RemoveCast(i);
                        break;
                    }
                    same();
                    if (button(localizer.Text("cancel","Cancel")+suffix+"no")) removeCast.reset();
                } else if (button(localizer.Text("casts.remove","Remove")+suffix+"remove")) removeCast=i;
            }
            return;
        }
        if (partEditor) {
            const auto index=*partEditor;
            const auto& outfit=outfits[index];
            line();
            const auto name=RoleName(index);
            text(localizer.Format("parts.for","Accessories for {0}",std::array<std::string_view,1>{name}));
            if (outfit.failed && job!=Job::parts) {
                if (button(localizer.Text("parts.retry","Retry"))) RequestParts(index);
            } else if (job!=Job::parts || editingParts) {
                if (outfit.entries.empty()) text(localizer.Text("parts.empty","No separate accessories for this skin"));
                else text(localizer.Text("parts.hint","Auto follows the last game setting, or shows the accessory if unknown."));
                for (size_t i=0;i<outfit.entries.size();++i) {
                    const auto& entry=outfit.entries[i];
                    const auto& label=outfit.labels.at(i);
                    const auto suffix="##entry"+std::to_string(i);
                    using Mode=ipc::PartMode;
                    if (choice(localizer.Text("parts.auto","Auto")+suffix+"a",entry.mode==Mode::automatic,70))
                        SetPart(index,i,Mode::automatic);
                    same();
                    if (choice(localizer.Text("parts.show","Show")+suffix+"s",entry.mode==Mode::show,70))
                        SetPart(index,i,Mode::show);
                    same();
                    if (choice(localizer.Text("parts.hide","Hide")+suffix+"h",entry.mode==Mode::hide,70))
                        SetPart(index,i,Mode::hide);
                    same();
                    text(label);
                }
            }
            if (button(localizer.Text("parts.done","Done"))) partEditor.reset();
            return;
        }
        if (dressing) {
            const auto index=*dressing;
            const bool live=(index?partner:lead)!=0;
            const auto& selected=live && !Pending(index)?currentFashion:settings.fashions[index];
            const auto name=RoleName(index);
            text(index?localizer.Format("fashion.partner","Choose partner skin for {0}",std::array<std::string_view,1>{name}):
                       localizer.Format("fashion.lead","Choose lead skin for {0}",std::array<std::string_view,1>{name}));
            if (button(localizer.Text("cancel","Cancel"))) dressing.reset();
            same();
            if (button((selected.empty()?"[x] ":"")+defaultSkin+"##defaultSkin")) ChooseFashion(index,{});
            if (options.empty()) text(localizer.Text("fashion.empty","Only the default skin is available"));
            for (const auto& option:options) {
                if (button((option==selected?"[x] ":"")+option+"##skin"+option)) ChooseFashion(index,option);
            }
            return;
        }
        if (picking) {
            const size_t index=*picking;
            ui.Search(localizer.Text("search","Search name or code"),filter);
            if (button(localizer.Text("cancel","Cancel"))) picking.reset();
            if (!models.empty()) text(localizer.Text("existing","Models already on stage"));
            for (const auto& model:models) {
                const auto name=ModelLabel(model);
                if (name.find(filter.data())==std::string::npos) continue;
                if (button("#"+std::to_string(model.id)+" "+name)) Choose(index,model.id,{});
            }
            text(localizer.Text("catalog","Spawn a character"));
            size_t column=0;
            for (const auto& entry:catalog) {
                const std::string code=entry.code.data();
                const auto name=CharacterLabel(code,entry.name.data());
                if (name.find(filter.data())==std::string::npos && code.find(filter.data())==std::string::npos)
                    continue;
                if (column++%3) same();
                if (button(name+"##new"+code)) Choose(index,0,code);
            }
            return;
        }
        const auto* a=Find(lead);
        const auto* b=Find(partner);
        if (confirmReplace) {
            if (button(role?localizer.Text("replace.partner","Replace with partner clip"):
                            localizer.Text("replace.lead","Replace with lead clip"))) BeginImport(role,true);
            same();
            if (button(localizer.Text("cancel","Cancel"))) {
                confirmReplace=false;
                automatic=false;
                message.clear();
            }
            return;
        }
        auto slider=[&](const std::string& label,float& value,float minValue,float maxValue,float length) {
            if (!ui.Add({Widget::slider,label,length,0,job==Job::idle,false,value,minValue,maxValue}))
                return false;
            value=static_cast<float>(ui.frame.rows.back().value);
            return true;
        };
        if (surfacePage && (!current || !pair)) {
            SurfacePanel(width,button,slider,text);
            return;
        }
        const bool changing=Pending(0) || Pending(1);
        if (changeCharacter[0] || changeCharacter[1])
            text(localizer.Text("cast.pending","Play duet to replace the previous stage character in place"));
        else if (changing)
            text(localizer.Text("fashion.pending","Play duet to replace the selected model in place with the new skin"));
        const bool ready=studioProbe.ready && poseProbe.ready && pair && (a || Choice(0)) && (b || Choice(1));
        if (!editing && !audioPage && !cameraPage && !picking && !dressing && !partEditor) {
            line();
            text(localizer.Text("section.playback","Playback controls"));
        }
        if (!pair && job==Job::idle) text(localizer.Text("hint.path","Choose a motion library in Placement and files"));
        else if (pair && !ready) text(localizer.Text("hint.roles","Choose a lead and partner from the catalog or existing models"));
        if (HasPair() && status.duration>0) {
            const auto now=std::format("{:.2f}",status.seconds);
            const auto total=std::format("{:.2f}",status.duration);
            const auto state=status.playing
                ?localizer.Text("playback.playing","Playing")
                :localizer.Text("playback.paused","Paused");
            text(localizer.Format("playback.state","{0}  {1} / {2} seconds",
                std::array<std::string_view,3>{state,now,total}));
        } else if (changing) {
            text(localizer.Text("playback.waiting","Changing character or skin. Playback controls are temporarily unavailable."));
        }
        if (choice(localizer.Text("run","Play duet"),true,146,34,ready)) {
            recenter=true;
            automatic=true;
            PreparePair();
        }
        const bool hasMotion=status.loaded || imported[0] || imported[1];
        same();
        if (button(localizer.Text("play","Play"),hasMotion,64,34)) Playback(ipc::PlaybackAction::play);
        same();
        if (button(localizer.Text("pause","Pause"),hasMotion,64,34)) Playback(ipc::PlaybackAction::pause);
        same();
        if (button(localizer.Text("stop","Stop"),hasMotion,64,34)) Playback(ipc::PlaybackAction::stop);
        same();
        const bool frameStepReady=HasPair() && !status.playing && job==Job::idle;
        if (button(localizer.Text("frame.previous","Previous frame"),frameStepReady,108,34))
            StepFrame(-1);
        same();
        if (button(localizer.Text("frame.next","Next frame"),frameStepReady,108,34))
            StepFrame(1);
        if (current && pair) {
            if (width>=690) same();
            if (button(localizer.Text("previous","Previous"),true,76,34)) StepMotion(-1);
            same();
            if (button(localizer.Text("next","Next"),true,76,34)) StepMotion(1);
        }
        line();
        if (current && pair) {
            const auto previousMode=settings.mode;
            const auto previousSpeed=settings.speed;
            auto mode=[&](Mode value,const std::string& label,float length) {
                if (choice(label,settings.mode==value,length,27)) settings.mode=value;
            };
            mode(Mode::loop,localizer.Text("mode.loop","Loop"),70);
            same();
            mode(Mode::once,localizer.Text("mode.once","Once"),70);
            same();
            mode(Mode::chain,localizer.Text("mode.chain","Auto advance"),116);
            if (width>525) same();
            float speed=static_cast<float>(settings.speed);
            if (slider(localizer.Text("speed","Speed"),speed,0.5f,4.f,155))
                settings.speed=std::clamp(std::round(speed*20)/20.0,0.5,4.0);
            if (width>625) same();
            if (button("1.0x",settings.speed!=1,58,27)) settings.speed=1;
            if (settings.speed!=previousSpeed || settings.mode!=previousMode) {
                if (settings.mode!=previousMode) waitingForNext=false;
                configure=HasPair();
                if (!settings.Save()) message=localizer.Text("error.save","Could not queue settings");
            }
            if (HasPair() && status.duration>0) {
                float position=static_cast<float>(seek.value_or(status.seconds));
                const float length=static_cast<float>(status.duration);
                if (slider(localizer.Text("progress","Progress"),position,0,length,(std::max)(120.f,width-265))) {
                    seek=std::clamp(position,0.f,length);
                    ++audioSeek;
                    SetBodyPosition(*seek,status.duration);
                }
                same();
                const auto seconds=std::format("{:.2f}",status.seconds);
                const auto duration=std::format("{:.2f}",status.duration);
                text(localizer.Format("time","{0} / {1} s",std::array<std::string_view,2>{seconds,duration}));
            }
            line();
            if (surfacePage) {
                SurfacePanel(width,button,slider,text);
                return;
            }
            if (cameraPage) {
                CameraPanel(width,choice,button,slider,text,same,line);
                return;
            }
            if (audioPage) {
                AudioPanel(width,choice,button,slider,text,same,line);
                return;
            }
            if (tuningPage) {
                TuningPanel(width,choice,button,slider,text,same,line);
                return;
            }
            if (expressionPage) {
                ExpressionPanel(width,choice,button,slider,text,same,line);
                return;
            }
        }
        if (!advanced && !library.groups.empty()) {
            auto tab=[&](LibraryTab page,const std::string& label) {
                if (choice(label,libraryTab==page,78,28) && libraryTab!=page) {
                    libraryTab=page;
                    FilterGroups();
                }
            };
            tab(LibraryTab::All,localizer.Text("library.all","All"));
            same();
            tab(LibraryTab::Recent,localizer.Text("library.recent","Recent"));
            same();
            tab(LibraryTab::Favorites,localizer.Text("library.favorites","Favorites")+"##favorites");
            if (width>=690) same();
            if (ui.Search(localizer.Text("find.motion","Name, tag, size or phase"),query,
                          width>=690 ? width-515 : (std::max)(95.f,width-245))) FilterGroups();
            if (query[0]) {
                same();
                if (button(localizer.Text("clear","Clear"))) {
                    query.fill(0);
                    FilterGroups();
                }
            }
            if (libraryTab==LibraryTab::Recent) {
                if (recentMatches.empty()) {
                    text(searchTerms.empty()?localizer.Text("empty.recent","Play a motion to see it here"):
                                            localizer.Text("empty.search","No matching motions"));
                    return;
                }
                ui.Add({Widget::child,"recent",0,browserHeight});
                {
                    for (const auto entry:recentMatches) {
                        const auto& item=library.Get(entry);
                        const auto& row=library.groups[entry.group];
                        const auto title=row.name+"    /    "+item.size+"    /    "+item.name;
                        if (choice((favoriteGroups.contains(entry.group)?"* ":"")+title+"##recent-"+item.id,current==entry,-1)) {
                            if (current!=entry || !pair) ChangeMotion(entry);
                            else if (HasPair() && !status.playing) Playback(ipc::PlaybackAction::play);
                        }
                    }
                }
                ui.Add({Widget::end});
                return;
            }
            if (matches.empty()) {
                text(libraryTab==LibraryTab::Favorites && searchTerms.empty() ?
                    localizer.Text("empty.saved","Save a motion group to see it here"):
                    localizer.Text("empty.search","No matching motions"));
                return;
            }
            const auto found=std::to_string(matches.size()), total=std::to_string(library.count);
            text(localizer.Format("summary","{0} matching groups   /   {1} library entries",
                                  std::array<std::string_view,2>{found,total}));
            const auto groupList=libraryTab==LibraryTab::Favorites?"favorite-groups":"groups";
            ui.Add({Widget::child,groupList,(std::min)(244.f,width*0.38f),browserHeight});
            {
                for (auto index:matches) {
                    const auto& row=library.groups[index];
                    if (choice((favoriteGroups.contains(index)?"* ":"")+row.name+"##group"+std::to_string(index),group==index,-1)) {
                        group=index;
                        SelectSize();
                    }
                }
            }
            ui.Add({Widget::end});
            same();
            const auto& row=library.groups[group];
            bool toggleGroup=false;
            ui.Add({Widget::child,"variants"+std::to_string(group),0,browserHeight});
            {
                const bool favorite=favoriteGroups.contains(group);
                const auto action=favorite?localizer.Text("unstar","Remove group"):localizer.Text("star","Save group");
                toggleGroup=choice(action+"###favoriteGroup",favorite,112,28);
                if (width>=490) same();
                text(row.name);
                if (!row.tags.empty()) text(localizer.Format("library.tags","Tags  {0}",
                    std::array<std::string_view,1>{row.tags}));
                size_t visible=0;
                for (const auto& size:row.sizes) {
                    if (!std::any_of(row.items.begin(),row.items.end(),[&](const Motion& item){
                        return item.size==size && Matches(row,item);
                    })) continue;
                    if (visible++%(width<650?3:6)) same();
                    if (choice(size+"##size",sizeFilter==size,44,26)) sizeFilter=size;
                }
                line();
                for (size_t i=0;i<row.items.size();++i) {
                    const auto& item=row.items[i];
                    if (item.size!=sizeFilter || !Matches(row,item)) continue;
                    const auto seconds=std::format("{:.2f}",item.duration);
                    const auto title=localizer.Format("item","{0}    {1} s",std::array<std::string_view,2>{item.name,seconds});
                    if (choice(title+"##"+item.id,
                               current==Selection{group,i},-1) && (!pair || current!=Selection{group,i}))
                        ChangeMotion({group,i});
                }
            }
            ui.Add({Widget::end});
            if (toggleGroup) ToggleFavoriteGroup(group);
            if (imported[0] && imported[1] && !changing)
                text(localizer.Text("hint.switch","Selecting another motion starts it on the current pair"));
            return;
        }
        if (!settings.library.empty())
            text(localizer.Format("library.path","Motion library  {0}",std::array<std::string_view,1>{settings.library}));
        if (choice(localizer.Text("library.choose","Choose library..."),true,158,30)) PickLibrary();
        same();
        if (button(localizer.Text("status","Read status"))) Send(Job::status,ipc::kMotionStatus);
        if (!pair) return;
        line();
        if (button(localizer.Text("apply","Apply placement and height"),a && b && !changing))
            Submit(Job::origin,ipc::kStudioModel,ipc::StudioModelQuery{lead-1});
        same();
        ProfileButtons(width,button,same);
        if (a && b && !changing) {
            if (button(localizer.Text("load.lead","Import lead clip"))) BeginImport(0);
            same();
            if (button(imported[0] && !imported[1]?localizer.Text("load.play","Import partner and play"):
                       localizer.Text("load.partner","Import partner clip"))) BeginImport(1);
        }
        if (status.external_target && status.duration>0) {
            double position=status.seconds;
            if (job==Job::idle && ui.Number(localizer.Text("seek","Seek (s)"),position,0.1,1) && std::isfinite(position) && position>=0)
                Playback(ipc::PlaybackAction::seek,position);
        }
        line();
        bool changed=false;
        auto& layout=settings.layout;
        const auto before=layout;
        auto edit=[&](const std::string& name,double& value){
            double input=value;
            if (job==Job::idle && ui.Number(name,input,1,10) && std::isfinite(input)) {
                value=input;
                changed=true;
            }
        };
        if (job==Job::idle && ui.Add({Widget::check,localizer.Text("ground.auto","Automatic ground calibration"),
                                      0,0,true,settings.autoGround})) {
            settings.autoGround=ui.frame.rows.back().selected;
            changed=true;
        }
        edit(localizer.Text("ground.trim","Shared height adjustment (cm)"),settings.groundTrim);
        if (ground && !changed) {
            if (settings.autoGround && !ground->measured)
                text(localizer.Text("ground.missing","Skeleton unavailable. Only the manual height adjustment was applied"));
            else {
                const auto lift=std::format("{:.2f}",ground->lift_cm);
                const auto total=std::format("{:.2f}",ground->lift_cm+settings.groundTrim);
                text(localizer.Format("ground.result","Automatic lift {0} cm    Total adjustment {1} cm",
                     std::array<std::string_view,2>{lift,total}));
            }
        } else text(localizer.Text("ground.hint","Apply placement and height or play the duet to update calibration"));
        line();
        edit(localizer.Text("forward","Forward (cm)"),layout.forward);
        edit(localizer.Text("right","Right (cm)"),layout.right);
        edit(localizer.Text("up","Partner relative height (cm)"),layout.height);
        edit(localizer.Text("yaw","Relative yaw (degrees)"),layout.yaw);
        if (a && b) {
            const auto target=layout.Place(*a,*b);
            const auto number=[](double value) { return std::format("{:.2f}",value); };
            const auto x=number(target.position_cm[0]), y=number(target.position_cm[1]);
            const auto z=number(target.position_cm[2]), yaw=number(target.yaw_degrees);
            text(localizer.Format("preview","Partner preview   X {0}   Y {1}   Z {2}   Yaw {3}",
                                  std::array<std::string_view,4>{x,y,z,yaw}));
        }
        if (changed) {
            Record(before);
            ground.reset();
            if (!settings.Save()) message=localizer.Text("error.save","Could not queue settings");
        }
    }
};

AnomalyStatusV1 ANOMALY_CALL Load(const AnomalyHostApiV1* host,void** output) noexcept {
    if (!output) return {ANOMALY_STATUS_V1_INVALID_ARGUMENT};
    *output=nullptr;
    try {
        auto c=std::make_unique<Stage>();
        c->localizer=anomaly::sdk::Localizer(host);
        const anomaly::sdk::Host services(host);
        c->ipc_service=services.Query<AnomalyIpcServiceV1>(ANOMALY_IPC_SERVICE_V1_ID).get();
        c->scheduler=services.Query<AnomalySchedulerServiceV1>(ANOMALY_SCHEDULER_SERVICE_V1_ID).get();
        if (!c->ipc_service || c->ipc_service->struct_size<sizeof(AnomalyIpcServiceV1) ||
            !c->ipc_service->invoke_async || !c->ipc_service->cancel || !c->scheduler ||
            c->scheduler->struct_size<sizeof(AnomalySchedulerServiceV1) || !c->scheduler->schedule ||
            !c->settings.Load(host)) return {ANOMALY_STATUS_V1_UNAVAILABLE};
        c->stageCamera.Initialize(host,c->localizer);
        *output=c.release();
        return anomaly::sdk::Ok();
    } catch (...) {return {ANOMALY_STATUS_V1_FAILED};}
}
AnomalyStatusV1 ANOMALY_CALL Start(void* raw) noexcept {
    auto& stage=*static_cast<Stage*>(raw);
    stage.stageCamera.Start();
    stage.surfaces.Start(stage.stageCamera);
    stage.wardrobe.Start(stage.stageCamera);
    try { stage.audioOutput.Start(); }
    catch (...) { stage.audioOutput.failed=true; }
    return anomaly::sdk::Ok();
}
AnomalyStatusV1 ANOMALY_CALL Stop(void* raw,uint32_t deadlineMs) noexcept {
    auto& c=*static_cast<Stage*>(raw);
    c.wardrobe.Stop(c.stageCamera);
    c.surfaces.Stop(c.stageCamera);
    c.stageCamera.Stop();
    c.audioOutput.Stop();
    const bool closed=c.picker.Stop((std::min)(deadlineMs,1000u));
    if (c.surfaceCall.id) c.ipc_service->cancel(c.ipc_service->user,c.surfaceCall);
    if (c.faceCall.id) c.ipc_service->cancel(c.ipc_service->user,c.faceCall);
    if (c.tuningCall.id) c.ipc_service->cancel(c.ipc_service->user,c.tuningCall);
    if (c.preload.call.id) c.ipc_service->cancel(c.ipc_service->user,c.preload.call);
    if (c.watchCall.id) c.ipc_service->cancel(c.ipc_service->user,c.watchCall);
    if (c.call.id) c.ipc_service->cancel(c.ipc_service->user,c.call);
    for (auto* probe:{&c.studioProbe,&c.poseProbe})
        if (probe->call.id) c.ipc_service->cancel(c.ipc_service->user,probe->call);
    return c.settings.queue.Flush() && closed?anomaly::sdk::Ok():AnomalyStatusV1{ANOMALY_STATUS_V1_FAILED};
}
void ANOMALY_CALL Unload(void* raw) noexcept {delete static_cast<Stage*>(raw);}
void ANOMALY_CALL Update(void* raw,double delta_seconds) noexcept {
    try {
        auto& stage=*static_cast<Stage*>(raw);
        stage.CheckProviders();
        if (stage.refreshAfterRecovery && stage.studioProbe.ready && stage.opened && stage.job==Job::idle) {
            stage.refreshAfterRecovery=false;
            stage.RefreshModels();
        }
        auto input=stage.panel.Take();
        if (input.close) {
            stage.lastCameraInput={};
            stage.stageCamera.typing=false;
            stage.stageCamera.Select(camera::Mode::Game);
        }
        if (stage.opened) stage.Tick();
        if (input.windowOpen) {
            stage.stageCamera.typing=input.typing;
            stage.ProcessCameraMouse(input.captured);
        }
        if (input.requested) {
            if (input.revision!=stage.panelRevision) input.edits.clear();
            auto frame=std::make_shared<PanelFrame>();
            const bool clicked=std::any_of(input.edits.begin(),input.edits.end(),[](const PanelEdit& edit) {
                return edit.kind==Widget::button || edit.kind==Widget::choice;
            });
            PanelBuilder builder{input,*frame};
            stage.Panel(builder);
            if (clicked) {
                // A tab or role change may replace the controls halfway through
                // a pass. Publish a complete view of the resulting selection.
                ++stage.panelRevision;
                input.edits.clear();
                frame->rows.clear();
                stage.Panel(builder);
            }
            frame->revision=stage.panelRevision;
            std::shared_ptr<const PanelFrame> published=std::move(frame);
            std::lock_guard lock(stage.panel.mutex);
            stage.panel.frame.swap(published);
        }
        if (stage.job==Job::anchor) stage.AnchorLead();
        const bool overlap=stage.stageActive && stage.HasPair() && stage.settings.spawnInPlace &&
                           stage.inPlaceLead && stage.inPlaceLead==stage.lead;
        if (!stage.stageCamera.UpdatePlayerVisibility(overlap ? &stage.placementAnchor : nullptr))
            stage.message=stage.localizer.Text("spawn.visible","Unable to update player visibility");
        stage.stageCamera.Update(stage.settings.cameraViews,delta_seconds);
        if (stage.stageCamera.inputPaused) stage.lastCameraInput={};
        stage.UpdateSurfaces();
        stage.UpdateWardrobe();
    } catch (...) { /* Keep exceptions inside the plugin callback boundary. */ }
}
void ANOMALY_CALL Draw(void* raw,const AnomalyUiServiceV1* ui) noexcept {
    if (!raw || !ui || ui->struct_size<offsetof(AnomalyUiServiceV1,text_wrapped)+sizeof(ui->text_wrapped) ||
        !ui->begin_window || !ui->end_window || !ui->text ||
        !ui->input_double || !ui->button || !ui->same_line) return;
    try {
        auto& c=*static_cast<Stage*>(raw);
        if (!c.sized && ui->set_next_window_size) {
            ui->set_next_window_size(ui->user,760,710,0);
            c.sized=true;
        }
        int open=1;
        anomaly::sdk::UiWindow window(ui,c.localizer.Text("window.title","Duet Stage"),&open);
        PanelInput input;
        input.windowOpen=open!=0;
        input.close=!open;
        // A collapsed window still participates in input capture, even without a body.
        if (open && ui->struct_size>=offsetof(AnomalyUiServiceV1,frame_state)+sizeof(ui->frame_state) && ui->frame_state) {
            const auto flags=ui->frame_state(ui->user);
            input.typing=flags&ANOMALY_UI_FRAME_V1_WANT_TEXT_INPUT;
            input.captured=flags&ANOMALY_UI_FRAME_V1_WANT_CAPTURE_MOUSE;
        }
        if (window && open) {
            input.requested=true;
            if (ui->get_window_size) ui->get_window_size(ui->user,&input.width,&input.height);
            std::shared_ptr<const PanelFrame> frame;
            {
                std::lock_guard lock(c.panel.mutex);
                frame=c.panel.frame;
            }
            if (frame) frame->Draw(*ui,input);
        }
        c.panel.Submit(std::move(input));
    } catch (...) { /* Keep exceptions inside the plugin callback boundary. */ }
}
} // namespace duet_stage

ANOMALY_SDK_EXPORT AnomalyStatusV1 ANOMALY_CALL AnomalyPluginEntryV1(AnomalyPluginDescriptorV1* out) {
    using namespace duet_stage;
    if (!out || out->struct_size<sizeof(*out)) return {ANOMALY_STATUS_V1_INVALID_ARGUMENT};
    *out={sizeof(*out),ANOMALY_PLUGIN_API_V1_MAJOR,ANOMALY_PLUGIN_API_V1_MINOR,
          StringView(DUET_STAGE_ID),StringView("Duet Stage"),StringView("CCYellowStar2"),
          StringView(DUET_STAGE_VERSION),Load,Start,Stop,Unload,Update,Draw};
    return anomaly::sdk::Ok();
}
