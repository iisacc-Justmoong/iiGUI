#include <iiGUI/EditTargets.h>
#include "../src/Widgets/WidgetState.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace ii::gui;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
template<class T> T take(ii::core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(*result);
}
void good(ii::core::Result<void> result) { if (!result) throw std::runtime_error(result.error().message); }
void run() {
    FocusedEditTargetRouter router;
    const std::vector<EditTarget> targets{
        {.id="canvas", .kind=EditTargetKind::canvas, .focused=false, .actions=all_edit_actions},
        {.id="editor", .kind=EditTargetKind::text, .focused=true, .actions=all_edit_actions},
    };
    auto route=router.execute(targets, EditAction::copy);
    check(route && *route && (*route)->id=="editor" && (*route)->action==EditAction::copy,
          "The focused text target must receive the action");
    auto other=targets;other[1].actions=0;
    route=router.execute(other,EditAction::copy);
    check(route && !*route,"An unavailable action must not fall through to the canvas");
    other=targets;other[0].focused=true;
    check(!router.execute(other,EditAction::copy),"Ambiguous focus must be rejected");
    other=targets;other[1].focused=false;
    route=router.execute(other,EditAction::copy);
    check(route && !*route,"An unfocused target must not receive commands");

    WidgetSnapshot editor{.kind=WidgetKind::input_field,.id="editor"};
    editor.focused=true;editor.text_input=true;editor.text="A😀B";editor.text_selection={0,3};
    NativeTextEditActionSink sink;
    auto event=sink.execute(editor,EditAction::copy,nullptr);
    check(event && *event && (*event)->clipboard_write && (*event)->clipboard_write->text=="A😀" && !(*event)->input,
          "Copy must return the selected Unicode text for the clipboard");
    event=sink.execute(editor,EditAction::cut,nullptr);
    check(event && *event && (*event)->clipboard_write && (*event)->input && (*event)->input->text_service &&
          (*event)->input->text.empty(),"Cut must provide the clipboard write before a guarded deletion");
    editor.text_selection={1,1};
    check(!sink.execute(editor,EditAction::copy,nullptr),"A selection cannot split a Unicode scalar");
    editor.text_selection={0,3};
    editor.password=true;
    event=sink.execute(editor,EditAction::cut,nullptr);
    check(event && !*event,"Password text cannot be cut to the clipboard");
    editor.password=false;editor.read_only=true;
    event=sink.execute(editor,EditAction::undo,nullptr);
    check(event && !*event,"Read-only text cannot be changed");
    event=sink.execute(editor,EditAction::copy,nullptr);
    check(event && *event,"Read-only text must remain copyable");
    editor.read_only=false;
    ClipboardContent paste{.text="한글"};
    event=sink.execute(editor,EditAction::paste,&paste);
    check(event && *event && (*event)->input && (*event)->input->kind==WidgetInputKind::text && (*event)->input->content &&
          (*event)->input->content->text=="한글" && (*event)->input->text=="한글" && (*event)->input->text_service,
          "Paste must preserve text and guard the focused input target");
    editor.focused=false;
    event=sink.execute(editor,EditAction::paste,&paste);
    check(event && !*event,"A stale focus snapshot must not produce input");

    auto tree=std::make_shared<detail::WidgetState>([](ii::runtime::Task task){task();});
    auto root=take(tree->absolute_stack({},"root",{300,60}));
    auto first=take(tree->input_field(root,"first",{.text="first"},{},{}));
    auto second=take(tree->input_field(root,"second",{.text="second"},{},{}));
    good(first.set_frame({0,0,120,30}));good(second.set_frame({150,0,120,30}));
    (void)take(tree->drawing_snapshot({300,60}));good(first.focus());
    auto prepared=take(sink.execute(take(first.snapshot()),EditAction::paste,&paste));
    check(bool(prepared),"A focused field did not accept paste");
    good(second.focus());
    check(prepared->input && !tree->input(*prepared->input) && take(second.snapshot()).text=="second",
          "A paste prepared before focus changed reached another editor");
    good(first.focus());
    prepared=take(sink.execute(take(first.snapshot()),EditAction::paste,&paste));
    check(bool(prepared),"The refocused field did not accept paste");
    good(tree->input(*prepared->input));
    check(take(first.snapshot()).text.find("한글")!=std::string::npos,
          "The text action did not reach the focused iiGUI field");
    tree->close();
}
}
int main() { run(); }
