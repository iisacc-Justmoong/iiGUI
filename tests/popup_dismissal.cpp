#include <iiGUI/WidgetState.h>
#include <chrono>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class T>T take(ii::core::Result<T> result){if(!result)throw std::runtime_error(result.error().message);return std::move(*result);}
void good(ii::core::Result<void> result){if(!result)throw std::runtime_error(result.error().message);}

void nested_popup_routes_beyond_its_host() {
    using namespace ii::gui;
    auto tree = std::make_shared<detail::WidgetState>([](ii::runtime::Task task) { task(); });
    int optionPresses = 0, backgroundPresses = 0;
    Widget anchor, popup, option;
    good(tree->construct([&](WidgetBuilder &window) -> ii::core::Result<void> {
        auto root = take(window.absolute_stack({}, "root", {400,300}));
        auto host = take(window.content_host(root, "composer", {120,60}));
        good(host.set_frame({40,30,120,60}));
        good(host.set_content([&](WidgetBuilder &builder) -> ii::core::Result<void> {
            auto parent = take(builder.absolute_stack({}, "controls", {120,60}));
            auto slot = take(builder.content_host(parent, "choice", {100,24}));
            good(slot.set_frame({0,0,100,24}));
            return slot.set_content([&](WidgetBuilder &inner) -> ii::core::Result<void> {
                auto content = take(inner.absolute_stack({}, "control", {100,24}));
                anchor = take(inner.button(content, "anchor", {.text="Options"}, [] {}));
                good(anchor.set_frame({0,0,100,24}));
                popup = take(inner.popover(content, "popup", {
                    .width=115,.height=120,.padding=0,.margins=0,.focus_on_open=false,.preserve_input=true}));
                auto body = take(inner.absolute_stack(popup, "body", {115,120}));
                option = take(inner.button(body, "option", {.text="Pick"}, [&] { ++optionPresses; }));
                return option.set_frame({6,85,100,22});
            });
        }));
        auto background = take(window.button(root, "background", {.text="Content"}, [&] { ++backgroundPresses; }));
        return background.set_frame({0,91,400,209});
    }));
    (void)take(tree->drawing_snapshot({400,300}));
    good(popup.open_for(anchor, 0, 24));
    auto click = [&](double x, double y) {
        good(tree->input({.kind=WidgetInputKind::pointer_down,.x=x,.y=y,.buttons=1}));
        good(tree->input({.kind=WidgetInputKind::pointer_up,.x=x,.y=y}));
    };
    const auto point = take(option.snapshot()).visual_bounds;
    require(point.y > 91, "Fixture popup option did not overlap the underlying control");
    click(point.x + point.width/2, point.y + point.height/2);
    require(optionPresses == 1 && backgroundPresses == 0, "Pointer missed a visible deeply embedded popup");
    click(260, 200);
    require(backgroundPresses == 1 && !take(popup.snapshot()).opened,
            "Outside press did not dismiss the nested popup before reaching another control");
    tree->close();
}
// An anchored popup may belong to a different retained content scope than its owner.
void cross_scope_anchor_lifecycle() {
    using namespace ii::gui;
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    Widget slot,anchor,popup,item;
    good(tree->construct([&](WidgetBuilder &builder)->ii::core::Result<void>{
        auto root=take(builder.absolute_stack({},"root",{400,300}));
        slot=take(builder.content_host(root,"slot",{120,40}));good(slot.set_frame({40,20,120,40}));
        good(slot.set_content([&](WidgetBuilder &nested)->ii::core::Result<void>{
            auto content=take(nested.absolute_stack({},"content",{120,40}));
            anchor=take(nested.button(content,"anchor",{.text="Menu"}));
            return anchor.set_frame({0,0,100,30});
        }));
        popup=take(builder.menu(root,"popup",{.item_width=120}));
        item=take(builder.menu_item(popup,"item",{.label="Item",.has_child_items=false}));return {};
    }));
    good(tree->activate_paint_view());
    (void)take(tree->drawing_snapshot({400,300}));
    good(popup.open_for(anchor,0,30));
    require(take(anchor.interaction()).pressed,"Cross-scope menu did not keep its owner pressed");
    auto self_anchor=popup.open_for(item);
    require(!self_anchor&&self_anchor.error().code==ii::core::ErrorCode::invalid_argument,
            "A popup anchored to its own content did not retain the invalid-argument contract");
    good(popup.close_popup());
    require(!take(anchor.interaction()).pressed,"Closing cross-scope menu left its owner pressed");
    good(popup.open_for(anchor,0,30));good(slot.clear_content());
    require(!take(popup.snapshot()).opened,"Retiring a cross-scope owner left its menu open");
    tree->close();
}

