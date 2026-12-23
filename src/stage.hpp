#pragma once
#include "../common/character_studio_ipc.hpp"
#include "../common/better_pose_ipc.hpp"
#include "face_animation.hpp"
#include "surface.hpp"
#include "sound.hpp"
#include <anomaly/sdk/config_save_queue.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <map>
#include <set>
#include <vector>
#include <stdexcept>
#include <string>

namespace duet_stage {
namespace ipc = anomaly::plugins::character_ipc;
using Json = nlohmann::json;
using anomaly::sdk::StringView;
using anomaly::sdk::Succeeded;

struct Expression {
    anomaly::plugins::face::Values values{};
    face_animation::Playback animation{};
    float strength{100.f};

    bool operator==(const Expression& other) const {
        // A running sequence's clock is transient, a paused frame is saved.
        return values==other.values && strength==other.strength &&
               animation.sequence==other.animation.sequence && animation.paused==other.animation.paused &&
               animation.followBody==other.animation.followBody &&
               (!animation.paused || animation.cursor==other.animation.cursor);
    }
};

struct Layout {
    double forward{45}, right{}, height{}, yaw{180};
    ipc::PairTuning tuning{};
    std::array<face_animation::Playback,2> animations{};
    static constexpr std::array<float,2> defaultStrength{100.f,100.f};
    std::array<float,2> expressionStrength=defaultStrength;
    // An explicit neutral expression must override even a non-neutral default.
    std::array<bool,2> expressionOverrides{};
    Expression GetExpression(size_t role) const {
        return {tuning[role].expressions,animations[role],expressionStrength[role]};
    }
    void SetExpression(size_t role,const Expression& expression) {
        tuning[role].expressions=expression.values;
        animations[role]=expression.animation;
        expressionStrength[role]=expression.strength;
    }
    bool operator==(const Layout&) const = default;
    bool SamePlacement(const Layout& other) const {
        return forward==other.forward && right==other.right && height==other.height && yaw==other.yaw;
    }
    // Only store edited controls. Slot 0 is the body, 1..4 are IK endpoints,
    // slots 5..26 follow kPoseBones, and 27 holds the role's facial controls.
    static constexpr size_t expressionSlot=27, animationSlot=28;
    void WriteTuning(Json& row) const {
        if (expressionStrength!=defaultStrength) row["expressionStrength"]=expressionStrength;
        for (size_t role=0;role<tuning.size();++role) {
            const auto& pose=tuning[role];
            auto write=[&](size_t slot,const auto& values) {
                for (float value:values) {
                    if (value==0) continue;
                    row["tuning"].push_back({{"role",role},{"slot",slot},{"values",values}});
                    break;
                }
            };
            write(0,pose.body);
            write(expressionSlot,pose.expressions);
            const auto& animation=animations[role];
            if (animation.sequence) {
                // A running loop starts afresh on load. A pause retains the exact frame.
                row["tuning"].push_back({{"role",role},{"slot",animationSlot},
                    {"values",{animation.sequence,animation.paused?1:0,animation.paused?animation.cursor:0.0,
                               animation.followBody?1:0}}});
            }
            for (size_t i=0;i<pose.targets.size();++i) write(1+i,pose.targets[i]);
            for (size_t i=0;i<pose.joints.size();++i) write(5+i,pose.joints[i]);
        }
    }
    static Layout Read(const Json& row) {
        Layout layout{row.at("forward"),row.at("right"),row.at("height"),row.at("yaw")};
        if (row.contains("expressionStrength"))
            row.at("expressionStrength").get_to(layout.expressionStrength);
        if (row.contains("tuning")) {
            for (const auto& edit:row.at("tuning")) {
                const auto role=edit.at("role").get<size_t>();
                if (role>=layout.tuning.size()) throw std::runtime_error("Invalid tuning role");
                auto& pose=layout.tuning.at(role);
                const auto slot=edit.at("slot").get<size_t>();
                if (slot>animationSlot) throw std::runtime_error("Invalid tuning slot");
                const auto& values=edit.at("values");
                if (slot==0) values.get_to(pose.body);
                else if (slot==expressionSlot) {
                    // Earlier layouts only stored the first eight controls.
                    pose.expressions={};
                    if (values.size()>pose.expressions.size())
                        throw std::runtime_error("Invalid expression tuning");
                    for (size_t i=0;i<values.size();++i)
                        pose.expressions.at(i)=values.at(i).get<float>();
                }
                else if (slot==animationSlot) {
                    const double id=values.at(0), paused=values.at(1), cursor=values.at(2);
                    // Three-value records predate the per-role body sync switch.
                    const double follow=values.size()>3 ? values.at(3).get<double>() : layout.animations[role].followBody;
                    if ((follow!=0 && follow!=1) ||
                        id<1 || id>face_animation::sequences.size() || id!=std::floor(id) ||
                        (paused!=0 && paused!=1) || cursor<0 || !std::isfinite(cursor))
                        throw std::runtime_error("Invalid expression sequence");
                    layout.animations[role]={static_cast<size_t>(id), paused!=0, cursor,
                                             face_animation::Clock::now(), follow!=0};
                }
                else if (slot<=4) values.get_to(pose.targets.at(slot-1));
                else values.get_to(pose.joints.at(slot-5));
            }
        }
        if (!layout.Valid()) throw std::runtime_error("Invalid stage adjustments");
        return layout;
    }
    bool Valid() const {
        for (float strength:expressionStrength)
            if (!std::isfinite(strength) || strength<0 || strength>200) return false;
        return std::isfinite(forward) && std::isfinite(right) &&
               std::isfinite(height) && std::isfinite(yaw) && tuning[0].Valid() && tuning[1].Valid();
    }
    ipc::StudioPlacement Place(const ipc::StudioModel& lead, const ipc::StudioModel& partner) const {
        // Character Studio reports mesh yaw. In the NTE reference pose the
        // toes face local +Y and the right hand lies on -X.
        const double angle = (lead.yaw_degrees + 90.0) * std::numbers::pi / 180;
        const double x = std::cos(angle), y = std::sin(angle);
        return {partner.generation, partner.id,
                {lead.position_cm[0] + forward*x - right*y,
                 lead.position_cm[1] + forward*y + right*x, lead.position_cm[2] + height},
                std::remainder(lead.yaw_degrees + yaw, 360.0)};
    }
};

enum class Mode { loop, once, chain };

struct Cast {
    std::array<std::string,2> codes, fashions;
    bool operator==(const Cast&) const = default;
    bool Valid() const {
        for (size_t i=0;i<2;++i) {
            if (codes[i].empty() || codes[i].size()>=ipc::CharacterCode{}.size() ||
                fashions[i].size()>=ipc::FashionCode{}.size() ||
                codes[i].find('\0')!=std::string::npos || fashions[i].find('\0')!=std::string::npos)
                return false;
        }
        return true;
    }
};

struct SettingsData {
    using Skin = std::array<std::string,2>; // character and fashion, empty fashion means default
    std::set<Skin> boneFaces;
    Layout layout;
    sound::Settings audio;
    std::map<std::string,int> droplets;
    std::map<std::string,bool> parts;
    camera::Views cameraViews=camera::defaults;
    Mode mode{Mode::loop};
    double speed{1};
    std::string layoutKey;
    // The saved forward value is relative to the source spacing for each phase.
    std::map<std::string,Layout> placements;
    std::map<std::string,Expression> characterExpressions;
    bool spawnInPlace{};
    bool autoGround{true};
    double groundTrim{10.0};
    std::array<std::string,2> codes, fashions;
    std::string library, motion;
    std::vector<std::string> favorites,recent;
    std::vector<Cast> casts;

