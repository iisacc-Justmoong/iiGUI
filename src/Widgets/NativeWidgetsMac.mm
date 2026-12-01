#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#include <iiGUI/WidgetSurfaceNative.h>
#include <iiGUI/NativeCanvas.h>
#include <iiGUI/DesktopCommon.h>
#include <iiGUI/Desktop.h>
#include <iiGUI/FontDatabase.h>
#include "../Graphics/GraphicsValidation.h"
#include "AccessibilityGrouping.h"
#include "AccessibilityTree.h"
#include <algorithm>
#include <limits>
#include <mutex>
#include <unordered_map>

namespace {
using namespace ii::gui;
NSString* native(std::string_view v) { return [[NSString alloc] initWithBytes:v.data() length:v.size() encoding:NSUTF8StringEncoding]; }
void register_fonts() {
    const auto loaded=FontDatabase::application()->load_bundled_fonts();
    if(!loaded)throw std::runtime_error(loaded.error().message);
}
WidgetKey key(unsigned short code) {
    switch(code) {
        case 48:return WidgetKey::tab; case 36:case 76:return WidgetKey::enter; case 49:return WidgetKey::space;
        case 53:return WidgetKey::escape; case 123:return WidgetKey::left; case 124:return WidgetKey::right;
        case 125:return WidgetKey::down; case 126:return WidgetKey::up; case 115:return WidgetKey::home;
        case 119:return WidgetKey::end; case 51:return WidgetKey::backspace; case 117:return WidgetKey::delete_forward;
        case 116:return WidgetKey::page_up; case 121:return WidgetKey::page_down; case 114:return WidgetKey::insert;
        default:return WidgetKey::none;
    }
}
// AppKit's text translation reflects the active input source, so an ANSI Z
// press can arrive as a Hangul character even while Command is held. Preserve
// logical Latin-layout shortcuts and use the standard physical position only
// when the input source returns a non-Latin character. Ordinary text and
// Option-modified combinations are left to their existing handlers.
WidgetKey edit_key(NSEvent* event,WidgetKey fallback) {
    const auto flags=event.modifierFlags;
    if(fallback!=WidgetKey::none || !(flags&(NSEventModifierFlagCommand|NSEventModifierFlagControl)) ||
       (flags&NSEventModifierFlagOption)) return fallback;
    NSString* character=event.charactersIgnoringModifiers.lowercaseString;
    const bool nonLatin=character.length>0 && [character characterAtIndex:0]>0x7f;
    const bool z=[character isEqualToString:@"z"] || (nonLatin && event.keyCode==6);
    const bool y=[character isEqualToString:@"y"] || (nonLatin && event.keyCode==16);
    if(z) return (flags&NSEventModifierFlagShift)?WidgetKey::redo:WidgetKey::undo;
    if(y) return WidgetKey::redo;
    return fallback;
}
// Copy the native key qualifiers separately from the translated character so
// shortcuts can distinguish held keys and the keypad without changing text.
WidgetInput native_input(NSEvent* event,WidgetInputKind kind){
    WidgetInput value;value.kind=kind;value.shift=(event.modifierFlags&NSEventModifierFlagShift)!=0;
    value.control=(event.modifierFlags&NSEventModifierFlagControl)!=0;value.alt=(event.modifierFlags&NSEventModifierFlagOption)!=0;
    value.meta=(event.modifierFlags&NSEventModifierFlagCommand)!=0;value.timestamp=event.timestamp;value.buttons=std::uint32_t(NSEvent.pressedMouseButtons);
    const auto type=event.type;
    if (type == NSEventTypeKeyDown || type == NSEventTypeKeyUp) {
        value.key_repeat = type == NSEventTypeKeyDown && [event isARepeat];
        value.numeric_keypad = (event.modifierFlags & NSEventModifierFlagNumericPad) != 0;
    }
    const bool mouse_down = type == NSEventTypeLeftMouseDown ||
                            type == NSEventTypeRightMouseDown || type == NSEventTypeOtherMouseDown;
    const bool mouse_up = type == NSEventTypeLeftMouseUp ||
                          type == NSEventTypeRightMouseUp || type == NSEventTypeOtherMouseUp;
    const bool mouse_drag = type == NSEventTypeLeftMouseDragged ||
                            type == NSEventTypeRightMouseDragged || type == NSEventTypeOtherMouseDragged;
    const bool mouse = mouse_down || mouse_up || mouse_drag || type == NSEventTypeMouseMoved;
    if (mouse_down || mouse_up || mouse_drag) {
        // AppKit's global sample is taken at dispatch time. The event itself
        // identifies the changed button for queued and synthesized events.
        const bool secondary = type == NSEventTypeRightMouseDown ||
                               type == NSEventTypeRightMouseUp || type == NSEventTypeRightMouseDragged;
        const bool other = type == NSEventTypeOtherMouseDown ||
                           type == NSEventTypeOtherMouseUp || type == NSEventTypeOtherMouseDragged;
        const auto button = other ? event.buttonNumber : secondary ? 1 : 0;
        if (button >= 0 && button < std::numeric_limits<std::uint32_t>::digits) {
            const auto bit = std::uint32_t{1} << button;
            value.buttons = mouse_up ? value.buttons & ~bit : value.buttons | bit;
        }
    }
    if(kind==WidgetInputKind::pointer_down && mouse_down){
        const auto count=event.clickCount;
        if(count>0)value.native_click_count=static_cast<std::uint32_t>(std::min<NSInteger>(count,std::numeric_limits<std::uint32_t>::max()));
    }
    if(type==NSEventTypeTabletPoint||(mouse&&event.subtype==NSEventSubtypeTabletPoint)){
        value.device=event.pointingDeviceType==NSPointingDeviceTypeEraser?PointerDevice::eraser:PointerDevice::pen;
        value.device_id=event.deviceID;value.pressure=std::clamp(double(event.pressure),0.,1.);
        value.tilt_x=std::clamp(event.tilt.x*90.,-90.,90.);value.tilt_y=std::clamp(event.tilt.y*90.,-90.,90.);value.rotation=event.rotation;
    }
    return value;
}
}
// Virtual accessibility peers, never OS views or controls. All values and
// geometry are queried from the C++ widget tree.
@interface IIGUIWidgetElement : NSAccessibilityElement {
@public
    std::string identity;
    __weak NSView* surface;
    std::function<WidgetSnapshot()> read;
    std::function<void(WidgetInput)> send;
    std::function<ii::core::Result<TextContent>(std::string_view,ii::gui::TextRange)> text_content;
    NSMutableArray* entries;
}
@end
@implementation IIGUIWidgetElement
- (BOOL)isAccessibilityElement { auto n=read?read():WidgetSnapshot{};return n.attached && n.visible && !n.input_blocked; }
- (NSArray*)accessibilityChildren { return entries?[entries copy]:@[]; }
- (NSArray*)accessibilityColumnHeaderUIElements {
    auto owner=read?read():WidgetSnapshot{};
    if(!owner.accessibility_semantics||owner.accessibility_semantics->role!=AccessibilityRole::table)return nil;
    auto result=[NSMutableArray new];
    for(IIGUIWidgetElement* entry in entries){auto child=entry->read?entry->read():WidgetSnapshot{};
        if(child.accessibility_semantics&&child.accessibility_semantics->role==AccessibilityRole::column_header)[result addObject:entry];}
    return [result copy];
}
- (NSString*)accessibilityIdentifier { return native(identity); }
- (NSString*)accessibilityRole {
    auto n=read?read():WidgetSnapshot{};
    if(n.accessibility_semantics){
        if(n.accessibility_semantics->role==AccessibilityRole::progress)return NSAccessibilityProgressIndicatorRole;
        if(n.accessibility_semantics->role==AccessibilityRole::image)return NSAccessibilityImageRole;
        if(n.accessibility_semantics->role==AccessibilityRole::slider)return NSAccessibilitySliderRole;
        if(n.accessibility_semantics->role==AccessibilityRole::stepper)return NSAccessibilityIncrementorRole;
        if(n.accessibility_semantics->role==AccessibilityRole::tab_group)return NSAccessibilityTabGroupRole;
        if(n.accessibility_semantics->role==AccessibilityRole::menu)return NSAccessibilityMenuRole;
        if(n.accessibility_semantics->role==AccessibilityRole::table)return NSAccessibilityTableRole;
        if(n.accessibility_semantics->role==AccessibilityRole::cell)return NSAccessibilityCellRole;
        if(n.accessibility_semantics->role==AccessibilityRole::column_header_group)return NSAccessibilityGroupRole;
        if(n.accessibility_semantics->role==AccessibilityRole::column_header)return n.accessibility_actionable?NSAccessibilityButtonRole:NSAccessibilityStaticTextRole;
    }
    if(n.text_input)return n.multiline?NSAccessibilityTextAreaRole:NSAccessibilityTextFieldRole;
    switch(n.kind) {
        case WidgetKind::content_host:return NSAccessibilityGroupRole;
        case WidgetKind::menu:return NSAccessibilityMenuRole;
        case WidgetKind::popover:return NSAccessibilityGroupRole;
        case WidgetKind::scroll_view:return NSAccessibilityScrollAreaRole;
        case WidgetKind::menu_item:return NSAccessibilityMenuItemRole;
        case WidgetKind::button:case WidgetKind::combo_box:return NSAccessibilityButtonRole;
        case WidgetKind::action_surface:
            if(n.action_role==ActionRole::link)return NSAccessibilityLinkRole;
            if(n.action_role==ActionRole::menu_item)return NSAccessibilityMenuItemRole;
            if(n.action_role==ActionRole::radio_button||n.action_role==ActionRole::tab)return NSAccessibilityRadioButtonRole;
            if(n.action_role==ActionRole::check_box||n.action_role==ActionRole::toggle_switch)return NSAccessibilityCheckBoxRole;
            return NSAccessibilityButtonRole;
        case WidgetKind::stepper:return NSAccessibilityIncrementorRole;
        case WidgetKind::check_box:case WidgetKind::toggle_switch:return NSAccessibilityCheckBoxRole;
        case WidgetKind::radio_button:return NSAccessibilityRadioButtonRole;
        case WidgetKind::tab:return NSAccessibilityRadioButtonRole;
        case WidgetKind::input_field:return NSAccessibilityTextFieldRole;
        case WidgetKind::slider:return NSAccessibilitySliderRole;
        case WidgetKind::progress:return NSAccessibilityProgressIndicatorRole;
        case WidgetKind::color_surface:return NSAccessibilityColorWellRole;
        case WidgetKind::image:return NSAccessibilityImageRole;
        default:return NSAccessibilityStaticTextRole;
    }
}
- (NSString*)accessibilitySubrole {auto n=read?read():WidgetSnapshot{};
    return n.kind==WidgetKind::action_surface&&n.action_role==ActionRole::tab?NSAccessibilityTabButtonSubrole:nil;}
