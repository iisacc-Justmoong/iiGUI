#include <iiGUI/WidgetState.h>
#include <memory>
#include <stdexcept>

// This independently linked consumer borrows a synchronous dispatcher and
// owns the complete widget tree. It never creates an OS window or renderer.
int main() {
    auto tree=std::make_shared<ii::gui::detail::WidgetState>([](ii::runtime::Task task) { task(); });
    auto host=tree->content_host({},"host",{120,80});
    if (!host) throw std::runtime_error("Cannot construct a headless content host");
    auto nodes=tree->snapshots();
    if (!nodes || nodes->empty()) throw std::runtime_error("Cannot inspect a headless widget tree");
    if (!tree->find(nodes->front().id)) throw std::runtime_error("Cannot find the headless widget");
    if (!tree->drawing_snapshot({120,80})) throw std::runtime_error("Cannot inspect the headless drawing");
    if (!tree->input({.kind=ii::gui::WidgetInputKind::pointer_move,.x=20,.y=20}))
        throw std::runtime_error("Cannot route a headless pointer event");
    tree->close();
}
