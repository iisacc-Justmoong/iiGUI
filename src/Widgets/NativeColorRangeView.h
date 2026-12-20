#pragma once

#include <iiGUI/ColorRangeModel.h>
#include <iiGUI/NativeWidgets.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace ii::gui {

// Notifications are user-originated and delivered on the widget owner
// thread after its geometry and accessibility state have been updated.
struct ColorRangeCallbacks final {
    std::function<void(double)> center_changed,outer_start_changed,inner_start_changed,inner_end_changed,outer_end_changed;
};

// A retained, self-rendered color range control. iiGUI owns input, focus,
// hit-testing, layout and accessibility. The caller owns the source image,
// supplies design-system colors and serializes updates on the owner thread.
class NativeColorRange final {
    struct State final {
        ColorRangeModel model;
        Widget root,track;
        std::array<Widget,4> markers;
        ColorRangeCallbacks callbacks;
        const std::thread::id owner=std::this_thread::get_id();
        double width=0,height=0,drag_x=0,drag_value=0,drag_length=0;
        std::uint64_t drag_device=0,revision=0;
        unsigned drag_candidates=0;
        ColorRangePart drag_part=ColorRangePart::center,drag_focus=ColorRangePart::center;
        bool live=false,retired=false,dragging=false;
    };
    std::shared_ptr<State> state_;
    explicit NativeColorRange(std::shared_ptr<State> state):state_(std::move(state)) {}

    [[nodiscard]] static Color linear(WidgetColor source,double opacity=1) noexcept {
        const auto channel=[](double v) {return v<=.04045 ? v/12.92 : std::pow((v+.055)/1.055,2.4);};
        return {float(channel(source.red)),float(channel(source.green)),float(channel(source.blue)),float(source.alpha*opacity)};
    }
    [[nodiscard]] static std::string label(const ColorRangeConfiguration& config,ColorRangePart part) {
        const char* suffix=part==ColorRangePart::center ? " center" :
            part==ColorRangePart::outer_start ? " outer start" : part==ColorRangePart::inner_start ? " inner start" :
            part==ColorRangePart::inner_end ? " inner end" : " outer end";
        return config.accessibility_name+suffix;
    }
    [[nodiscard]] static AccessibilitySemantics semantics(const ColorRangeModel& model,ColorRangePart part) {
        const auto& config=model.configuration();AccessibilitySemantics value;
        value.role=AccessibilityRole::slider;value.name=label(config,part);
        value.range=part==ColorRangePart::center ? AccessibilityRange{0,360,model.value(part)} :
                                                  AccessibilityRange{-180,180,model.value(part)};
        return value;
    }
    [[nodiscard]] static std::function<void(double)> callback(const ColorRangeCallbacks& c,ColorRangePart part) {
        switch(part) {
        case ColorRangePart::center:return c.center_changed;
        case ColorRangePart::outer_start:return c.outer_start_changed;
        case ColorRangePart::inner_start:return c.inner_start_changed;
        case ColorRangePart::inner_end:return c.inner_end_changed;
        case ColorRangePart::outer_end:return c.outer_end_changed;
        }
        return {};
    }

    // Update existing children without recreating the widget generation or
    // emitting a user callback. Child hit targets stay inside the parent.
    [[nodiscard]] static ii::core::Result<void> refresh(const std::shared_ptr<State>& state,double width,double height) {
        const auto& config=state->model.configuration();
        const auto points=state->model.positions(width);
        if (!points || !std::isfinite(height) || height<18 || height>8192)
            return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid color range extent");
        constexpr double hit=16;
        if (auto result=state->track.set_frame({0,0,float(width),float(height)});!result) return result;
        if (auto result=state->track.set_accessibility_semantics(semantics(state->model,ColorRangePart::center));!result) return result;
        for (std::size_t i=0;i<state->markers.size();++i) {
            const auto x=std::clamp((*points)[i]-hit/2,0.0,width-hit);
            if (auto result=state->markers[i].set_frame({float(x),0,float(hit),float(height)});!result) return result;
            if (auto result=state->markers[i].set_accessibility_semantics(
                    semantics(state->model,static_cast<ColorRangePart>(i+1)));!result) return result;
            if (auto result=state->markers[i].request_repaint();!result) return result;
        }
        if (auto result=state->root.set_enabled(config.enabled);!result) return result;
        state->width=width;state->height=height;
        return state->track.request_repaint();
    }

