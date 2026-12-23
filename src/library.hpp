#pragma once

#include "stage.hpp"
#include <algorithm>
#include <format>
#include <optional>
#include <memory>
#include <map>
#include <set>

namespace duet_stage {

// Fold ASCII stage codes without changing the bytes of UTF-8 names and tags.
inline std::string SearchText(std::string value) {
    for (char& c:value)
        if (c>='A' && c<='Z') c=static_cast<char>(c-'A'+'a');
    return value;
}

inline std::vector<std::string> SearchTerms(std::string_view query) {
    std::vector<std::string> terms;
    constexpr std::string_view separators=" \t\r\n,";
    for (auto pos=query.find_first_not_of(separators);pos!=query.npos;) {
        const auto end=query.find_first_of(separators,pos);
        terms.push_back(SearchText(std::string(query.substr(pos,end-pos))));
        if (end==query.npos) break;
        pos=query.find_first_not_of(separators,end);
    }
    return terms;
}

struct Motion {
    std::string id, size, name;
    uint32_t bank{}, offset{}, frames{};
    double duration{}, distance{};
    std::string phase;
    sound::Cue audio{};
    std::string search;
};

// Version 1 banks shipped with translated data labels only. These are keys in
// the library file, independent of the language of the plugin UI.
inline std::string LegacyPhase(std::string_view label) {
    using namespace std::string_view_literals;
    const bool variant=label.starts_with("\u53d8\u4f53 · ");
    if (variant) label.remove_prefix("\u53d8\u4f53 · "sv.size());
    const std::string prefix=variant?"A_":"";
    static const std::map<std::string_view,std::string_view> names{
        {"\u5f85\u673a","Idle"},{"\u9884\u5907","InsertIdle"},{"\u8fdb\u5165","Insert"},{"\u8f7b\u7f13","WLoop"},
        {"\u8f7b\u7f13 1","WLoop1"},{"\u8f7b\u7f13 2","WLoop2"},{"\u4e2d\u901f 1","MLoop1"},{"\u4e2d\u901f 2","MLoop2"},
        {"\u5f3a\u70c8","SLoop"},{"\u5f3a\u70c8 1","SLoop1"},{"\u5f3a\u70c8 2","SLoop2"},{"\u8fc7\u6e21","OLoop"},
        {"\u79bb\u5f00","Pull"},{"\u4e0b\u843d","Drop"},{"\u6682\u505c\u59ff\u6001","Stop_Idle"},
        {"\u996e\u7528","Drink"},{"\u996e\u7528 A","Drink_A"},{"\u996e\u7528 · \u8fdb\u5165","Drink_IN"},
        {"\u6536\u5c3e A","IN_A"},{"\u6536\u5c3e B","OUT_A"},{"\u6536\u5c3e","Orgasm"}
    };
    if (const auto it=names.find(label);it!=names.end()) return prefix+std::string(it->second);
    static const std::map<std::string_view,std::string_view> suffixes{
        {"\u5185\u8d77\u59cb","IN_Start"},{"\u5916\u8d77\u59cb","OUT_Start"},{"\u5185\u5faa\u73af","IN_Loop"},
        {"\u5916\u5faa\u73af","OUT_Loop"},{"\u5185\u6536\u5c3e","IN_A"},{"\u5916\u6536\u5c3e","OUT_A"}
    };
    const auto split=label.find(" · ");
    const auto suffix=split==label.npos?label:label.substr(split+" · "sv.size());
    if (const auto it=suffixes.find(suffix);it!=suffixes.end()) {
        const auto family=split==label.npos?"":std::string(label.substr(0,split))+"_";
        return prefix+family+std::string(it->second);
    }
    return prefix+std::string(label);
}

struct Route {
    std::optional<size_t> next;
    uint32_t repeats{1};
};

struct MotionGroup {
    std::string name, tags, search;
    std::vector<std::string> sizes;
    std::vector<Motion> items;

