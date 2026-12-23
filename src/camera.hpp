#pragma once

#include "../CameraDirector/engine.hpp"
#include "../common/camera_control.hpp"
#include <Windows.h>
#include <cctype>
#include <vector>

namespace duet_stage::camera {
using namespace camera_director;
using anomaly::sdk::StringView;
using anomaly::sdk::Succeeded;

enum class Mode { Game, Free, Lead, Partner };
enum class State { Idle, Unavailable, Waiting, Active, NoHead, Lost, InputUnavailable, KeysHeld };

struct View {
    // Local forward/right/up in cm, then pitch/yaw/roll and horizontal FOV.
    std::array<float,7> values{0,0,0,0,0,0,80};
    View Persistent(Mode mode) const {
        if (mode!=Mode::Free) return *this;
        View result;
        result.values[6]=values[6];
        return result;
    }
    bool operator==(const View&) const = default;
};

using Views=std::array<View,3>;
inline constexpr Views defaults{View{},View{{7,0,0,0,0,0,90}},View{{7,0,0,0,0,0,90}}};

inline float Limit(Mode mode,size_t axis) {
    if (axis<3) return mode==Mode::Free ? 1000.f : 50.f;
    return axis==3 ? 89.f : 180.f;
}

inline Vector ViewAngles(const View& view,double basePitch=0) {
    const auto& v=view.values;
    return {std::clamp(std::remainder(basePitch,360.)+v[3],-89.,89.),v[4],v[5]};
}

inline Vector Cross(const Vector& a,const Vector& b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
inline Vector Rotate(const Transform& transform,Vector v) {
    const auto& q=transform.rotation;
    const Vector xyz{q[0],q[1],q[2]};
    const auto first=Cross(xyz,v);
    const auto second=Cross(xyz,first);
    for (size_t i=0;i<3;++i) v[i]+=2*(q[3]*first[i]+second[i]);
    return v;
}

struct Basis {
    Vector origin{}, forward{}, right{}, up{};

    Vector ToWorld(const Vector& local) const {
        Vector result{};
        for (size_t i=0;i<3;++i)
            result[i]=forward[i]*local[0]+right[i]*local[1]+up[i]*local[2];
        return result;
    }
    static Basis Free(const Pose& pose) {
        const auto transform=NativeTransform(pose);
        return {pose.position,Rotate(transform,{1,0,0}),Rotate(transform,{0,1,0}),Rotate(transform,{0,0,1})};
    }
    static Basis FirstPerson(const Transform& head,Vector eyes) {
        // In the library's Bip001-Head bind frame +X is up, -Y forward, -Z right.
        return {eyes,Rotate(head,{0,-1,0}),Rotate(head,{0,0,-1}),Rotate(head,{1,0,0})};
    }
    Pose Resolve(const View& view) const {
        const auto& v=view.values;
        Pose result;
        const auto offset=ToWorld({v[0],v[1],v[2]});
        for (size_t i=0;i<3;++i) result.position[i]=origin[i]+offset[i];
        const auto aim=Free(Pose{{},ViewAngles(view)});
        const auto x=ToWorld(aim.forward), y=ToWorld(aim.right), z=ToWorld(aim.up);
        constexpr double degrees=180/std::numbers::pi;
        const double horizontal=std::hypot(x[0],x[1]);
        result.rotation={std::atan2(x[2],horizontal)*degrees,
                         std::atan2(x[1],x[0])*degrees,std::atan2(-y[2],z[2])*degrees};
        if (horizontal<1e-6) {
            result.rotation[1]=std::atan2(-y[0],y[1])*degrees;
            result.rotation[2]=0;
        }
        return result;
    }
};

// A free camera turns about world up. Composing yaw in a pitched player's
// local frame would bank the horizon even when the roll slider is zero.
inline Pose FreePose(const Pose& start,const View& view) {
    const auto& v=view.values;
    const double yaw=start.rotation[1]*std::numbers::pi/180;
    Pose result;
    result.position={start.position[0]+std::cos(yaw)*v[0]-std::sin(yaw)*v[1],
                     start.position[1]+std::sin(yaw)*v[0]+std::cos(yaw)*v[1],
                     start.position[2]+v[2]};
    result.rotation=ViewAngles(view,start.rotation[0]);
    result.rotation[1]=std::remainder(start.rotation[1]+result.rotation[1],360.);
    return result;
}

inline void Pan(View& view,Mode mode,const Pose& freeBase,float dx,float dy) {
    // Offsets are stored in the initial yaw frame or the head frame. Convert
    // only the drag delta from the current screen into that storage frame.
    const bool free=mode==Mode::Free;
    const auto angles=ViewAngles(view,free ? freeBase.rotation[0] : 0.);
    const auto screen=Basis::Free(Pose{{},angles});
    const double step=free ? .3 : .03;
    const auto delta=screen.ToWorld({0.,-dx*step,dy*step});
    for (size_t i=0;i<3;++i) {
        const auto limit=Limit(mode,i);
        view.values[i]=std::clamp(view.values[i]+static_cast<float>(delta[i]),-limit,limit);
    }
}

using Name=std::array<uint32_t,2>;
struct HeadRig {
    Handle actor{},mesh{};
    Name head{},leftEye{},rightEye{};

    bool HasEyes() const { return leftEye[0] && rightEye[0]; }
    void Match(std::string_view spelling,Name name) {
        // Keep the original FName from this mesh, including its number.
        auto matches=[&](std::string_view wanted) {
            return std::equal(spelling.begin(),spelling.end(),wanted.begin(),wanted.end(),
                [](unsigned char c,char expected) {
                    return (c=='_' ? '-' : std::tolower(c))==expected;
                });
        };
        if (matches("bip001-head")) head=name;
        else if (matches("bon-eyeball-l")) leftEye=name;
        else if (matches("bon-eyeball-r")) rightEye=name;
    }
};

struct Camera {
    std::unique_ptr<Engine> engine;
    anomaly::plugins::CameraControl control;
    const AnomalyCoreServiceV1* core{};
    const AnomalyNteSessionServiceV1* session{};
    const AnomalyNtePlayerServiceV1* player{};
    const AnomalyUe5NamesServiceV1* names{};
    const AnomalyGameLifecycleServiceV1* lifecycle{};
    const AnomalyInputServiceV1* input{};
    std::vector<Handle> reservedKeys;
    bool typing{};
    Handle cleanup{},world{},controller{},pawn{},savedTarget{};
    LiveItem live{};
    Pose freeBase{};
    bool enteringFree{};
    bool inputPaused{};
    ULONGLONG captureDeadline{};
    static bool GameFocused() noexcept {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        return pid==GetCurrentProcessId();
    }
    Mode mode=Mode::Game;
    State state=State::Unavailable;
    std::string error;
    std::array<Handle,2> actors{};
    bool prepared{};
    float lastFov{};
    std::array<HeadRig,2> rigs{};
    static constexpr auto socket="/Script/Engine.SceneComponent:GetSocketTransform";
    static constexpr auto boneCount="/Script/Engine.SkinnedMeshComponent:GetNumBones";
    static constexpr auto boneName="/Script/Engine.SkinnedMeshComponent:GetBoneName";

    Handle hiddenPawn{};
    struct Anchor {
        Handle playerPawn{},sessionWorld{};
        Vector position{};
        double yaw{};
    };
    bool PlayerSnapshot(Anchor& result,AnomalyNtePlayerSnapshotV1& body) const {
        AnomalyNteSessionSnapshotV1 info{sizeof(info)};
        Handle pc{};
        if (!engine || !cleanup.id || !Succeeded(session->snapshot(session->user,&info)) ||
            info.state!=ANOMALY_NTE_SESSION_V1_WORLD_READY || !info.world.id ||
            !Succeeded(player->snapshot(player->user,&body)) ||
            !(body.flags & ANOMALY_NTE_SNAPSHOT_V1_VALID) || (body.flags & ANOMALY_NTE_SNAPSHOT_V1_STALE) ||
            !Succeeded(player->get_object_handles(player->user,&result.playerPawn,&pc)) ||
            !result.playerPawn.id) return false;
        result.sessionWorld=info.world;
        return true;
    }
    bool ReadAnchor(bool here,Anchor& result) {
        AnomalyNtePlayerSnapshotV1 body{sizeof(body)};
        if (!PlayerSnapshot(result,body)) return false;
        const auto local=engine->Resolve(result.playerPawn);
        if (!engine->IsA(local,"Character")) return false;
        const auto mesh=engine->ObjectField(local,"Mesh");
        if (!engine->IsA(mesh,"SkeletalMeshComponent")) return false;
        constexpr auto rotation="/Script/Engine.SceneComponent:K2_GetComponentRotation";
        engine->Bind(rotation,{{"ReturnValue","StructProperty",sizeof(Vector),"Rotator"}});
        result.yaw=engine->Call(rotation,mesh).Get<Vector>("ReturnValue")[1];
        if (here) {
            constexpr auto location="/Script/Engine.SceneComponent:K2_GetComponentLocation";
            engine->Bind(location,{{"ReturnValue","StructProperty",sizeof(Vector),"Vector"}});
            result.position=engine->Call(location,mesh).Get<Vector>("ReturnValue");
        } else {
            // Match Character Studio's camera-relative spawn and capsule offset.
            AnomalyNteCameraSnapshotV1 view{sizeof(view)};
            if (!player->camera_snapshot || !Succeeded(player->camera_snapshot(player->user,&view)) ||
                !(view.flags & ANOMALY_NTE_SNAPSHOT_V1_VALID) ||
                (view.flags & (ANOMALY_NTE_SNAPSHOT_V1_STALE | ANOMALY_NTE_SNAPSHOT_V1_PARTIAL)) ||
                !Same(view.world,result.sessionWorld) || !Same(view.player,body.handle)) return false;
            const double angle=view.rotation[1]*std::numbers::pi/180;
            result.position={body.position[0]+200*std::cos(angle),body.position[1]+200*std::sin(angle),
                             body.position[2]-90};
        }
        return Finite(result.position) && std::isfinite(result.yaw);
    }
    void HidePlayer(Address local,bool hidden) {
        engine->Bind("/Script/Engine.Actor:SetActorHiddenInGame",{{"bNewHidden","BoolProperty",1}});
        engine->Set(local,"Actor:SetActorHiddenInGame","bNewHidden",hidden);
    }
    bool RestorePlayer() noexcept {
        if (!hiddenPawn.id) return true;
        try {
            if (const auto local=engine->Resolve(hiddenPawn)) HidePlayer(local,false);
            hiddenPawn={};
            return true;
        } catch (...) { return false; }
    }
    bool UpdatePlayerVisibility(const Anchor* anchor) noexcept {
        if (!anchor) return RestorePlayer();
        try {
            Anchor current;
            AnomalyNtePlayerSnapshotV1 body{sizeof(body)};
            if (!PlayerSnapshot(current,body) || !Same(current.playerPawn,anchor->playerPawn) ||
                !Same(current.sessionWorld,anchor->sessionWorld) ||
                !engine->Resolve(actors[0]) || !engine->Resolve(actors[1]) ||
                std::hypot(body.position[0]-anchor->position[0],body.position[1]-anchor->position[1])>60 ||
                std::abs(body.position[2]-anchor->position[2])>180) return RestorePlayer();
            if (Same(hiddenPawn,current.playerPawn)) return true;
            if (!RestorePlayer()) return false;
            const auto local=engine->Resolve(current.playerPawn);
            if (!local) return true;
            const auto field=engine->Property(engine->Class(local),{"bHidden","BoolProperty",1},false);
            if (!(engine->Read<uint8_t>(local+field.offset+field.bool_byte)&field.bool_mask)) {
                HidePlayer(local,true);
                hiddenPawn=current.playerPawn;
            }
            return true;
        } catch (...) {
            RestorePlayer();
            return false;
        }
    }

    // The host drains normal callbacks before running this on the game thread.
    static AnomalyStatusV1 ANOMALY_CALL Cleanup(void* raw) noexcept {
        auto& self=*static_cast<Camera*>(raw);
        const bool restored=self.RestorePlayer();
        return self.Release() && restored ? anomaly::sdk::Ok() : AnomalyStatusV1{ANOMALY_STATUS_V1_FAILED};
    }
    void Initialize(const AnomalyHostApiV1* host,const anomaly::sdk::Localizer& localizer) {
        const anomaly::sdk::Host api(host);
        core=api.Query<AnomalyCoreServiceV1>(ANOMALY_CORE_SERVICE_V1_ID).get();
        auto objects=api.Query<AnomalyUe5ObjectsServiceV1>(ANOMALY_UE5_OBJECTS_SERVICE_V1_ID);
        auto framework=api.Query<AnomalyUe5FrameworkServiceV1>(ANOMALY_UE5_FRAMEWORK_SERVICE_V1_ID);
        names=api.Query<AnomalyUe5NamesServiceV1>(ANOMALY_UE5_NAMES_SERVICE_V1_ID,2).get();
        player=api.Query<AnomalyNtePlayerServiceV1>(ANOMALY_NTE_PLAYER_SERVICE_V1_ID).get();
        session=api.Query<AnomalyNteSessionServiceV1>(ANOMALY_NTE_SESSION_SERVICE_V1_ID).get();
        lifecycle=api.Query<AnomalyGameLifecycleServiceV1>(ANOMALY_GAME_LIFECYCLE_SERVICE_V1_ID).get();
        input=api.Query<AnomalyInputServiceV1>(ANOMALY_INPUT_SERVICE_V1_ID).get();
        if (!core || !core->read_memory || !core->write_memory || !objects || !framework ||
            !names || !player || !session || !lifecycle || !control.Initialize(host)) return;
        try {
            auto backend=std::make_unique<Engine>(*core,*objects.get(),*names,*framework.get(),localizer);
            backend->Initialize(host);
            engine=std::move(backend);
        } catch (const std::exception& e) { error=e.what(); }
    }
    void Start() {
        if (engine && Succeeded(lifecycle->register_stop_cleanup(lifecycle->user,Cleanup,this,&cleanup)))
            state=State::Idle;
        if (core && core->log) {
            const bool ready=state==State::Idle;
            core->log(core->user,ready ? ANOMALY_CORE_LOG_LEVEL_V1_INFO : ANOMALY_CORE_LOG_LEVEL_V1_WARNING,
                      StringView(ready ? "Duet camera services ready" : "Duet camera services unavailable"));
            if (!error.empty()) core->log(core->user,ANOMALY_CORE_LOG_LEVEL_V1_WARNING,StringView(error));
        }
    }
    void Stop() {
        ReleaseKeys();
        if (cleanup.id) lifecycle->unregister_stop_cleanup(lifecycle->user,cleanup);
        cleanup={};
    }
    void Select(Mode next) {
        if (state==State::Unavailable) return;
        if (next!=mode) enteringFree=next==Mode::Free;
        mode=next;
        error.clear();
        state=mode==Mode::Game ? State::Idle : State::Waiting;
    }
    void UnbindRole(size_t role) {
        actors[role]={};
        rigs[role]={};
        if (mode==(role==0 ? Mode::Lead : Mode::Partner)) Select(Mode::Game);
    }
    bool Release() noexcept {
        bool ok=true;
        if (live.actor.id) {
            try {
                if (Same(engine->GetViewTarget(controller),live.actor)) {
                    const auto target=engine->Resolve(savedTarget) ? savedTarget : pawn;
                    if (engine->Resolve(target)) ok=engine->SetViewTarget(controller,target);
                }
            } catch (...) { ok=false; }
            try { engine->Destroy(live); } catch (...) { ok=false; }
            live={};
        }
        savedTarget={};
        ReleaseKeys();
        control.Release();
        return ok;
    }
    void Fail(State reason) {
        Release();
        mode=Mode::Game;
        state=reason;
    }
    bool HeadError(std::string_view reason) const {
        if (core && core->log) core->log(core->user,ANOMALY_CORE_LOG_LEVEL_V1_WARNING,StringView(reason));
        return false;
    }
    bool BindHead(Handle actor,Address model,HeadRig& rig) {
        if (!engine->IsA(model,"SkeletalMeshActor") || !Same(engine->WorldForActor(actor),world))
            return HeadError("Duet POV: actor class or world changed");
        const auto mesh=engine->ObjectField(model,"SkeletalMeshComponent");
        if (!engine->IsA(mesh,"SkeletalMeshComponent"))
            return HeadError("Duet POV: body mesh missing");
        HeadRig candidate{actor,engine->Pin(mesh)};
        if (!candidate.mesh.id) return HeadError("Duet POV: body mesh expired");
        engine->Bind(boneCount,{{"ReturnValue","IntProperty",sizeof(int32_t)}});
        engine->Bind(boneName,{{"BoneIndex","IntProperty",sizeof(int32_t)},
                               {"ReturnValue","NameProperty",sizeof(Name)}});
        engine->Bind(socket,{{"InSocketName","NameProperty",sizeof(Name)},
                             {"TransformSpace","ByteProperty|EnumProperty",1},
                             {"ReturnValue","StructProperty",sizeof(Transform),"Transform"}});
        // find_utf8 searches only the most recent name blocks. Read the
        // skeleton's actual bone names once when the role or mesh changes.
        const auto count=engine->Call(boneCount,mesh).Get<int32_t>("ReturnValue");
        if (count<=0 || count>8192) return HeadError("Duet POV: invalid bone count");
        std::array<char,256> buffer{};
        for (int32_t i=0;i<count;++i) {
            const auto name=engine->Call(boneName,mesh,[&](Parameters& args) {
                args.Put("BoneIndex",i);
            }).Get<Name>("ReturnValue");
            size_t size=buffer.size();
            if (!name[0] || !Succeeded(names->resolve_utf8(names->user,name[0],buffer.data(),&size)) ||
                size<2 || size>buffer.size()) continue;
            candidate.Match(std::string_view(buffer.data(),size-1),name);
            if (candidate.head[0] && candidate.HasEyes()) break;
        }
        if (!candidate.head[0]) return HeadError("Duet POV: no Bip001 head in the current skeleton");
        rig=candidate;
        if (core && core->log)
            core->log(core->user,ANOMALY_CORE_LOG_LEVEL_V1_INFO,
                      StringView(rig.HasEyes() ? "Duet POV: head and eyes bound" : "Duet POV: head bound, estimated eyes"));
        return true;
    }
    Transform Bone(Address mesh,Name name) const {
        return engine->Call(socket,mesh,[&](Parameters& args) {
            args.Put("InSocketName",name);
            args.Put("TransformSpace",uint8_t{0});
        }).Get<Transform>("ReturnValue");
    }
    bool HeadView(size_t role,Basis& basis) {
        const auto actor=actors[role];
        const auto model=engine->Resolve(actor);
        if (!model) return HeadError("Duet POV: actor handle expired");
        auto& rig=rigs[role];
        if (!Same(actor,rig.actor) || !engine->Resolve(rig.mesh)) {
            if (!BindHead(actor,model,rig)) return false;
        }
        const auto mesh=engine->Resolve(rig.mesh);
        const auto transform=Bone(mesh,rig.head);
        Vector eyes{};
        if (rig.HasEyes()) {
            const auto l=Bone(mesh,rig.leftEye),r=Bone(mesh,rig.rightEye);
            for (size_t i=0;i<3;++i) eyes[i]=(l.translation[i]+r.translation[i])*.5;
        } else {
            // Approximate eye centre for skins without separate eyeballs.
            const auto offset=Rotate(transform,{5.3,-5,0});
            for (size_t i=0;i<3;++i) eyes[i]=transform.translation[i]+offset[i];
        }
        basis=Basis::FirstPerson(transform,eyes);
        return Finite(eyes) || HeadError("Duet POV: invalid eye coordinates");
    }

    static bool Key(const AnomalyInputSnapshotV1& input,unsigned key) {
        return key<256 && (input.keys[key/8]&(1u<<(key%8)))!=0;
    }
    // The host consumes key messages. Continuous motion comes from the frame snapshot.
    static void ANOMALY_CALL ReservedKey(void*,Handle,const AnomalyInputSnapshotV1*) noexcept {}
    void ReleaseKeys() noexcept {
        inputPaused=false;
        captureDeadline=0;
        for (const auto key:reservedKeys) input->release_hotkey(input->user,key);
        reservedKeys.clear();
    }
    bool ReserveKeys() {
        if (!input->register_hotkey || !input->release_hotkey) return false;
        constexpr uint32_t shift=ANOMALY_INPUT_MODIFIER_V1_SHIFT;
        constexpr uint32_t ctrl=ANOMALY_INPUT_MODIFIER_V1_CONTROL;
        constexpr uint32_t alt=ANOMALY_INPUT_MODIFIER_V1_ALT;
        constexpr std::array<uint32_t,8> masks{0,shift,ctrl,alt,ctrl|shift,alt|shift,ctrl|alt,ctrl|alt|shift};
        reservedKeys.reserve(4*masks.size()+2);
        auto reserve=[&](uint32_t key,uint32_t modifiers,bool any) {
            const auto id="duet-camera-"+std::to_string(key)+"-"+std::to_string(modifiers);
            AnomalyHotkeySpecV1 spec{sizeof(spec)};
            spec.id=StringView(id);
            spec.virtual_key=key;
            spec.modifiers=modifiers;
            spec.flags=ANOMALY_HOTKEY_V1_ALLOW_WHILE_UI_CAPTURED|ANOMALY_HOTKEY_V1_CONSUME_GAME_INPUT;
            if (any) spec.flags|=ANOMALY_HOTKEY_V1_ALLOW_EXTRA_MODIFIERS;
            Handle handle{};
            const auto status=input->register_hotkey(input->user,&spec,ReservedKey,nullptr,&handle);
            if (!Succeeded(status)) return status.code;
            if (!handle.id) return uint32_t{ANOMALY_STATUS_V1_FAILED};
            reservedKeys.push_back(handle);
            return uint32_t{ANOMALY_STATUS_V1_OK};
        };
        for (const auto key:{'W','A','S','D'}) {
            auto status=reserve(key,0,true);
            if (status==ANOMALY_STATUS_V1_OK) continue;
            if (status!=ANOMALY_STATUS_V1_CONFLICT) return false;
            // Creative Mode may already own Ctrl shortcuts. Require both travel speeds.
            for (const auto mask:masks) {
                status=reserve(key,mask,false);
                if (status==ANOMALY_STATUS_V1_CONFLICT && (mask&(ctrl|alt))) continue;
                if (status!=ANOMALY_STATUS_V1_OK) return false;
            }
        }
        for (const auto key:{VK_SHIFT,VK_SPACE}) {
            const auto status=reserve(key,0,true);
            if (status!=ANOMALY_STATUS_V1_OK && status!=ANOMALY_STATUS_V1_CONFLICT) return false;
        }
        if (core && core->log)
            core->log(core->user,ANOMALY_CORE_LOG_LEVEL_V1_INFO,StringView("Duet free camera: WASD and Shift+WASD reserved"));
        return true;
    }
    bool FreeInput(AnomalyInputSnapshotV1& sample,bool focused,ULONGLONG now) {
        // Keep renewing the camera while the host resets input on focus loss.
        if (!focused) {
            inputPaused=true;
            captureDeadline=0;
            sample={sizeof(sample)};
            return true;
        }
        const bool available=input && input->snapshot && Succeeded(input->snapshot(input->user,&sample));
        if (!available || !(sample.capture_flags&ANOMALY_INPUT_CAPTURE_V1_MOUSE)) {
            // The focus event and the next captured frame can arrive on different ticks.
            if (live.actor.id) {
                if (!captureDeadline) captureDeadline=now+250;
                if (now<captureDeadline) {
                    inputPaused=true;
                    sample={sizeof(sample)};
                    return true;
                }
            }
            Fail(available ? State::Idle : State::InputUnavailable);
            return false;
        }
        captureDeadline=0;
        if (inputPaused) {
            inputPaused=false;
            sample={sizeof(sample)};
            return true;
        }
        if (!reservedKeys.empty()) return true;
        for (const auto key:{'W','A','S','D'}) {
            if (Key(sample,key)) {
                Fail(State::KeysHeld);
                return false;
            }
        }
        if (!ReserveKeys()) {
            Fail(State::InputUnavailable);
            return false;
        }
        return true;
    }
    void MoveFree(const AnomalyInputSnapshotV1& sample,Pose& pose,double seconds) {
        if (typing || seconds<=0 || (sample.modifiers&~uint32_t{ANOMALY_INPUT_MODIFIER_V1_SHIFT})) return;
        const double forward=Key(sample,'W')-Key(sample,'S');
        const double right=Key(sample,'D')-Key(sample,'A');
        const double length=std::hypot(forward,right);
        if (!length) return;
        const double speed=(sample.modifiers&ANOMALY_INPUT_MODIFIER_V1_SHIFT) ? 750. : 250.;
        const auto delta=Basis::Free(pose).ToWorld({forward,right,0.});
        const double step=speed*std::min(seconds,.1)/length;
        for (size_t i=0;i<3;++i) {
            freeBase.position[i]+=delta[i]*step;
            pose.position[i]+=delta[i]*step;
        }
    }
    void Update(Views& views,double seconds) {
        if (mode==Mode::Game) {
            if (!Release()) state=State::Lost;
            return;
        }
        if (mode!=Mode::Free) ReleaseKeys();
        try {
            Handle nextPawn{},nextController{};
            AnomalyNteSessionSnapshotV1 snapshot{sizeof(snapshot)};
            if (!Succeeded(session->snapshot(session->user,&snapshot)) ||
                snapshot.state!=ANOMALY_NTE_SESSION_V1_WORLD_READY ||
                !Succeeded(player->get_object_handles(player->user,&nextPawn,&nextController))) {
                Fail(State::Lost);
                return;
            }
            const auto nextWorld=engine->WorldForActor(nextPawn.id ? nextPawn : nextController);
            if (!nextWorld.id || (live.actor.id && (!Same(world,nextWorld) || !Same(controller,nextController)))) {
                Fail(State::Lost);
                return;
            }
            pawn=nextPawn;
            controller=nextController;
            world=nextWorld;
            engine->SetWorld(world,controller);
            if (!control.Request(anomaly::plugins::CameraPriority::Director)) {
                if (live.actor.id) Fail(State::Lost);
                else state=State::Waiting;
                return;
            }
            if (!prepared) {
                engine->Preflight();
                prepared=true;
            }
            if (!live.actor.id || enteringFree) {
                Pose start;
                float fov=0;
                if (!engine->ReadPlayerView(controller,start.position,start.rotation,fov)) {
                    Fail(State::Lost);
                    return;
                }
                freeBase=start;
                if (mode==Mode::Free) views[0]=views[0].Persistent(Mode::Free);
                enteringFree=false;
            }
            if (!live.actor.id) {
                savedTarget=engine->GetViewTarget(controller);
                if (!savedTarget.id) {
                    Fail(State::Lost);
                    return;
                }
            }
            const auto& view=views[static_cast<size_t>(mode)-1];
            Pose pose;
            if (mode==Mode::Free) {
                AnomalyInputSnapshotV1 sample{sizeof(sample)};
                if (!FreeInput(sample,GameFocused(),GetTickCount64())) return;
                pose=FreePose(freeBase,view);
                MoveFree(sample,pose,seconds);
            } else {
                Basis basis;
                if (!HeadView(mode==Mode::Lead?0:1,basis)) {
                    Fail(State::NoHead);
                    return;
                }
                pose=basis.Resolve(view);
            }
            const auto fov=view.values[6];
            if (!pose.Valid()) {
                Fail(State::Lost);
                return;
            }
            if (!live.actor.id) {
                live=engine->SpawnFreeCamera(pose,fov);
                lastFov=0;
            }
            engine->Renew(live);
            engine->Move(live,pose);
            if (lastFov!=fov) {
                engine->SetFreeCameraFov(live,fov);
                lastFov=fov;
            }
            const auto currentTarget=engine->GetViewTarget(controller);
            if (!Same(currentTarget,live.actor) && !Same(currentTarget,savedTarget)) {
                Fail(State::Lost);
                return;
            }
            if (!Same(currentTarget,live.actor) && !engine->SetViewTarget(controller,live.actor)) {
                Fail(State::Lost);
                return;
            }
            state=State::Active;
        } catch (const std::exception& e) {
            Fail(State::Lost);
            error=e.what();
            if (core && core->log) core->log(core->user,ANOMALY_CORE_LOG_LEVEL_V1_WARNING,StringView(error));
        } catch (...) { Fail(State::Lost); }
    }
};
} // namespace duet_stage::camera
