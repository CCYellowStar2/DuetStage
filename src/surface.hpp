#pragma once

#include "camera.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cwchar>
#include <optional>
#include <string>
#include <vector>

namespace duet_stage::surface {
using camera_director::Address;
using camera_director::Engine;
using camera_director::Handle;
using camera_director::NativeArray;
using camera_director::Parameters;
using camera_director::Same;
using camera::Name;

// The spelling of these parameters comes from the game's character materials.
inline constexpr std::array normalMaps{L"NomralMap",L"NormalMap"};
inline constexpr std::array normalControls{L"NormalTilling",L"LightNormalStrength",L"MatcapNomralStrength"};
using NormalValues=std::array<float,normalControls.size()>;
struct SoftAsset {
    int32_t index{-1},serial{};
    Name package{},asset{};
    NativeArray subpath{};
};

inline NormalValues DropletDetail(int percent) {
    const float amount=percent*.01f;
    return {1.f+2.f*amount,.35f+1.7f*amount,.35f+1.75f*amount};
}

inline bool CanShade(std::string name) {
    std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    for (const auto part:{"face","eye","lash","brow","jiemao","gaoguang","gaogaung","mouth","teeth","weapon","mask"})
        if (name.find(part)!=std::string::npos) return false;
    return true;
}

struct Slot {
    Handle mesh,original,instance;
    int32_t index{};
    bool hadOverride{};
    Name normal{};
    NormalValues detail{};
};

struct Materials {
    Engine& engine;
    const AnomalyNtePlayerServiceV1* player;
    std::array<Name,normalMaps.size()> normalNames{};
    std::array<Name,normalControls.size()> controlNames{};
    Name faceName{};
    SoftAsset beads{};
    Handle texture{};
    static constexpr auto readTexture="/Script/Engine.MaterialInstanceDynamic:K2_GetTextureParameterValue";
    static constexpr auto writeTexture="/Script/Engine.MaterialInstanceDynamic:SetTextureParameterValue";
    static constexpr auto load="/Script/Engine.KismetSystemLibrary:LoadAsset_Blocking";
    static constexpr auto count="/Script/Engine.PrimitiveComponent:GetNumMaterials";
    static constexpr auto get="/Script/Engine.PrimitiveComponent:GetMaterial";
    static constexpr auto set="/Script/Engine.PrimitiveComponent:SetMaterial";
    static constexpr auto childCount="/Script/Engine.SceneComponent:GetNumChildrenComponents";
    static constexpr auto child="/Script/Engine.SceneComponent:GetChildComponent";
    static constexpr auto owner="/Script/Engine.ActorComponent:GetOwner";
    static constexpr auto make="/Script/Engine.KismetMaterialLibrary:CreateDynamicMaterialInstance";
    static constexpr auto read="/Script/Engine.MaterialInstanceDynamic:K2_GetScalarParameterValue";
    static constexpr auto write="/Script/Engine.MaterialInstanceDynamic:SetScalarParameterValue";
    static constexpr auto convert="/Script/Engine.KismetStringLibrary:Conv_StringToName";

