"""Exercise Python against the same native editing and clipboard contracts."""
import os

import iigui


def run():
    library = iigui.Library(os.environ["IIGUI_PYTHON_LIBRARY"])
    assert iigui.DesktopMenuCapacity(library).execute() == 4096
    indicators = iigui.DesktopIndicatorPolicy(library)
    assert indicators.execute("cocoa").status_text
    assert indicators.execute("win32").status_icon
    assert indicators.execute("win32").icon_overlay
    assert indicators.execute("win32").badge
    assert not indicators.execute("wayland").status_icon
    router = iigui.FocusedEditTargetRouter(library)
    targets = [iigui.EditTarget("canvas", "canvas", False, 63),
               iigui.EditTarget("editor", "text", True, 63)]
    assert router.execute(targets, "copy").id == "editor"
    targets[1] = iigui.EditTarget("editor", "text", True, 0)
    assert router.execute(targets, "copy") is None
    sink = iigui.NativeTextEditActionSink(library)
    event = sink.execute("paste", focused=True, text="한글")
    assert event and event.kind == "text" and event.text == "한글"
    event = sink.execute("copy", focused=True, editor_text="A😀B", selection_length=3)
    assert event and event.kind == "clipboard" and event.clipboard_text == "A😀"
    assert sink.execute("copy", focused=True, password=True, selection_length=3) is None
    builder = iigui.MultiFormatClipboardPayload(library)
    payload = builder.execute(text="sample", image_mime="image/png", image=b"png",
                              formats=[("application/vnd.iisacc.canvas", b"native")])
    bridge = iigui.CanvasClipboardBridge(library)
    assert bridge.execute(payload) == ("application/vnd.iisacc.canvas", b"native")
    assert bridge.execute(builder.execute(image_mime="image/png", image=b"png")) == ("image/png", b"png")
    try:
        builder.execute(formats=[("bad mime", b"x")])
    except iigui.Error:
        pass
    else:
        raise AssertionError("An invalid MIME type was accepted")
    adapter = iigui.MobilePresentationHostAdapter(library)
    assert adapter.execute("android", "external_display", parent=1, attached=True, display_id=2) == "android_external_display"
    try:
        adapter.execute("ios", "modal", parent=1, attached=True, busy=True)
    except iigui.Error:
        pass
    else:
        raise AssertionError("A busy presenter was accepted")


if __name__ == "__main__":
    run()