// Closing a keyboard-opened popover must restore the owner's keyboard focus.
void keyboard_popover_focus() {
    using namespace ii::gui;
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    Widget anchor,popup,inner;
    good(tree->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        auto root=take(builder.absolute_stack({},"root",{300,200}));
        anchor=take(builder.button(root,"anchor",{.text="Options"},[&]{good(popup.open_for(anchor,0,30));}));
        good(anchor.set_frame({20,20,100,30}));
        popup=take(builder.popover(root,"popup",{.width=120,.height=80,.padding=0,.focus_on_open=true}));
        return popup.set_popup_content([&](WidgetBuilder& content)->ii::core::Result<void>{
            auto body=take(content.absolute_stack({},"body",{120,80}));
            inner=take(content.button(body,"inner",{.text="Action"}));
            return inner.set_frame({0,0,100,30});
        });
    }));
    good(tree->activate_paint_view());
    (void)take(tree->drawing_snapshot({300,200}));
    good(anchor.focus());
    good(tree->input({.kind=WidgetInputKind::key_down,.key=WidgetKey::space}));
    good(tree->input({.kind=WidgetInputKind::key_up,.key=WidgetKey::space}));
    require(take(popup.snapshot()).opened&&take(inner.interaction()).focus_visible,
            "Keyboard-opened popover did not show its focused child");
    good(tree->input({.kind=WidgetInputKind::key_down,.key=WidgetKey::escape}));
    require(!take(popup.snapshot()).opened&&take(anchor.interaction()).focus_visible,
            "Keyboard popover dismissal did not restore the owner's keyboard focus");
    tree->close();
}

