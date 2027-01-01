#pragma once
#include <iiGUI/Desktop.h>
#include <iiGUI/CodeViewport.h>
#include <iiGUI/Image.h>
#include <iiGUI/NativeWidgets.h>
#include <iiGUI/TextLine.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
namespace ii::gui {
template<class Policy>
class BasicNativeCodeEditor final {
    using CodeEditorInput=typename Policy::Input;using CodeEditorAppearance=typename Policy::Appearance;using NativeCodeEditorCallbacks=typename Policy::Callbacks;
    using NativeCodeEditorClipboard=typename Policy::Clipboard;using NativeCodeEditorSnapshot=typename Policy::Snapshot;using StyleColor=typename Policy::Color;
    using CodeEditorSession=typename Policy::Session;using CodeSelection=typename Policy::Selection;using CodeMove=typename Policy::Move;using CodeErase=typename Policy::Erase;
    using CodeViewportLine=typename Policy::ViewportLine;using CodeViewportFrame=typename Policy::ViewportFrame;using CodeDocumentRange=typename Policy::DocumentRange;
    using CodeDocumentView=typename Policy::DocumentView;using CodeDocumentChange=typename Policy::DocumentChange;using CodeDocumentError=typename Policy::Error;
    using CodeDocumentErrorCode=typename Policy::ErrorCode;using CodeDocumentLimits=typename Policy::Limits;
    template<class T>using CodeDocumentResult=typename Policy::template Result<T>;
    // Owner-thread gesture data is local to a document view. Retain offsets,
    // never a reference into a shaped line or an earlier document snapshot.
    struct Click final {
        double time = 0, x = 0, y = 0;
        PointerDevice device = PointerDevice::mouse;
        std::uint64_t device_id = 0;
        unsigned count = 0;
        bool released = false;
        bool moved = false;
        TextSelectionSpan origin{};
    };
    // Sparse checkpoints belong to one immutable snapshot, font and width.
    // A checkpoint names the next logical fragment and its first visual row.
    // No text, glyphs or document ownership survive a viewport query here.
    struct WrapPoint { std::size_t line{}, column{}, row{}; };
    struct WrapIndex {
        std::weak_ptr<const CodeDocumentView> source;
        TextLineStyle style;
        double width{};
        std::uint64_t revision{};
        bool composing{};
        std::vector<WrapPoint> points;
    };
    struct State final {
        mutable WrapIndex wraps;
        CodeEditorInput input;
        std::optional<CodeEditorSession> session;
        NativeCodeEditorCallbacks callbacks;
        NativeCodeEditorClipboard clipboard;
        ii::gui::Widget root;
        ii::gui::Size extent;
        std::string inherited_font;
        double scroll_x = 0, scroll_y = 0;
        std::size_t first_column = 0;
        Click click;
#if defined(IIGUI_TEXT_REVISION_API)
        std::uint64_t text_revision=0;
        bool text_revision_exhausted=false;
#endif
        std::optional<CodeEditorAppearance> pending_appearance;
        unsigned updates = 0;
        bool retired = false, handling = false, dragging = false, dispatching = false, draining = false, pending_refresh = false, composition_cursor_hidden = false;
        const std::thread::id owner = std::this_thread::get_id();
        State(CodeEditorInput value, CodeEditorSession active, NativeCodeEditorCallbacks events,
              NativeCodeEditorClipboard clip, std::string font)
            : input(std::move(value)), session(std::move(active)), callbacks(std::move(events)), clipboard(std::move(clip)),
              extent{input.appearance.width, input.appearance.height}, inherited_font(std::move(font)) {}
    };
    struct Area final { double x, y, width, height; };
    struct Shaped final { CodeViewportLine line; ii::gui::TextLine text; std::size_t row; };
    struct Layout final { CodeViewportFrame frame; std::vector<Shaped> lines; };
    std::shared_ptr<State> state_;
    static void release(const std::shared_ptr<State>& state)noexcept {
        if(state->session)(void)state->session->cancel_composition();state->session.reset();state->input.source.reset();state->input.editor.reset();
        state->callbacks={};state->clipboard={};state->pending_appearance.reset();state->pending_refresh=false;
    }
    struct UpdateGuard final{std::shared_ptr<State> state;explicit UpdateGuard(std::shared_ptr<State> value):state(std::move(value)){++state->updates;}
        ~UpdateGuard(){if(--state->updates==0&&state->retired)release(state);}};
    explicit BasicNativeCodeEditor(std::shared_ptr<State> state) : state_(std::move(state)) {}

