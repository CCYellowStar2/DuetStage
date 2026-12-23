#pragma once

#include "camera.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace duet_stage::wardrobe {
using camera_director::Address;
using camera_director::Engine;
using camera_director::Handle;
using camera_director::NativeArray;
using camera_director::Parameters;
using camera_director::Same;
using camera::Name;

struct OriginalMaterial {
    Handle original{};
    bool hadOverride{};
};

enum class SyncStatus { Synced, Unchanged, Mismatch, Failed };

struct SyncResult {
    SyncStatus status{SyncStatus::Failed};
    int materials{};
    int sections{};
    int morphs{};
    std::string detail;
};

struct Ops {
    Engine& engine;
    const AnomalyNtePlayerServiceV1* player;
    const AnomalyUe5ObjectsServiceV1* objects;
    static constexpr auto matCount = "/Script/Engine.PrimitiveComponent:GetNumMaterials";
    static constexpr auto matGet = "/Script/Engine.PrimitiveComponent:GetMaterial";
    static constexpr auto matSet = "/Script/Engine.PrimitiveComponent:SetMaterial";
    static constexpr auto getMesh = "/Script/Engine.SkeletalMeshComponent:GetSkeletalMeshAsset";
    static constexpr auto getMorph = "/Script/Engine.SkeletalMeshComponent:GetMorphTarget";
    static constexpr auto setMorph = "/Script/Engine.SkeletalMeshComponent:SetMorphTarget";
    static constexpr auto isSectionShown = "/Script/Engine.SkinnedMeshComponent:IsMaterialSectionShown";
    static constexpr auto showSection = "/Script/Engine.SkinnedMeshComponent:ShowMaterialSection";
    static constexpr auto showAllSections = "/Script/Engine.SkinnedMeshComponent:ShowAllMaterialSections";
    static constexpr auto isDestroyed = "/Script/Engine.Actor:IsActorBeingDestroyed";

    void Bind() {
        engine.Bind(matCount, {{"ReturnValue", "IntProperty", 4}});
        engine.Bind(matGet, {{"ElementIndex", "IntProperty", 4}, {"ReturnValue", "ObjectProperty", sizeof(Address)}});
        engine.Bind(matSet, {{"ElementIndex", "IntProperty", 4}, {"Material", "ObjectProperty", sizeof(Address)}});
        engine.Bind(getMesh, {{"ReturnValue", "ObjectProperty", sizeof(Address)}});
        engine.Bind(getMorph, {{"MorphTargetName", "NameProperty", sizeof(Name)}, {"ReturnValue", "FloatProperty", 4}});
        engine.Bind(setMorph, {{"MorphTargetName", "NameProperty", sizeof(Name)},
                               {"Value", "FloatProperty", 4}, {"bRemoveZeroWeight", "BoolProperty", 1}});
        engine.Bind(isSectionShown, {{"MaterialID", "IntProperty", 4}, {"LODIndex", "IntProperty", 4},
                                     {"ReturnValue", "BoolProperty", 1}});
        engine.Bind(showSection, {{"MaterialID", "IntProperty", 4}, {"SectionIndex", "IntProperty", 4},
                                  {"bShow", "BoolProperty", 1}, {"LODIndex", "IntProperty", 4}});
        engine.Bind(showAllSections, {{"LODIndex", "IntProperty", 4}});
        engine.Bind(isDestroyed, {{"ReturnValue", "BoolProperty", 1}});
    }

    static bool ValidArray(const NativeArray& arr, int32_t maxCount) {
        return arr.count >= 0 && arr.count <= maxCount && arr.capacity >= arr.count &&
            arr.capacity <= maxCount * 4 && (arr.count == 0 || arr.data != 0);
    }

    Address MeshAsset(Address comp) {
        if (!comp || !engine.IsA(comp, "SkeletalMeshComponent")) return 0;
        const auto asset = engine.Call(getMesh, comp).Get<Address>("ReturnValue");
        return (asset && engine.IsA(asset, "SkeletalMesh")) ? asset : 0;
    }

