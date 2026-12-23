#pragma once

#include <anomaly/sdk/cpp.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <utility>

namespace duet_stage {

// Game owns the session. Render consumes immutable rows and returns value edits,
// never references to a model, a motion or a control in the live session.
enum class Widget { text, button, choice, slider, number, check, search, same, line, child, end };

struct Row {
    Widget kind{};
    std::string label;
    float width{}, height{};
    bool enabled{true}, selected{};
    double value{}, low{}, high{};
    std::string input;
};

struct PanelEdit {
    Widget kind{};
    std::string label;
    double value{};
    std::string input;
};

struct PanelInput {
    float width{760}, height{710};
    bool requested{}, windowOpen{}, close{}, typing{}, captured{};
    std::uint64_t revision{};
    std::vector<PanelEdit> edits;
};

struct PanelFrame {
    std::uint64_t revision{};
    std::vector<Row> rows;

    // Only one level of lists is used by the motion browser.
    void Draw(const AnomalyUiServiceV1& ui, PanelInput& input) const {
        using anomaly::sdk::StringView;
        input.revision=revision;
        struct ChildScope {
            const AnomalyUiServiceV1& ui;
            bool active{};
            void Close() {
                if (active) {
                    active=false;
                    ui.end_child(ui.user);
                }
            }
            ~ChildScope() { Close(); }
        } child{ui};
        bool visible=true;
        for (const auto& row:rows) {
            if (row.kind==Widget::end) {
                child.Close();
                visible=true;
                continue;
            }
            if (!visible) continue;
            const auto label=StringView(row.label);
            const auto edit=[&](double value=0, std::string text={}) {
                if (row.enabled) input.edits.push_back({row.kind,row.label,value,std::move(text)});
            };
            switch (row.kind) {
            case Widget::child:
                if (ui.begin_child && ui.end_child) {
                    visible=ui.begin_child(ui.user,label,row.width,row.height,0)!=0;
                    child.active=true;
                }
                break;
            case Widget::same: ui.same_line(ui.user,0,8); break;
            case Widget::line: if (ui.separator) ui.separator(ui.user); break;
            case Widget::text:
                if (ui.text_wrapped) ui.text_wrapped(ui.user,label);
                else ui.text(ui.user,label);
                break;
            case Widget::choice:
            case Widget::button: {
                int pressed{};
                if (row.kind==Widget::choice &&
                    ui.struct_size>=offsetof(AnomalyUiServiceV1,button_selected)+sizeof(ui.button_selected) &&
                    ui.button_selected)
                    pressed=ui.button_selected(ui.user,label,row.width,row.height,row.selected,row.enabled);
                else if (ui.button_enabled)
                    pressed=ui.button_enabled(ui.user,label,row.width,row.height,row.enabled);
                else pressed=ui.button(ui.user,label,row.width,row.height);
                if (pressed) edit();
                break;
            }
            case Widget::slider:
            case Widget::search: {
                if ((row.kind==Widget::slider && !ui.slider_float) ||
                    (row.kind==Widget::search && !ui.input_text)) break;
                if (row.width && ui.struct_size>=offsetof(AnomalyUiServiceV1,set_next_item_width)+sizeof(ui.set_next_item_width)
                    && ui.set_next_item_width) ui.set_next_item_width(ui.user,row.width);
                if (row.kind==Widget::search) {
                    std::array<char,96> buffer{};
                    std::copy_n(row.input.data(),(std::min)(row.input.size(),buffer.size()-1),buffer.data());
                    if (ui.input_text(ui.user,label,buffer.data(),buffer.size(),0)) edit(0,buffer.data());
                    break;
                }
                float value=static_cast<float>(row.value);
                const auto lo=static_cast<float>(row.low), hi=static_cast<float>(row.high);
                const bool changed=ui.struct_size>=offsetof(AnomalyUiServiceV1,slider_float_enabled)+sizeof(ui.slider_float_enabled)
                    && ui.slider_float_enabled
                    ? ui.slider_float_enabled(ui.user,label,&value,lo,hi,row.enabled)
                    : ui.slider_float(ui.user,label,&value,lo,hi);
                if (changed && std::isfinite(value)) edit(value);
                break;
            }
            case Widget::number: {
                double value=row.value;
                if (ui.input_double(ui.user,label,&value,row.low,row.high) && std::isfinite(value)) edit(value);
                break;
            }
            case Widget::check: {
                int value=row.selected;
                if (ui.checkbox && ui.checkbox(ui.user,label,&value)) edit(value);
                break;
            }
            case Widget::end: break;
            }
        }
    }
};

struct PanelBuilder {
    PanelInput& input;
    PanelFrame& frame;

    bool Add(Row row) {
        frame.rows.push_back(std::move(row));
        auto& current=frame.rows.back();
        if (input.edits.empty() || !current.enabled) return false;
        const auto found=std::find_if(input.edits.begin(),input.edits.end(),[&](const PanelEdit& edit) {
            return edit.kind==current.kind && edit.label==current.label;
        });
        if (found==input.edits.end()) return false;
        current.value=found->value;
        current.input=std::move(found->input);
        if (current.kind==Widget::check) current.selected=current.value!=0;
        input.edits.erase(found);
        return true;
    }
    bool Search(const std::string& label, std::array<char,96>& buffer, float width=0) {
        Row row{Widget::search,label,width};
        row.input=buffer.data();
        if (!Add(std::move(row))) return false;
        const auto& value=frame.rows.back().input;
        buffer.fill(0);
        std::copy_n(value.data(),(std::min)(value.size(),buffer.size()-1),buffer.data());
        return true;
    }
    bool Number(const std::string& label,double& value,double step,double fast) {
        if (!Add({Widget::number,label,0,0,true,false,value,step,fast})) return false;
        value=frame.rows.back().value;
        return true;
    }
};

struct PanelExchange {
    std::mutex mutex;
    PanelInput pending;
    std::shared_ptr<const PanelFrame> frame;

    PanelInput Take() {
        std::lock_guard lock(mutex);
        return std::exchange(pending,{});
    }
    void Submit(PanelInput input) {
        std::lock_guard lock(mutex);
        if (pending.close && !input.close) return;
        // Several renders can precede one game update. Keep unrelated edits
        // and use the most recent drag value for each control.
        if (input.requested && input.revision==pending.revision) {
            for (auto& previous:pending.edits) {
                const auto replaced=std::any_of(input.edits.begin(),input.edits.end(),[&](const PanelEdit& edit) {
                    return edit.kind==previous.kind && edit.label==previous.label;
                });
                if (!replaced) input.edits.push_back(std::move(previous));
            }
        }
        pending=std::move(input);
    }
};
} // namespace duet_stage
