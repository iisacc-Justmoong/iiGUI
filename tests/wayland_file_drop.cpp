#include "../src/Platform/WaylandFileDrop.h"
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
}
int main() try {
    using ii::gui::detail::wayland_file_uris;
    const auto paths = wayland_file_uris("# source\r\nfile:///tmp/a%20b.png\r\nfile://localhost/tmp/%ED%95%9C.mkv\r\nhttps://example.com/x\r\nfile://remote/tmp/x\r\n");
    check(paths && *paths == std::vector<std::string>{"/tmp/a b.png", "/tmp/한.mkv"}, "local paths or escaping were incorrect");
    check(!wayland_file_uris("file:///tmp/%0.png\n"), "truncated URI escape was accepted");
    check(!wayland_file_uris("file:///tmp/%00.png\n"), "NUL in a path was accepted");
    check(!wayland_file_uris("file:///" + std::string(32769, 'x')), "oversized path was accepted");
    std::string many;
    for (int i = 0; i < 257; ++i) many += "file:///tmp/x\n";
    check(!wayland_file_uris(many), "too many files were accepted");
    check(!wayland_file_uris("file:///tmp/x\n" + std::string(8 * 1024 * 1024, 'x')), "oversized transfer was accepted");
    const auto none = wayland_file_uris("https://example.com/\nfile://remote/tmp/x\n");
    check(none && none->empty(), "remote URIs were treated as local files");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