    [[nodiscard]] static ii::core::Error convert(const CodeDocumentError& value) {
        using E = CodeDocumentErrorCode; using C = ii::core::ErrorCode;
        const auto code = value.code == E::wrong_thread ? C::wrong_executor : value.code == E::busy ? C::busy :
            value.code == E::too_large || value.code == E::out_of_range || value.code == E::exhausted ? C::out_of_range : C::invalid_argument;
        return {code, value.message};
    }
    [[nodiscard]] static CodeDocumentResult<std::string> read_range(const CodeDocumentView& view, CodeDocumentRange range) {
        // Copy and selection expansion can cross the single-read budget.
        // Assemble scalar-aligned slices from the same immutable revision.
        if (range.location > view.length() || range.length > view.length() - range.location)
            return Policy::error(CodeDocumentErrorCode::out_of_range, "Code selection exceeds the document");
        auto bytes = view.range_byte_size(range); if (!bytes) return std::unexpected(bytes.error());
        if (*bytes > CodeDocumentLimits{}.maximum_bytes)
            return Policy::error(CodeDocumentErrorCode::too_large, "Code selection exceeds the document byte limit");
        std::string text; text.reserve(*bytes);
        const auto end = range.location + range.length;
        for (auto position = range.location; position < end;) {
            auto count = std::min<std::size_t>(65536, end - position);
            auto part = view.read({position, count}, 4 * 65536);
            if (!part && part.error().code == CodeDocumentErrorCode::out_of_range && count > 1) {
                --count; part = view.read({position, count}, 4 * 65536);
            }
            if (!part) return std::unexpected(part.error());
            if (!Policy::valid_document_text(*part) || part->size() > *bytes - text.size())
                return Policy::error(CodeDocumentErrorCode::invalid, "Invalid code selection from source");
            std::size_t units = 0;
            for (std::size_t at = 0; at < part->size();) {
                const auto size = Policy::scalar_bytes(static_cast<unsigned char>((*part)[at]));
                units += size == 4 ? 2 : 1; at += size;
            }
            if (units != count)
                return Policy::error(CodeDocumentErrorCode::invalid, "Partial code selection from source");
            text += *part; position += count;
        }
        if (text.size() != *bytes)
            return Policy::error(CodeDocumentErrorCode::invalid, "Inconsistent code selection size");
        return text;
    }
    [[nodiscard]] static bool valid(const CodeEditorInput& input) noexcept {
        const auto& a = input.appearance;
        const auto range = [](double x, double lo, double hi) { return std::isfinite(x) && x >= lo && x <= hi; };
        const auto color = [&](StyleColor c) { return range(c.red,0,1) && range(c.green,0,1) && range(c.blue,0,1) && range(c.alpha,0,1); };
        return input.source && Policy::valid_accessibility_text(a.font_family) && a.font_family.size() <= 256 &&
            Policy::valid_accessibility_text(a.accessibility_name) && range(a.width,1,8192) && range(a.height,1,4096) &&
            range(a.horizontal_padding,0,1024) && range(a.vertical_padding,0,1024) && range(a.font_size,1,256) &&
            range(a.line_height,12,1024) && range(a.tab_stop,1,8192) && range(a.corner_radius,0,8192) &&
            color(a.palette.background) && color(a.palette.hover) && color(a.palette.text) && color(a.palette.selection) &&
            color(a.palette.caret) && color(a.palette.focus);
    }
    [[nodiscard]] static ii::core::Result<void> ready(const std::shared_ptr<State>& state, bool mutation = false) {
        if (state->owner != std::this_thread::get_id()) return ii::core::fail(ii::core::ErrorCode::wrong_executor, "Code editor requires its owner thread");
        if (state->retired || !state->session) return ii::core::fail(ii::core::ErrorCode::closed, "Code editor retired");
        if (mutation && state->handling) return ii::core::fail(ii::core::ErrorCode::busy, "Code editor is handling an input");
        auto alive = state->root.snapshot(); if (!alive) return std::unexpected(alive.error());
        if (state->retired || !state->session) return ii::core::fail(ii::core::ErrorCode::closed, "Code editor retired");return {};
    }
    [[nodiscard]] static Area area(const State& state) noexcept {
        const auto& a = state.input.appearance;
        const auto x = (std::min)(a.horizontal_padding, (std::max)(0., state.extent.width / 2));
        const auto y = (std::min)(a.vertical_padding, (std::max)(0., state.extent.height / 2));
        return {x, y, (std::max)(0., state.extent.width - 2 * x), (std::max)(0., state.extent.height - 2 * y)};
    }
    [[nodiscard]] static std::size_t visible_count(const State& state) noexcept {
        return std::min<std::size_t>(512, std::size_t(std::ceil(area(state).height / state.input.appearance.line_height)) + 2);
    }
    [[nodiscard]] static std::size_t line_budget(const State& state) noexcept {
        return std::max<std::size_t>(2, std::min<std::size_t>(65536, (4 * 1024 * 1024) / std::max<std::size_t>(1, visible_count(state)) / 4));
    }
    [[nodiscard]] static ii::core::Result<CodeViewportFrame> viewport(const State& state) {
        auto view = state.session->view(); if (!view) return std::unexpected(convert(view.error()));
        if ((*view)->line_count() > 100000000) return ii::core::fail(ii::core::ErrorCode::out_of_range, "Code view exceeds the native line limit");
        const auto first = std::min<std::size_t>((*view)->line_count(), std::size_t(state.scroll_y / state.input.appearance.line_height));
        auto frame = BasicCodeViewport<typename Policy::ViewportPolicy>::frame(**view, {.first_line=first, .line_count=visible_count(state), .first_column=state.first_column,
            .line_units=line_budget(state), .maximum_bytes=4 * 1024 * 1024});
        if (!frame) return std::unexpected(convert(frame.error())); return std::move(*frame);
    }
    // Host policies predating soft wrap keep their original behaviour.
    static bool wrapping(const State& state) noexcept {
        if constexpr (requires { state.input.appearance.wrap_enabled; })
            return state.input.appearance.wrap_enabled;
        return false;
    }
    static TextLineStyle line_style(const State& state) {
        const auto& a = state.input.appearance;
        return {.font_family=a.font_family.empty() ? state.inherited_font : a.font_family,
                .font_size=a.font_size, .line_height=a.line_height, .tab_stop_distance=a.tab_stop};
    }
    // Seek by visual row for drawing/scrolling or by document offset for
    // caret reveal. Only shape up to the requested window. For huge logical
    // lines, use bounded scalar-safe reads and continue at the next column.
    // frame.total_lines is a lower bound until the last paragraph is visited.
    [[nodiscard]] static core::Result<Layout> wrapped(const State& state, std::size_t first,
            std::size_t count, std::optional<std::size_t> position = {}) {
        auto view = state.session->view();
        if (!view) return std::unexpected(convert(view.error()));
        const auto& source = **view;
        const auto width = std::clamp(area(state).width, 1., 8192.);
        auto& cache = state.wraps;
        const auto style = line_style(state);
        if (cache.source.lock() != *view || cache.style != style || cache.width != width || cache.points.empty()) {
            auto mark = state.session->marked();
            if (!mark) return std::unexpected(convert(mark.error()));
            cache = WrapIndex{*view, style, width, source.revision(), mark->has_value(), {WrapPoint{}}};
        }
        std::size_t line = 0, column = 0;
        if (position) {
            auto logical = code_line_at(source, *position);
            if (!logical) return std::unexpected(convert(logical.error()));
            line = *logical;
            auto start = source.line_start(line);
            if (!start) return std::unexpected(convert(start.error()));
            column = *position - *start;
        }
        const auto after = std::upper_bound(cache.points.begin(), cache.points.end(), first,
            [&](std::size_t target, const WrapPoint& point) {
                if (!position) return target < point.row;
                return line < point.line || (line == point.line && column < point.column);
            });
        auto cursor = *std::prev(after);
        Layout result;
        result.frame.revision = source.revision();
        while (cursor.line < source.line_count() && result.lines.size() < count) {
            auto frame = BasicCodeViewport<typename Policy::ViewportPolicy>::frame(source,
                {.first_line=cursor.line, .line_count=1, .first_column=cursor.column, .line_units=8192});
            if (!frame) return std::unexpected(convert(frame.error()));
            auto& part = frame->lines.front();
            auto index = TextIndex::create(std::move(part.text));
            if (!index) return std::unexpected(index.error());
            auto shaped = TextLine::create(std::move(*index), style);
            if (!shaped) return std::unexpected(shaped.error());
            auto metrics = shaped->metrics();
            if (!metrics) return std::unexpected(metrics.error());
            std::vector<TextLineSlice> slices;
            if (metrics->width <= width)
                slices.push_back({0, part.visible_end - part.visible_start, std::move(*shaped)});
            else {
                auto split = shaped->wrap(width, 8192);
                if (!split) return std::unexpected(split.error());
                slices = std::move(*split);
            }
            // A bounded read can end mid-word. Reflow the unfinished
            // last row with the next chunk instead of forcing a break at
            // the read boundary. A full first row still guarantees progress.
            if (part.clipped_after && slices.size() > 1) {
                part.visible_end = part.visible_start + slices.back().first;
                slices.pop_back();
            }
            for (auto& slice : slices) {
                const auto row = cursor.row++;
                const auto begin = part.visible_start + slice.first, end = part.visible_start + slice.last;
                if (position) {
                    if (cursor.line != line || *position < begin || (*position >= end && end < part.end)) continue;
                } else if (row < first || result.lines.size() == count) continue;
                CodeViewportLine fragment{part.line, part.start, part.end, begin, end,
                    std::string(slice.line.index().text()), begin > part.start, end < part.end};
                result.lines.push_back({std::move(fragment), std::move(slice.line), row});
            }
            if (part.clipped_after) cursor.column = part.visible_end - part.start;
            else { ++cursor.line; cursor.column = 0; }
            // Bound checkpoint storage even for a file of mostly blank lines.
            if (cursor.row > cache.points.back().row && (cursor.column || cursor.line % 32 == 0))
                cache.points.push_back(cursor);
        }
        result.frame.total_lines = cursor.row + source.line_count() - cursor.line;
        return result;
    }
    [[nodiscard]] static core::Result<std::size_t> visual_row(const State& state, std::size_t offset) {
        auto found = wrapped(state, 0, 1, offset);
        if (!found) return std::unexpected(found.error());
        if (found->lines.empty()) return core::fail(core::ErrorCode::out_of_range, "Missing wrapped caret row");
        return found->lines.front().row;
    }
    [[nodiscard]] static ii::core::Result<Layout> layout(const State& state) {
        if (wrapping(state))
            return wrapped(state, std::size_t(state.scroll_y / state.input.appearance.line_height), visible_count(state));
        auto frame = viewport(state); if (!frame) return std::unexpected(frame.error());
        Layout result; result.frame = std::move(*frame); result.lines.reserve(result.frame.lines.size());
        const auto style = line_style(state);
        for (const auto& line : result.frame.lines) {
            auto index = ii::gui::TextIndex::create(line.text); if (!index) return std::unexpected(index.error());
            auto shaped = ii::gui::TextLine::create(std::move(*index), style); if (!shaped) return std::unexpected(shaped.error());
            result.lines.push_back({line, std::move(*shaped), line.line});
        }
        return result;
    }
    [[nodiscard]] static ii::gui::Color color(StyleColor value, bool enabled = true) noexcept {
        const auto linear = [](double c) { return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); };
        return {float(linear(value.red)),float(linear(value.green)),float(linear(value.blue)),float(value.alpha * (enabled ? 1 : .5))};
    }
    [[nodiscard]] static std::optional<ii::gui::Rect> clip(ii::gui::Rect rect, Area bounds) noexcept {
        const auto left = (std::max)(double(rect.x),bounds.x), top = (std::max)(double(rect.y),bounds.y);
        const auto right = (std::min)(double(rect.x + rect.width),bounds.x + bounds.width), bottom = (std::min)(double(rect.y + rect.height),bounds.y + bounds.height);
        if (right <= left || bottom <= top) return {}; return ii::gui::Rect{float(left),float(top),float(right-left),float(bottom-top)};
    }
    [[nodiscard]] static ii::core::Result<ii::gui::Rect> caret(const State& state, const Layout& shaped, std::size_t at) {
        auto source = state.session->view(); if (!source) return std::unexpected(convert(source.error()));
        auto line = code_line_at(**source, at); if (!line) return std::unexpected(convert(line.error()));
        const auto bounds = area(state); const auto& a = state.input.appearance;
        for (const auto& row : shaped.lines) if (row.line.line == *line) {
            if (wrapping(state) && (at < row.line.visible_start ||
                (row.line.clipped_after && at >= row.line.visible_end))) continue;
            const auto unit = std::clamp(at,row.line.visible_start,row.line.visible_end) - row.line.visible_start;
            auto x = row.text.caret(unit); if (!x) return std::unexpected(x.error());
            return ii::gui::Rect{float(bounds.x + *x - state.scroll_x),float(bounds.y + double(row.row) * a.line_height - state.scroll_y),1,float(a.line_height)};
        }
        return ii::gui::Rect{float(bounds.x),float(bounds.y),0,0};
    }
    // A horizontally scrolled fragment may start inside a word or sentence.
    // Resolve against the logical line, excluding CR/LF. Reuse the shaped
    // index for complete lines and keep the document's bounded read contract.
    [[nodiscard]] static core::Result<TextSelectionSpan> expanded_hit(const State& state, const Shaped& row,
            double x, std::size_t hit, TextSelectionUnit unit) {
        auto index = row.text.index();
        // hit_test returns the nearest caret. On the trailing half of a
        // glyph, use its actual visual span, including in bidirectional text.
        if (hit) {
            const auto previous = index.previous_grapheme(hit);
            auto spans = row.text.selection(previous, hit);
            if (!spans) return std::unexpected(spans.error());
            for (const auto& span : *spans) {
                if (x >= span.x && x < span.x + span.width) { hit = previous; break; }
            }
        }
        const auto& line = row.line;
        // Interior words have both boundaries in the shaped fragment. Avoid
        // copying a large line on every drag event when no context is missing.
        if ((!line.clipped_before && !line.clipped_after) || unit == TextSelectionUnit::word) {
            const auto span = index.selection_span(hit, unit);
            if ((!line.clipped_before || span.first > 0) && (!line.clipped_after || span.last < index.utf16_size()))
                return TextSelectionSpan{line.visible_start + span.first, line.visible_start + span.last};
        }
        auto source = state.session->view();
        if (!source) return std::unexpected(convert(source.error()));
        auto text = read_range(**source, {line.start, line.end - line.start});
        if (!text) return std::unexpected(convert(text.error()));
        auto full = TextIndex::create(std::move(*text));
        if (!full) return std::unexpected(full.error());
        const auto span = full->selection_span(line.visible_start - line.start + hit, unit);
        return TextSelectionSpan{line.start + span.first, line.start + span.last};
    }
    // Both the platform caret provider and document gestures share layout,
    // scrolling and clipping. Only multi-clicks request semantic expansion.
    [[nodiscard]] static core::Result<TextSelectionSpan> pointer_hit(const State& state, double x, double y, TextSelectionUnit unit) {
        if (!std::isfinite(x) || !std::isfinite(y)) return ii::core::fail(ii::core::ErrorCode::invalid_argument, "Code pointer position must be finite");
        auto shaped = layout(state); if (!shaped) return std::unexpected(shaped.error());
        if (shaped->lines.empty()) return TextSelectionSpan{};
        const auto bounds = area(state); const auto height = state.input.appearance.line_height;
        const auto desired = (std::max)(0., std::floor((y - bounds.y + state.scroll_y) / height));
        const auto first = shaped->lines.front().row, last = shaped->lines.back().row;
        const auto line = std::clamp<std::size_t>(std::size_t((std::min)(desired,double(last))),first,last);
        const auto& row = shaped->lines[line - first];
        const auto local = x - bounds.x + state.scroll_x;
        auto hit = row.text.hit_test(local);
        if (!hit) return std::unexpected(hit.error());
        const auto offset = (std::min)(*hit,row.line.visible_end-row.line.visible_start);
        if (unit != TextSelectionUnit::caret) return expanded_hit(state, row, local, offset, unit);
        const auto caret = row.line.visible_start + offset;
        return TextSelectionSpan{caret, caret};
    }
    [[nodiscard]] static core::Result<std::size_t> position(const State& state, double x, double y) {
        auto hit = pointer_hit(state, x, y, TextSelectionUnit::caret);
        if (!hit) return std::unexpected(hit.error());
        return hit->first;
    }
    [[nodiscard]] static ii::core::Result<ii::gui::TextInputState> text_state(const State& state) {
        auto source = state.session->view(); auto selection = state.session->selection(); auto marked = state.session->marked();
        if (!source) return std::unexpected(convert(source.error())); if (!selection) return std::unexpected(convert(selection.error()));
        if (!marked) return std::unexpected(convert(marked.error()));
        auto shaped = layout(state); if (!shaped) return std::unexpected(shaped.error());
        auto point = caret(state,*shaped,selection->caret); if (!point) return std::unexpected(point.error());
        const auto range = selection->range(); ii::gui::TextInputState result;
        result.length = (*source)->length(); result.selection = {range.location,range.length};
#if defined(IIGUI_TEXT_REVISION_API)
        if(!state.text_revision_exhausted)result.revision=state.text_revision;
#endif
#if defined(IIGUI_DIRECTIONAL_TEXT_SELECTION_API)
        result.selection_reversed=selection->anchor>selection->caret;
#endif
        if (*marked) result.marked = ii::gui::TextRange{(*marked)->location,(*marked)->length};
        result.caret = clip(*point,area(state)).value_or(ii::gui::Rect{float(area(state).x),float(area(state).y),0,0});
        result.read_only = !state.session->editable(); result.multiline = true; return result;
    }
#if defined(IIGUI_TEXT_GEOMETRY_API)
    [[nodiscard]] static ii::core::Result<ii::gui::TextInputGeometry> text_geometry(const State& state,ii::gui::TextRange range) {
        auto source=state.session->view();if(!source)return std::unexpected(convert(source.error()));
        if(range.location>(*source)->length()||range.length>(*source)->length()-range.location)
            return ii::core::fail(ii::core::ErrorCode::out_of_range,"Code geometry exceeds the document");
        auto start=(*source)->read({range.location,0},0),end=(*source)->read({range.location+range.length,0},0);
        if(!start)return std::unexpected(convert(start.error()));if(!end)return std::unexpected(convert(end.error()));
        auto shaped=layout(state);if(!shaped)return std::unexpected(shaped.error());
        const auto bounds=area(state);const auto& a=state.input.appearance;
        const auto endpoint=[&](std::size_t position)->ii::core::Result<ii::gui::Rect>{
            auto line=code_line_at(**source,position);if(!line)return std::unexpected(convert(line.error()));
            for(const auto& row:shaped->lines)if(row.line.line==*line){
                if(position<row.line.visible_start||position>row.line.visible_end)continue;
                auto point=caret(state,*shaped,position);if(!point)return std::unexpected(point.error());
                return clip(*point,bounds).value_or(ii::gui::Rect{float(bounds.x),float(bounds.y),0,0});
            }
            return ii::gui::Rect{float(bounds.x),float(bounds.y),0,0};
        };
        auto first=endpoint(range.location),last=endpoint(range.location+range.length);
        if(!first)return std::unexpected(first.error());if(!last)return std::unexpected(last.error());
        ii::gui::TextInputGeometry result{*first,*last,{}};
        const auto end_position=range.location+range.length;
        for(const auto& row:shaped->lines){
            const auto begin=(std::max)(range.location,row.line.visible_start),end=(std::min)(end_position,row.line.visible_end);
            if(begin>=end)continue;
            auto spans=row.text.selection(begin-row.line.visible_start,end-row.line.visible_start);if(!spans)return std::unexpected(spans.error());
            const auto y=bounds.y+double(row.row)*a.line_height-state.scroll_y;
            for(const auto& span:*spans){
                const ii::gui::Rect value{float(bounds.x+span.x-state.scroll_x),float(y),float(span.width),float(a.line_height)};
                if(auto visible=clip(value,bounds))result.selection.push_back(*visible);
                if(result.selection.size()>4096)return ii::core::fail(ii::core::ErrorCode::out_of_range,"Code geometry exceeds its visible span limit");
            }
        }
        return result;
    }
#endif
    [[nodiscard]] static ii::core::Result<std::shared_ptr<const ii::gui::WidgetDrawing>> paint(const std::shared_ptr<State>& state,
            const ii::gui::WidgetPaintState& view) {
        if(state->retired||!state->session)return ii::core::fail(ii::core::ErrorCode::closed,"Code editor retired");UpdateGuard guard(state);
        try {
            auto drawing = std::make_shared<ii::gui::WidgetDrawing>(); const auto& a = state->input.appearance;
            const auto width = float(view.size.width), height = float(view.size.height);
            if (width <= 0 || height <= 0) return std::shared_ptr<const ii::gui::WidgetDrawing>(std::move(drawing));
            const auto fill = color(view.hovered ? a.palette.hover : a.palette.background,view.enabled);
            drawing->panels.push_back({{0,0,width,height},fill,fill,float((std::min)({a.corner_radius,double(width)/2,double(height)/2}))});
            if (view.focused&&view.focus_visible) { const auto edge = color(a.palette.focus,view.enabled); drawing->panels.push_back({{0,0,width,height},edge,edge,
                float((std::min)({a.corner_radius,double(width)/2,double(height)/2})),1}); }
            const auto bounds = area(*state); if (bounds.width <= 0 || bounds.height <= 0)
                return std::shared_ptr<const ii::gui::WidgetDrawing>(std::move(drawing));
            auto shaped = layout(*state); if (!shaped) return std::unexpected(shaped.error());
            auto selection = state->session->selection(); auto marked = state->session->marked();
            if (!selection) return std::unexpected(convert(selection.error())); if (!marked) return std::unexpected(convert(marked.error()));
            const auto draw_range = [&](CodeDocumentRange range, StyleColor fill_color, bool underline) -> ii::core::Result<void> {
                const auto end = range.location + range.length;
                for (const auto& row : shaped->lines) {
                    const auto first = (std::max)(range.location,row.line.visible_start), last = (std::min)(end,row.line.visible_end);
                    if (first >= last) continue;
                    auto spans = row.text.selection(first-row.line.visible_start,last-row.line.visible_start); if (!spans) return std::unexpected(spans.error());
                    const auto y = bounds.y + double(row.row) * a.line_height - state->scroll_y;
                    for (const auto& span : *spans) {
                        ii::gui::Rect rect{float(bounds.x + span.x - state->scroll_x),float(y + (underline ? a.line_height-1 : 0)),
                            float(span.width),float(underline ? 1 : a.line_height)};
                        if (auto clipped = clip(rect,bounds)) { const auto ink = color(fill_color,view.enabled); drawing->panels.push_back({*clipped,ink,ink,0}); }
                    }
                }
                return {};
            };
            if (view.focused && selection->range().length) if (auto r=draw_range(selection->range(),a.palette.selection,false); !r) return std::unexpected(r.error());
            if (view.focused && *marked) if (auto r=draw_range(**marked,a.palette.focus,true); !r) return std::unexpected(r.error());
            if (view.focused && state->session->editable() && (!*marked || !state->composition_cursor_hidden)) {
                auto point = caret(*state,*shaped,selection->caret); if (!point) return std::unexpected(point.error());
                if (auto rect = clip(*point,bounds)) { const auto ink=color(a.palette.caret,view.enabled); drawing->panels.push_back({*rect,ink,ink,0}); }
            }
            const auto ink = color(a.palette.text,view.enabled);
            for (const auto& row : shaped->lines) {
                if (row.line.text.empty()) continue;
                const auto y = bounds.y + double(row.row) * a.line_height - state->scroll_y;
                const auto top = (std::max)(y,bounds.y), bottom = (std::min)(y+a.line_height,bounds.y+bounds.height);
                if (bottom <= top) continue;
                auto bitmap = row.text.render(state->scroll_x,bounds.width,ink,view.backing_scale); if (!bitmap) return std::unexpected(bitmap.error());
                auto image = ii::gui::rgba_image(bitmap->width,bitmap->height,std::move(bitmap->rgba)); if (!image) return std::unexpected(image.error());
                ii::gui::ImageRun run; run.bounds={float(bounds.x),float(top),float(bounds.width),float(bottom-top)}; run.image=std::move(*image);
                run.source={0,float((top-y)/a.line_height),1,float((bottom-top)/a.line_height)}; drawing->images.push_back(std::move(run));
            }
            return std::shared_ptr<const ii::gui::WidgetDrawing>(std::move(drawing));
        } catch (...) { return ii::core::fail(ii::core::ErrorCode::failed, "Code editor paint failed", std::current_exception()); }
    }
    [[nodiscard]] static ii::core::Result<void> reveal(State& state) {
        auto view = state.session->view(); auto selection = state.session->selection();
        if (!view) return std::unexpected(convert(view.error())); if (!selection) return std::unexpected(convert(selection.error()));
        auto line = code_line_at(**view,selection->caret); if (!line) return std::unexpected(convert(line.error()));
        auto bounds = code_line_bounds(**view,*line); if (!bounds) return std::unexpected(convert(bounds.error()));
        const auto column = (std::min)(selection->caret,bounds->end) - bounds->start, budget = line_budget(state);
        if (wrapping(state)) {
            auto row = visual_row(state, selection->caret);
            if (!row) return std::unexpected(row.error());
            *line = *row;
            state.scroll_x = 0;
            state.first_column = 0;
        } else if (column < state.first_column) { state.first_column = column; state.scroll_x = 0; }
        else if (column - state.first_column >= budget) { state.first_column = column - budget / 2; state.scroll_x = 0; }
        const auto row_y = double(*line) * state.input.appearance.line_height, height = area(state).height;
        if (row_y < state.scroll_y) state.scroll_y = row_y;
        else if (row_y + state.input.appearance.line_height > state.scroll_y + height)
            state.scroll_y = (std::max)(0.,row_y + state.input.appearance.line_height - height);
        if (wrapping(state)) return {};
        auto shaped = layout(state); if (!shaped) return std::unexpected(shaped.error());
        auto point = caret(state,*shaped,selection->caret); if (!point) return std::unexpected(point.error());
        const auto a = area(state);
        if (point->x < a.x) state.scroll_x = (std::max)(0.,state.scroll_x + point->x - a.x);
        else if (point->x + point->width > a.x + a.width) state.scroll_x += point->x + point->width - (a.x + a.width);
        return {};
    }
    [[nodiscard]] static ii::core::Result<void> publish(const std::shared_ptr<State>& state, CodeSelection before,
            bool text_changed, const std::vector<CodeDocumentChange>& edits = {}, bool reveal_caret = true) {
#if defined(IIGUI_TEXT_REVISION_API)
        if(state->text_revision==(std::numeric_limits<std::uint64_t>::max)())state->text_revision_exhausted=true;
        else if(!state->text_revision_exhausted)++state->text_revision;
#endif
        // A single committed edit cannot affect rows before its paragraph.
        // Reuse only that verified prefix. IME projections and external
        // revisions are separate snapshots even at the same revision number.
        auto& cache = state->wraps;
        if (wrapping(*state) && edits.size() == 1 && !cache.points.empty() && !cache.composing &&
            edits.front().before_revision == cache.revision) {
            auto current = state->session->view();
            auto mark = state->session->marked();
            if (current && mark && !*mark && (*current)->revision() == edits.front().revision) {
                auto changed = code_line_at(**current, edits.front().removed.location);
                if (changed) {
                    while (cache.points.size() > 1 && cache.points.back().line >= *changed)
                        cache.points.pop_back();
                    cache.source = *current;
                    cache.revision = (*current)->revision();
                }
            }
        }
        if (reveal_caret) if (auto visible = reveal(*state); !visible) return visible;
        if (auto r=state->root.notify_text_input_changed(text_changed); !r) return r;
        if (auto r=state->root.request_repaint(); !r) return r;
        auto after = state->session->selection(); if (!after) return std::unexpected(convert(after.error()));
        {
            state->dispatching=true; struct Reset final { bool& value; ~Reset(){value=false;} } reset{state->dispatching};
            for (const auto& edit : edits) {
                if (state->callbacks.edited) { auto callback = state->callbacks.edited; callback(edit); }
                if (!state->root.snapshot()) return {};
            }
            if (*after != before && state->callbacks.selection_changed) { auto callback = state->callbacks.selection_changed; callback(*after); }
        }
        if (state->draining || (!state->pending_appearance && !state->pending_refresh) || !state->root.snapshot()) return {};
        const bool handling=state->handling; state->handling=false; state->draining=true;
        struct DrainReset final { State& state; bool handling; ~DrainReset(){state.handling=handling;state.draining=false;} } reset{*state,handling};
        for (unsigned pass=0; pass<8 && (state->pending_appearance || state->pending_refresh); ++pass) {
            auto appearance=std::exchange(state->pending_appearance,std::nullopt);
            const bool refresh=std::exchange(state->pending_refresh,false);
            if (appearance) if (auto r=BasicNativeCodeEditor(state).set_appearance(std::move(*appearance)); !r) return r;
            if (refresh) if (auto r=BasicNativeCodeEditor(state).sync_source(); !r) return r;
            if (!state->root.snapshot()) return {};
        }
        if (state->pending_appearance || state->pending_refresh) return ii::core::fail(ii::core::ErrorCode::busy,"Code editor updates did not settle");
        return {};
    }
    // Native counts take precedence. Backends without counts use the same
    // logical-pixel tolerance and seconds as ordinary text fields. Windows
    // reports a fresh single press after WM_LBUTTONDBLCLK.
    static constexpr double click_distance = 4, click_interval = .5;
    [[nodiscard]] static Click begin_click(const Click& previous, const WidgetInput& event) noexcept {
        if (event.shift || (event.buttons & ~1u)) return {};
        const auto& point = *event.local_position;
        const bool consecutive = previous.released && !previous.moved && previous.device == event.device &&
            (event.device == PointerDevice::touch || previous.device_id == event.device_id) &&
            std::hypot(point.x - previous.x, point.y - previous.y) <= click_distance &&
            previous.time > 0 && event.timestamp >= previous.time && event.timestamp - previous.time <= click_interval;
        unsigned count = event.native_click_count;
        if (!count) count = consecutive && previous.count < 3 ? previous.count + 1 : 1;
#if defined(_WIN32)
        else if (count == 1 && consecutive && previous.count == 2) count = 3;
#endif
        return Click{event.timestamp, point.x, point.y, event.device, event.device_id, count};
    }