    bool Decode(const Json& doc);
};

struct Settings : SettingsData {
    static constexpr std::string_view id = "duet-stage.settings";
    // Accept the retired path field in older settings until the next save.
    static constexpr std::string_view schema = R"({
        "type":"object","additionalProperties":false,
        "required":["forward","right","height","yaw"],
        "properties":{"path":{"type":"string","maxLength":1023},
        "leadCode":{"type":"string","maxLength":63},"partnerCode":{"type":"string","maxLength":63},
        "casts":{"type":"array","maxItems":128,"items":{"type":"object","additionalProperties":false,
            "required":["codes","fashions"],"properties":{
            "codes":{"type":"array","minItems":2,"maxItems":2,"items":{"type":"string","minLength":1,"maxLength":63}},
            "fashions":{"type":"array","minItems":2,"maxItems":2,"items":{"type":"string","maxLength":127}}}}},
        "leadFashion":{"type":"string","maxLength":127},"partnerFashion":{"type":"string","maxLength":127},
        "library":{"type":"string","maxLength":1023},"motion":{"type":"string","maxLength":20},
        "recent":{"type":"array","maxItems":32,"items":{"type":"string","maxLength":20}},
        "favorites":{"type":"array","maxItems":512,"items":{"type":"string","maxLength":20}},
        "speed":{"type":"number","minimum":0.5,"maximum":4},
        "mode":{"type":"integer","minimum":0,"maximum":2},
        "layoutKey":{"type":"string","maxLength":256},
        "parts":{"type":"object","maxProperties":2048,"additionalProperties":{"type":"boolean"}},
        "boneFaces":{"type":"array","maxItems":1024,"items":{"type":"array","minItems":2,"maxItems":2,
            "items":{"type":"string","maxLength":127}}},
        "surfaces":{"type":"array","maxItems":512,"items":{
            "type":"object","additionalProperties":false,"required":["key","levels"],
            "properties":{"key":{"type":"string","maxLength":128},"levels":{
                "type":"array","minItems":4,"maxItems":4,"items":{"type":"integer","minimum":0,"maximum":100}}}}},
        "cameraViews":{"type":"array","minItems":3,"maxItems":3,"items":{
            "type":"array","minItems":7,"maxItems":7,"items":{"type":"number"}}},
        "audio":{"type":"object","additionalProperties":false,"properties":{
            "linked":{"type":"boolean"},"followStage":{"type":"boolean"},"followSpeed":{"type":"boolean"},
            "voice":{"type":"integer","minimum":0,"maximum":2},
            "rate":{"type":"integer","minimum":75,"maximum":125},
            "volume":{"type":"integer","minimum":0,"maximum":400},
            "levels":{"type":"array","minItems":4,"maxItems":4,"items":{"type":"integer","minimum":0,"maximum":100}}}},
        "expressionStrength":{"type":"array","minItems":2,"maxItems":2,"items":{"type":"number","minimum":0,"maximum":200}},
        "tuning":{"type":"array","maxItems":58,"items":{"type":"object","additionalProperties":false,
            "required":["role","slot","values"],"properties":{"role":{"type":"integer","minimum":0,"maximum":1},
            "slot":{"type":"integer","minimum":0,"maximum":28},
            "values":{"type":"array","minItems":3,"maxItems":20,"items":{"type":"number"}}}}},
        "characterExpressions":{"type":"array","maxItems":1024,"items":{
            "type":"object","additionalProperties":false,
            "required":["code","values","strength","sequence","paused","cursor","followBody"],
            "properties":{"code":{"type":"string","minLength":1,"maxLength":63},
            "values":{"type":"array","minItems":20,"maxItems":20,"items":{"type":"number","minimum":0,"maximum":100}},
            "strength":{"type":"number","minimum":0,"maximum":200},"sequence":{"type":"integer","minimum":0},
            "paused":{"type":"boolean"},"cursor":{"type":"number","minimum":0},"followBody":{"type":"boolean"}}}},
        "placements":{"type":"array","maxItems":1024,"items":{
            "type":"object","additionalProperties":false,
            "required":["key","forward","right","height","yaw"],
            "properties":{"tuning":{"type":"array","maxItems":58,"items":{"type":"object","additionalProperties":false,
            "required":["role","slot","values"],"properties":{"role":{"type":"integer","minimum":0,"maximum":1},
            "slot":{"type":"integer","minimum":0,"maximum":28},
            "values":{"type":"array","minItems":3,"maxItems":20,"items":{"type":"number"}}}}},
            "expressionStrength":{"type":"array","minItems":2,"maxItems":2,"items":{"type":"number","minimum":0,"maximum":200}},
            "expressionOverrides":{"type":"array","minItems":2,"maxItems":2,"items":{"type":"boolean"}},
            "key":{"type":"string","maxLength":256},"forward":{"type":"number"},
            "right":{"type":"number"},"height":{"type":"number"},"yaw":{"type":"number"}}}},
        "spawnInPlace":{"type":"boolean"},"autoGround":{"type":"boolean"},"groundTrim":{"type":"number"},
        "forward":{"type":"number"},"right":{"type":"number"},
        "height":{"type":"number"},"yaw":{"type":"number"}}})";
    const AnomalyConfigServiceV1* config{};
    AnomalyGenerationHandleV1 handle{};
    anomaly::sdk::ConfigSaveQueue queue;
    bool recovered{};
    bool switching{};

    ~Settings() {
        if (handle.id) config->unregister_schema(config->user, handle);
    }
    bool Load(const AnomalyHostApiV1* host) {
        config = anomaly::sdk::Host(host).Query<AnomalyConfigServiceV1>(ANOMALY_CONFIG_SERVICE_V1_ID).get();
        if (!config || config->struct_size < sizeof(*config) || !config->register_schema ||
            !config->unregister_schema || !config->read || !config->write_atomic) return false;
        if (!Succeeded(config->register_schema(config->user, StringView(id), 1,
            {reinterpret_cast<const uint8_t*>(schema.data()), schema.size()}, &handle))) return false;
        queue.Bind(host, config, id, 1);
        try {
            std::vector<uint8_t> bytes(1024*1024);
            size_t size = bytes.size();
            uint32_t version{};
            const auto status = config->read(config->user, StringView(id), &version,
                                             {bytes.data(), bytes.size()}, &size);
            if (status.code == ANOMALY_STATUS_V1_NOT_FOUND) return true;
            SettingsData parsed;
            if (Succeeded(status) && version==1 && size<=bytes.size() &&
                parsed.Decode(Json::parse(bytes.begin(),bytes.begin()+size))) {
                static_cast<SettingsData&>(*this)=std::move(parsed);
                return true;
            }
        } catch (const std::exception&) {
            // The document may predate one of the current layout records.
        }
        recovered=true;
        return true;
    }
    bool Save() {
        // The target motion and layout are provisional until both tracks start.
        if (switching) return true;
        Json records=Json::array();
        for (const auto& [key,offset]:placements) {
            records.push_back({{"key",key},{"forward",offset.forward},{"right",offset.right},
                               {"height",offset.height},{"yaw",offset.yaw}});
            if (offset.expressionOverrides[0] || offset.expressionOverrides[1])
                records.back()["expressionOverrides"]=offset.expressionOverrides;
            offset.WriteTuning(records.back());
        }
        Json data{{"forward",layout.forward},
            {"mode",static_cast<int>(mode)},{"speed",speed},{"layoutKey",layoutKey},
            {"placements",std::move(records)},
            {"spawnInPlace",spawnInPlace},{"autoGround",autoGround},{"groundTrim",groundTrim},
            {"library",library},{"motion",motion},{"favorites",favorites},{"recent",recent},
            {"leadCode",codes[0]}, {"partnerCode",codes[1]},
            {"leadFashion",fashions[0]}, {"partnerFashion",fashions[1]},
            {"right",layout.right}, {"height",layout.height}, {"yaw",layout.yaw}};
        if (characterExpressions.size()>1024) return false;
        for (const auto& [code,expression]:characterExpressions) {
            const auto& animation=expression.animation;
            data["characterExpressions"].push_back({{"code",code},{"values",expression.values},
                {"strength",expression.strength},{"sequence",animation.sequence},{"paused",animation.paused},
                {"cursor",animation.paused?animation.cursor:0.0},{"followBody",animation.followBody}});
        }
        if (droplets.size()>512 || parts.size()>2048) return false;
        if (casts.size()>128) return false;
        for (const auto& cast:casts)
            data["casts"].push_back({{"codes",cast.codes},{"fashions",cast.fashions}});
        if (!parts.empty()) data["parts"]=parts;
        if (boneFaces.size()>1024) return false;
        if (!boneFaces.empty()) data["boneFaces"]=boneFaces;
        // Keep the v1 configuration readable by existing hosts.
        for (const auto& [key,amount]:droplets)
            data["surfaces"].push_back({{"key",key},{"levels",{0,amount,0,0}}});
        auto savedViews=cameraViews;
        savedViews[0]=savedViews[0].Persistent(camera::Mode::Free);
        if (savedViews!=camera::defaults)
            for (const auto& view:savedViews) data["cameraViews"].push_back(view.values);
        data["audio"]={{"linked",audio.linked},{"followStage",audio.followStage},
            {"followSpeed",audio.followSpeed},{"voice",audio.voice},{"rate",audio.rate},{"volume",audio.volume},{"levels",audio.levels}};
        layout.WriteTuning(data);
        const auto document=data.dump();
        return layout.Valid() && document.size()<=1024*1024 && queue.Queue(document);
    }
};

