# Windows 네이티브 회귀 검증

D3D11은 일반 장면의 색상 attachment만 먼저 만들고 backdrop·shadow가 처음 필요한
프레임에서 두 snapshot을 할당한다. 일반 장면은 픽셀당 4바이트, 효과 snapshot을
보유한 장면은 추가 8바이트를 실제 `cached_texture_bytes`에 반영한다. resize는
기존 snapshot을 폐기하며, 새 snapshot과 sampler가 모두 생성된 뒤 교체한다.
일반 graphics 검사와 효과 검사를 모두 실행하여 무효 자원을 참조하지 않는지 확인한다.

상호작용 관찰 fixture의 입력 가로채기는 공개 계약에 따라 조상 stack에 연결한다.
콘텐츠 호스트의 Enter 검사는 key_down에서 아직 활성화되지 않고 key_up에서 한 번
활성화되는 전체 입력 수명을 검사한다. 실제 Win32 입력 구현의 계약은 유지한다.

글리프 crop 검사는 실제 호스트 폰트의 ink 시작 행을 먼저 확인하여 그 일부를
잘라낸다. 플랫폼마다 다른 native font leading을 고정 픽셀로 가정하지 않으며,
잘린 결과가 원본의 글리프 모양·원점·남은 픽셀을 유지하고 지정 clip 밖에 그리지
않는지 확인한다. native와 Vulkan 출력에서 같은 검사를 실행한다.

`Widget::measure(available_width)`의 결과 너비는 유효한 제안 너비를 넘지 않게 한다.
고정된 실제 frame을 수정하지 않고 측정 결과만 제한한다. 회귀 검사는 두 제안 너비와
무효 값 거절, 원래 160px frame 보존을 함께 확인한다.
# LVRS 소비자 계약

절대 스택은 비어 있는 0 크기를 생성·변경할 수 있다. 음수·비정상 값 검사는 유지한다.
텍스트 입력 제공자를 연결한 사용자 정의 편집기는 접근성 이름을 설정할 수 있고,
일반 스택에 같은 속성을 설정하는 것은 계속 거절한다. composition과 text input
provider 검사는 이 경계와 실제 snapshot 메타데이터를 확인한다.

## GPU 작업 계수

D3D11은 blur를 effect fragment shader 안에서 실행하므로 `backdrop_blurs`와
`shadow_blurs`는 실제 효과 draw 횟수이다. Metal의 보관된 별도 blur pass 계수와
구분한다. 정적 프레임은 재실행하지 않으며 바뀐 프레임은 inline blur를 다시 실행한다.
활성 backdrop snapshot 저장소와 복사 횟수를 기록하며, 없는 shadow 중간 텍스처를
할당된 것처럼 보고하지 않는다. Metal의 효과 보관 성능을 Windows 성공으로 주장하지 않는다.

## Windows 이미지 API의 DLL 경계와 매크로

- Windows DLL에서 이미지 생성 함수를 가져오거나 내보낼 때 `RasterImage` 안의 세 `friend` 선언과 각 공개 함수가 동일한 `IIGUI_EXPORT`를 사용한다. `rgba_image`의 기본형과 픽셀 한도를 받는 형식, 장치용 `device_rgba_image`를 모두 검사한다. 정적 라이브러리에서는 이 매크로가 빈 선언으로 남는다.
- `windows.h`를 먼저 포함하는 프로그램의 `small`, `min`, `max` 매크로를 보존한다. Windows의 `small`은 `AvatarModel.h` 내부에서만 잠시 해제한다. 창의 최소 크기를 계산하는 코드는 괄호를 사용해 함수형 `max` 매크로의 치환을 막는다.
- `iiGUI.windows_image_header_macros`는 매크로가 설정된 Windows 소비자 프로그램을 컴파일하고 실제로 링크·실행한다. MSVC의 DLL 선언 불일치 경고 C4273은 이 소비자에서 오류로 처리한다. 반환된 포인터의 원래 참조를 해제한 뒤 보유한 복사본으로 크기와 여덟 바이트의 RGBA 값을 읽는다. 픽셀 한도 초과와 잘못된 길이 및 영 크기도 거부되어야 한다.
- 빌드 디렉터리에서 `cmake --build . --target iiGUIWindowsImageHeaderMacros`를 실행한 다음 `ctest -R "^iiGUI[.]windows_image_header_macros$" --output-on-failure`로 검증한다. 정적 선언, DLL 가져오기와 내보내기의 구문 검사와 실제로 링크한 공유 라이브러리 시험의 범위를 구분한다.

## Windows 아이콘 처리와 내부 위젯 시험용 DLL