    // Resolve before publishing gesture state so failed reads cannot leave a
    // partially selected range. Dragging across the original unit reverses
    // the anchor. A stationary release keeps the complete initial selection.
    [[nodiscard]] static core::Result<bool> select_pointer(State& state, const WidgetInput& event, CodeSelection before) {
        const bool down = event.kind == WidgetInputKind::pointer_down;
        auto click = down ? begin_click(state.click, event) : state.click;
        const auto& point = *event.local_position;
        const auto unit = click.count == 2 ? TextSelectionUnit::word :
                          click.count == 3 ? TextSelectionUnit::sentence : TextSelectionUnit::caret;
        if (!down && std::hypot(point.x - click.x, point.y - click.y) > click_distance) click.moved = true;
        click.released = event.kind == WidgetInputKind::pointer_up;
        CodeSelection next = before;
        if (down || unit == TextSelectionUnit::caret || click.moved) {
            auto hit = pointer_hit(state, point.x, point.y, unit);
            if (!hit) return std::unexpected(hit.error());
            if (down) click.origin = *hit;
            if (unit == TextSelectionUnit::caret)
                next = {down && !event.shift ? hit->first : before.anchor, hit->last};
            else if (hit->first < click.origin.first)
                next = {click.origin.last, hit->first};
            else
                next = {click.origin.first, (std::max)(click.origin.last, hit->last)};
        }
        auto result = state.session->set_selection(next.anchor, next.caret);
        if (!result) return std::unexpected(convert(result.error()));
        state.click = click;
        state.dragging = !click.released;
        return *result;
    }

