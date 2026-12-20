# Self-rendered C++ widgets

Native color state and six own-rendered domains are documented in [Colors.md](Colors.md).
Fixed authored layout, image-backed controls and focus-loss commits are documented
in [Composition.md](Composition.md).

The widget implementation now follows the explicit requirement that iiGUI owns
rendering. Earlier AppKit-widget validation records describe the superseded
implementation. Cocoa controls are no longer used for mounted widgets or legacy
Host text content on macOS.

`WidgetState.cpp` owns C++ nodes, logical layout, measurement caches, geometry,
hit testing, capture, hover/press, focus order, checked/radio state, numeric values,
UTF-8 editing and action dispatch. It produces CanvasFrame panels, text and images.
The existing native GPU renderer presents them: Metal on macOS, with the existing
Vulkan fallback. Native text shaping/rasterization is a font service, not a widget.

`NativeWidgetsMac.mm` now contains one NSView input/presentation surface per tree
and virtual NSAccessibilityElement peers. It creates no NSButton, NSTextField,
NSStackView, NSControl or NSLayoutConstraint. Cocoa translates pointer/key events
and committed/preedit IME text; iiGUI targets widgets and implements their behavior.
The platform adapter handles window coordinates and reports virtual widget
geometry/roles/actions to accessibility tools. No C++ widget corresponds to an OS
control object. The legacy `native_class` snapshot field reports `iiGUI.Label`,
`iiGUI.Button`, etc.; `renderer` is explicitly `iiGUI`.

Current primitives include vertical/horizontal/overlay stacks, spacers, labels,
five button tones, checkboxes, radio groups, switches, basic text inputs, sliders
and interval progress, icon/help/dropdown button visuals and icon-bearing tabs.
TabBar uses equal-width children, single selection, disabled-tab reconciliation,
and focus-only Left/Right/Home/End navigation; activation changes selection.
ComboBox is a 97×20 clickable field with an 18×18 stepper indicator, not an
implicitly constructed menu. Stepper emits +1/-1 from its clicked half or an
explicit direction; it does not own a numeric value or run a repeat timer.
Single-arrow controls ignore the opposite direction. Up/Down keys emit once per
key event, and virtual increment/decrement accessibility actions use the same
C++ dispatch. Enter/Space and pointer activation dispatch pressed, released,
clicked, then stepped. Outside release omits the click; disabling, Escape,
focus loss and moving focus cancel capture once. A release callback may unmount
its generation without a stale click following it.
`SegmentedControl`은 독립적인 자식 동작을 유지하는 가로 또는 세로 컨테이너다.
기본 프레임은 바깥 패딩과 테두리가 없고 자식 간 간격은 2이다. 둥근 사각형의
기본 반경은 버튼과 같은 8이며, 원통형은 이용 가능한 짧은 변의 절반을 쓴다.
표면 색상은 호출자가 제공한다. LVUI는 `Panel/subSurface` 토큰을 전달한다. 따라서 표면은
세그먼트 버튼의 전체 크기에 맞는다. 목록 항목에 포함된 기본 세그먼트도 같다.
가로·세로 패딩, 간격, 불투명 배경과 테두리, 둥근 사각형·원통형 및 무테 톤
전파를 지원한다. 생성 시 `SegmentedOptions::vertical`을 설정하면 자식을 세로로
배치한다. 선택 상태를 자동으로 만들지 않으며 자식 수에 고정 상한은 없다.
LVRS 디자인은 2~15개 변형을 제공한다. 자식 버튼의 `checkable`·`checked` 상태는 원래 톤을 유지하며 앱 악센트 기반 Selected 배경을 그린다.
macOS arm64 헤드리스 검사에서 가로·세로 2~15개 배치와 명시적 패딩·테두리,
LVUI 생성 뷰와의 결합을 확인했다. 운영체제 창을 띄우지는 않았다.
Self-rendered [menus](Menus.md) add popup ownership, regular/context rows and
dividers, context binding, scrolling, placement, input capture and focus return.
[Popovers](Popovers.md) mount ordinary native C++ widget content in the same GPU
overlay path, with modal/nonmodal input, close policies and retained content.
An explicit [activation factory](PopupContent.md) can instead build/retire a
generation of C++ content per open while reusing the same native GPU surface.
The disabled tone remains effectively disabled when `set_enabled(true)` is called;
the Boolean setter cannot bypass the authored tone contract. The borderless
Stepper pressed surface uses LVRS's opaque accent-muted mix.
Mutations and input require the UI owner; stale handles
cannot affect a successor tree. Unchanged text skips mutation/layout invalidation;
layout caches intrinsic metrics, redraw requests coalesce on the OS surface, and
identical GPU scenes reuse retained attachments.
Foreground textures are keyed by immutable image identity, text, geometry and scale;
panel-only hover/background changes do not reshape text, rasterize icons or upload
their pixels. `foreground_rasterizations` and `foreground_texture_bytes` expose
actual work and active texture storage. See [Images and layers](Images.md).
An empty Host allocates no widget surface or GPU renderer. Explicit text content,
widget mounting or canvas submission creates presentation resources on demand.
Font snapshots report the resolved native family after bundle-font registration.
Applications and games can opt into the same Core frame loop with a native
[display-synchronized source](DisplayFrames.md); duration timers remain independent.

