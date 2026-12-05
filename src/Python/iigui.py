"""Explicit-library Python access to iiGUI editing and presentation policies.

The caller supplies the native bridge path. No system clipboard, window or
event loop is accessed by these value-oriented operations.
"""
from __future__ import annotations

import ctypes
from dataclasses import dataclass
import os


class Error(RuntimeError):
    """A native operation rejected the request or could not complete."""


class _Bytes(ctypes.Structure):
    _fields_ = [("data", ctypes.POINTER(ctypes.c_uint8)), ("size", ctypes.c_size_t)]


class _Target(ctypes.Structure):
    _fields_ = [("id", _Bytes), ("kind", ctypes.c_int), ("focused", ctypes.c_int),
                ("actions", ctypes.c_uint32)]


class _Format(ctypes.Structure):
    _fields_ = [("mime", _Bytes), ("bytes", _Bytes)]


def _span(value, owners):
    raw = value.encode("utf-8") if isinstance(value, str) else bytes(value)
    storage = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
    owners.append(storage)
    return _Bytes(ctypes.cast(storage, ctypes.POINTER(ctypes.c_uint8)), len(raw))


def _ordinal(value, names):
    try:
        return names.index(value)
    except ValueError as error:
        raise Error("Unknown value: " + str(value)) from error


class Library:
    """Own a loaded C ABI library; the supplied path is never searched implicitly."""

    def __init__(self, path):
        self.native = ctypes.CDLL(os.fspath(path))
        self.native.iigui_editing_abi_version.argtypes = []
        self.native.iigui_editing_abi_version.restype = ctypes.c_uint32
        if self.native.iigui_editing_abi_version() != 1:
            raise ImportError("iiGUI editing bridge ABI mismatch")
        c_int_p = ctypes.POINTER(ctypes.c_int)
        c_index_p = ctypes.POINTER(ctypes.c_ssize_t)
        common = [ctypes.c_char_p, ctypes.c_size_t]
        self.native.iigui_route_edit.argtypes = [ctypes.POINTER(_Target), ctypes.c_size_t,
                                                 ctypes.c_int, c_index_p] + common
        self.native.iigui_text_action.argtypes = [ctypes.c_int, ctypes.c_uint32, ctypes.c_size_t,
            ctypes.c_size_t, _Bytes, _Bytes, c_int_p, c_int_p, ctypes.c_char_p, ctypes.c_size_t] + common
        self.native.iigui_clipboard_choose.argtypes = [_Bytes, _Bytes, _Bytes, ctypes.POINTER(_Format),
                                                        ctypes.c_size_t, c_index_p] + common
        self.native.iigui_mobile_plan.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_void_p,
            ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_void_p, c_int_p] + common
        self.native.iigui_desktop_indicator_capabilities.argtypes = [ctypes.c_int, ctypes.POINTER(ctypes.c_uint32)] + common
        for name in ("iigui_route_edit", "iigui_text_action", "iigui_clipboard_choose", "iigui_mobile_plan", "iigui_desktop_indicator_capabilities"):
            getattr(self.native, name).restype = ctypes.c_int

    def call(self, function, *arguments):
        error = ctypes.create_string_buffer(1024)
        if function(*arguments, error, len(error)):
            raise Error(error.value.decode("utf-8", "replace"))


@dataclass(frozen=True)
class EditTarget:
    id: str
    kind: str
    focused: bool
    actions: int


@dataclass(frozen=True)
class TextAction:
    kind: str
    key: str = ""
    text: str = ""
    clipboard_text: str = ""


@dataclass(frozen=True)
class ClipboardPayload:
    text: str = ""
    image_mime: str = ""
    image: bytes = b""
    formats: tuple[tuple[str, bytes], ...] = ()


@dataclass(frozen=True)
class DesktopIndicatorCapabilities:
    """Compiled backend features; an actual desktop can still reject a request."""
    icon_overlay: bool
    badge: bool
    status_icon: bool
    status_text: bool
    action_icon: bool


class DesktopMenuCapacity:
    """Read the compiled menu-tree bound without opening a desktop or window."""

    def __init__(self, library):
        """Retain the caller-supplied native library for this query's lifetime."""
        self.library = library

    def execute(self):
        """Return the host-independent bound without creating or changing a menu."""
        query = self.library.native.iigui_desktop_menu_capacity
        query.argtypes = []
        query.restype = ctypes.c_size_t
        return query()