inline bool SettingsData::Decode(const Json& doc) {
    if (doc.contains("boneFaces")) {
        for (const auto& row:doc.at("boneFaces")) {
            const auto skin=row.get<Skin>();
            if (skin[0].empty() || skin[0].size()>=64 || skin[1].size()>=128) return false;
            boneFaces.insert(skin);
        }
    }
    if (doc.contains("casts")) {
        for (const auto& row:doc.at("casts")) {
            Cast cast;
            row.at("codes").get_to(cast.codes);
            row.at("fashions").get_to(cast.fashions);
            if (cast.Valid() && std::find(casts.begin(),casts.end(),cast)==casts.end())
                casts.push_back(std::move(cast));
        }
    }
    if (doc.contains("surfaces")) {
        for (const auto& row:doc.at("surfaces")) {
            // Version 1 stored the droplet amount in the second of four sliders.
            const int amount=row.at("levels").at(1).get<int>();
            if (amount<0 || amount>100) return false;
            if (amount) droplets.emplace(row.at("key").get<std::string>(),amount);
        }
    }
    if (doc.contains("cameraViews") && doc.at("cameraViews").is_array() &&
        doc.at("cameraViews").size()==cameraViews.size()) {
        for (size_t i=0;i<cameraViews.size();++i) {
            auto& values=cameraViews[i].values;
            if (!doc.at("cameraViews").at(i).is_array() ||
                doc.at("cameraViews").at(i).size()!=values.size()) continue;
            doc.at("cameraViews").at(i).get_to(values);
            for (size_t axis=0;axis<6;++axis) {
                const auto limit=camera::Limit(static_cast<camera::Mode>(i+1),axis);
                values[axis]=std::clamp(values[axis],-limit,limit);
            }
            values[6]=std::clamp(values[6],20.f,150.f);
        }
    }
    // Ignore position and rotation saved by older free-camera versions.
    cameraViews[0]=cameraViews[0].Persistent(camera::Mode::Free);
    if (doc.contains("audio")) {
        const auto& mix=doc.at("audio");
        audio.linked=mix.value("linked",audio.linked);
        audio.followStage=mix.value("followStage",audio.followStage);
        audio.followSpeed=mix.value("followSpeed",audio.followSpeed);
        audio.voice=mix.value("voice",audio.voice);
        audio.rate=mix.value("rate",audio.rate);
        audio.volume=std::clamp(mix.value("volume",audio.volume),0,sound::Settings::maxVolume);
        audio.levels=mix.value("levels",audio.levels);
    }
    library=doc.value("library","");
    motion=doc.value("motion","");
    parts=doc.value("parts",std::map<std::string,bool>{});
    speed=doc.value("speed",1.0);
    if (!std::isfinite(speed) || speed<0.5 || speed>4.0) speed=1.0;
    const auto mode_value=doc.value("mode",0);
    mode=mode_value>=0 && mode_value<=2 ? static_cast<Mode>(mode_value) : Mode::loop;
    layoutKey=doc.value("layoutKey","");
    if (doc.contains("placements")) {
        for (const auto& row:doc.at("placements")) {
            auto saved=Layout::Read(row);
            if (row.contains("expressionOverrides"))
                row.at("expressionOverrides").get_to(saved.expressionOverrides);
            else {
                // Older placement records omitted neutral faces.
                for (size_t i=0;i<2;++i) saved.expressionOverrides[i]=saved.GetExpression(i)!=Expression{};
            }
            placements.emplace(row.at("key").get<std::string>(),std::move(saved));
        }
    }
    if (doc.contains("characterExpressions")) {
        for (const auto& row:doc.at("characterExpressions")) {
            Expression expression;
            row.at("values").get_to(expression.values);
            expression.strength=row.at("strength");
            auto& animation=expression.animation;
            animation.sequence=row.at("sequence");
            animation.paused=row.at("paused");
            animation.cursor=row.at("cursor");
            animation.followBody=row.at("followBody");
            animation.started=face_animation::Clock::now();
            Layout check;
            check.SetExpression(0,expression);
            if (!check.Valid() || animation.sequence>face_animation::sequences.size() ||
                !std::isfinite(animation.cursor) || animation.cursor<0) return false;
            characterExpressions.emplace(row.at("code").get<std::string>(),expression);
        }
    }
    spawnInPlace=doc.value("spawnInPlace",false);
    autoGround=doc.value("autoGround",true);
    groundTrim=doc.value("groundTrim",groundTrim);
    favorites=doc.value("favorites",std::vector<std::string>{});
    recent=doc.value("recent",std::vector<std::string>{});
    if (favorites.size()>512) favorites.resize(512);
    if (recent.size()>32) recent.resize(32);
    codes={doc.value("leadCode",""),doc.value("partnerCode","")};
    fashions={doc.value("leadFashion",""),doc.value("partnerFashion","")};
    for (const auto& fashion : fashions)
        if (fashion.size()>=ipc::FashionCode{}.size() || fashion.find('\0')!=std::string::npos)
            return false;
    layout=Layout::Read(doc);
    return layout.Valid() && std::isfinite(groundTrim) &&
           audio.voice>=0 && audio.voice<=2 && audio.rate>=75 && audio.rate<=125 &&
           std::all_of(audio.levels.begin(),audio.levels.end(),[](int level) {
               return level>=0 && level<=100;
           });
}

struct Pair {
    Layout layout;
    std::array<std::string,2> clips;
    double duration{};
    sound::Cue audio;
};

inline std::string ReadFile(const std::filesystem::path& file, size_t limit) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto len = input.tellg();
    if (len <= 0 || static_cast<size_t>(len) > limit) throw std::runtime_error("Invalid input size");
    std::string bytes(static_cast<size_t>(len), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), len)) throw std::runtime_error("Cannot read clip");
    return bytes;
}
} // namespace duet_stage
