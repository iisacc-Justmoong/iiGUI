#include <iiGUI/NativeColorRangeView.h>
#include <iiGUI/WidgetState.h>
#include <cmath>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {
void check(bool value,const char* message) {if (!value) throw std::runtime_error(message);}
template<class T> T take(ii::core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);return std::move(*result);
}
void good(ii::core::Result<void> result) {if (!result) throw std::runtime_error(result.error().message);}
}

int main() {
    using namespace ii::gui;
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task) {task();});
    auto host=take(tree->content_host({},"host",{400,100}));std::optional<NativeColorRange> range;
    std::vector<double> centers,inner_starts;ColorRangeConfiguration config;
    config.width=320;config.marker={1,1,1,1};config.focus={0,.5,1,1};
    auto image=rgba_image(2,1,{255,0,0,255,0,0,255,255});check(bool(image),"Cannot create spectrum");config.spectrum=*image;
    auto owned=std::make_shared<int>(1);std::weak_ptr<int> weak=owned;
    good(host.set_content([&](WidgetBuilder& builder) -> ii::core::Result<void> {
        auto built=NativeColorRange::create(builder,{},"range",config,
            {.center_changed=[&,held=owned](double value) {centers.push_back(value);},
             .inner_start_changed=[&](double value) {inner_starts.push_back(value);}});
        if (!built) return std::unexpected(built.error());range=*built;return {};
    }));
    owned.reset();check(!weak.expired(),"Live control lost its callback");
    auto center=take(host.content_item("range.center"));auto marker=take(host.content_item("range.handle-1"));
    const auto marker_before=take(marker.snapshot());
    check(marker_before.accessibility_semantics && marker_before.accessibility_semantics->role==AccessibilityRole::slider,
          "Range handle lacks slider accessibility");
    auto drawing=take(tree->drawing_snapshot({400,100}));bool image_seen=!drawing.images.empty();
    for (const auto& overlay:drawing.overlays) image_seen|=!overlay.images.empty();
    check(image_seen,"Spectrum was not drawn");
    auto place=take(marker.snapshot()).bounds;const auto start=take(range->options()).inner_start;
    good(tree->input({.kind=WidgetInputKind::pointer_down,.x=place.x+place.width/2,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_move,.x=place.x+place.width/2-12,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_up,.x=place.x+place.width/2-12,.y=place.y+11}));
    check(take(range->options()).inner_start<start && !inner_starts.empty(),"Dragging a handle did not update the range");
    good(tree->set_accessibility_value(take(marker.snapshot()).id,-20));
    check(take(range->options()).inner_start==-20 && inner_starts.back()==-20,"Accessible value did not move the handle");
    good(marker.focus());good(tree->input({.kind=WidgetInputKind::key_down,.key=WidgetKey::right}));
    check(take(range->options()).inner_start==-19 && inner_starts.back()==-19,"Keyboard did not move the focused handle");
    good(tree->input({.kind=WidgetInputKind::key_down,.key=WidgetKey::home}));
    check(take(range->options()).inner_start==take(range->options()).outer_start,
          "Keyboard Home crossed the neighboring boundary");
    const auto before_programmatic=inner_starts.size();auto update=take(range->options());update.inner_start=-25;
    good(range->set_options(update));check(inner_starts.size()==before_programmatic,"Programmatic update called the user callback");
    update.outer_start=-60;update.inner_start=-60;good(range->set_options(update));
    place=take(marker.snapshot()).bounds;
    good(tree->input({.kind=WidgetInputKind::pointer_down,.x=place.x+place.width/2,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_move,.x=place.x+place.width/2-12,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_up,.x=place.x+place.width/2-12,.y=place.y+11}));
    check(take(range->options()).outer_start < -60 && take(range->options()).inner_start == -60,
          "Dragging left did not separate coincident start boundaries");
    update=take(range->options());update.outer_start=-60;update.inner_start=-60;good(range->set_options(update));
    place=take(marker.snapshot()).bounds;
    good(tree->input({.kind=WidgetInputKind::pointer_down,.x=place.x+place.width/2,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_move,.x=place.x+place.width/2+12,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_up,.x=place.x+place.width/2+12,.y=place.y+11}));
    check(take(range->options()).outer_start == -60 && take(range->options()).inner_start > -60,
          "Dragging right did not separate coincident start boundaries");
    const auto moved_inner=take(range->options()).inner_start;
    good(tree->input({.kind=WidgetInputKind::key_down,.key=WidgetKey::right}));
    check(std::abs(take(range->options()).inner_start-moved_inner-1)<1e-9 && take(range->options()).outer_start == -60,
          "Keyboard focus did not follow the separated boundary");
    update=take(range->options());update.outer_start=-60;update.inner_start=-55;good(range->set_options(update));
    auto outer_start=take(host.content_item("range.handle-0"));place=take(outer_start.snapshot()).bounds;
    good(tree->input({.kind=WidgetInputKind::pointer_down,.x=place.x+place.width/2,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_move,.x=place.x+place.width/2-12,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_up,.x=place.x+place.width/2-12,.y=place.y+11}));
    check(take(range->options()).outer_start < -60 && take(range->options()).inner_start == -55,
          "Overlapping hit targets did not select the nearest boundary");
    const auto moved_outer=take(range->options()).outer_start;
    good(tree->input({.kind=WidgetInputKind::key_down,.key=WidgetKey::right}));
    check(std::abs(take(range->options()).outer_start-moved_outer-1)<1e-9 && take(range->options()).inner_start == -55,
          "Keyboard focus did not follow the selected boundary");
    update=take(range->options());update.inner_start=-25;update.inner_end=60;update.outer_end=60;
    good(range->set_options(update));auto end_marker=take(host.content_item("range.handle-3"));
    place=take(end_marker.snapshot()).bounds;
    good(tree->input({.kind=WidgetInputKind::pointer_down,.x=place.x+place.width/2,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_move,.x=place.x+place.width/2+12,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_up,.x=place.x+place.width/2+12,.y=place.y+11}));
    check(take(range->options()).outer_end > 60 && take(range->options()).inner_end == 60,
          "Dragging right did not separate coincident end boundaries");
    place=take(center.snapshot()).bounds;
    good(tree->input({.kind=WidgetInputKind::pointer_down,.x=place.x+160,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_move,.x=place.x+170,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_up,.x=place.x+170,.y=place.y+11}));
    check(!centers.empty() && take(range->options()).center>0,"Dragging the track did not move the complete interval");
    place=take(marker.snapshot()).bounds;
    good(tree->input({.kind=WidgetInputKind::pointer_down,.x=place.x+place.width/2,.y=place.y+11,.buttons=1}));
    good(tree->input({.kind=WidgetInputKind::pointer_cancel}));const auto canceled=take(range->options());
    good(tree->input({.kind=WidgetInputKind::pointer_move,.x=place.x+place.width/2+30,.y=place.y+11,.buttons=1}));
    check(take(range->options())==canceled,"Canceled pointer continued adjusting the range");
    update=take(range->options());update.enabled=false;good(range->set_options(update));
    check(!tree->set_accessibility_value(take(marker.snapshot()).id,-10),"Disabled range accepted accessibility input");
    auto invalid=update;invalid.outer_start=100;check(!range->set_options(invalid),"Invalid range replaced widget state");
    good(host.clear_content());check(weak.expired(),"Retired control retained callbacks");
    check(!range->set_options(config),"Retired range accepted updates");tree->close();
}