    // Commit one bounded input and notify only when its value changed. The
    // copied callback may retire the control; no widget access follows it.
    [[nodiscard]] static ii::core::Result<void> update(const std::shared_ptr<State>& state,ColorRangePart part,double value) {
        if (!state->live || !state->model.configuration().enabled)
            return ii::core::fail(ii::core::ErrorCode::closed,"Color range is not active");
        auto next=state->model;
        if (!next.set(part,value)) return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid color range value");
        if (next.value(part)==state->model.value(part)) return {};
        if (state->revision==(std::numeric_limits<std::uint64_t>::max)())
            return ii::core::fail(ii::core::ErrorCode::out_of_range,"Color range revision exhausted");
        const auto previous=state->model;state->model=std::move(next);++state->revision;
        if (auto refreshed=refresh(state,state->width,state->height);!refreshed) {
            state->model=previous;(void)refresh(state,state->width,state->height);return refreshed;
        }
        auto notify=callback(state->callbacks,part);const auto changed=state->model.value(part);
        try {if (notify && state->live) notify(changed);return {};}
        catch (...) {return ii::core::fail(ii::core::ErrorCode::failed,"Color range callback failed",std::current_exception());}
    }

    [[nodiscard]] static ii::core::Result<std::shared_ptr<const WidgetDrawing>> paint_track(
        const std::shared_ptr<State>& state,const WidgetPaintState& paint) {
        try {
            const auto& c=state->model.configuration();auto drawing=std::make_shared<WidgetDrawing>();
            const auto width=std::max(0.0,paint.size.width-2*c.inset);
            const Rect bounds{float(c.inset),float((paint.size.height-c.track_height)/2),float(width),float(c.track_height)};
            const auto opacity=paint.enabled ? 1.0 : .32;
            if (c.spectrum) drawing->images.push_back({.bounds=bounds,.image=c.spectrum,.opacity=float(opacity)});
            else {const auto color=linear(c.track,opacity);drawing->panels.push_back({bounds,color,color,0});}
            return std::shared_ptr<const WidgetDrawing>(std::move(drawing));
        } catch (...) {return ii::core::fail(ii::core::ErrorCode::failed,"Cannot draw color range",std::current_exception());}
    }

    [[nodiscard]] static ii::core::Result<std::shared_ptr<const WidgetDrawing>> paint_marker(
        const std::shared_ptr<State>& state,std::size_t index,const WidgetPaintState& paint) {
        try {
            const auto& c=state->model.configuration();auto drawing=std::make_shared<WidgetDrawing>();
            const bool inner=index==1 || index==2;const auto height=inner ? c.inner_height : c.track_height;
            const auto y=(paint.size.height-height)/2,x=(paint.size.width-c.marker_width)/2;
            const auto opacity=paint.enabled ? 1.0 : .32;
            if (paint.enabled && (paint.hovered || paint.pressed || (paint.focused && paint.focus_visible))) {
                const auto focus=linear(c.focus);const Rect ring{float(x-4),float(y-2),float(c.marker_width+8),float(height+4)};
                drawing->panels.push_back({ring,focus,focus,4,paint.pressed ? 2.F : 1.5F});
            }
            const auto marker=linear(c.marker,opacity);
            drawing->panels.push_back({{float(x),float(y),float(c.marker_width),float(height)},marker,marker,0});
            return std::shared_ptr<const WidgetDrawing>(std::move(drawing));
        } catch (...) {return ii::core::fail(ii::core::ErrorCode::failed,"Cannot draw color range handle",std::current_exception());}
    }