    // Up/down follow the adjacent shaped row, including within a paragraph.
    // Preserve the anchor for Shift. At a soft edge the shared UTF-16 offset
    // belongs to the following row, so keep a short-row hit inside its text.
    static core::Result<bool> move_visual(State& state, bool down, bool extend) {
        auto selected = state.session->selection();
        if (!selected) return std::unexpected(convert(selected.error()));
        auto current = wrapped(state, 0, 1, selected->caret);
        if (!current) return std::unexpected(current.error());
        if (current->lines.empty()) return false;
        const auto& from = current->lines.front();
        if (!down && from.row == 0) return false;
        auto next = wrapped(state, down ? from.row + 1 : from.row - 1, 1);
        if (!next) return std::unexpected(next.error());
        if (next->lines.empty()) return false;
        const auto& to = next->lines.front();
        auto x = from.text.caret((std::min)(selected->caret, from.line.visible_end) - from.line.visible_start);
        if (!x) return std::unexpected(x.error());
        auto hit = to.text.hit_test(*x);
        if (!hit) return std::unexpected(hit.error());
        if (to.line.clipped_after && *hit == to.line.visible_end - to.line.visible_start)
            *hit = to.text.index().previous_grapheme(*hit);
        const auto offset = to.line.visible_start + *hit;
        auto moved = state.session->set_selection(extend ? selected->anchor : offset, offset);
        if (!moved) return std::unexpected(convert(moved.error()));
        return *moved;
    }