- (NSArray*)accessibilityTabs {auto n=read?read():WidgetSnapshot{};
    return n.accessibility_semantics&&n.accessibility_semantics->role==AccessibilityRole::tab_group?[entries copy]:nil;}
- (NSArray*)accessibilitySelectedChildren {auto n=read?read():WidgetSnapshot{};
    if(!n.accessibility_semantics||n.accessibility_semantics->role!=AccessibilityRole::tab_group)return nil;
    auto result=[NSMutableArray new];for(IIGUIWidgetElement* child in entries)if(child.isAccessibilitySelected)[result addObject:child];return result;}
- (NSString*)accessibilityLabel {
    auto n=read?read():WidgetSnapshot{};
    if(!n.accessibility_name.empty()) return native(n.accessibility_name);
    if(n.kind==WidgetKind::menu) return native(n.id);
    return native(n.kind==WidgetKind::input_field?(n.placeholder.empty()?n.id:n.placeholder):n.text.empty()?n.icon_name:n.text);
}
- (NSString*)accessibilityHelp { auto n=read?read():WidgetSnapshot{};if(n.accessibility_semantics&&n.accessibility_semantics->role==AccessibilityRole::column_header)return nil;return n.accessibility_description.empty()?nil:native(n.accessibility_description); }
- (BOOL)isAccessibilitySelected { return read && read().selected; }
- (id)accessibilityValue {
    if(read && read().password)return @"";
    auto n=read?read():WidgetSnapshot{};
    if(n.accessibility_semantics&&n.accessibility_semantics->role==AccessibilityRole::column_header)
        return n.accessibility_description.empty()?nil:native(n.accessibility_description);
    if(n.accessibility_semantics&&(n.accessibility_semantics->role==AccessibilityRole::progress||n.accessibility_semantics->role==AccessibilityRole::slider))
        return n.accessibility_semantics->range?@(n.value):nil;
    if(n.kind==WidgetKind::tab) return @(n.selected);
    if(n.kind==WidgetKind::check_box || n.kind==WidgetKind::radio_button || n.kind==WidgetKind::toggle_switch ||
       (n.kind==WidgetKind::action_surface && (n.action_role==ActionRole::check_box || n.action_role==ActionRole::radio_button || n.action_role==ActionRole::toggle_switch || n.action_role==ActionRole::tab || n.action_role==ActionRole::menu_item))) return @(n.checked);
    if(n.kind==WidgetKind::slider || n.kind==WidgetKind::progress) return @(n.value);
    if(n.color_state)return native("#"+n.color_state->hex);
    if(n.text_input&&n.kind!=WidgetKind::input_field){if(n.text_length>65536||!text_content)return nil;auto content=text_content(identity,{0,n.text_length});return content?native(content->text):nil;}
    return native(n.text);
}
- (id)accessibilityMinValue {
    auto n=read?read():WidgetSnapshot{};
    if(n.accessibility_semantics&&(n.accessibility_semantics->role==AccessibilityRole::progress||n.accessibility_semantics->role==AccessibilityRole::slider))
        return n.accessibility_semantics->range?@(n.minimum):nil;
    return (n.kind==WidgetKind::slider||n.kind==WidgetKind::progress)?@(n.minimum):nil;
}
- (id)accessibilityMaxValue {
    auto n=read?read():WidgetSnapshot{};
    if(n.accessibility_semantics&&(n.accessibility_semantics->role==AccessibilityRole::progress||n.accessibility_semantics->role==AccessibilityRole::slider))
        return n.accessibility_semantics->range?@(n.maximum):nil;
    return (n.kind==WidgetKind::slider||n.kind==WidgetKind::progress)?@(n.maximum):nil;
}
- (NSInteger)accessibilityNumberOfCharacters { auto n=read?read():WidgetSnapshot{};return NSInteger(std::min(n.text_length,std::size_t(NSIntegerMax))); }
- (NSRange)accessibilitySelectedTextRange { auto n=read?read():WidgetSnapshot{};return n.text_input?NSMakeRange(n.text_selection.location,n.text_selection.length):NSMakeRange(NSNotFound,0); }
- (NSString*)accessibilityStringForRange:(NSRange)range { if((read&&read().password)||!text_content||range.location==NSNotFound||range.length>65536)return nil;auto content=text_content(identity,{range.location,range.length});return content&&content->range.length==range.length?native(content->text):nil; }
- (BOOL)isAccessibilityEnabled { auto n=read?read():WidgetSnapshot{};return n.attached && n.enabled && n.visible && !n.input_blocked; }
- (BOOL)isAccessibilityFocused { return read && read().focused; }
- (BOOL)isAccessibilitySelectorAllowed:(SEL)selector {
    auto n=read?read():WidgetSnapshot{};
    if(!n.attached || !n.visible || n.input_blocked) return NO;
    if(selector==@selector(accessibilityPerformShowMenu)) return n.enabled && n.has_context_menu;
    if(selector==@selector(accessibilityPerformCancel)) return (n.kind==WidgetKind::menu||n.kind==WidgetKind::popover)&&n.opened;
    if(selector==@selector(setAccessibilityValue:)) return n.text_input && n.enabled && !n.read_only;
    const bool adjustable=n.accessibility_semantics&&(n.accessibility_semantics->role==AccessibilityRole::slider||n.accessibility_semantics->role==AccessibilityRole::stepper);
    if(selector==@selector(accessibilityPerformIncrement)) return n.enabled && ((adjustable&&n.accessibility_semantics->can_increment) || (n.kind==WidgetKind::stepper && n.arrow!=StepperArrow::down) || (n.color_state && n.color_field>=ColorField::hue_rail));
    if(selector==@selector(accessibilityPerformDecrement)) return n.enabled && ((adjustable&&n.accessibility_semantics->can_decrement) || (n.kind==WidgetKind::stepper && n.arrow!=StepperArrow::up) || (n.color_state && n.color_field>=ColorField::hue_rail));
    if(selector==@selector(accessibilityPerformPress) && !n.accessibility_actionable)return NO;
    if(selector==@selector(accessibilityPerformPress) || selector==@selector(setAccessibilityFocused:))
        return n.enabled && (n.text_input || n.kind==WidgetKind::button || n.kind==WidgetKind::action_surface || n.kind==WidgetKind::check_box || n.kind==WidgetKind::radio_button || n.kind==WidgetKind::toggle_switch || n.kind==WidgetKind::slider || n.kind==WidgetKind::tab || n.kind==WidgetKind::stepper || n.kind==WidgetKind::combo_box || n.kind==WidgetKind::menu_item || n.kind==WidgetKind::color_surface);
    return [super isAccessibilitySelectorAllowed:selector];
}
- (void)setAccessibilityFocused:(BOOL)value {
    auto n=read?read():WidgetSnapshot{};if(!n.attached || !n.enabled || !n.visible || n.input_blocked) return;
    auto action=send; if(value && action) action({.kind=WidgetInputKind::focus,.target=identity});
    if(value && surface) NSAccessibilityPostNotification(surface,NSAccessibilityFocusedUIElementChangedNotification);
}
- (NSRect)accessibilityFrame {
    if(!surface || !read) return NSZeroRect;
    auto n=read();auto r=n.visual_bounds;
    if(n.visual_clip_bounds) {auto c=*n.visual_clip_bounds;const auto right=std::min(r.x+r.width,c.x+c.width),bottom=std::min(r.y+r.height,c.y+c.height);r.x=std::max(r.x,c.x);r.y=std::max(r.y,c.y);r.width=std::max(0.f,right-r.x);r.height=std::max(0.f,bottom-r.y);}
    return [surface.window convertRectToScreen:[surface convertRect:NSMakeRect(r.x,r.y,r.width,r.height) toView:nil]];
}
- (BOOL)accessibilityPerformPress {
    auto action=send; auto id=identity;
    auto n=read?read():WidgetSnapshot{};
    if(!action || !n.enabled || !n.attached || !n.visible || n.input_blocked || !n.accessibility_actionable) return NO;
    if(n.text_input || n.kind==WidgetKind::slider || (n.accessibility_semantics&&(n.accessibility_semantics->role==AccessibilityRole::slider||n.accessibility_semantics->role==AccessibilityRole::stepper)) || n.kind==WidgetKind::color_surface) {
        action({.kind=WidgetInputKind::focus,.target=std::move(id)});
        if(surface) NSAccessibilityPostNotification(surface,NSAccessibilityFocusedUIElementChangedNotification);
        return YES;
    }
    action({.kind=WidgetInputKind::activate,.target=std::move(id)}); return YES;
}
- (BOOL)accessibilityPerformCancel {
    auto n=read?read():WidgetSnapshot{};auto action=send;
    if(!action || (n.kind!=WidgetKind::menu&&n.kind!=WidgetKind::popover) || !n.opened) return NO;
    action({.kind=WidgetInputKind::close_popup,.target=identity});return YES;
}
- (BOOL)accessibilityPerformShowMenu {
    auto n=read?read():WidgetSnapshot{};auto action=send;
    if(!action || !n.attached || !n.visible || n.input_blocked || !n.enabled || !n.has_context_menu) return NO;
    action({.kind=WidgetInputKind::context_request,.x=n.visual_bounds.x+n.visual_bounds.width/2,.y=n.visual_bounds.y+n.visual_bounds.height/2,.target=identity});return YES;
}
- (BOOL)accessibilityPerformIncrement {
    auto n=read?read():WidgetSnapshot{};auto action=send;
    if(!action || !n.attached || !n.visible || n.input_blocked || !n.enabled || !((n.accessibility_semantics&&(n.accessibility_semantics->role==AccessibilityRole::slider||n.accessibility_semantics->role==AccessibilityRole::stepper)&&n.accessibility_semantics->can_increment) || (n.kind==WidgetKind::stepper && n.arrow!=StepperArrow::down) || (n.color_state && n.color_field>=ColorField::hue_rail))) return NO;
    action({.kind=WidgetInputKind::increment,.target=identity});return YES;
}
- (BOOL)accessibilityPerformDecrement {
    auto n=read?read():WidgetSnapshot{};auto action=send;
    if(!action || !n.attached || !n.visible || n.input_blocked || !n.enabled || !((n.accessibility_semantics&&(n.accessibility_semantics->role==AccessibilityRole::slider||n.accessibility_semantics->role==AccessibilityRole::stepper)&&n.accessibility_semantics->can_decrement) || (n.kind==WidgetKind::stepper && n.arrow!=StepperArrow::up) || (n.color_state && n.color_field>=ColorField::hue_rail))) return NO;
    action({.kind=WidgetInputKind::decrement,.target=identity});return YES;
}
- (void)setAccessibilityValue:(id)value {
    auto n=read?read():WidgetSnapshot{}; auto action=send;
    if(!action || !n.attached || !n.visible || n.input_blocked || !n.enabled || n.read_only || !n.text_input || ![value isKindOfClass:NSString.class]) return;
    auto id=identity;
    action({.kind=WidgetInputKind::focus,.target=id});
    action({.kind=WidgetInputKind::key_down,.key=WidgetKey::select_all});
    action({.kind=WidgetInputKind::text,.text=std::string([(NSString*)value UTF8String])});
    if(surface) NSAccessibilityPostNotification(surface,NSAccessibilityFocusedUIElementChangedNotification);
}
@end