    Address MaterialAt(Address mesh, int32_t index) {
        return engine.Call(matGet, mesh, [&](Parameters& p) {
            p.Put("ElementIndex", index);
        }).Get<Address>("ReturnValue");
    }

    void SetMaterial(Address mesh, int32_t index, Address material) {
        engine.Call(matSet, mesh, [&](Parameters& p) {
            p.Put("ElementIndex", index);
            p.Put("Material", material);
        });
    }

    bool HasMaterialOverride(Address mesh, int32_t index) {
        try {
            const auto field = engine.Property(engine.Class(mesh),
                {"OverrideMaterials", "ArrayProperty", sizeof(NativeArray)});
            const auto overrides = engine.Read<NativeArray>(mesh + field.offset);
            if (!ValidArray(overrides, 512) || index < 0 || index >= overrides.count) return false;
            return engine.Read<Address>(overrides.data + sizeof(Address) * static_cast<size_t>(index)) != 0;
        } catch (...) {
            return false;
        }
    }

    bool SectionShown(Address mesh, int32_t materialId, int32_t lod) {
        return engine.Call(isSectionShown, mesh, [&](Parameters& p) {
            p.Put("MaterialID", materialId);
            p.Put("LODIndex", lod);
        }).Get<uint8_t>("ReturnValue") != 0;
    }

    void SetSectionShown(Address mesh, int32_t materialId, bool show, int32_t lod) {
        engine.Call(showSection, mesh, [&](Parameters& p) {
            p.Put("MaterialID", materialId);
            p.Put("SectionIndex", int32_t{0});
            p.Put("bShow", show);
            p.Put("LODIndex", lod);
        });
    }

    void ResetSections(Address mesh, int32_t lod) {
        engine.Call(showAllSections, mesh, [&](Parameters& p) {
            p.Put("LODIndex", lod);
        });
    }

    float ReadMorph(Address mesh, Name name) {
        if (!name[0]) return 0.f;
        const float value = engine.Call(getMorph, mesh, [&](Parameters& p) {
            p.Put("MorphTargetName", name);
        }).Get<float>("ReturnValue");
        return std::isfinite(value) ? value : 0.f;
    }

    void WriteMorph(Address mesh, Name name, float value) {
        if (!name[0]) return;
        const float clamped = std::isfinite(value) ? std::clamp(value, -10.f, 10.f) : 0.f;
        const bool remove = std::abs(clamped) <= 0.0001f;
        engine.Call(setMorph, mesh, [&](Parameters& p) {
            p.Put("MorphTargetName", name);
            p.Put("Value", remove ? 0.f : clamped);
            p.Put("bRemoveZeroWeight", remove);
        });
    }

    Address StaticMaterial(Address mat) {
        for (int depth = 0; mat && depth < 4 && engine.IsA(mat, "MaterialInstanceDynamic"); ++depth) {
            try {
                const auto parent = engine.ObjectField(mat, "Parent");
                if (!parent || !engine.IsA(parent, "MaterialInterface")) break;
                mat = parent;
            } catch (...) {
                break;
            }
        }
        return mat;
    }