// One window owns one menu chain; replaced activations retire before the next factory runs.
void exclusive_menu_activations() {
    using namespace ii::gui;
    struct Resource final {
        int& retired;
        explicit Resource(int& value):retired(value){}
        ~Resource(){++retired;}
    };
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    auto other=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    Widget main_menu,next_menu,ordinary,other_menu,anchor_a,anchor_b,submenu_a,submenu_b,retired_item;
    std::weak_ptr<Resource> root_resource,a_resource,b_resource,next_resource;
    int retired_root=0,retired_a=0,retired_b=0,retired_next=0;
    good(tree->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        auto root=take(builder.absolute_stack({},"root",{600,400}));
        ordinary=take(builder.popover(root,"ordinary",{.width=80,.height=50}));
        main_menu=take(builder.popover(root,"main-menu",{.width=220,.height=120,.padding=0,.menu_exclusive=true}));
        good(main_menu.set_popup_content([&](WidgetBuilder& content)->ii::core::Result<void>{
            auto resource=std::make_shared<Resource>(retired_root);root_resource=resource;good(content.retain(resource));
            auto body=take(content.absolute_stack({},"body",{220,120}));
            const auto row=[&](std::string_view id,double y,Widget& anchor,Widget& submenu,
                               std::weak_ptr<Resource>& observed,int& retired)->ii::core::Result<void>{
                auto host=take(content.content_host(body,id,{180,30}));good(host.set_frame({0,float(y),180,30}));
                return host.set_content([&,id,host](WidgetBuilder& nested)->ii::core::Result<void>{
                    auto node=take(nested.absolute_stack({},"row",{180,30}));
                    anchor=take(nested.button(node,std::string(id)+"-anchor",{.text=std::string(id)}));
                    good(anchor.set_frame({0,0,180,30}));
                    submenu=take(nested.popover(node,std::string(id)+"-submenu",{.width=100,.height=50,.padding=0,.menu_exclusive=true}));
                    return submenu.set_popup_content([&,id](WidgetBuilder& leaf)->ii::core::Result<void>{
                        auto resource=std::make_shared<Resource>(retired);observed=resource;good(leaf.retain(resource));
                        retired_item=take(leaf.button({},std::string(id)+"-item",{.text="Item"}));return {};
                    });
                });
            };
            good(row("a",0,anchor_a,submenu_a,a_resource,retired_a));
            return row("b",40,anchor_b,submenu_b,b_resource,retired_b);
        }));
        next_menu=take(builder.popover(root,"next-menu",{.width=100,.height=60,.padding=0,.menu_exclusive=true}));
        return next_menu.set_popup_content([&](WidgetBuilder& content)->ii::core::Result<void>{
            require(root_resource.expired()&&a_resource.expired()&&b_resource.expired(),
                    "The previous menu content survived until the replacement factory");
            auto resource=std::make_shared<Resource>(retired_next);next_resource=resource;good(content.retain(resource));
            (void)take(content.button({},"new-item",{.text="New"}));return {};
        });
    }));
    good(other->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        other_menu=take(builder.popover({},"other-window-menu",{.width=100,.height=60,.menu_exclusive=true}));return {};
    }));
    good(tree->activate_paint_view());good(other->activate_paint_view());
    good(ordinary.open_at(400,20));good(other_menu.open_at(0,0));good(main_menu.open_at(20,20));
    (void)take(tree->drawing_snapshot({600,400}));
    good(submenu_a.open_for(anchor_a,180,0));
    const auto old_item=retired_item;
    require(!a_resource.expired()&&take(main_menu.snapshot()).opened,"The first menu branch did not open");
    auto invalid=next_menu.open_at(std::numeric_limits<double>::quiet_NaN(),0);
    require(!invalid&&take(submenu_a.snapshot()).opened,"An invalid replacement retired the current menu");
    good(submenu_b.open_for(anchor_b,180,0));
    require(a_resource.expired()&&retired_a==1&&!old_item.snapshot()&&
            take(main_menu.snapshot()).opened&&take(submenu_b.snapshot()).opened,
            "Switching sibling submenus did not destroy the previous activation");
    good(next_menu.open_at(350,80));
    require(root_resource.expired()&&b_resource.expired()&&retired_root==1&&retired_b==1&&
            !next_resource.expired()&&take(next_menu.snapshot()).opened&&
            take(ordinary.snapshot()).opened&&take(other_menu.snapshot()).opened,
            "A replacement menu did not retire exactly its own window's previous menu chain");
    good(next_menu.close_popup());
    require(next_resource.expired()&&retired_next==1,"Closing the menu retained its activation resources");
    for(int cycle=0;cycle<20;++cycle){
        good(main_menu.open_at(20,20));good(submenu_a.open_for(anchor_a,180,0));
        good(submenu_b.open_for(anchor_b,180,0));good(main_menu.close_popup());
        require(root_resource.expired()&&a_resource.expired()&&b_resource.expired()&&
                retired_root==cycle+2&&retired_a==cycle+2&&retired_b==cycle+2,
                "Repeated menu replacements retained an old activation or its resources");
    }
    tree->close();other->close();
}