// One OS input/presentation surface for the entire C++ widget tree. It creates
// no OS control or layout. Drawing goes through iiGUI's Metal/Vulkan renderer.
@interface IIGUIWidgetSurface : NSView <NSTextInputClient> {
@public
    std::function<void()> paint;
    std::function<void(WidgetInput)> send;
    std::function<std::vector<WidgetSnapshot>()> snapshots;
    std::function<WidgetSnapshot(std::string_view)> lookup;
    std::function<void(std::exception_ptr)> failure;
    std::function<ii::core::Result<TextContent>(std::string_view,ii::gui::TextRange)> text_content;
    std::function<ii::core::Result<std::size_t>(std::string_view,double,double)> text_position;
    NSMutableDictionary<NSString*,IIGUIWidgetElement*>* peers;
    // AppKit asks for the surface's children repeatedly during one traversal.
    // Keep the assembled hierarchy until a widget or geometry invalidation;
    // individual peers still read their current state when queried or invoked.
    NSArray<IIGUIWidgetElement*>* accessibleRoots;
    NSString* accessibleFocus;
    std::unordered_map<std::string,WidgetSnapshot> accessibleSnapshots;
    NSString* marked;
    NSRange selection;
    NSTrackingArea* tracking;
    NSTextInputContext* textContext;
    NSCursor* transparentPointer;
    bool nativePointerHidden;
}
- (void)setNativePointerHidden:(bool)hidden;
- (void)invalidateAccessibilityCache;
@end
@implementation IIGUIWidgetSurface
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)acceptsFirstMouse:(NSEvent*)event { (void)event; return YES; }
- (NSView*)hitTest:(NSPoint)point { return NSPointInRect(point,self.frame)?self:nil; }
- (void)resetCursorRects {
    [super resetCursorRects];
    if(nativePointerHidden) [self addCursorRect:self.visibleRect cursor:transparentPointer];
}
- (void)setNativePointerHidden:(bool)hidden {
    if(nativePointerHidden==hidden) return;
    if(hidden && !transparentPointer) {
        auto image=[NSImage imageWithSize:NSMakeSize(1,1) flipped:NO drawingHandler:^BOOL(NSRect){ return YES; }];
        transparentPointer=[[NSCursor alloc] initWithImage:image hotSpot:NSZeroPoint];
    }
    nativePointerHidden=hidden;
    [self.window invalidateCursorRectsForView:self];
    const auto point=[self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
    if(NSApp.isActive && self.window.isKeyWindow && NSPointInRect(point,self.visibleRect))
        [(hidden ? transparentPointer : NSCursor.arrowCursor) set];
}
- (NSTextInputContext*)inputContext {
    if(!textContext) textContext=[[NSTextInputContext alloc] initWithClient:self];
    return textContext;
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty; auto draw=paint;
    try { if(draw) draw(); } catch(...) { auto handler=failure; if(handler) handler(std::current_exception()); }
}
- (void)invalidateAccessibilityCache { accessibleRoots=nil;accessibleFocus=nil;accessibleSnapshots.clear(); }
- (void)setFrameSize:(NSSize)size { [super setFrameSize:size]; [self invalidateAccessibilityCache]; self.needsDisplay=YES; }
- (void)viewDidChangeBackingProperties { [super viewDidChangeBackingProperties]; self.needsDisplay=YES; }
- (void)updateTrackingAreas {
    [super updateTrackingAreas]; if(tracking) [self removeTrackingArea:tracking];
    tracking=[[NSTrackingArea alloc] initWithRect:NSZeroRect options:NSTrackingMouseMoved|NSTrackingMouseEnteredAndExited|NSTrackingActiveInActiveApp|NSTrackingInVisibleRect owner:self userInfo:nil];
    [self addTrackingArea:tracking];
}
- (void)pointer:(NSEvent*)event kind:(WidgetInputKind)kind {
    auto p=[self convertPoint:event.locationInWindow fromView:nil]; auto action=send;
    auto value=native_input(event,kind);value.x=p.x;value.y=p.y;if(action)action(std::move(value));
}
- (void)mouseDown:(NSEvent*)event { [self.window makeFirstResponder:self]; [self pointer:event kind:WidgetInputKind::pointer_down]; }
- (void)rightMouseDown:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::context_request]; }
- (void)scrollWheel:(NSEvent*)event {
    auto p=[self convertPoint:event.locationInWindow fromView:nil];auto action=send;
    auto value=native_input(event,WidgetInputKind::scroll);value.x=p.x;value.y=p.y;value.precise_scroll=event.hasPreciseScrollingDeltas;
    value.scroll_y=-event.scrollingDeltaY*(value.precise_scroll?1:20);value.scroll_x=-event.scrollingDeltaX*(value.precise_scroll?1:20);if(action)action(std::move(value));
}
- (void)mouseUp:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_up]; }
- (void)mouseMoved:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_move]; }
- (void)mouseDragged:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_move]; }
- (void)rightMouseDragged:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_move]; }
- (void)rightMouseUp:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_up]; }
- (void)otherMouseDown:(NSEvent*)event { [self.window makeFirstResponder:self];[self pointer:event kind:WidgetInputKind::pointer_down]; }
- (void)otherMouseDragged:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_move]; }
- (void)otherMouseUp:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_up]; }
- (void)tabletPoint:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_move]; }
- (void)mouseExited:(NSEvent*)event { [self pointer:event kind:WidgetInputKind::pointer_leave]; }
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender { (void)sender;return NSDragOperationCopy; }
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    auto content=ii::gui::detail::read_drop_pasteboard((__bridge void*)sender.draggingPasteboard);if(!content)return NO;
    auto point=[self convertPoint:sender.draggingLocation fromView:nil];auto action=send;
    if(!action)return NO;WidgetInput event{.kind=WidgetInputKind::drop,.x=point.x,.y=point.y};event.content=std::make_shared<ClipboardContent>(std::move(*content));action(std::move(event));return YES;
}
- (BOOL)resignFirstResponder {
    marked=@""; auto action=send;
    if(action) { action({.kind=WidgetInputKind::focus_lost}); action({.kind=WidgetInputKind::composition}); }
    return [super resignFirstResponder];
}
- (void)keyDown:(NSEvent*)event {
    auto code=edit_key(event,key(event.keyCode));
    bool editing=false;
    for(const auto& n:snapshots?snapshots():std::vector<WidgetSnapshot>{}) if(n.focused && !n.input_blocked && n.text_input) {editing=true;break;}
    if(event.modifierFlags&NSEventModifierFlagCommand){
        if(event.keyCode==0){[self selectAll:nil];return;}if(event.keyCode==9){[self paste:nil];return;}
        if(event.keyCode==8){[self copy:nil];return;}if(event.keyCode==7){[self cut:nil];return;}
    }
    if(((code!=WidgetKey::none&&code!=WidgetKey::space)||!editing||(event.modifierFlags&(NSEventModifierFlagCommand|NSEventModifierFlagControl))) && (!self.hasMarkedText || !editing)) {
        auto value=native_input(event,WidgetInputKind::key_down);value.key=code==WidgetKey::none?WidgetKey::character:code;
        value.text=event.charactersIgnoringModifiers.lowercaseString.UTF8String?:"";auto action=send;if(action)action(std::move(value));
    } else [self interpretKeyEvents:@[event]];
}
- (void)keyUp:(NSEvent*)event {
    auto code=edit_key(event,key(event.keyCode)); auto action=send;
    auto value=native_input(event,WidgetInputKind::key_up);value.key=code==WidgetKey::none?WidgetKey::character:code;
    value.text=event.charactersIgnoringModifiers.lowercaseString.UTF8String?:"";if(action)action(std::move(value));
}
- (void)selectAll:(id)sender { (void)sender; auto action=send; if(action) action({.kind=WidgetInputKind::key_down,.key=WidgetKey::select_all}); }
- (void)paste:(id)sender {
    (void)sender;
    for(const auto& item:snapshots?snapshots():std::vector<WidgetSnapshot>{})if(item.focused&&item.kind==WidgetKind::input_field){
        auto text=[NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];if(text)[self insertText:text replacementRange:NSMakeRange(NSNotFound,0)];return;
    }
    auto content=ii::gui::read_clipboard();if(!content)throw std::runtime_error(content.error().message);
    auto action=send;if(action)action({.kind=WidgetInputKind::text,.content=std::make_shared<const ClipboardContent>(std::move(*content))});
}
- (void)copy:(id)sender {
    (void)sender;for(const auto& item:snapshots?snapshots():std::vector<WidgetSnapshot>{})if(item.focused&&item.kind==WidgetKind::input_field){
        if(item.password)return;NSString* text=native(item.text);auto range=item.text_selection;
        if(range.location<=text.length&&range.length<=text.length-range.location){
            [NSPasteboard.generalPasteboard clearContents];[NSPasteboard.generalPasteboard setString:[text substringWithRange:NSMakeRange(range.location,range.length)] forType:NSPasteboardTypeString];
        }return;
    }
    auto action=send;if(action)action({.kind=WidgetInputKind::key_down,.key=WidgetKey::copy,.meta=true});
}
- (void)cut:(id)sender { [self copy:sender];auto action=send;if(action)action({.kind=WidgetInputKind::key_down,.key=WidgetKey::cut}); }
- (void)insertText:(id)value replacementRange:(NSRange)range {
    NSString* text=[value isKindOfClass:NSAttributedString.class]?[(NSAttributedString*)value string]:(NSString*)value;
    WidgetInput event{.kind=WidgetInputKind::text,.text=std::string(text.UTF8String)};
    if(range.location!=NSNotFound){auto current=[self markedRange];if(current.location==NSNotFound||!NSEqualRanges(current,range))event.replacement_range=ii::gui::TextRange{range.location,range.length};}
    marked=@"";auto action=send;if(action)action(std::move(event));
}
- (void)setMarkedText:(id)value selectedRange:(NSRange)selected replacementRange:(NSRange)range {
    auto current=[self markedRange];marked=[value isKindOfClass:NSAttributedString.class]?[(NSAttributedString*)value string]:(NSString*)value;selection=selected;
    WidgetInput event{.kind=WidgetInputKind::composition,.text=std::string(marked.UTF8String)};
    event.composition_selection=ii::gui::TextRange{selected.location,selected.length};
    if(range.location!=NSNotFound&&(current.location==NSNotFound||!NSEqualRanges(current,range)))event.replacement_range=ii::gui::TextRange{range.location,range.length};
    auto action=send;if(action)action(std::move(event));
}
- (void)unmarkText { marked=@""; auto action=send; if(action) action({.kind=WidgetInputKind::commit_composition}); }
- (BOOL)hasMarkedText { return marked.length>0; }
- (NSRange)markedRange { for(const auto& n:snapshots?snapshots():std::vector<WidgetSnapshot>{})if(n.focused&&n.marked_range)return NSMakeRange(n.marked_range->location,n.marked_range->length);return NSMakeRange(NSNotFound,0); }
- (NSRange)selectedRange { for(const auto& n:snapshots?snapshots():std::vector<WidgetSnapshot>{})if(n.focused&&n.text_input)return NSMakeRange(n.text_selection.location,n.text_selection.length);return NSMakeRange(NSNotFound,0); }
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText { return @[]; }
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actual {
    if(actual)*actual=NSMakeRange(NSNotFound,0);if(!text_content||range.location==NSNotFound)return nil;
    for(const auto& item:snapshots?snapshots():std::vector<WidgetSnapshot>{})if(item.focused&&item.text_input&&!item.password){auto content=text_content(item.id,{range.location,range.length});if(!content)return nil;if(actual)*actual=NSMakeRange(content->range.location,content->range.length);return [[NSAttributedString alloc] initWithString:native(content->text)];}return nil;
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point { if(!text_position)return NSNotFound;auto local=[self convertPoint:[self.window convertPointFromScreen:point] fromView:nil];for(const auto& item:snapshots?snapshots():std::vector<WidgetSnapshot>{})if(item.focused&&item.text_input){auto position=text_position(item.id,local.x,local.y);return position?*position:NSNotFound;}return NSNotFound; }
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actual {
    if(actual) *actual=range; auto list=snapshots?snapshots():std::vector<WidgetSnapshot>{};
    for(auto& item:list) if(item.focused) { auto r=item.text_input?item.caret_bounds:item.visual_bounds; return [self.window convertRectToScreen:[self convertRect:NSMakeRect(r.x,r.y,r.width,r.height) toView:nil]]; }
    return [self.window convertRectToScreen:self.frame];
}
- (void)doCommandBySelector:(SEL)selector {
    if(selector==@selector(paste:)) { [self paste:nil]; return; }
    WidgetKey code=selector==@selector(deleteBackward:)?WidgetKey::backspace:selector==@selector(deleteForward:)?WidgetKey::delete_forward:
        selector==@selector(moveLeft:)?WidgetKey::left:selector==@selector(moveRight:)?WidgetKey::right:selector==@selector(insertTab:)?WidgetKey::tab:
        selector==@selector(insertNewline:)?WidgetKey::enter:WidgetKey::none;
    auto action=send; if(code!=WidgetKey::none && action) action({.kind=WidgetInputKind::key_down,.key=code});
}
- (BOOL)isAccessibilityElement { return NO; }
- (NSString*)accessibilityRole { return NSAccessibilityGroupRole; }
- (NSArray*)accessibilityChildren {
    if(accessibleRoots) return accessibleRoots;
    if(!peers) peers=[NSMutableDictionary new];
    auto current=snapshots?snapshots():std::vector<WidgetSnapshot>{}; auto result=[NSMutableArray new];
    // Hidden static widgets keep their identity. Removed activation generations
    // leave the snapshot entirely and must not accumulate in the native cache.
    auto live=[NSMutableSet new];for(const auto& item:current)[live addObject:native(item.id)];
    for(NSString* key in peers.allKeys)if(![live containsObject:key]){
        auto peer=peers[key];peer->read={};peer->send={};peer->surface=nil;[peer->entries removeAllObjects];peer.accessibilityParent=nil;[peers removeObjectForKey:key];
    }
    for(IIGUIWidgetElement* peer in peers.allValues) {[peer->entries removeAllObjects];peer.accessibilityParent=nil;}
    const ii::gui::detail::AccessibilityTree projection(current);
    for(std::size_t index=0;index<projection.size();++index) {
        const auto& item=projection.node(index).snapshot;
        auto id=native(item.id); auto peer=peers[id];
        if(!peer) {
            peer=[IIGUIWidgetElement new];peer->entries=[NSMutableArray new]; peer->identity=item.id; peer->surface=self;
            __weak IIGUIWidgetSurface* weak=self; auto identity=item.id;
            peer->read=[weak,identity] {
                IIGUIWidgetSurface* view=weak;
                if(view && view->accessibleRoots) {
                    auto cached=view->accessibleSnapshots.find(identity);
                    if(cached!=view->accessibleSnapshots.end()) return cached->second;
                }
                // A peer can be queried directly after invalidation, before
                // AppKit asks for the new root list. In that case consult the
                // live tree so values and action guards are never stale.
                if(view && view->lookup) {
                    auto snapshot=view->lookup(identity);
                    if(snapshot.password){std::string{}.swap(snapshot.text);std::string{}.swap(snapshot.composition_text);}
                    return snapshot;
                }
                return WidgetSnapshot{};
            };
            peer->send=send;peer->text_content=text_content;peers[id]=peer;
        }
        peer.accessibilityParent=self;
    }
    for(std::size_t index=0;index<projection.size();++index) {
        const auto& node=projection.node(index);
        auto peer=peers[native(node.snapshot.id)];
        if(node.parent) {
            auto parent=peers[native(projection.node(*node.parent).snapshot.id)];
            [parent->entries addObject:peer];peer.accessibilityParent=parent;
        } else [result addObject:peer];
    }
    accessibleSnapshots.clear();accessibleSnapshots.reserve(current.size());
    for(auto& item:current) {
        auto id=item.id;
        if(item.password){std::string{}.swap(item.text);std::string{}.swap(item.composition_text);}
        accessibleSnapshots.emplace(std::move(id),std::move(item));
    }
    if(auto focus=projection.focus()) accessibleFocus=native(projection.node(*focus).snapshot.id);
    accessibleRoots=[result copy];
    return accessibleRoots;
}
- (id)accessibilityFocusedUIElement {
    (void)self.accessibilityChildren;
    return accessibleFocus ? peers[accessibleFocus] : self;
}
@end

namespace ii::gui::detail {
struct NativeWidgetSurface::Impl final {
    IIGUIWidgetSurface* view=nil;
    __weak NSResponder* previous_responder=nil;
    __weak NSWindow* responder_window=nil;
    std::unique_ptr<NativeCanvas> canvas;
    WidgetSurfaceCallbacks callbacks;
    bool paced=false,dirty=true;
    Size rendered_size;
    double rendered_scale=0;
    void draw() {
        if(!view || !callbacks.frame) return;
        auto size=view.bounds.size; if(size.width<1 || size.height<1) return;
        auto frame=callbacks.frame({size.width,size.height});
        if(!valid_surface_canvas(frame)) throw std::runtime_error("Invalid iiGUI widget draw list");
        canvas->draw(frame,view.window.backingScaleFactor,size.height);
        dirty=false;rendered_size={size.width,size.height};rendered_scale=view.window.backingScaleFactor;
    }
    ~Impl() {
        if(view) {
            [view setNativePointerHidden:false];
            view->paint={}; view->send={}; view->snapshots={}; view->lookup={}; view->failure={};view->text_content={};view->text_position={};
            for(IIGUIWidgetElement* peer in view->peers.allValues) { peer->read={}; peer->send={};[peer->entries removeAllObjects]; peer.accessibilityParent=nil; }
            [view->peers removeAllObjects]; view->textContext=nil;
            NSWindow* owner=responder_window;NSResponder* previous=previous_responder;
            const bool restore=owner && owner.firstResponder==view && previous && previous!=view;
            canvas.reset(); [view removeFromSuperview];
            if(restore)[owner makeFirstResponder:previous];
            view=nil;
        }
    }
};
NativeWidgetSurface::NativeWidgetSurface(void* value,WidgetSurfaceCallbacks callbacks):impl_(std::make_unique<Impl>()) {
    register_fonts(); auto parent=(__bridge NSView*)value;
    if(!parent) throw std::invalid_argument("Widget surface requires a native parent");
    impl_->callbacks=std::move(callbacks);
    impl_->view=[[IIGUIWidgetSurface alloc] initWithFrame:parent.bounds];
    auto view=impl_->view; view.identifier=@"iiGUI.widget.surface";
    [view registerForDraggedTypes:@[NSPasteboardTypeFileURL,NSPasteboardTypeURL,NSPasteboardTypePNG,NSPasteboardTypeTIFF,NSPasteboardTypeString]];
    view.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable; view.wantsLayer=YES;
    view->marked=@""; view->selection=NSMakeRange(0,0); view->send=impl_->callbacks.input;
    view->snapshots=impl_->callbacks.accessibility; view->lookup=impl_->callbacks.lookup; view->failure=impl_->callbacks.failure;
    view->text_content=impl_->callbacks.text_content;view->text_position=impl_->callbacks.text_position;
    impl_->responder_window=parent.window;impl_->previous_responder=parent.window.firstResponder;
    [parent addSubview:view];
    impl_->canvas=std::make_unique<NativeCanvas>((__bridge void*)view,nullptr,Acceleration::prefer_hardware,impl_->callbacks.renderer,impl_->callbacks.presentations);
    auto state=impl_.get(); view->paint=[state] { state->dirty=true;if(!state->paced) state->draw(); };
    [view.window makeFirstResponder:view]; invalidate();
}
NativeWidgetSurface::~NativeWidgetSurface()=default;
void NativeWidgetSurface::invalidate() { [impl_->view invalidateAccessibilityCache];impl_->dirty=true;if(!impl_->paced) impl_->view.needsDisplay=YES; }
void NativeWidgetSurface::accessibility_changed() {
    [impl_->view invalidateAccessibilityCache];
    NSAccessibilityPostNotification(impl_->view,NSAccessibilityLayoutChangedNotification);
    NSAccessibilityPostNotification(impl_->view,NSAccessibilityFocusedUIElementChangedNotification);
}
void NativeWidgetSurface::accessibility_value_changed(std::string_view id) {
    [impl_->view invalidateAccessibilityCache];
    auto peer=impl_->view->peers[native(id)];if(peer)NSAccessibilityPostNotification(peer,NSAccessibilityValueChangedNotification);
}
void NativeWidgetSurface::set_frame_paced(bool value) { impl_->paced=value;if(value) impl_->view.needsDisplay=NO;else invalidate(); }
void NativeWidgetSurface::set_native_pointer_hidden(bool hidden) { [impl_->view setNativePointerHidden:hidden]; }
void NativeWidgetSurface::flush() { if(!impl_->paced || impl_->dirty || size()!=impl_->rendered_size || impl_->rendered_scale!=impl_->view.window.backingScaleFactor) impl_->draw(); }
Size NativeWidgetSurface::size() const { auto s=impl_->view.bounds.size; return {s.width,s.height}; }
double NativeWidgetSurface::backing_scale() const {return impl_->view.window.backingScaleFactor;}
std::string NativeWidgetSurface::resolve_font_family(std::string_view requested) const {
    return FontDatabase::application()->resolve_family(requested);
}
GraphicsInfo NativeWidgetSurface::info() { return impl_->canvas->info(); }
PixelBuffer NativeWidgetSurface::capture() { return impl_->canvas->capture(); }
} // namespace ii::gui::detail

namespace ii::gui::detail { bool NativeWidgetSurface::native_event(const void*){return false;} }