    Address FindMatchingPlayerMesh(Address pawn, Address wantedAsset) {
        if (!pawn || !wantedAsset) return 0;
        const auto matchCharacter = [&](Address body) -> Address {
            if (!body) return 0;
            if (MeshAsset(body) == wantedAsset) return body;
            if (!engine.IsA(body, "SceneComponent")) return 0;
            try {
                const auto field = engine.Property(engine.Class(body),
                    {"AttachChildren", "ArrayProperty", sizeof(NativeArray)});
                const auto children = engine.Read<NativeArray>(body + field.offset);
                if (ValidArray(children, 128)) {
                    for (int32_t i = 0; i < children.count; ++i) {
                        const auto child = engine.Read<Address>(children.data + sizeof(Address) * static_cast<size_t>(i));
                        if (child && MeshAsset(child) == wantedAsset) return child;
                    }
                }
            } catch (...) {
            }
            return 0;
        };
        Address rootMesh{};
        try {
            rootMesh = engine.ObjectField(pawn, "Mesh");
        } catch (...) {
            rootMesh = 0;
        }
        if (const auto hit = matchCharacter(rootMesh)) return hit;

        // Tier 2: check background party / cached Character actors in the same PersistentLevel.
        if (!rootMesh || !objects || !objects->count) return 0;
        const auto persistentLevel = engine.Member<Address>(pawn, "object.outer");
        const auto meshName = engine.Member<Name>(rootMesh, "object.name");
        if (!persistentLevel || !meshName[0]) return 0;
        const uint32_t total = (std::min)(objects->count(objects->user), uint32_t{2000000});
        for (uint32_t i = 0; i < total; ++i) {
            uint32_t serial{};
            const auto obj = engine.ObjectAt(i, serial);
            if (!obj || obj == rootMesh) continue;
            if (engine.Member<uint32_t>(obj, "object.name") != meshName[0]) continue;
            const auto outer = engine.Member<Address>(obj, "object.outer");
            if (!outer || outer == pawn) continue;
            if (engine.Member<Address>(outer, "object.outer") != persistentLevel) continue;
            if (!engine.IsA(outer, "Character")) continue;
            if (engine.Call(isDestroyed, outer).Get<uint8_t>("ReturnValue") != 0) continue;
            if (const auto hit = matchCharacter(obj)) return hit;
        }
        return 0;
    }
};

struct Role {
    Handle actor{};
    Handle rootMesh{};
    std::map<int32_t, OriginalMaterial> originalMaterials;
    std::set<std::pair<uint32_t, uint32_t>> drivenMorphs;
    bool touchedSections{};
    bool pendingSync{};

    bool Restore(Ops& ops) noexcept {
        bool ok = true;
        if (rootMesh.id) {
            const auto mesh = ops.engine.Resolve(rootMesh);
            if (mesh) {
                for (auto it = originalMaterials.begin(); it != originalMaterials.end(); ) {
                    try {
                        const auto orig = ops.engine.Resolve(it->second.original);
                        ops.SetMaterial(mesh, it->first, it->second.hadOverride ? orig : Address{});
                        it = originalMaterials.erase(it);
                    } catch (...) {
                        ok = false;
                        ++it;
                    }
                }
                if (touchedSections) {
                    try {
                        for (int32_t lod = 0; lod < 4; ++lod) ops.ResetSections(mesh, lod);
                        touchedSections = false;
                    } catch (...) {
                        ok = false;
                    }
                }
                for (auto it = drivenMorphs.begin(); it != drivenMorphs.end(); ) {
                    try {
                        ops.WriteMorph(mesh, Name{it->first, it->second}, 0.f);
                        it = drivenMorphs.erase(it);
                    } catch (...) {
                        ok = false;
                        ++it;
                    }
                }
            } else {
                originalMaterials.clear();
                drivenMorphs.clear();
                touchedSections = false;
            }
        }
        if (ok) {
            actor = {};
            rootMesh = {};
            pendingSync = false;
        }
        return ok;
    }