// Reusing the same menu with a different owner is a new activation, not a reposition.
void reanchor_retires_menu_activation() {
    using namespace ii::gui;
    struct Resource final {int& retired;~Resource(){++retired;}};
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    Widget first,second,menu,item;std::weak_ptr<Resource> resource;int retired=0;
    good(tree->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        auto root=take(builder.absolute_stack({},"root",{300,200}));
        first=take(builder.button(root,"first",{.text="First"}));good(first.set_frame({0,0,80,25}));
        second=take(builder.button(root,"second",{.text="Second"}));good(second.set_frame({90,0,80,25}));
        menu=take(builder.popover(root,"menu",{.width=100,.height=50,.padding=0,.menu_exclusive=true}));
        return menu.set_popup_content([&](WidgetBuilder& content)->ii::core::Result<void>{
            auto value=std::make_shared<Resource>(retired);resource=value;good(content.retain(value));
            item=take(content.button({},"item",{.text="Item"}));return {};
        });
    }));
    good(tree->activate_paint_view());(void)take(tree->drawing_snapshot({300,200}));
    good(menu.open_for(first,0,25));const auto old_resource=resource;const auto old_item=item;
    good(menu.open_for(second,0,25));
    require(old_resource.expired()&&retired==1&&!old_item.snapshot()&&!resource.expired()&&
            !take(first.interaction()).pressed&&take(second.interaction()).pressed,
            "Reanchoring did not replace the old menu activation and transfer its pressed owner");
    good(menu.close_popup());require(resource.expired()&&retired==2,"Reanchored menu resources survived close");
    good(menu.open_at(10,60));const auto old_context=resource;const auto old_context_item=item;
    good(menu.open_at(30,80));
    require(old_context.expired()&&!old_context_item.snapshot()&&retired==3&&!resource.expired(),
            "A second context request reused the previous menu activation");
    good(menu.close_popup());require(resource.expired()&&retired==4,"The reopened context menu retained resources");
    tree->close();
}

// Nested menu rows and their conditional contents must remain within one window.
void deeply_embedded_menu_content() {
    using namespace ii::gui;
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    Widget root,leaf;
    good(tree->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        root=take(builder.vstack({},"root"));
        auto first=take(builder.content_host(root,"level-0",{}));
        auto build=[&](auto&& self,WidgetBuilder& current,int level)->ii::core::Result<void>{
            auto container=take(current.vstack({},"container-"+std::to_string(level)));
            if(level==10){leaf=take(current.button(container,"leaf",{.text="Leaf"}));return {};}
            auto next=take(current.content_host(container,"level-"+std::to_string(level),{}));
            return next.set_content([&,level](WidgetBuilder& child){return self(self,child,level+1);});
        };
        return first.set_content([&](WidgetBuilder& child){return build(build,child,0);});
    }));
    good(tree->activate_paint_view());(void)take(tree->drawing_snapshot({320,240}));
    require(take(leaf.is_within(root)),"Deep menu content lost its window ancestry");
    (void)take(leaf.snapshot_scene());
    tree->close();
    auto bounded=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    auto excessive=bounded->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        auto build=[&](auto&& self,WidgetBuilder& current,int level)->ii::core::Result<void>{
            auto host=current.content_host({},"depth-"+std::to_string(level),{});
            if(!host)return std::unexpected(host.error());
            if(level==17)return {};
            return host->set_content([&,level](WidgetBuilder& child){return self(self,child,level+1);});
        };
        return build(build,builder,0);
    });
    require(!excessive&&excessive.error().code==ii::core::ErrorCode::out_of_range,
            "Content activation ancestry did not enforce its bounded depth");
    bounded->close();
}

// A close callback may open a newer menu; the older request must not replace it.
void reentrant_menu_replacement() {
    using namespace ii::gui;
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    Widget first,requested,winner;int closed=0;
    good(tree->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        auto root=take(builder.absolute_stack({},"root",{300,200}));
        first=take(builder.popover(root,"first",{.width=100,.height=50,.menu_exclusive=true},
            {.closed=[&]{++closed;good(winner.open_at(30,30));}}));
        requested=take(builder.popover(root,"requested",{.width=100,.height=50,.menu_exclusive=true}));
        winner=take(builder.popover(root,"winner",{.width=100,.height=50,.menu_exclusive=true}));
        return {};
    }));
    good(tree->activate_paint_view());good(first.open_at(10,10));
    const auto older=requested.open_at(20,20);
    require(!older&&older.error().code==ii::core::ErrorCode::cancelled&&closed==1&&
            !take(first.snapshot()).opened&&!take(requested.snapshot()).opened&&take(winner.snapshot()).opened,
            "A stale menu request replaced a newer menu opened by a close callback");
    tree->close();
}