    Route Next(size_t index) const {
        const auto& from=items.at(index);
        const auto& code=from.phase;
        const auto prefix=code.starts_with("A_") || code.starts_with("B_")?code.substr(0,2):"";
        const auto phase=code.substr(prefix.size());
        auto find=[&](std::string_view name,uint32_t repeats) -> Route {
            const auto target=prefix+std::string(name);
            for (size_t i=0;i<items.size();++i)
                if (items[i].size==from.size && items[i].phase==target) return {i,repeats};
            return {};
        };
        if (phase.ends_with("_Start")) return find(phase.substr(0,phase.size()-6)+"_Loop",1);
        if (phase.ends_with("_Loop")) return find(phase.substr(0,phase.size()-5)+"_A",4);
        if (phase=="OLoop") {
            for (const auto ending:{"OUT_A","IN_A","Orgasm"})
                if (auto route=find(ending,3);route.next) return route;
            return {};
        }
        static constexpr std::array<std::string_view,12> order{
            "Idle","InsertIdle","Insert","WLoop","WLoop1","WLoop2",
            "MLoop1","MLoop2","SLoop","SLoop1","SLoop2","OLoop"
        };
        const auto repeats=phase=="Idle"?2u:phase.find("Loop")!=phase.npos?4u:1u;
        auto step=std::find(order.begin(),order.end(),phase);
        if (step==order.end()) return {};
        for (++step;step!=order.end();++step)
            if (auto route=find(*step,repeats);route.next) return route;
        return {};
    }
};

struct Selection {
    size_t group{}, item{};
    bool operator==(const Selection&) const = default;
};

enum class LibraryError { none, missing, invalid, version, unavailable, incomplete, corrupt };

struct Library {
    std::filesystem::path directory;
    Json skeleton;
    std::shared_ptr<const sound::Bank> audio;
    size_t indexedSounds{};
    std::vector<MotionGroup> groups;
    std::map<std::string,Selection,std::less<>> byId;
    std::set<std::string,std::less<>> sizeCodes;
    size_t count{}, skipped{}, unavailable{};
    std::string firstBadBank;

    const Motion& Get(Selection selection) const {
        return groups.at(selection.group).items.at(selection.item);
    }

    std::optional<Selection> Locate(std::string_view id) const {
        const auto it=byId.find(id);
        if (it==byId.end()) return {};
        return it->second;
    }

    bool Matches(const MotionGroup& group,const Motion& motion,const std::vector<std::string>& terms) const {
        for (const auto& term:terms) {
            // A single M must not match MLoop or the two-role sizes MM and ML.
            if (sizeCodes.contains(term)) {
                if (SearchText(motion.size)!=term) return false;
            } else if (group.search.find(term)==std::string::npos && motion.search.find(term)==std::string::npos) {
                return false;
            }
        }
        return true;
    }