    SyncResult SyncFromPlayer(Ops& ops, Handle target) {
        if (actor.id && !Same(actor, target)) Restore(ops);
        actor = target;

        const auto model = ops.engine.Resolve(target);
        if (!ops.engine.IsA(model, "SkeletalMeshActor"))
            throw std::runtime_error("Stage model expired");
        Handle pawnHandle{}, controllerHandle{};
        if (!ops.player || !anomaly::sdk::Succeeded(
                ops.player->get_object_handles(ops.player->user, &pawnHandle, &controllerHandle)))
            throw std::runtime_error("Player unavailable");
        const auto world = ops.engine.WorldForActor(pawnHandle.id ? pawnHandle : controllerHandle);
        if (!world.id || !Same(world, ops.engine.WorldForActor(target)))
            throw std::runtime_error("Stage model world changed");
        const auto pawn = ops.engine.Resolve(pawnHandle);
        if (!pawn) throw std::runtime_error("Player pawn unavailable");

        const auto stageComp = ops.engine.ObjectField(model, "SkeletalMeshComponent");
        const auto stageAsset = ops.MeshAsset(stageComp);
        if (!stageAsset) throw std::runtime_error("Stage mesh unavailable");
        rootMesh = ops.engine.Pin(stageComp);

        const auto playerComp = ops.FindMatchingPlayerMesh(pawn, stageAsset);
        if (!playerComp) return SyncResult{SyncStatus::Mismatch};

        SyncResult result{SyncStatus::Synced};
        const auto numStage = ops.engine.Call(Ops::matCount, stageComp).Get<int32_t>("ReturnValue");
        const auto numPlayer = ops.engine.Call(Ops::matCount, playerComp).Get<int32_t>("ReturnValue");
        const int32_t slots = std::clamp((std::min)(numStage, numPlayer), int32_t{0}, int32_t{256});

        // 1. Sync per-slot material overrides (unwrapping transient MIDs to their static parent)
        for (int32_t i = 0; i < slots; ++i) {
            const bool playerHas = ops.HasMaterialOverride(playerComp, i);
            const auto playerRaw = playerHas ? ops.MaterialAt(playerComp, i) : Address{};
            const auto playerMat = ops.StaticMaterial(playerRaw);
            const bool stageHas = ops.HasMaterialOverride(stageComp, i);
            const auto stageRaw = ops.MaterialAt(stageComp, i);
            const auto stageMat = ops.StaticMaterial(stageRaw);
            if (playerHas) {
                if (!playerMat || playerMat == stageMat) continue;
                if (!originalMaterials.contains(i)) {
                    originalMaterials.emplace(i, OriginalMaterial{stageRaw ? ops.engine.Pin(stageRaw) : Handle{}, stageHas});
                }
                ops.SetMaterial(stageComp, i, playerMat);
                ++result.materials;
            } else if (stageHas) {
                if (!originalMaterials.contains(i)) {
                    originalMaterials.emplace(i, OriginalMaterial{stageRaw ? ops.engine.Pin(stageRaw) : Handle{}, stageHas});
                }
                ops.SetMaterial(stageComp, i, Address{});
                ++result.materials;
            }
        }

        // 2. Sync material section visibility across LOD 0..3
        for (int32_t lod = 0; lod < 4; ++lod) {
            for (int32_t i = 0; i < slots; ++i) {
                const bool playerShown = ops.SectionShown(playerComp, i, lod);
                const bool stageShown = ops.SectionShown(stageComp, i, lod);
                if (playerShown == stageShown) continue;
                ops.SetSectionShown(stageComp, i, playerShown, lod);
                touchedSections = true;
                ++result.sections;
            }
        }

        // 3. Sync MorphTarget weights
        try {
            const auto morphField = ops.engine.Property(ops.engine.Class(stageAsset),
                {"MorphTargets", "ArrayProperty", sizeof(NativeArray)});
            const auto morphArr = ops.engine.Read<NativeArray>(stageAsset + morphField.offset);
            if (Ops::ValidArray(morphArr, 512)) {
                for (int32_t i = 0; i < morphArr.count; ++i) {
                    const auto morphObj = ops.engine.Read<Address>(morphArr.data + sizeof(Address) * static_cast<size_t>(i));
                    if (!morphObj) continue;
                    const auto name = ops.engine.Member<Name>(morphObj, "object.name");
                    if (!name[0]) continue;
                    const float playerVal = ops.ReadMorph(playerComp, name);
                    const float stageVal = ops.ReadMorph(stageComp, name);
                    if (std::abs(playerVal - stageVal) <= 0.0001f) continue;
                    ops.WriteMorph(stageComp, name, playerVal);
                    if (std::abs(playerVal) > 0.0001f) drivenMorphs.emplace(name[0], name[1]);
                    ++result.morphs;
                }
            }
        } catch (...) {
        }

        if (result.materials == 0 && result.sections == 0 && result.morphs == 0)
            result.status = SyncStatus::Unchanged;
        return result;
    }
};