- 기본 창의 작은 아이콘과 큰 아이콘을 준비하는 지역 변수는 Windows RPC의 `small` 매크로와 충돌하지 않는 이름을 사용한다. `iiGUI.desktop_indicator_policy`는 16×16 및 256×256 래스터의 합성 영역과 남은 픽셀을 확인한다. 작업 표시줄의 실제 표시 상태를 이 검사로 단정하지 않는다.
- `DesktopWindows.cpp`와 `NativeDialogsWindows.cpp`는 호출자가 제공한 `NOMINMAX`를 보존한다. MSVC의 기존 두 컴파일 명령에 `/Zs /we4005`를 추가해 매크로 재정의를 검사할 수 있다.
- `IIGUI_HEADLESS_WIDGET_TEST_API=ON`으로 구성한 같은 빌드의 위젯 시험에서는 `WidgetState` 클래스에만 DLL 내보내기 지정을 적용한다. 클래스와 개별 멤버를 함께 지정하면 MSVC가 C2487로 거부한다. `iiGUI.image_view`는 이미지 뷰를 해제한 다음 위젯 트리를 닫기 전후의 상태도 확인하며 `iiGUI.avatar_view`는 실제 합성 결과를 확인한다.
- 일반 설치에서는 `IIGUI_HEADLESS_WIDGET_TEST_API=OFF`로 다시 구성하고 공개 라이브러리만 배치한다. Windows의 실행 파일 옆 `resources`에는 패키지가 지정한 `iiGUI_NATIVE_RESOURCES`를 배치한다. 여기에는 글꼴 10개와 재배포 고지 2개가 들어 있다.

## Windows 헤더를 먼저 읽는 슬라이더와 카드

- Windows RPC 헤더 뒤에 슬라이더, 카드, 아바타와 모바일 탭의 그리기 헤더를 함께 포함해도 `small` 매크로가 C++ 열거형이나 지역 변수로 치환되지 않아야 한다. 슬라이더와 카드는 헤더 내부에서만 매크로를 해제하고 복구한다. 탭의 배지 그리기는 매크로와 충돌하지 않는 지역 변수를 사용한다.
- `iiGUI.windows_image_header_macros`는 이 조합으로 컴파일하고 나서 기존 매크로의 보존과 이미지 함수 동작을 검사한다. `iiGUI.slider_model`, `iiGUI.card_model`과 `iiGUI.app_card_model`은 위젯 모델별 회귀 검사이다.

## DirectComposition 내장 창의 투명 배경

Windows의 외부 창에 부착한 위젯은 미리 곱한 알파 값을 사용하는 DirectComposition 출력으로 렌더링한다. 이 경로에서 Direct3D 장면을 검사할 때는 투명한 바탕을 허용하는 내부 표면 검사와 장면 순서를 함께 사용한다. 일반 캔버스와 기본 Direct3D 경로의 불투명 배경 조건은 유지한다. 크기, 색상 범위, 원본 장면의 순환 참조와 효과 텍스처 예산 검사는 투명 위젯에도 적용한다.

- `iiGUI.canvas_scene_graph`는 기본 출력과 합성용 출력의 투명 배경 허용 여부를 구분하고 범위를 벗어난 알파 값 및 순환 참조를 거부하는지 확인한다.
- `iiGUI.host_embedded_windows`와 `iiGUI.host_embedded_parent_close_windows`는 별도 메시지 루프가 소유하는 숨겨진 부모 창에서 투명 캔버스, 버튼의 입력과 다시 부착, 크기 변경 통지, 두 종류의 종료를 확인한다. 실패하면 창을 열고 닫았는지, 활성화와 크기 변경 횟수, 위젯을 부착하는 중 발생한 예외를 기록한다.
- 실제 Windows 하드웨어에서 실행한다. Direct3D 위젯 표면을 그리는 검사이며 모델 추론 가속 여부를 뜻하지 않는다.

## Windows 비모달 알림의 상호작용 조회 비용

Windows에서 큰 화면 위에 읽기 전용 안내와 같은 비모달 알림이 열린 동안 각 위젯이 입력 가능 여부를 조회할 때 모든 내장 호스트를 순회하면 창의 입력과 종료가 지연될 수 있다. `WidgetState`의 `modal_host()`는 공유 팝업 경로에 메뉴나 모달 팝오버 후보가 있을 때만 하위 호스트를 탐색한다. 비모달 안내는 입력을 가로채지 않는다. 자식 호스트에 열린 실제 모달 창의 입력 차단은 유지한다.

- `widget_interaction`은 내장 호스트 256개에 대해 대상의 `interaction()`을 512회 조회한다. 알림 전후 각각 세 번 측정한 최솟값으로 비교하며, 알림이 열렸을 때의 상한은 기준의 8배에 1,500마이크로초를 더한 값이다. 중첩 모달 창과 메뉴의 입력 차단은 별도의 회귀 시험으로 확인한다.
- `fanout` 시험은 마운트 과정에서 Windows가 초기 상태를 곧바로 전달할 수 있으므로 마운트 완료 후에 구독을 등록한다. 한 구독자의 오류가 동료에게 전달할 알림을 누락시키지 않으며 오류 해소 뒤 새 알림이 계속 전달되는지 확인한다.
- Windows x64 진단 빌드와 배포 빌드를 분리한다. `IIGUI_HEADLESS_WIDGET_TEST_API=ON`에서 전용 시험을 수행하고 `OFF`로 재구성한 DLL에서 시험용 내보내기가 제거되었는지와 기존 소비자의 실행을 확인한다.