Tests reject OS controls/layout in the actual content tree, deliver actual Cocoa
mouse/key events through the surface, activate virtual accessibility peers, and
read GPU pixels for primary/disabled LVRS states. They also cover capture cancel,
keyboard focus, scalar-safe UTF-8 deletion, IME preedit vs commit, radio exclusion,
range clamping and unchanged-scene reuse.
Value mutation rejects labels/buttons; inputs report virtual focus and editable
values. Some OS accessibility clients still report read-only virtual peers as
writable because of the shared value-setter bridge; that metadata discrepancy
remains to be corrected. The single input surface handles Command-V and Cocoa
paste commands without creating a native field editor or OS text control.

This supersedes the previous claim that native OS controls are the widget backend.
Full LVRS parity remains in progress in `LVRS/catalog/native/parity.json`. The OS
input/presentation adapter currently supports macOS; Windows/Linux mounting still
returns unsupported. Full IME replacement ranges, pointer text selection, clipboard
and advanced input contracts remain incomplete. Self-rendering does not imply
those remaining behaviors have already been implemented.

## 색상 범위 위젯

`NativeColorRange`는 하나의 색상 띠에서 원형 색조 범위의 안쪽 시작·끝과 바깥
페더 시작·끝을 조작하는 자체 렌더링 위젯이다. 중심은 0 이상 360 미만의 각도이며
네 경계는 중심에 대한 -180~180도의 순서 있는 오프셋이다. 트랙을 끌면 네 경계를
함께 이동하고 0°와 360° 사이를 이어서 순환한다. 경계는 이웃을 넘어가지 않는다.
입력 영역이 겹치면 가장 가까운 경계를 선택하고 정확히 겹친 경계는 끌기 방향에
따라 분리한다. 이후 키보드 초점도 실제로 조작한 경계를 따른다.

호출자는 불변 `RasterImage` 스펙트럼과 색상·기하 설정, 사용자 변경 콜백을
제공한다. iiGUI는 그리기·포인터 캡처·키보드 입력·초점·접근성 슬라이더와
위젯 세대의 수명을 소유한다. 중앙과 네 경계는 독립 접근성 값으로 제공하며
방향 키는 1도씩 이동한다. 프로그램 설정은 사용자 콜백을 발생시키지 않고 잘못된
설정은 이전 상태를 보존한다. 비활성 또는 퇴역한 위젯은 입력을 거부한다.
선택 범위와 페더의 별도 음영은 아직 그리지 않는다.

macOS의 헤드리스 모델·위젯 검사에서 원형 경계, 겹친 손잡이, 포인터와 키보드,
접근성 값 변경, 비활성화 및 퇴역을 검사하였다. 실제 운영체제 스크린 리더,
GPU 픽셀과 다른 운영체제에서의 화면 표시는 검사하지 않았다.

---
수정: Codex (GPT-6) · 2026-12-20 20:04 KST · 색상 범위 위젯의 입력·접근성·수명 계약과 검증 범위를 추가한다.

## 작성·변경 기록

- 변경: Codex | 2026-12-20T20:04:01+09:00 | 원형 색조 범위의 네 경계 조작과 헤드리스 검증을 기록한다.