class DesktopIndicatorPolicy:
    """Inspect a named backend without creating windows or system indicators."""

    def __init__(self, library):
        self.library = library

    def execute(self, backend):
        mask = ctypes.c_uint32()
        self.library.call(self.library.native.iigui_desktop_indicator_capabilities,
                          _ordinal(backend, ("cocoa", "win32", "x11", "wayland", "android", "uikit", "web", "none")),
                          ctypes.byref(mask))
        return DesktopIndicatorCapabilities(*(bool(mask.value & bit) for bit in (1, 2, 4, 8, 16)))


class FocusedEditTargetRouter:
    """Select the focused capable target without retaining the input sequence."""

    def __init__(self, library):
        self.library = library

    def execute(self, targets, action):
        owners = []
        targets = tuple(targets)
        native = (_Target * len(targets))(*(_Target(_span(t.id, owners),
            _ordinal(t.kind, ("text", "canvas", "other")), t.focused, t.actions) for t in targets))
        selected = ctypes.c_ssize_t(-1)
        self.library.call(self.library.native.iigui_route_edit, native, len(native),
            _ordinal(action, ("undo", "redo", "cut", "copy", "paste", "select_all")), ctypes.byref(selected))
        return None if selected.value < 0 else targets[selected.value]


class NativeTextEditActionSink:
    """Translate a focused editor snapshot to a widget event, without dispatching it."""

    def __init__(self, library):
        self.library = library

    def execute(self, action, *, focused=False, enabled=True, visible=True, blocked=False,
                read_only=False, password=False, selection_start=0, selection_length=0, editor_text="", text=""):
        if selection_start < 0 or selection_length < 0:
            raise Error("Selection coordinates cannot be negative")
        flags = sum(bit for value, bit in ((focused, 1), (enabled, 2), (visible, 4),
                                           (blocked, 8), (read_only, 16), (password, 32)) if value)
        owners = []
        kind, key = ctypes.c_int(), ctypes.c_int()
        copied = ctypes.create_string_buffer(len(editor_text.encode("utf-8")) + 1)
        self.library.call(self.library.native.iigui_text_action,
            _ordinal(action, ("undo", "redo", "cut", "copy", "paste", "select_all")), flags,
            selection_start, selection_length, _span(editor_text, owners), _span(text, owners),
            ctypes.byref(kind), ctypes.byref(key), copied, len(copied))
        if kind.value == 0:
            return None
        return TextAction("text" if kind.value == 2 else "clipboard" if kind.value == 3 else "key",
                          action if kind.value == 1 else "", text if kind.value == 2 and action == "paste" else "",
                          copied.value.decode("utf-8"))


def _clipboard(library, payload):
    owners = []
    entries = (_Format * len(payload.formats))(*(_Format(_span(mime, owners), _span(data, owners))
                                                  for mime, data in payload.formats))
    chosen = ctypes.c_ssize_t(-1)
    library.call(library.native.iigui_clipboard_choose, _span(payload.text, owners),
                 _span(payload.image_mime, owners), _span(payload.image, owners), entries,
                 len(entries), ctypes.byref(chosen))
    return chosen.value


class MultiFormatClipboardPayload:
    """Validate standard data and preserve every caller-supplied MIME representation."""

    def __init__(self, library):
        self.library = library

    def execute(self, *, text="", image_mime="", image=b"", formats=()):
        payload = ClipboardPayload(text, image_mime, bytes(image), tuple((mime, bytes(data)) for mime, data in formats))
        _clipboard(self.library, payload)
        return payload


class CanvasClipboardBridge:
    """Select application canvas data or an encoded image without decoding it."""

    def __init__(self, library):
        self.library = library

    def execute(self, payload):
        selected = _clipboard(self.library, payload)
        if selected == -1:
            return None
        if selected == -2:
            return payload.image_mime, payload.image
        return payload.formats[selected]


class MobilePresentationHostAdapter:
    """Resolve a host plan; the caller presents and retains the native handles."""

    def __init__(self, library):
        self.library = library

    def execute(self, platform, kind, *, parent, attached, busy=False, scenes=False,
                display_id=-1, ios_display=0):
        result = ctypes.c_int()
        self.library.call(self.library.native.iigui_mobile_plan,
            _ordinal(platform, ("ios", "android")),
            _ordinal(kind, ("embedded", "modal", "secondary_window", "external_display")),
            parent, attached, busy, scenes, display_id, ios_display, ctypes.byref(result))
        return ("embedded", "uikit_presenter", "uikit_scene", "android_activity_window",
                "android_external_display")[result.value]