// Closing a retained menu must stop its frame work even when its declaration remains reusable.
void closed_menu_stops_frames() {
    using namespace ii::gui;
    ii::runtime::EventLoop events;ii::runtime::FrameLoop frames(events);
    detail::WidgetFrameHooks hooks;hooks.frames=[&]()->ii::core::Result<ii::runtime::FrameLoop*>{return &frames;};
    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();},WidgetAppearance{},std::move(hooks));
    Widget menu,animated,submenu,nested;int ticks=0,nested_ticks=0;
    good(tree->construct([&](WidgetBuilder& builder)->ii::core::Result<void>{
        auto root=take(builder.absolute_stack({},"root",{200,100}));
        menu=take(builder.popover(root,"menu",{.width=100,.height=50,.padding=0,.menu_exclusive=true}));
        auto body=take(builder.absolute_stack(menu,"body",{100,50}));
        animated=take(builder.button(body,"animated",{.text="Animated"}));
        good(animated.set_frame_handler([&](auto)->ii::core::Result<bool>{++ticks;return true;}));
        submenu=take(builder.popover(body,"submenu",{.width=80,.height=40,.padding=0,.menu_exclusive=true}));
        auto child=take(builder.absolute_stack(submenu,"child",{80,40}));
        nested=take(builder.button(child,"nested",{.text="Nested"}));
        return nested.set_frame_handler([&](auto)->ii::core::Result<bool>{++nested_ticks;return true;});
    }));
    good(tree->activate_paint_view());good(menu.open_at(0,0));good(submenu.open_at(100,0));
    good(animated.request_frames());good(nested.request_frames());
    const auto now=ii::runtime::Clock::now();(void)frames.step(now);const auto before=ticks;
    const auto nested_before=nested_ticks;
    require(before>0&&nested_before>0,"The retained menu fixture did not start its frame work");
    good(menu.close_popup());(void)frames.step(now+std::chrono::milliseconds{20});
    require(ticks==before&&nested_ticks==nested_before,"A closed menu continued consuming frame work");
    good(menu.open_at(0,0));(void)frames.step(now+std::chrono::milliseconds{40});
    require(ticks>before&&nested_ticks==nested_before,
            "A reopened menu did not resume its own frames or resumed a closed submenu");
    good(submenu.open_at(100,0));(void)frames.step(now+std::chrono::milliseconds{60});
    require(nested_ticks>nested_before,"A reopened submenu did not resume its suspended frame work");
    tree->close();
}
}
int main(){
    namespace gui=ii::gui;
    auto tree=std::make_shared<gui::detail::WidgetState>([](ii::runtime::Task task){task();});
    auto host=take(tree->content_host({},"host",{400,300}));gui::Widget popup,nested;
    gui::PopoverOptions options;options.width=100;options.height=80;options.padding=0;
    options.dismiss_on_outside_press=false;options.dismiss_on_context_request=true;
    good(host.set_content([&](gui::WidgetBuilder& builder)->ii::core::Result<void>{
        auto root=builder.vstack({},"root");if(!root)return std::unexpected(root.error());
        auto result=builder.popover(*root,"popup",options);if(!result)return std::unexpected(result.error());popup=*result;
        auto content=builder.absolute_stack(popup,"content",{100,80});if(!content)return std::unexpected(content.error());
        auto inner=builder.popover(*content,"nested",{.width=80,.height=60,.padding=0});if(!inner)return std::unexpected(inner.error());nested=*inner;
        auto body=builder.absolute_stack(nested,"nested-content",{80,60});if(!body)return std::unexpected(body.error());return {};
    }));
    const auto context=[&]{good(tree->input({.kind=gui::WidgetInputKind::context_request,.x=350,.y=250}));};
    const auto press=[&]{good(tree->input({.kind=gui::WidgetInputKind::pointer_down,.x=350,.y=250}));
        good(tree->input({.kind=gui::WidgetInputKind::pointer_up,.x=350,.y=250}));};
    good(popup.open_at(20,20));press();require(take(popup.snapshot()).opened,"Outside press ignored its disabled policy");
    context();require(!take(popup.snapshot()).opened,"Outside context request did not dismiss the popup");
    options.dismiss_on_outside_press=true;options.dismiss_on_context_request=false;good(popup.set_popover_options(options));
    good(popup.open_at(20,20));context();require(take(popup.snapshot()).opened,"Context request ignored its disabled policy");
    press();require(!take(popup.snapshot()).opened,"Outside press did not dismiss the popup");
    options.dismiss_on_outside_press=false;options.dismiss_on_context_request.reset();good(popup.set_popover_options(options));
    good(popup.open_at(20,20));context();require(take(popup.snapshot()).opened,"Default context policy did not follow the outside-press setting");
    good(popup.close_popup());options.dismiss_on_outside_press=true;options.dismiss_on_context_request=true;good(popup.set_popover_options(options));
    good(popup.open_at(20,20));good(nested.open_at(160,20));
    auto bounds=take(nested.snapshot()).bounds;
    good(tree->input({.kind=gui::WidgetInputKind::context_request,.x=bounds.x+bounds.width/2,.y=bounds.y+bounds.height/2}));
    require(take(popup.snapshot()).opened&&take(nested.snapshot()).opened,"Context request inside a descendant dismissed its parent popup");
    context();require(!take(popup.snapshot()).opened&&!take(nested.snapshot()).opened,"Outside context request did not close nested popups");
    // Host accessibility cancellation follows the same policy as the Escape key.
    const auto accessible_cancel=[&]{
        good(tree->input({.kind=gui::WidgetInputKind::close_popup,.target=take(popup.snapshot()).id}));
    };
    options.modal=true;options.dismiss_on_escape=false;good(popup.set_popover_options(options));
    good(popup.open_at(20,20));accessible_cancel();
    require(take(popup.snapshot()).opened,"Accessibility cancellation closed a mandatory modal");
    options.dismiss_on_escape=true;good(popup.set_popover_options(options));
    accessible_cancel();
    require(!take(popup.snapshot()).opened,"Accessibility cancellation did not close a dismissible modal");
    options.modal=false;
    int closed=0,canceled=0;bool reopen_then_close=false;
    good(host.set_content([&](gui::WidgetBuilder& builder)->ii::core::Result<void>{
        auto root=builder.vstack({},"root");if(!root)return std::unexpected(root.error());
        gui::PopoverEvents events;
        events.closed=[&]{++closed;if(reopen_then_close){reopen_then_close=false;good(popup.open_at(20,20));good(popup.close_popup());}};
        events.canceled=[&]{++canceled;};
        auto value=builder.popover(*root,"popup",options,std::move(events));if(!value)return std::unexpected(value.error());popup=*value;
        auto body=builder.absolute_stack(popup,"content",{100,80});if(!body)return std::unexpected(body.error());return {};
    }));
    good(popup.open_at(20,20));good(popup.cancel_popup());
    require(closed==1&&canceled==1,"A current popup cancellation was lost");
    good(popup.open_at(20,20));reopen_then_close=true;good(popup.cancel_popup());
    require(closed==3&&canceled==1&&!take(popup.snapshot()).opened,
            "A stale cancellation reached a popup that reopened and closed again");
    tree->close();
    nested_popup_routes_beyond_its_host();
    cross_scope_anchor_lifecycle();
    keyboard_popover_focus();
    exclusive_menu_activations();
    reanchor_retires_menu_activation();
    deeply_embedded_menu_content();
    reentrant_menu_replacement();
    closed_menu_stops_frames();
}