struct Runtime {
    std::optional<Ops> ops;
    std::array<Role, 2> roles{};
    Handle cleanup{};
    bool checked{};
    Handle sessionWorld{};
    std::string error;

    static AnomalyStatusV1 ANOMALY_CALL Cleanup(void* raw) noexcept {
        auto& self = *static_cast<Runtime*>(raw);
        bool ok = true;
        if (self.ops) {
            for (auto& role : self.roles) {
                if (!role.Restore(*self.ops)) ok = false;
            }
        }
        return ok ? anomaly::sdk::Ok() : AnomalyStatusV1{ANOMALY_STATUS_V1_FAILED};
    }

    void Start(camera::Camera& camera) {
        if (camera.engine && anomaly::sdk::Succeeded(camera.lifecycle->register_stop_cleanup(
                camera.lifecycle->user, Cleanup, this, &cleanup)))
            ops.emplace(*camera.engine, camera.player, camera.objects);
    }

    void Stop(camera::Camera& camera) {
        if (cleanup.id) camera.lifecycle->unregister_stop_cleanup(camera.lifecycle->user, cleanup);
        cleanup = {};
    }

    void RequestSync(size_t index) {
        if (index < roles.size()) roles[index].pendingSync = true;
    }

    template<class Callback>
    void Update(camera::Camera& camera, const std::array<bool, 2>& enabled, Callback&& onResult) {
        if (!ops) return;
        AnomalyNteSessionSnapshotV1 session{sizeof(session)};
        const bool ready = anomaly::sdk::Succeeded(camera.session->snapshot(camera.session->user, &session)) &&
            session.state == ANOMALY_NTE_SESSION_V1_WORLD_READY && session.world.id;
        const bool active = ready && (!sessionWorld.id || Same(sessionWorld, session.world));
        sessionWorld = ready ? session.world : Handle{};
        if (ready && !checked) {
            checked = true;
            try {
                ops->Bind();
            } catch (const std::exception& e) {
                error = e.what();
                if (camera.core && camera.core->log) {
                    camera.core->log(camera.core->user, ANOMALY_CORE_LOG_LEVEL_V1_WARNING,
                        anomaly::sdk::StringView(std::string("Duet wardrobe bind failed: ") + error));
                }
                ops.reset();
                return;
            }
        }
        if (!checked) return;
        for (size_t i = 0; i < roles.size(); ++i) {
            auto& role = roles[i];
            const auto actor = active && enabled[i] ? camera.actors[i] : Handle{};
            if (!actor.id) {
                if (role.actor.id || role.rootMesh.id) role.Restore(*ops);
                continue;
            }
            if (!role.pendingSync) continue;
            role.pendingSync = false;
            try {
                const auto res = role.SyncFromPlayer(*ops, actor);
                onResult(i, res);
            } catch (const std::exception& e) {
                if (camera.core && camera.core->log) {
                    camera.core->log(camera.core->user, ANOMALY_CORE_LOG_LEVEL_V1_WARNING,
                        anomaly::sdk::StringView(std::string("Duet wardrobe sync failed: ") + e.what()));
                }
                onResult(i, SyncResult{SyncStatus::Failed, 0, 0, 0, e.what()});
            }
        }
    }
};
} // namespace duet_stage::wardrobe