    [[nodiscard]] static ii::core::Result<bool> input(const std::shared_ptr<State>& state,ColorRangePart preferred,const WidgetInput& event) {
        using K=WidgetInputKind;using Key=WidgetKey;
        if (state->owner!=std::this_thread::get_id())
            return ii::core::fail(ii::core::ErrorCode::wrong_executor,"Color range requires its owner thread");
        if (event.kind==K::focus_lost || event.kind==K::pointer_cancel) {state->dragging=false;return false;}
        if (!state->live || !state->model.configuration().enabled) return false;
        if (event.kind==K::pointer_down) {
            if ((event.buttons && !(event.buttons&1)) || !event.local_position) return false;
            auto part=preferred==ColorRangePart::center ? state->model.hit(event.local_position->x,state->width) : preferred;
            // Marker hit targets may overlap even when their visible lines do
            // not. Resolve to the nearest line in the root's coordinates.
            if (preferred!=ColorRangePart::center) {
                const auto root=state->root.snapshot();
                if (root) {
                    const auto nearest=state->model.hit(event.x-root->bounds.x,state->width);
                    if (nearest!=ColorRangePart::center) part=nearest;
                }
            }
            auto target=part==ColorRangePart::center ? state->track : state->markers[static_cast<std::size_t>(part)-1];
            if (auto focused=target.focus();!focused) return std::unexpected(focused.error());
            if (!state->live) return false;
            state->dragging=true;state->drag_part=part;state->drag_focus=part;
            state->drag_x=event.x;state->drag_value=state->model.value(part);
            state->drag_candidates=0;
            if (part!=ColorRangePart::center) {
                const auto points=state->model.positions(state->width);
                const auto selected=static_cast<std::size_t>(part)-1;
                if (points) for (std::size_t i=0;i<points->size();++i)
                    if (std::abs((*points)[i]-(*points)[selected])<1e-6) state->drag_candidates|=1U<<i;
                if ((state->drag_candidates & (state->drag_candidates-1U))==0) state->drag_candidates=0;
            }
            state->drag_length=state->width-2*state->model.configuration().inset;state->drag_device=event.device_id;return true;
        }
        if (state->dragging && (event.kind==K::pointer_move || event.kind==K::pointer_up)) {
            if (state->drag_device && event.device_id && state->drag_device!=event.device_id) return false;
            // Coincident ordered boundaries separate towards the first or
            // last boundary in the direction of the first pointer movement.
            if (state->drag_candidates && event.x!=state->drag_x) {
                int chosen=event.x<state->drag_x ? 0 : 3;
                while (!(state->drag_candidates & (1U<<chosen))) chosen+=event.x<state->drag_x ? 1 : -1;
                state->drag_part=static_cast<ColorRangePart>(chosen+1);
                state->drag_value=state->model.value(state->drag_part);state->drag_candidates=0;
            }
            const auto part=state->drag_part;
            const auto value=state->drag_value+(event.x-state->drag_x)*360/state->drag_length;
            if (event.kind==K::pointer_up) state->dragging=false;
            if (auto changed=update(state,part,value);!changed) return std::unexpected(changed.error());
            if (event.kind==K::pointer_up && state->live && part!=state->drag_focus) {
                auto previous=state->drag_focus==ColorRangePart::center ? state->track :
                    state->markers[static_cast<std::size_t>(state->drag_focus)-1];
                const auto focused=previous.snapshot();
                // Preserve a focus change made by the application callback.
                if (focused && focused->focused) {
                    auto target=part==ColorRangePart::center ? state->track :
                        state->markers[static_cast<std::size_t>(part)-1];
                    if (auto result=target.focus();!result) return std::unexpected(result.error());
                }
            }
            return true;
        }
        double delta=0;
        if (event.kind==K::increment) delta=1;
        else if (event.kind==K::decrement) delta=-1;
        else if (event.kind==K::key_down) {
            if (event.key==Key::left || event.key==Key::down) delta=-1;
            else if (event.key==Key::right || event.key==Key::up) delta=1;
            else if (event.key==Key::home || event.key==Key::end) {
                const auto value=event.key==Key::home ? (preferred==ColorRangePart::center ? 0.0 : -180.0) :
                                                          (preferred==ColorRangePart::center ? 359.0 : 180.0);
                if (auto changed=update(state,preferred,value);!changed) return std::unexpected(changed.error());return true;
            }
        }
        if (!delta) return false;
        if (auto changed=update(state,preferred,state->model.value(preferred)+delta);!changed)
            return std::unexpected(changed.error());
        return true;
    }