    void Bind() {
        engine.Bind(count,{{"ReturnValue","IntProperty",4}});
        engine.Bind(get,{{"ElementIndex","IntProperty",4},{"ReturnValue","ObjectProperty",sizeof(Address)}});
        engine.Bind(set,{{"ElementIndex","IntProperty",4},{"Material","ObjectProperty",sizeof(Address)}});
        engine.Bind(childCount,{{"ReturnValue","IntProperty",4}});
        engine.Bind(child,{{"ChildIndex","IntProperty",4},{"ReturnValue","ObjectProperty",sizeof(Address)}});
        engine.Bind(owner,{{"ReturnValue","ObjectProperty",sizeof(Address)}});
        engine.Bind(make,{{"WorldContextObject","ObjectProperty",sizeof(Address)},
                          {"Parent","ObjectProperty",sizeof(Address)},{"OptionalName","NameProperty",sizeof(Name)},
                          {"CreationFlags","EnumProperty|ByteProperty",1},{"ReturnValue","ObjectProperty",sizeof(Address)}});
        engine.Bind(read,{{"ParameterName","NameProperty",sizeof(Name)},{"ReturnValue","FloatProperty",4}});
        engine.Bind(write,{{"ParameterName","NameProperty",sizeof(Name)},{"Value","FloatProperty",4}});
        engine.Bind(readTexture,{{"ParameterName","NameProperty",sizeof(Name)},{"ReturnValue","ObjectProperty",sizeof(Address)}});
        engine.Bind(writeTexture,{{"ParameterName","NameProperty",sizeof(Name)},{"Value","ObjectProperty",sizeof(Address)}});
        engine.Bind(load,{{"Asset","SoftObjectProperty",sizeof(SoftAsset)},{"ReturnValue","ObjectProperty",sizeof(Address)}});
        engine.Bind(convert,{{"InString","StrProperty",sizeof(NativeArray)},{"ReturnValue","NameProperty",sizeof(Name)}});
        const auto library=engine.Require("/Script/Engine.Default__KismetStringLibrary");
        const auto makeName=[&](const wchar_t* text) {
            const auto n=static_cast<int32_t>(std::wcslen(text)+1);
            const auto name=engine.Call(convert,library,[&](Parameters& p) {
                p.Put("InString",NativeArray{reinterpret_cast<Address>(text),n,n});
            }).Get<Name>("ReturnValue");
            if (!name[0]) throw std::runtime_error("Duet surface parameter name unavailable");
            return name;
        };
        for (size_t i=0;i<normalNames.size();++i) normalNames[i]=makeName(normalMaps[i]);
        for (size_t i=0;i<controlNames.size();++i) controlNames[i]=makeName(normalControls[i]);
        beads.package=makeName(L"/Game/EasyRain/System/SystemTextures/Leak/T_waterDroplets_01_N");
        beads.asset=makeName(L"T_waterDroplets_01_N");
        faceName=makeName(L"isface");
    }
    Address Get(Address mesh,int32_t index) {
        return engine.Call(get,mesh,[&](Parameters& p) {
            p.Put("ElementIndex",index);
        }).Get<Address>("ReturnValue");
    }
    void Set(Address mesh,int32_t index,Address material) {
        engine.Call(set,mesh,[&](Parameters& p) {
            p.Put("ElementIndex",index);
            p.Put("Material",material);
        });
        if (material && Get(mesh,index)!=material) throw std::runtime_error("Duet surface slot rejected material");
    }
    Address LoadTexture(const SoftAsset& reference,Handle& handle) {
        if (const auto resolved=engine.Resolve(handle)) return resolved;
        const auto library=engine.Require("/Script/Engine.Default__KismetSystemLibrary");
        const auto asset=engine.Call(load,library,[&](Parameters& p) {
            p.Put("Asset",reference);
        }).Get<Address>("ReturnValue");
        if (!engine.IsA(asset,"Texture2D")) return 0;
        handle=engine.Pin(asset);
        return engine.Resolve(handle);
    }
    Address Texture(Address mid,Name name) {
        return engine.Call(readTexture,mid,[&](Parameters& p) {
            p.Put("ParameterName",name);
        }).Get<Address>("ReturnValue");
    }
    float Read(Address mid,Name name) {
        return engine.Call(read,mid,[&](Parameters& p) {
            p.Put("ParameterName",name);
        }).Get<float>("ReturnValue");
    }
    void Write(Address mid,Name name,float value) {
        engine.Call(write,mid,[&](Parameters& p) {
            p.Put("ParameterName",name);
            p.Put("Value",value);
        });
        if (!(std::abs(Read(mid,name)-value)<.0001f))
            throw std::runtime_error("Duet surface scalar readback failed");
    }
    // GetMaterial returns the effective asset even for an inherited slot.
    // Clearing an inherited slot lets later costume changes supply a new default.
    bool HasOverride(Address mesh,int32_t index,Address source) {
        const auto field=engine.Property(engine.Class(mesh),{"OverrideMaterials","ArrayProperty",sizeof(NativeArray)});
        const auto overrides=engine.Read<NativeArray>(mesh+field.offset);
        if (overrides.count<0 || overrides.count>overrides.capacity || (overrides.count && !overrides.data))
            throw std::runtime_error("Duet surface overrides unavailable");
        if (index>=overrides.count) return false;
        const auto value=engine.Read<Address>(overrides.data+sizeof(Address)*index);
        if (value && value!=source) throw std::runtime_error("Duet surface material override changed");
        return value!=0;
    }
    void Collect(Handle actor,std::vector<Slot>& slots) {
        // Resolve the asset before allocating any temporary material instances.
        if (!LoadTexture(beads,texture)) return;
        const auto model=engine.Resolve(actor);
        if (!engine.IsA(model,"SkeletalMeshActor")) throw std::runtime_error("Duet surface actor expired");
        Handle pawn{},controller{};
        if (!player || !anomaly::sdk::Succeeded(player->get_object_handles(player->user,&pawn,&controller)))
            throw std::runtime_error("Duet surface player unavailable");
        const auto world=engine.WorldForActor(pawn.id ? pawn : controller);
        if (!world.id || !Same(world,engine.WorldForActor(actor)))
            throw std::runtime_error("Duet surface actor world changed");
        const auto root=engine.ObjectField(model,"SkeletalMeshComponent");
        if (!engine.IsA(root,"SkeletalMeshComponent")) throw std::runtime_error("Duet surface body unavailable");
        const auto library=engine.Require("/Script/Engine.Default__KismetMaterialLibrary");
        const auto children=engine.Call(childCount,root).Get<int32_t>("ReturnValue");
        // Character Studio attaches each extra costume mesh directly to the body.
        for (int32_t c=-1;c<children;++c) {
            const auto mesh=c<0 ? root : engine.Call(child,root,[&](Parameters& p) {
                p.Put("ChildIndex",c);
            }).Get<Address>("ReturnValue");
            if (!engine.IsA(mesh,"SkinnedMeshComponent") ||
                engine.Call(owner,mesh).Get<Address>("ReturnValue")!=model) continue;
            const auto total=engine.Call(count,mesh).Get<int32_t>("ReturnValue");
            for (int32_t index=0;index<total;++index) {
                const auto source=Get(mesh,index);
                // Never edit a shared material or parent a new MID to another MID.
                if (!engine.IsA(source,"MaterialInstanceConstant") || !CanShade(engine.Name(source))) continue;
                const auto mid=engine.Call(make,library,[&](Parameters& p) {
                    p.Put("WorldContextObject",mesh);
                    p.Put("Parent",source);
                    p.Put("OptionalName",Name{});
                    p.Put("CreationFlags",uint8_t{});
                }).Get<Address>("ReturnValue");
                if (!engine.IsA(mid,"MaterialInstanceDynamic") || engine.ObjectField(mid,"Parent")!=source)
                    continue;
                Slot slot{engine.Pin(mesh),engine.Pin(source),engine.Pin(mid),index};
                if (!slot.mesh.id || !slot.original.id || !slot.instance.id) continue;
                if (Read(mid,faceName)>=.5f) continue;
                for (const auto name:normalNames) {
                    if (!engine.IsA(Texture(mid,name),"Texture2D")) continue;
                    slot.normal=name;
                    for (size_t i=0;i<controlNames.size();++i) slot.detail[i]=Read(mid,controlNames[i]);
                    slot.hadOverride=HasOverride(mesh,index,source);
                    slots.push_back(slot);
                    break;
                }
            }
        }
    }
    void Apply(const Slot& slot,int amount,bool initial) {
        const auto mesh=engine.Resolve(slot.mesh), mid=engine.Resolve(slot.instance);
        const auto expected=initial ? engine.Resolve(slot.original) : mid;
        if (!mesh || !mid || !expected || Get(mesh,slot.index)!=expected)
            throw std::runtime_error("Duet surface slot changed");
        if (initial) {
            const auto water=engine.Resolve(texture);
            if (!water) throw std::runtime_error("Duet droplet texture expired");
            engine.Call(writeTexture,mid,[&](Parameters& p) {
                p.Put("ParameterName",slot.normal);
                p.Put("Value",water);
            });
            if (Texture(mid,slot.normal)!=water) throw std::runtime_error("Duet droplet texture rejected");
        }
        const auto detail=DropletDetail(amount);
        for (size_t i=0;i<detail.size();++i)
            if (slot.detail[i]>0 && std::isfinite(slot.detail[i]))
                Write(mid,controlNames[i],detail[i]);
        if (initial) Set(mesh,slot.index,mid);
    }
    void Restore(const Slot& slot) {
        const auto mesh=engine.Resolve(slot.mesh), mid=engine.Resolve(slot.instance);
        if (!mesh || !mid || Get(mesh,slot.index)!=mid) return;
        const auto source=engine.Resolve(slot.original);
        if (!source) throw std::runtime_error("Duet surface original material expired");
        Set(mesh,slot.index,slot.hadOverride ? source : Address{});
        if (!slot.hadOverride && Get(mesh,slot.index)==mid)
            throw std::runtime_error("Duet surface could not clear material override");
    }
};

enum class Status { Idle, Applied, Unsupported, Failed, RestoreFailed };
struct Role {
    Handle actor{};
    int droplets{};
    std::vector<Slot> slots;
    Status status=Status::Idle;
    bool retry{};