    [[nodiscard]] static ii::core::Result<bool> input(const std::shared_ptr<State>& state, const ii::gui::WidgetInput& event) {
        using Kind=ii::gui::WidgetInputKind; using Key=ii::gui::WidgetKey;
        if (auto checked=ready(state,true); !checked) return std::unexpected(checked.error());
        UpdateGuard guard(state);if (!state->input.appearance.enabled) return false;
        try {
            state->handling = true; struct Reset final { bool& value; ~Reset() { value=false; } } reset{state->handling};
#if defined(IIGUI_TEXT_CHANGE_SCOPE_API)
            const bool edits_text=event.kind==Kind::text||event.kind==Kind::composition||event.kind==Kind::text_surrounding_delete||
                (event.kind==Kind::key_down&&(event.key==Key::backspace||event.key==Key::delete_forward||event.key==Key::cut||
                  event.key==Key::undo||event.key==Key::redo||event.key==Key::enter));
            const bool changes_selection=edits_text||event.kind==Kind::text_selection||event.kind==Kind::commit_composition||
                event.kind==Kind::text_composition_region||event.kind==Kind::pointer_down||
                (state->dragging&&(event.kind==Kind::pointer_move||event.kind==Kind::pointer_up))||event.kind==Kind::key_down;
            std::optional<ii::gui::TextInputChange> notice;
            if(changes_selection){
                auto started=state->root.begin_text_input_change(edits_text,event.text_service);if(!started)return std::unexpected(started.error());
                notice.emplace(std::move(*started));if(auto live=state->root.snapshot();!live)return std::unexpected(live.error());
            }
#endif
            auto before = state->session->selection(); if (!before) return std::unexpected(convert(before.error()));
            std::vector<CodeDocumentChange> edits; bool changed = false, text_changed = false;
            bool reveal_caret = true;
            if (event.kind == Kind::key_down || event.kind == Kind::text || event.kind == Kind::composition ||
                event.kind == Kind::scroll) state->click = {};
            const auto commit = [&]() -> ii::core::Result<void> {
                auto result=state->session->commit_composition(); if (!result) return std::unexpected(convert(result.error()));
                if (*result) { if ((**result).revision != (**result).before_revision) edits.push_back(**result);
                    changed=true; text_changed=true; } return {};
            };
#if defined(IIGUI_TEXT_SELECTION_API)
            if(event.kind==Kind::text_selection){
                if(!event.replacement_range||event.replacement_range->length>(std::numeric_limits<std::size_t>::max)()-event.replacement_range->location)
                    return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Text selection requires a valid UTF-16 range");
                const auto range=*event.replacement_range;
                auto anchor=range.location,caret=range.location+range.length;
#if defined(IIGUI_DIRECTIONAL_TEXT_SELECTION_API)
                if(event.selection_reversed)std::swap(anchor,caret);
#endif
                auto result=state->session->set_input_selection(anchor,caret);
                if(!result)return std::unexpected(convert(result.error()));changed=*result;
            } else
#endif
#if defined(IIGUI_TEXT_COMPOSITION_REGION_API)
            if(event.kind==Kind::text_composition_region){
                if(!state->session->editable())return true;
                if(!event.replacement_range)return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Composition region requires a UTF-16 range");
                const auto range=*event.replacement_range;
                auto result=state->session->set_input_composition_region({range.location,range.length});
                if(!result)return std::unexpected(convert(result.error()));
                if(result->committed&&result->committed->revision!=result->committed->before_revision)edits.push_back(*result->committed);
                changed=result->updated;
            } else
#endif
#if defined(IIGUI_TEXT_SURROUNDING_DELETE_API)
            if(event.kind==Kind::text_surrounding_delete){
                if(!state->session->editable())return true;
                if(!event.replacement_range)return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Surrounding deletion requires a UTF-16 range");
                const auto range=*event.replacement_range;
                auto result=state->session->erase_input_surrounding({range.location,range.length});
                if(!result)return std::unexpected(convert(result.error()));
                if(result->committed&&result->committed->revision!=result->committed->before_revision)edits.push_back(*result->committed);
                changed=result->updated;text_changed=changed;
            } else
#endif
            if (event.kind == Kind::composition) {
                if (!state->session->editable()) return true;
                const auto replacement = event.replacement_range ? std::optional<CodeDocumentRange>{{event.replacement_range->location,event.replacement_range->length}} : std::nullopt;
                const auto selected = event.composition_selection ? std::optional<CodeDocumentRange>{{event.composition_selection->location,event.composition_selection->length}} : std::nullopt;
#if defined(IIGUI_TEXT_COMPOSITION_PRESENTATION_API)
                const bool hidden=event.composition_cursor_hidden,reversed=event.selection_reversed;
#else
                constexpr bool hidden=false,reversed=false;
#endif
                auto result=
#if defined(IIGUI_TEXT_REPLACEMENT_CURSOR_API)
                    event.text_cursor_offset?state->session->set_input_composition(event.text,replacement,*event.text_cursor_offset):
#endif
                    state->session->set_composition(event.text,replacement,selected,{},reversed);
                if (!result) return std::unexpected(convert(result.error()));
                auto marked=state->session->marked();if(!marked)return std::unexpected(convert(marked.error()));
                const bool next_hidden=hidden&&bool(*marked);
                changed=*result||next_hidden!=state->composition_cursor_hidden;text_changed=*result;state->composition_cursor_hidden=next_hidden;
            } else if (event.kind == Kind::commit_composition) {
                if (auto result=commit(); !result) return std::unexpected(result.error());
            } else if (event.kind == Kind::text) {
                if (!state->session->editable()) return true;
                if (event.content && event.content->text.empty()) return true;
                const auto replacement = event.replacement_range ? std::optional<CodeDocumentRange>{{event.replacement_range->location,event.replacement_range->length}} : std::nullopt;
                const auto& text = event.content ? event.content->text : event.text;
                auto marked=state->session->marked(); if (!marked) return std::unexpected(convert(marked.error()));
                auto result=
#if defined(IIGUI_TEXT_REPLACEMENT_SELECTION_API)
                    event.text_selection_after?state->session->insert_input_text_selection(text,replacement,
                        event.selection_reversed?CodeSelection{event.text_selection_after->location+event.text_selection_after->length,event.text_selection_after->location}:
                        CodeSelection{event.text_selection_after->location,event.text_selection_after->location+event.text_selection_after->length}):
#endif
#if defined(IIGUI_TEXT_REPLACEMENT_CURSOR_API)
                    event.text_cursor_offset?state->session->insert_input_text(text,replacement,*event.text_cursor_offset):
#endif
                    state->session->insert(text,replacement);
                if (!result) return std::unexpected(convert(result.error()));
                auto after=state->session->selection(); if (!after) return std::unexpected(convert(after.error()));
                const bool edited=result->revision!=result->before_revision;
                if (edited) edits.push_back(*result); changed=edited||marked->has_value()||*after!=*before; text_changed=edited||marked->has_value();
            } else if (event.kind == Kind::pointer_down || (state->dragging && (event.kind == Kind::pointer_move || event.kind == Kind::pointer_up))) {
                if (auto result=commit(); !result) return std::unexpected(result.error());
                if (!event.local_position) return ii::core::fail(ii::core::ErrorCode::invalid_argument, "Code editor needs local pointer coordinates");
                if (event.kind == Kind::pointer_down) if (auto focus=state->root.focus(); !focus) return std::unexpected(focus.error());
                auto result = select_pointer(*state, event, *before);
                if (!result) return std::unexpected(result.error());
                changed = changed || *result;
                // Keep the clicked glyph under the pointer for the next press,
                // even when the selected word or sentence ends off screen.
                reveal_caret = state->click.moved || (state->click.count != 2 && state->click.count != 3);
            } else if (event.kind == Kind::focus_lost
#if defined(IIGUI_POINTER_CANCEL_API)
                       || event.kind == Kind::pointer_cancel
#endif
            ) { state->dragging=false; state->click={}; return false;
            } else if (event.kind == Kind::scroll) {
                auto view=state->session->view(); if (!view) return std::unexpected(convert(view.error()));
                if ((*view)->line_count()>100000000) return ii::core::fail(ii::core::ErrorCode::out_of_range,"Code view exceeds the native line limit");
                const auto direction=event.device==ii::gui::PointerDevice::touch?-1.:1.;
                const auto target=std::clamp(state->scroll_y+direction*event.scroll_y,0.,1e12);
                const auto height=state->input.appearance.line_height;
                auto total=(*view)->line_count();
                if (wrapping(*state)) {
                    auto rows=wrapped(*state,std::size_t(target/height),visible_count(*state));
                    if (!rows) return std::unexpected(rows.error());
                    total=rows->frame.total_lines;
                }
                const auto maximum=(std::max)(0.,double(total)*height-area(*state).height);
                state->scroll_y=(std::min)(target,maximum);
                state->scroll_x=wrapping(*state)?0.:std::clamp(state->scroll_x+direction*event.scroll_x,0.,1e7);
                if (auto r=state->root.notify_text_input_changed(false); !r) return std::unexpected(r.error());
                if (auto r=state->root.request_repaint(); !r) return std::unexpected(r.error()); return true;
            } else if (event.kind == Kind::key_down) {
                if (auto result=commit(); !result) return std::unexpected(result.error());
                std::optional<CodeMove> move;
                if (event.key==Key::left) move=CodeMove::previous_scalar; else if (event.key==Key::right) move=CodeMove::next_scalar;
                else if (event.key==Key::up) move=CodeMove::previous_line; else if (event.key==Key::down) move=CodeMove::next_line;
                else if (event.key==Key::home) move=event.control||event.meta?CodeMove::document_start:CodeMove::line_start;
                else if (event.key==Key::end) move=event.control||event.meta?CodeMove::document_end:CodeMove::line_end;
                if (wrapping(*state) && (event.key == Key::up || event.key == Key::down)) {
                    auto result = move_visual(*state, event.key == Key::down, event.shift);
                    if (!result) return std::unexpected(result.error());
                    changed = changed || *result;
                } else if (move) { auto result=state->session->move(*move,event.shift); if (!result) return std::unexpected(convert(result.error())); changed=changed||*result; }
                else if (event.key==Key::select_all) {
                    auto view=state->session->view(); if (!view) return std::unexpected(convert(view.error()));
                    auto result=state->session->set_selection(0,(*view)->length()); if (!result) return std::unexpected(convert(result.error())); changed=changed||*result;
                } else if (event.key==Key::backspace || event.key==Key::delete_forward) {
                    if (state->session->editable()) { auto result=state->session->erase(event.key==Key::backspace?CodeErase::previous_scalar:CodeErase::next_scalar);
                        if (!result) return std::unexpected(convert(result.error())); if (*result) { edits.push_back(**result); changed=true; text_changed=true; } }
                } else if (event.key==Key::enter && state->session->editable()) {
                    auto result=state->session->insert("\n"); if (!result) return std::unexpected(convert(result.error()));
                    if (result->revision!=result->before_revision) edits.push_back(*result); changed=true; text_changed=true;
                } else if (event.key==Key::copy || event.key==Key::cut) {
                    auto selection=state->session->selection(); auto view=state->session->view(); if (!selection) return std::unexpected(convert(selection.error()));
                    if (!view) return std::unexpected(convert(view.error())); const auto range=selection->range();
                    if (range.length) {
                        auto text=read_range(**view,range); if (!text) return std::unexpected(convert(text.error()));
                        auto copied=state->clipboard.write?state->clipboard.write(std::move(*text)):ii::gui::write_clipboard({.text=std::move(*text)});
                        if (!copied) return std::unexpected(copied.error());
                        if (event.key==Key::cut && state->session->editable()) { auto result=state->session->insert({});
                            if (!result) return std::unexpected(convert(result.error()));
                            if (result->revision!=result->before_revision) edits.push_back(*result); changed=true; text_changed=true; }
                    }
                } else { if (changed) { if (auto r=publish(state,*before,text_changed,edits); !r) return std::unexpected(r.error()); } return false; }
            } else return false;
            if (changed) if (auto result=publish(state,*before,text_changed,edits,reveal_caret); !result) return std::unexpected(result.error());
            return true;
        } catch (...) { return ii::core::fail(ii::core::ErrorCode::failed, "Code editor input failed", std::current_exception()); }
    }
public:
    [[nodiscard]] static ii::core::Result<BasicNativeCodeEditor> create(ii::gui::WidgetBuilder& builder, ii::gui::Widget parent,
            std::string_view id, CodeEditorInput input, NativeCodeEditorCallbacks callbacks = {}, NativeCodeEditorClipboard clipboard = {}) {
        if (!valid(input)) return ii::core::fail(ii::core::ErrorCode::invalid_argument, "Invalid code editor input");
        try {
            auto session=CodeEditorSession::create(input.source,input.editor); if (!session) return std::unexpected(convert(session.error()));
            auto appearance=builder.appearance(); if (!appearance) return std::unexpected(appearance.error());
            auto state=std::make_shared<State>(std::move(input),std::move(*session),std::move(callbacks),std::move(clipboard),appearance->font_family);
            auto root=builder.absolute_stack(parent,id,state->extent); if (!root) return std::unexpected(root.error()); state->root=*root;
            std::weak_ptr<State> weak=state;
            if (auto r=root->set_input_handler([state](const auto& event){return BasicNativeCodeEditor::input(state,event);}); !r) return std::unexpected(r.error());
            auto provider=std::make_shared<ii::gui::TextInputProvider>();
            provider->state=[weak]() -> ii::core::Result<ii::gui::TextInputState> { auto state=weak.lock(); if (!state || state->retired || !state->session) return ii::core::fail(ii::core::ErrorCode::closed,"Code editor retired"); UpdateGuard guard(state);return text_state(*state); };
            provider->read=[weak](ii::gui::TextRange range) -> ii::core::Result<ii::gui::TextContent> { auto state=weak.lock(); if (!state || state->retired || !state->session) return ii::core::fail(ii::core::ErrorCode::closed,"Code editor retired");
                UpdateGuard guard(state);auto view=state->session->view(); if (!view) return std::unexpected(convert(view.error())); auto text=(*view)->read({range.location,range.length},4*1024*1024);
                if (!text) return std::unexpected(convert(text.error())); return ii::gui::TextContent{range,std::move(*text)}; };
            provider->position=[weak](double x,double y) -> ii::core::Result<std::size_t> { auto state=weak.lock(); if (!state || state->retired || !state->session) return ii::core::fail(ii::core::ErrorCode::closed,"Code editor retired"); UpdateGuard guard(state);return position(*state,x,y); };
            provider->focus_changed=[weak](bool focused) -> ii::core::Result<void> { auto state=weak.lock(); if (!state || state->retired || !state->session || focused) return {};
                UpdateGuard guard(state);auto marked=state->session->marked(); if (!marked) return std::unexpected(convert(marked.error())); if (!*marked) return {};
                auto result=BasicNativeCodeEditor::input(state,ii::gui::WidgetInput{.kind=ii::gui::WidgetInputKind::commit_composition}); if (!result) return std::unexpected(result.error()); return {}; };
            if (auto r=root->set_text_input_provider(std::move(provider)); !r) return std::unexpected(r.error());
#if defined(IIGUI_TEXT_GEOMETRY_API)
            if(auto r=root->set_text_geometry_provider([weak](ii::gui::TextRange range)->ii::core::Result<ii::gui::TextInputGeometry>{auto state=weak.lock();
                if(!state||state->retired||!state->session)return ii::core::fail(ii::core::ErrorCode::closed,"Code editor retired");UpdateGuard guard(state);return text_geometry(*state,range);});!r)return std::unexpected(r.error());
#endif
            if (auto r=root->set_accessibility_name(state->input.appearance.accessibility_name); !r) return std::unexpected(r.error());
            if (auto r=root->set_enabled(state->input.appearance.enabled); !r) return std::unexpected(r.error());
            if (auto r=root->set_layout_handler([weak](ii::gui::Rect rect){ if (auto state=weak.lock()) state->extent={rect.width,rect.height}; }); !r) return std::unexpected(r.error());
            if (auto r=root->set_paint_handler([state](const auto& value){return paint(state,value);}); !r) return std::unexpected(r.error());
            if (auto r=builder.on_retire([weak]{if(auto state=weak.lock()){state->retired=true;if(state->updates==0)release(state);}});!r)return std::unexpected(r.error());
            return BasicNativeCodeEditor(std::move(state));
        } catch (...) { return ii::core::fail(ii::core::ErrorCode::failed, "Code editor construction failed", std::current_exception()); }
    }
    [[nodiscard]] ii::gui::Widget root() const { return state_->root; }
    [[nodiscard]] ii::core::Result<NativeCodeEditorSnapshot> snapshot() const {
        if (auto r=ready(state_); !r) return std::unexpected(r.error()); UpdateGuard guard(state_);
        auto view=state_->session->view(); auto selected=state_->session->selection(); auto marked=state_->session->marked();
        if (!view) return std::unexpected(convert(view.error())); if (!selected) return std::unexpected(convert(selected.error()));
        if (!marked) return std::unexpected(convert(marked.error()));
        return NativeCodeEditorSnapshot{(*view)->revision(),*selected,*marked,state_->scroll_x,state_->scroll_y,state_->first_column};
    }
    [[nodiscard]] ii::core::Result<CodeViewportFrame> frame() const {
        if (auto r=ready(state_); !r) return std::unexpected(r.error()); UpdateGuard guard(state_);
        if (!wrapping(*state_)) return viewport(*state_);
        auto visible = layout(*state_);
        if (!visible) return std::unexpected(visible.error());
        auto source = state_->session->view();
        if (!source) return std::unexpected(convert(source.error()));
        visible->frame.total_lines = (*source)->line_count();
        for (auto& row : visible->lines) visible->frame.lines.push_back(std::move(row.line));
        return std::move(visible->frame);
    }
    [[nodiscard]] ii::core::Result<CodeEditorAppearance> appearance() const {
        if (auto r=ready(state_); !r) return std::unexpected(r.error()); UpdateGuard guard(state_); return state_->input.appearance;
    }
    [[nodiscard]] ii::core::Result<void> set_appearance(CodeEditorAppearance value) const {
        if (auto r=ready(state_); !r) return r; UpdateGuard guard(state_);
        auto candidate=state_->input; candidate.appearance=value;
        if (!valid(candidate)) return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Invalid code editor appearance");
        if (state_->handling) {
            if (!state_->dispatching) return ii::core::fail(ii::core::ErrorCode::busy,"Code editor is handling an input");
            state_->pending_appearance=std::move(value); return {};
        }
        if (value == state_->input.appearance) return {};
        auto marked=state_->session->marked(); if (!marked) return std::unexpected(convert(marked.error()));
        if (*marked && !value.enabled) return ii::core::fail(ii::core::ErrorCode::busy,"Commit or cancel composition before disabling the code editor");
        try {
            state_->handling=true; struct Reset final { bool& value; ~Reset(){value=false;} } reset{state_->handling};
            const auto previous=state_->input.appearance; const auto old_extent=state_->extent;
            state_->input.appearance=value;
            if (value.width != previous.width || value.height != previous.height)
                state_->extent={value.width,value.height};
            const auto rollback=[&] { state_->input.appearance=previous; state_->extent=old_extent;
                (void)state_->root.set_extent({previous.width,previous.height}); (void)state_->root.set_enabled(previous.enabled);
                (void)state_->root.set_accessibility_name(previous.accessibility_name); };
            if (auto r=state_->root.set_extent({value.width,value.height}); !r) { rollback(); return r; }
            if (auto r=state_->root.set_enabled(value.enabled); !r) { rollback(); return r; }
            if (auto r=state_->root.set_accessibility_name(value.accessibility_name); !r) { rollback(); return r; }
            if (auto r=reveal(*state_); !r) { rollback(); return r; }
            if (auto r=state_->root.notify_text_input_changed(false); !r) { rollback(); return r; }
            if (auto r=state_->root.request_repaint(); !r) { rollback(); return r; } return {};
        } catch (...) { return ii::core::fail(ii::core::ErrorCode::failed,"Code editor appearance failed",std::current_exception()); }
    }
    [[nodiscard]] ii::core::Result<void> set_selection(std::size_t anchor, std::size_t caret) const {
        if (auto r=ready(state_,true); !r) return r; UpdateGuard guard(state_);
        try { state_->handling=true; struct Reset final { bool& value; ~Reset(){value=false;} } reset{state_->handling};
            auto before=state_->session->selection(); if (!before) return std::unexpected(convert(before.error()));
#if defined(IIGUI_TEXT_CHANGE_SCOPE_API)
            auto started=state_->root.begin_text_input_change(false);if(!started)return std::unexpected(started.error());auto notice=std::move(*started);
            if(auto live=state_->root.snapshot();!live)return std::unexpected(live.error());
#endif
            auto result=state_->session->set_selection(anchor,caret); if (!result) return std::unexpected(convert(result.error()));
            if (*result) return publish(state_,*before,false); return {};
        } catch (...) { return ii::core::fail(ii::core::ErrorCode::failed,"Code selection failed",std::current_exception()); }
    }
    [[nodiscard]] ii::core::Result<void> insert(std::string text) const {
        if (auto r=ready(state_,true); !r) return r; UpdateGuard guard(state_);
        try { state_->handling=true; struct Reset final { bool& value; ~Reset(){value=false;} } reset{state_->handling};
            auto before=state_->session->selection(); if (!before) return std::unexpected(convert(before.error()));
#if defined(IIGUI_TEXT_CHANGE_SCOPE_API)
            auto started=state_->root.begin_text_input_change(true);if(!started)return std::unexpected(started.error());auto notice=std::move(*started);
            if(auto live=state_->root.snapshot();!live)return std::unexpected(live.error());
#endif
            auto marked=state_->session->marked(); if (!marked) return std::unexpected(convert(marked.error()));
            auto result=state_->session->insert(std::move(text)); if (!result) return std::unexpected(convert(result.error()));
            auto after=state_->session->selection(); if (!after) return std::unexpected(convert(after.error()));
            const bool edited=result->revision!=result->before_revision;
            if (!edited && !marked->has_value() && *after==*before) return {};
            return publish(state_,*before,edited||marked->has_value(),edited?std::vector<CodeDocumentChange>{*result}:std::vector<CodeDocumentChange>{});
        } catch (...) { return ii::core::fail(ii::core::ErrorCode::failed,"Code insertion failed",std::current_exception()); }
    }
    [[nodiscard]] ii::core::Result<void> refresh() const {
        if (auto r=ready(state_,true); !r) return r; UpdateGuard guard(state_);
        try { state_->handling=true; struct Reset final { bool& value; ~Reset(){value=false;} } reset{state_->handling};
            auto before=state_->session->selection(); if (!before) return std::unexpected(convert(before.error()));
#if defined(IIGUI_TEXT_CHANGE_SCOPE_API)
            auto started=state_->root.begin_text_input_change(true);if(!started)return std::unexpected(started.error());auto notice=std::move(*started);
            if(auto live=state_->root.snapshot();!live)return std::unexpected(live.error());
#endif
            auto result=state_->session->refresh(); if (!result) return std::unexpected(convert(result.error()));
            if (*result) {
                state_->click = {};
                state_->dragging = false;
                return publish(state_,*before,true);
            }
            return {};
        } catch (...) { return ii::core::fail(ii::core::ErrorCode::failed,"Code refresh failed",std::current_exception()); }
    }
    // An observer may echo the revision emitted by this view during its edit
    // callback; that confirmation is a no-op even while the callback is active.
    [[nodiscard]] ii::core::Result<void> sync_source() const {
        if (auto r=ready(state_); !r) return r; UpdateGuard guard(state_);
        auto latest=state_->input.source->snapshot(); auto current=state_->session->view();
        if (!latest) return std::unexpected(convert(latest.error()));
        if (!current) return std::unexpected(convert(current.error()));
        if (!*latest) return ii::core::fail(ii::core::ErrorCode::invalid_argument,"Code source returned no snapshot");
        if ((*latest)->revision()==(*current)->revision()) return {};
        if (state_->handling && state_->dispatching) { state_->pending_refresh=true; return {}; }
        return refresh();
    }
    [[nodiscard]] ii::core::Result<void> scroll_to_line(std::size_t line) const {
        if (auto r=ready(state_,true); !r) return r; UpdateGuard guard(state_);
        auto view=state_->session->view(); if (!view) return std::unexpected(convert(view.error()));
        if ((*view)->line_count()>100000000) return ii::core::fail(ii::core::ErrorCode::out_of_range,"Code view exceeds the native line limit");
        if (line>=(*view)->line_count()) return ii::core::fail(ii::core::ErrorCode::out_of_range,"Code line does not exist");
        const auto height=state_->input.appearance.line_height;
        auto total=(*view)->line_count();
        if (wrapping(*state_)) {
            auto offset=(*view)->line_start(line);
            if (!offset) return std::unexpected(convert(offset.error()));
            auto first=visual_row(*state_,*offset);
            if (!first) return std::unexpected(first.error());
            line=*first;
            auto rows=wrapped(*state_,line,visible_count(*state_));
            if (!rows) return std::unexpected(rows.error());
            total=rows->frame.total_lines;
        }
        const auto maximum=(std::max)(0.,double(total)*height-area(*state_).height);
        state_->scroll_y=(std::min)(double(line)*height,maximum);
        if (auto r=state_->root.notify_text_input_changed(false); !r) return r; return state_->root.request_repaint();
    }
};

} // namespace ii::gui