  public:
    // Build one child generation without retaining the builder or any app
    // object. Candidate failures propagate and retirement revokes callbacks.
    [[nodiscard]] static ii::core::Result<NativeColorRange> create(WidgetBuilder& builder,Widget parent,
        std::string_view id,const ColorRangeConfiguration& config,ColorRangeCallbacks callbacks={}) {
        if (!ColorRangeModel::validate(config)) return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid color range configuration");
        try {
            auto state=std::make_shared<State>();(void)state->model.set_configuration(config);state->callbacks=std::move(callbacks);
            auto root=builder.absolute_stack(parent,id,{config.width,config.height});if (!root) return std::unexpected(root.error());state->root=*root;
            auto track=builder.action_surface(*root,std::string(id)+".center",{.accessibility_name=label(config,ColorRangePart::center),
                .focus_ring=false,.width=config.width,.height=config.height});
            if (!track) return std::unexpected(track.error());state->track=*track;
            if (auto retained=builder.retain(state);!retained) return std::unexpected(retained.error());
            const std::weak_ptr<State> weak=state;
            if (auto installed=state->track.set_paint_handler([weak](const WidgetPaintState& value) -> ii::core::Result<std::shared_ptr<const WidgetDrawing>> {
                auto state=weak.lock();if (!state) return ii::core::fail(ii::core::ErrorCode::closed,"Color range retired");
                return paint_track(state,value);
            });!installed) return std::unexpected(installed.error());
            if (auto installed=state->track.set_input_handler([weak](const WidgetInput& event) -> ii::core::Result<bool> {
                auto state=weak.lock();return state ? input(state,ColorRangePart::center,event) : ii::core::Result<bool>{false};
            });!installed) return std::unexpected(installed.error());
            if (auto installed=state->track.set_accessibility_value_handler([weak](double value) -> ii::core::Result<void> {
                auto state=weak.lock();if (!state) return ii::core::fail(ii::core::ErrorCode::closed,"Color range retired");
                return update(state,ColorRangePart::center,value);
            });!installed) return std::unexpected(installed.error());
            for (std::size_t i=0;i<state->markers.size();++i) {
                const auto part=static_cast<ColorRangePart>(i+1);
                auto marker=builder.action_surface(*root,std::string(id)+".handle-"+std::to_string(i),
                    {.accessibility_name=label(config,part),.focus_ring=false,.width=16,.height=config.height});
                if (!marker) return std::unexpected(marker.error());state->markers[i]=*marker;
                if (auto installed=marker->set_paint_handler([weak,i](const WidgetPaintState& value) -> ii::core::Result<std::shared_ptr<const WidgetDrawing>> {
                    auto state=weak.lock();if (!state) return ii::core::fail(ii::core::ErrorCode::closed,"Color range retired");
                    return paint_marker(state,i,value);
                });!installed) return std::unexpected(installed.error());
                if (auto installed=marker->set_input_handler([weak,part](const WidgetInput& event) -> ii::core::Result<bool> {
                    auto state=weak.lock();return state ? input(state,part,event) : ii::core::Result<bool>{false};
                });!installed) return std::unexpected(installed.error());
                if (auto installed=marker->set_accessibility_value_handler([weak,part](double value) -> ii::core::Result<void> {
                    auto state=weak.lock();if (!state) return ii::core::fail(ii::core::ErrorCode::closed,"Color range retired");
                    return update(state,part,value);
                });!installed) return std::unexpected(installed.error());
                if (auto observed=marker->set_interaction_handler([weak,i](const WidgetInteraction&) {
                    if (auto state=weak.lock();state && state->live) (void)state->markers[i].request_repaint();
                });!observed) return std::unexpected(observed.error());
            }
            state->width=config.width;state->height=config.height;
            if (auto refreshed=refresh(state,config.width,config.height);!refreshed) return std::unexpected(refreshed.error());
            if (auto installed=root->set_layout_handler([weak](Rect bounds) {
                if (auto state=weak.lock();state && state->live && bounds.width>2*state->model.configuration().inset && bounds.height>=18) {
                    if (state->width!=bounds.width || state->height!=bounds.height) state->dragging=false;
                    (void)refresh(state,bounds.width,bounds.height);
                }
            });!installed) return std::unexpected(installed.error());
            if (auto published=builder.on_publish([weak] {if (auto state=weak.lock();state && !state->retired) state->live=true;});!published)
                return std::unexpected(published.error());
            if (auto retired=builder.on_retire([weak] {if (auto state=weak.lock()) {
                state->retired=true;state->live=false;state->dragging=false;state->callbacks={};
            }});!retired) return std::unexpected(retired.error());
            return NativeColorRange(std::move(state));
        } catch (...) {return ii::core::fail(ii::core::ErrorCode::failed,"Cannot create color range",std::current_exception());}
    }

    [[nodiscard]] Widget root() const {return state_->root;}
    [[nodiscard]] ii::core::Result<ColorRangeConfiguration> options() const {
        if (state_->owner!=std::this_thread::get_id()) return ii::core::fail(ii::core::ErrorCode::wrong_executor,"Color range requires its owner thread");
        if (state_->retired) return ii::core::fail(ii::core::ErrorCode::closed,"Color range retired");
        return state_->model.configuration();
    }
    // Programmatic updates preserve the generation and never call user input
    // callbacks. Invalid input or a retired generation retains prior state.
    [[nodiscard]] ii::core::Result<void> set_options(ColorRangeConfiguration config) const {
        if (state_->owner!=std::this_thread::get_id()) return ii::core::fail(ii::core::ErrorCode::wrong_executor,"Color range requires its owner thread");
        if (state_->retired) return ii::core::fail(ii::core::ErrorCode::closed,"Color range retired");
        if (!ColorRangeModel::validate(config)) return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid color range configuration");
        const auto previous=state_->model;const auto old_width=state_->width,old_height=state_->height;
        if (!config.enabled) state_->dragging=false;
        (void)state_->model.set_configuration(config);
        if (auto extent=state_->root.set_extent({config.width,config.height});!extent) {state_->model=previous;return extent;}
        if (auto refreshed=refresh(state_,old_width,old_height);!refreshed) {
            state_->model=previous;(void)state_->root.set_extent({previous.configuration().width,previous.configuration().height});
            (void)refresh(state_,old_width,old_height);return refreshed;
        }
        return {};
    }
};
} // namespace ii::gui
