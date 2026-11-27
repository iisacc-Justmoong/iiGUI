#pragma once

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ii::gui::detail {

// Decode a bounded URI list into local paths. Remote URIs are ignored; a
// malformed local URI rejects the entire transfer so no partial drop escapes.
inline std::optional<std::vector<std::string>> wayland_file_uris(std::string_view input) {
    constexpr std::size_t maximum_bytes = 8 * 1024 * 1024;
    constexpr std::size_t maximum_files = 256;
    constexpr std::size_t maximum_path = 32768;
    if (input.size() > maximum_bytes) return {};
    std::vector<std::string> files;
    const auto hex = [](char value) -> int {
        if (value >= '0' && value <= '9') return value - '0';
        if (value >= 'a' && value <= 'f') return value - 'a' + 10;
        if (value >= 'A' && value <= 'F') return value - 'A' + 10;
        return -1;
    };
    while (!input.empty()) {
        const auto end = input.find_first_of("\r\n");
        auto line = input.substr(0, end);
        if (end == input.npos) input = {};
        else input.remove_prefix(end + 1);
        if (line.empty() || line.front() == '#' || !line.starts_with("file://")) continue;
        line.remove_prefix(7);
        if (line.starts_with("localhost/")) line.remove_prefix(9);
        else if (line.empty() || line.front() != '/') continue;
        if (line.find_first_of("?#") != line.npos || files.size() == maximum_files) return {};
        std::string path;
        path.reserve((std::min)(line.size(), maximum_path));
        for (std::size_t i = 0; i < line.size(); ++i) {
            unsigned char byte = static_cast<unsigned char>(line[i]);
            if (byte == '%') {
                if (i + 2 >= line.size()) return {};
                const auto high = hex(line[i + 1]), low = hex(line[i + 2]);
                if (high < 0 || low < 0) return {};
                byte = static_cast<unsigned char>(high * 16 + low);
                i += 2;
            }
            if (!byte || path.size() == maximum_path) return {};
            path.push_back(static_cast<char>(byte));
        }
        if (path.empty() || path.front() != '/') return {};
        files.push_back(std::move(path));
    }
    return files;
}
} // namespace ii::gui::detail
