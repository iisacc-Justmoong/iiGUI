# Qt GUI comparison and implemented response

This audit compares the pre-0.3 iiGUI desktop text host to Qt's public GUI
contracts. Qt is a conceptual reference only: no Qt code, packages, types,
runtime, platform plugin or RHI dependency is added to iiGUI/Core/HelloGUI.
The inspected references are the official Qt 6 documentation on 2026-10-16.

Qt GUI supplies window-system integration, input/events, fonts/text, raster
painting and graphics interfaces. Qt Quick's retained scene graph is a
separate layer built above it; its batching/resource techniques are useful
references but must not be attributed to Qt GUI alone.

- Area: Platform coverage; Identified iiGUI limitation: Three desktop hosts only; Linux X11 pixel scale fixed at 1; Current source (0.3 base plus working-tree updates): Same C++23 GPU/host API and HelloGUI source on three desktops; live Xft.dpi logical scale on Linux; Remaining difference: Qt supports more targets; direct Wayland, Android, iOS and WASM GUI hosts are absent
- Area: Text quality; Identified iiGUI limitation: Windows GDI text; Linux manual UTF-8-prefix wrapping lacked shaping/fallback; Current source (0.3 base plus working-tree updates): DirectWrite/Direct2D and Pango/Cairo retained text layouts; native fallback, bidi, complex-script shaping; Remaining difference: Editable text/IME, selection on Windows/Linux, custom-control accessibility and complete input remain absent
- Area: Graphic quality; Identified iiGUI limitation: No graphics surface or GPU drawing path; Current source (0.3 base plus working-tree updates): Native sRGB GPU canvas, linear-light gradients and alpha, analytic rounded-edge AA, device-pixel sizing; Remaining difference: General paths, images/codecs, rich painting, ICC content, wide gamut/HDR and 3D/compute remain absent
- Area: Hardware/resource use; Identified iiGUI limitation: CPU text-only paint, repeated Linux measurement/repaint; Current source (0.3 base plus working-tree updates): Metal, D3D11 or Vulkan native drivers; instanced drawing; retained pipeline/attachment; equal-state suppression; Core-turn coalescing; on-demand GPU allocation; Remaining difference: No arbitrary scene graph, partial GPU damage, texture atlas, compute scheduler, threaded renderer or guaranteed device-loss recovery
- Area: Observability; Identified iiGUI limitation: No graphics/device information or pixel test path; Current source (0.3 base plus working-tree updates): Selected adapter/API, conservative hardware policy, actual storage/counters, explicit readback quality tests; Remaining difference: No Qt-vs-iiGUI benchmark or claimed general performance superiority

The desktop GPU backends deliberately match their platforms' broadly available
native interfaces. Metal is the maintained Apple path. D3D11 provides mature
native Windows support with flip-model presentation; adding D3D12 command
management is not required for this small instanced UI workload. The current
source uses Vulkan as the common fallback and the Linux default, with checked-in
SPIR-V and explicit swapchain/fence/semaphore ownership. The narrow
NativeCanvas boundary allows each implementation to be replaced without native
types entering the public API. New hardware capabilities should be added when
concrete drawing requirements justify them.

This is a real graphics/resource extension, not a claim that iiGUI replaces
all of Qt GUI or Qt Quick. It closes the absence of a GPU path and modern text
layout on the existing desktop scope. Windows/Linux executable and shader
execution must be confirmed on those desktops; cross compilation alone does
not establish image quality, DPI behavior or driver compatibility.

## Primary references

- [Qt GUI overview](https://doc.qt.io/qt-6/qtgui-overview.html)
- [Qt supported platforms](https://doc.qt.io/qt-6/supported-platforms.html)
- [Qt high DPI](https://doc.qt.io/qt-6/highdpi.html)
- [Qt GUI RHI window example](https://doc.qt.io/qt-6/qtgui-rhiwindow-example.html)
- [Qt Quick scene graph](https://doc.qt.io/qt-6/qtquick-visualcanvas-scenegraph.html)
- [Qt backing store](https://doc.qt.io/qt-6/qbackingstore.html)
- [Apple CAMetalLayer](https://developer.apple.com/documentation/quartzcore/cametallayer)
- [Direct2D resource/render targets](https://learn.microsoft.com/en-us/windows/win32/direct2d/render-targets-overview)
- [DXGI sRGB resource/view conversion](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/converting-data-color-space)
- [Pango architecture](https://www.gtk.org/docs/architecture/pango/)
- [OpenGL ES 3 specification](https://registry.khronos.org/OpenGL/specs/es/3.0/es_spec_3.0.pdf)