    bool Restore(auto& materials) noexcept {
        std::erase_if(slots,[&](const Slot& slot) {
            try { materials.Restore(slot); return true; }
            catch (...) { return false; }
        });
        status=slots.empty() ? Status::Idle : Status::RestoreFailed;
        return slots.empty();
    }
    void Sync(auto& materials,Handle target,int amount) {
        const bool initial=retry || !Same(actor,target) || status!=Status::Applied;
        retry=false;
        actor=target;
        droplets=amount;
        if ((initial || !amount) && !Restore(materials)) return;
        if (!target.id || !amount) return;
        try {
            if (initial) materials.Collect(actor,slots);
            for (const auto& slot:slots) materials.Apply(slot,amount,initial);
            status=slots.empty() ? Status::Unsupported : Status::Applied;
        } catch (...) {
            if (Restore(materials)) status=Status::Failed;
            throw;
        }
    }
};

struct Runtime {
    std::optional<Materials> materials;
    std::array<Role,2> roles{};
    Handle cleanup{};
    bool checked{};
    Handle sessionWorld{};
    std::string error;

    static AnomalyStatusV1 ANOMALY_CALL Cleanup(void* raw) noexcept {
        auto& self=*static_cast<Runtime*>(raw);
        bool ok=true;
        if (self.materials)
            for (auto& role:self.roles) if (!role.Restore(*self.materials)) ok=false;
        return ok ? anomaly::sdk::Ok() : AnomalyStatusV1{ANOMALY_STATUS_V1_FAILED};
    }
    void Start(camera::Camera& camera) {
        if (camera.engine && anomaly::sdk::Succeeded(camera.lifecycle->register_stop_cleanup(
                camera.lifecycle->user,Cleanup,this,&cleanup)))
            materials.emplace(*camera.engine,camera.player);
    }
    void Stop(camera::Camera& camera) {
        if (cleanup.id) camera.lifecycle->unregister_stop_cleanup(camera.lifecycle->user,cleanup);
        cleanup={};
    }
    void Update(camera::Camera& camera,const std::array<int,2>& amounts) {
        if (!materials) return;
        AnomalyNteSessionSnapshotV1 session{sizeof(session)};
        const bool ready=anomaly::sdk::Succeeded(camera.session->snapshot(camera.session->user,&session)) &&
            session.state==ANOMALY_NTE_SESSION_V1_WORLD_READY && session.world.id;
        const bool active=ready && (!sessionWorld.id || Same(sessionWorld,session.world));
        sessionWorld=ready ? session.world : Handle{};
        if (ready && !checked) {
            checked=true;
            try { materials->Bind(); }
            catch (const std::exception& e) { error=e.what(); materials.reset(); return; }
            if (camera.core && camera.core->log)
                camera.core->log(camera.core->user,ANOMALY_CORE_LOG_LEVEL_V1_INFO,
                    anomaly::sdk::StringView(materials->LoadTexture(materials->beads,materials->texture) ?
                        "Duet surface: water droplet normal texture loaded" : "Duet surface: water droplet texture unavailable"));
        }
        for (size_t i=0;i<roles.size();++i) {
            auto& role=roles[i];
            const auto actor=active && amounts[i] ? camera.actors[i] : Handle{};
            const int next=actor.id ? amounts[i] : 0;
            if (!role.retry && Same(role.actor,actor) && role.droplets==next) continue;
            try {
                role.Sync(*materials,actor,next);
            } catch (const std::exception& e) {
                if (camera.core && camera.core->log)
                    camera.core->log(camera.core->user,ANOMALY_CORE_LOG_LEVEL_V1_WARNING,
                        anomaly::sdk::StringView(std::string("Duet surface: ")+e.what()));
            }
        }
    }
};
} // namespace duet_stage::surface