    static Library Load(const std::string& path) {
        Library library;
        const auto file=std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path.c_str())));
        if (!file.is_absolute() || file.native().starts_with(L"\\\\"))
            throw std::runtime_error("Local motion library required");
        library.directory=file.parent_path();
        if (!std::filesystem::is_regular_file(file)) throw LibraryError::missing;
        auto doc=Json::parse(ReadFile(file,16*1024*1024));
        if (!doc.at("version").is_number_integer()) throw LibraryError::invalid;
        if (doc.at("version")!=1) throw LibraryError::version;
        library.skeleton=std::move(doc.at("template"));
        const auto& skeleton=library.skeleton;
        if (skeleton.at("format")!="betterpose-blender-motion" || skeleton.at("version")!=1)
            throw LibraryError::version;
        const auto& names=skeleton.at("bone_names");
        const auto fps=skeleton.value("fps",30.0);
        if (!names.is_array() || names.size()!=54 || !doc.at("groups").is_array() ||
            fps<1 || fps>240 || !std::all_of(names.begin(),names.end(),[](const Json& name) {
                return name.is_string() && !name.get_ref<const std::string&>().empty();
            })) throw LibraryError::invalid;
        const auto folder=library.directory/"audio";
        library.audio=sound::Bank::Load(folder);
        Json cues;
        try {
            auto index=Json::parse(ReadFile(folder/"index.json",8*1024*1024));
            if (index.at("version")==1 && index.at("motions").is_object())
                cues=std::move(index.at("motions"));
        } catch (const std::exception&) {
            // Motion libraries also work with just the WAVs or without audio.
        }
        for (const auto& group:doc.at("groups")) {
            if (!group.is_array() || group.size()<3 || !group[0].is_string() ||
                !group[2].is_array()) {
                ++library.skipped;
                continue;
            }
            MotionGroup row;
            row.name=group.at(0);
            std::vector<std::string> tags;
            for (const auto& tag:group.at(1)) {
                if (!tag.is_string()) continue;
                auto label=tag.get<std::string>();
                if (label.empty() || std::find(tags.begin(),tags.end(),label)!=tags.end()) continue;
                if (!row.tags.empty()) row.tags+="  ·  ";
                row.tags+=label;
                tags.push_back(std::move(label));
            }
            row.search=SearchText(row.name+" "+row.tags);
            std::vector<std::string> alternateEndings;
            for (const auto& entry:group.at(2)) {
                if (!entry.is_array() || entry.size()<8 || !entry[0].is_string() ||
                    !entry[1].is_string() || !entry[2].is_string() ||
                    !entry[3].is_number_unsigned() || entry[3]>UINT32_MAX ||
                    !entry[4].is_number_unsigned() || entry[4]>UINT32_MAX ||
                    !entry[5].is_number_unsigned() || entry[5]>301 ||
                    !entry[6].is_number() || !entry[7].is_number() ||
                    (entry.size()>8 && !entry[8].is_string())) {
                    ++library.skipped;
                    continue;
                }
                Motion motion{entry.at(0),entry.at(1),entry.at(2),entry.at(3),entry.at(4),
                              entry.at(5),entry.at(6),entry.at(7)};
                motion.phase=entry.size()>8?entry.at(8).get<std::string>():LegacyPhase(motion.name);
                if (motion.frames<2 || motion.duration<=0 || motion.duration>10 ||
                    motion.distance<=0 || motion.distance>300 || motion.id.size()!=20 ||
                    motion.size.empty() || motion.name.empty() || motion.id.find('\0')!=std::string::npos ||
                    library.byId.contains(motion.id)) {
                    ++library.skipped;
                    continue;
                }
                if (entry.size()==8 && motion.phase=="Orgasm") alternateEndings.push_back(motion.size);
                if (std::find(row.sizes.begin(),row.sizes.end(),motion.size)==row.sizes.end()) {
                    row.sizes.push_back(motion.size);
                    library.sizeCodes.insert(SearchText(motion.size));
                }
                library.byId.try_emplace(motion.id,Selection{library.groups.size(),row.items.size()});
                row.items.push_back(std::move(motion));
            }
            // Old indexes reuse the same two ending labels in groups that
            // have a separate, unlettered final phase.
            for (auto& item:row.items) {
                if (std::find(alternateEndings.begin(),alternateEndings.end(),item.size)==alternateEndings.end())
                    continue;
                if (item.phase=="IN_A") item.phase="Orgasm_A";
                if (item.phase=="OUT_A") item.phase="Orgasm_B";
            }
            // Older translated indexes lack the source category and stage code.
            // These labels are data keys from the version 1 library.
            // Version 1 has translated tags and no category; paired groups
            // with an insertion phase are the legacy rhythm-bearing family.
            const auto hasPhase=[&](std::string_view phase) {
                return std::any_of(row.items.begin(),row.items.end(),[&](const Motion& item) {
                    std::string_view code=item.phase;
                    if (code.starts_with("A_") || code.starts_with("B_")) code.remove_prefix(2);
                    return code==phase;
                });
            };
            const bool rhythmic=hasPhase("InsertIdle") && hasPhase("Insert");
            // Legacy descriptor tokens from motion metadata, not UI strings.
            constexpr std::array descriptors{
                "\u53e3\u90e8","\u53e3\u4ea4","\u6df1\u5589","\u624b\u53e3","\u53e3\u542b",
                "\u8214","\u30d5\u30a7\u30e9","\u8210\u3081","oral","deepthroat","blowjob"};
            const bool oral=!rhythmic && (hasPhase("Drink") || hasPhase("Oral_Idle") ||
                std::any_of(descriptors.begin(),descriptors.end(),[&](auto token) {
                    return row.search.find(token)!=std::string::npos;
                }));
            for (auto& item:row.items) {
                item.search=SearchText(item.name+" "+item.phase);
                item.audio=sound::Cue::Classify(item.phase,oral,rhythmic);
                const auto it=cues.find(item.id);
                if (it==cues.end() || !it->is_array() || it->size()!=3 ||
                    !(*it)[0].is_string() || !(*it)[1].is_boolean() || !(*it)[2].is_array()) continue;
                auto cue=sound::Cue::Classify((*it)[0].get_ref<const std::string&>(),(*it)[1].get<bool>());
                const auto& beats=(*it)[2];
                if (beats.size()>cue.beats.size() || !std::all_of(beats.begin(),beats.end(),[](const Json& beat) {
                    return beat.is_number() && beat>=0 && beat<1;
                })) continue;
                // An explicitly empty beat list is also a valid analysis result.
                for (const auto& beat:beats) cue.beats[cue.count++]=beat.get<float>();
                item.audio=cue;
                ++library.indexedSounds;
            }
            library.count+=row.items.size();
            if (!row.items.empty()) library.groups.push_back(std::move(row));
        }
        if (!library.count) throw std::runtime_error("Empty motion library");
        return library;
    }

    // Each bank stores both roles consecutively in target bone order.
    // Per frame: 53 local XYZW rotations, then root and pelvis XYZ deltas.
    struct Frame {
        std::array<std::array<float,4>,53> rotations;
        std::array<std::array<float,3>,2> translations;
    };
    static_assert(sizeof(Frame)==872);

    // Converted banks store a rotation delta and two local position deltas.
    // Rebuild the pelvis path in the root's resting coordinate system.
    static void SamplePath(const std::vector<Frame>& frames,const camera::Transform& rest,
                           std::array<camera::Vector,64>& path) {
        std::vector<camera::Vector> positions;
        positions.reserve(frames.size());
        for (const auto& frame:frames) {
            camera::Transform delta;
            double norm=0;
            for (float value:frame.rotations[0]) norm+=double(value)*value;
            norm=std::sqrt(norm);
            for (size_t i=0;i<4;++i) delta.rotation[i]=frame.rotations[0][i]/norm;
            auto local=rest.translation;
            for (size_t i=0;i<3;++i) local[i]+=frame.translations[1][i];
            auto point=camera::Rotate(delta,camera::Rotate(rest,local));
            for (size_t i=0;i<3;++i) point[i]+=frame.translations[0][i];
            positions.push_back(point);
        }
        for (size_t i=0;i<path.size();++i) {
            const double cursor=double(i)*(frames.size()-1)/path.size();
            const auto left=static_cast<size_t>(cursor);
            for (size_t axis=0;axis<3;++axis)
                path[i][axis]=std::lerp(positions[left][axis],positions[left+1][axis],cursor-left);
        }
    }

    // Keep indexed entries selectable so repaired banks can be retried in place.
    std::unique_ptr<Pair> Open(std::string_view preferred,Selection& selected) {
        std::map<uint32_t,uint64_t> sizes;
        const auto wanted=Locate(preferred).value_or(Selection{});
        std::unique_ptr<Pair> result;
        unavailable=0;
        firstBadBank.clear();
        auto inspect=[&](Selection candidate) {
            const auto& motion=Get(candidate);
            const auto name=std::to_string(motion.bank)+".bin";
            auto [it,inserted]=sizes.try_emplace(motion.bank);
            if (inserted) {
                std::error_code ec;
                const auto bytes=std::filesystem::file_size(directory/name,ec);
                it->second=ec?0:bytes;
            }
            if (motion.offset+2ULL*motion.frames*sizeof(Frame)<=it->second) {
                if (result) return;
                try {
                    result=std::make_unique<Pair>(Read(candidate));
                    selected=candidate;
                    return;
                } catch (LibraryError) {
                    // Continue to the next candidate without replacing the active library.
                }
            }
            ++unavailable;
            if (firstBadBank.empty()) firstBadBank=name;
        };
        inspect(wanted);
        for (size_t g=0;g<groups.size();++g)
            for (size_t i=0;i<groups[g].items.size();++i)
                if (Selection{g,i}!=wanted) inspect({g,i});
        if (!result) throw LibraryError::unavailable;
        return result;
    }

    Pair Read(Selection selection) const {
        return ReadMotion(directory,skeleton,Get(selection));
    }
    static Pair ReadMotion(const std::filesystem::path& folder,const Json& source,const Motion& motion) {
        std::ifstream file(folder/(std::to_string(motion.bank)+".bin"),std::ios::binary);
        if (!file) throw LibraryError::missing;
        file.seekg(motion.offset);
        Pair result;
        result.duration=motion.duration;
        result.layout.forward=motion.distance;
        result.audio=motion.audio;
        std::array<std::array<camera::Vector,64>,2> paths{};
        camera::Transform rest;
        if (motion.audio.analyze) {
            try {
                source.at("bone_rotations").at(1).get_to(rest.rotation);
                source.at("bone_positions").at(2).get_to(rest.translation);
            } catch (const Json::exception&) {
                result.audio.analyze=false;
            }
        }
        std::vector<Frame> frames(motion.frames);
        for (size_t role=0;role<result.clips.size();++role) {
            auto& clip=result.clips[role];
            if (!file.read(reinterpret_cast<char*>(frames.data()),frames.size()*sizeof(Frame)))
                throw LibraryError::incomplete;
            auto doc=source;
            doc["length"]=motion.frames-1;
            auto& track=doc["frames"]=Json::array();
            for (size_t i=0;i<frames.size();++i) {
                const auto& frame=frames[i];
                for (const auto& translation:frame.translations)
                    for (float value:translation)
                        if (!std::isfinite(value)) throw LibraryError::corrupt;
                auto bones=Json::array();
                for (size_t j=0;j<frame.rotations.size();++j) {
                    double norm=0;
                    for (double value:frame.rotations[j]) norm+=value*value;
                    if (!std::isfinite(norm) || norm<1e-12) throw LibraryError::corrupt;
                    Json key={{"i",j+1},{"q",frame.rotations[j]}};
                    if (j<frame.translations.size()) key["p"]=frame.translations[j];
                    bones.push_back(std::move(key));
                }
                track.push_back({{"time",motion.duration*i/(motion.frames-1)},
                                 {"root",{0,0,0}},{"bones",std::move(bones)}});
            }
            if (result.audio.analyze) SamplePath(frames,rest,paths[role]);
            clip=doc.dump();
            if (clip.size()>ipc::kMaximumMotionBytes-sizeof(ipc::Actor))
                throw LibraryError::corrupt;
        }
        if (result.audio.analyze) {
            std::array<double,64> distance{};
            for (size_t i=0;i<distance.size();++i) {
                const auto& a=paths[0][i];
                const auto& b=paths[1][i];
                // The second role faces back toward the first along +Y.
                distance[i]=std::hypot(a[0]+b[0],a[1]+b[1]-motion.distance,a[2]-b[2]);
            }
            result.audio.DetectBeats(distance);
        }
        return result;
    }
};

} // namespace duet_stage
