#pragma once
#include <iiGUI/Export.h>
#include <iiSDKCore/Core/Result/Result.h>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace ii::gui {
// Document hit testing uses half-open UTF-16 ranges in one logical line.
// A caret is a zero-length range. The caller owns the document offset.
enum class TextSelectionUnit { caret, word, sentence };
struct TextSelectionSpan final { std::size_t first = 0, last = 0; };

// Immutable UTF-8 text indexed in native UTF-16 units. No window, font,
// renderer or owner thread is required. ASCII runs need no per-scalar table.
class IIGUI_EXPORT TextIndex final {
public:
    TextIndex() = default;
    [[nodiscard]] static core::Result<TextIndex> create(std::string);
    [[nodiscard]] std::string_view text() const noexcept;
    [[nodiscard]] std::size_t utf16_size() const noexcept;
    [[nodiscard]] std::size_t storage_bytes() const noexcept;
    // Invalid offsets, including the middle of a surrogate pair, are errors.
    [[nodiscard]] core::Result<std::size_t> byte_for_utf16(std::size_t) const;
    [[nodiscard]] core::Result<std::size_t> utf16_for_byte(std::size_t) const;
    [[nodiscard]] std::size_t previous_grapheme(std::size_t) const noexcept;
    [[nodiscard]] std::size_t next_grapheme(std::size_t) const noexcept;
    // LVRS word movement: skip separators, then letters/numbers/underscore.
    // A movement never ends inside an extended grapheme cluster.
    [[nodiscard]] std::size_t previous_word(std::size_t) const noexcept;
    [[nodiscard]] std::size_t next_word(std::size_t) const noexcept;
    [[nodiscard]] bool word_at(std::size_t) const noexcept;
    // Expand a hit in a single line without modifying the index. Word hits on
    // separators retain one grapheme. Sentences include terminal punctuation
    // and closing quotes but omit surrounding whitespace. An end hit belongs
    // to the last grapheme. Safe for concurrent readers of this snapshot.
    [[nodiscard]] TextSelectionSpan selection_span(std::size_t hit, TextSelectionUnit unit) const noexcept;
    static constexpr std::size_t maximum_text_bytes = 64 * 1024 * 1024;
    static constexpr std::size_t maximum_index_bytes = 128 * 1024 * 1024;
private:
    struct Impl;
    std::shared_ptr<const Impl> impl_;
};
} // namespace ii::gui