## Windows 접근성 조회와 포커스된 편집기

Windows의 접근성 클라이언트가 여러 항목을 순서대로 조사할 때 같은 화면에 대해 `WM_GETOBJECT`를 반복해서 보낸다. Windows 어댑터는 마지막 게시 이후 화면이 변하지 않았다면 같은 불변 트리에서 새 공급자를 반환한다. 화면 무효화, 크기·배율·제목 변경은 다시 읽어야 할 상태로 표시한다. 프레임 갱신, 구조·값 변경 통지와 포커스 변경은 기존 게시 경로를 유지한다. 대기하던 입력과 텍스트 변경은 여전히 최신 대상 및 리비전을 확인한다. 조회 실패 뒤 재시도가 가능하고, 두 번째 조회 중에 다시 갱신이 요청되면 다음 요청에서 반영한다.

- Windows 편집기, IME와 커서 위치 계산은 호스트가 제공한 `focused_editor`를 우선한다. 포커스가 없다는 결과를 받으면 다른 입력란을 검색하지 않는다. 직접 조회를 제공하지 않는 기존 호스트에만 전체 접근성 탐색을 허용한다. 입력이 차단되거나 숨겨진 편집기는 대상에서 제외한다. 클립보드를 읽는 동안 포커스가 바뀌면 붙여넣기를 중단한다.
- `iiGUI.windows_accessibility_queries`는 숨긴 Windows 창에서 실제 MSAA 공급자를 얻어 같은 화면에 대한 25회 요청이 한 번만 트리를 만들며 값 변경, 구조 교체, 그리기 전 무효화, 실패 복구, 재진입과 공급자 종료가 구분되는지 점검한다.
- 시험용 내부 API 구성에서는 같은 시험에 한글, UTF-16 대리 쌍, 입력 중 포커스 해제를 포함한다. `WM_CHAR`와 커서 위치 계산 시 직접 조회를 제공하면 전체 트리 탐색이 없어야 한다. `iiGUI.win32_ime_protocol` 및 `iiGUI.incremental_widget_updates.focused_editor`와 함께 확인한 뒤 배포용 구성에서 시험용 심벌이 노출되지 않는지 검사한다.

---
수정: Codex (GPT-6) · 2027-01-01 09:20 KST · Windows 이미지 함수의 DLL 연결 방식, 헤더 매크로 보존과 소비자 실행 시험을 기록한다.
수정: Codex (GPT-6) · 2027-01-01 09:43 KST · Windows 매크로 충돌과 시험 전용 DLL 중복 내보내기를 해소하고 검증 절차를 기록한다.
수정: Codex (GPT-6) · 2027-01-01 09:50 KST · Windows RPC 헤더 이후 카드·슬라이더·모바일 탭 헤더의 매크로 충돌 방지와 검사 범위를 기록한다.
수정: Codex (GPT-6) · 2027-01-01 10:35 KST · DirectComposition 위젯의 투명 배경과 Windows 외부 창 입력·종료 회귀 검사를 기록한다.
수정: Codex (GPT-6) · 2027-01-01 12:57 KST · Windows 비모달 알림의 조회 비용과 마운트 후 구독 검증 추가
수정: Codex (GPT-6) · 2027-01-01 13:38 KST · Windows 접근성 트리 반복 조회와 문자 입력 경로의 회귀 검증 추가

## 작성·변경 기록

- 변경: Codex | 2027-01-01T09:20:31+09:00 | Windows 이미지 함수의 DLL 연결 방식, 헤더 매크로 보존과 소비자 실행 시험을 기록한다.
- 변경: Codex | 2027-01-01T09:43:03+09:00 | Windows 매크로 충돌과 시험 전용 DLL 중복 내보내기를 해소하고 검증 절차를 기록한다.
- 변경: Codex | 2027-01-01T09:50:32+09:00 | Windows RPC 헤더 이후 카드·슬라이더·모바일 탭 헤더의 매크로 충돌 방지와 검사 범위를 기록한다.
- 변경: Codex | 2027-01-01T10:35:08+09:00 | DirectComposition 위젯의 투명 배경과 Windows 외부 창 입력·종료 회귀 검사를 기록한다.
- 변경: Codex | 2027-01-01T12:57:06+09:00 | Windows 비모달 알림의 조회 비용과 마운트 후 구독 검증 추가
- 변경: Codex | 2027-01-01T13:38:06+09:00 | Windows 접근성 트리 반복 조회와 문자 입력 경로의 회귀 검증 추가
