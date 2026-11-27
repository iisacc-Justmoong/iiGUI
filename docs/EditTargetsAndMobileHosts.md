# 편집 대상과 모바일 호스트

이 문서는 포커스 기반 편집, 캔버스 클립보드와 모바일 네이티브 경계의 공개 계약과
현재 연결 범위를 설명한다. 공개 C++ 타입은 `<iiGUI>` 또는 각 헤더로 가져온다.
모든 실행 객체는 입력 데이터와 명시적으로 빌린 네이티브 핸들만 사용한다.

## 편집 명령

`FocusedEditTargetRouter::execute`는 호출자가 제공한 대상 스냅샷에서 현재 포커스와
명령 비트를 확인한다. 포커스가 없거나 지원하지 않는 명령은 빈 결과이고, 둘 이상의
대상이 포커스된 상태는 오류이다. 다른 문서나 캔버스로 명령을 대신 전달하지 않는다.
대상 수명과 포커스 재검사는 호출자가 관리하며, 포커스 링은 키보드 조작 때만 표시한다.

`NativeTextEditActionSink::execute`는 복사·잘라내기·붙여넣기·전체 선택·실행 취소·
다시 실행을 iiGUI 입력 또는 클립보드 쓰기 계획으로 변환한다. 일반 입력 필드의
복사와 잘라내기는 UTF-16 선택 범위를 확인하여 선택된 UTF-8 텍스트를 반환한다.
호출자는 클립보드 쓰기가 성공한 뒤에만 잘라내기의 삭제 입력을 전달한다. 붙여넣기와
삭제 입력에는 대상 및 텍스트 개정 검사를 부여한다. 비밀번호는 복사·잘라내지 않고
읽기 전용 텍스트는 변경하지 않는다. 복합 편집기는 기존 자체 복사·잘라내기 입력을
받는다. 입력 전달과 운영체제 클립보드 접근은 외부 조정자의 책임이다.

## 여러 클립보드 표현

`MultiFormatClipboardPayload`는 일반 텍스트·URL·이미지·파일과 별도 MIME 표현의
집합을 검증한다. 사용자 정의 표현은 최대 32개, 합계 64 MiB이며 중복되거나 잘못된
MIME 이름은 쓰기 전에 거절한다. `CanvasClipboardBridge`는
`application/vnd.iisacc.canvas`를 우선하고 없으면 기존 이미지 표현을 선택한다.
형식 변환과 이미지 디코딩은 호출자의 책임이다.

`read_multiformat_pasteboard`와 `write_multiformat_pasteboard`는 명시적으로 전달된
네이티브 엔드포인트를 사용한다. 읽기는 요청한 사용자 정의 MIME만 조회한다. macOS와
iOS는 메인 스레드의 `NSPasteboard` 또는 `UIPasteboard`를 사용하고 HTML은
`public.html`로 보관한다. Windows는 소유 `HWND`와 길이가 명시된 등록 형식을 사용한다.
Linux X11과 Wayland는 텍스트, URI, 이미지와 임의 바이트를 각각의 MIME으로 제공한다.
Windows와 Linux에서는 열린 `Host::clipboard_endpoint()`가 현재 스레드에서 빌릴 수
있는 핸들을 반환한다. 핸들은 호스트가 닫히면 만료된다. 동일한 MIME에 서로 다른
표현을 지정하면 X11·Wayland·Android에서는 운영체제에 쓰기 전에 오류를 반환한다.

Android에서는 빌린 `JavaVM`과 Activity, 명시적인 제공자 authority와 앱 비공개
스테이징 디렉터리를 `AndroidClipboardEndpoint`에 전달한다. 제공자는 선택한 MIME을
읽기 전용 `content://` URI로 노출한다. 앱은 설치된 `AndroidClipboardBridge.java`,
`AndroidClipboardProvider.java`, 두 축소 규칙과 `AndroidClipboardProvider.manifest.xml`을
앱의 DEX·설정·매니페스트에 포함한다. 매니페스트의 authority와 요청 값은 일치해야 한다.
스테이징 경로는 앱의 files 또는 cache 안에 이미 있는 부모 아래에 호출자가 지정한
아직 없는 `iigui-clipboard-` 접두사의 디렉터리이다. 생성된 사본은 호출자가 소유하며
클립보드를 받는 앱이 URI를 더 이상 사용하지 않을 때 그 디렉터리를 정리한다.
Android의 포그라운드 클립보드 제한과 URI 접근 권한은 운영체제가 적용한다. 웹의 이
동기 다중 형식 어댑터는 `unsupported`이다.

## iOS 이름 지정 저장과 내보내기

`IOSNamedSavePicker`와 `IOSNamedExportPicker`는 모두 호출자가 제공한 원본 파일을
`UIDocumentPickerViewController`의 복사 내보내기로 전달한다. 호출자는 메인 스레드에서
살아 있는 `UIViewController`, 원본 경로, 제안 파일 이름과 그 이름을 갖는 아직 없는
스테이징 파일 경로를 제공한다. 원본 코디네이션과 복사는 메인 스레드에서 동기 수행한다.
선택기는 자신이 만든 파일만 완료·취소·해제 시 지운다. 결과 URL은 장기 보안 권한이 아니다.
기존 `Host::choose_file`의 저장 경로는 이 객체에 자동 연결되지 않는다.

## Android 문서와 보조 창

`AndroidDocumentPicker`는 호출자가 빌려준 `JavaVM`, Activity와 임시 디렉터리로
Storage Access Framework의 파일 열기·파일 생성·폴더 선택을 시작한다. 파일은 원본
`content://` URI와 임시 복사 경로를 함께 반환하며, 디렉터리는 URI만 반환한다.
복사 크기 기본 한도는 선택 전체에 대해 512 MiB이고 호출자가 조정할 수 있다.
취소는 오류와 별도로 전달한다. 각 결과에는 읽기·쓰기와 영속 권한 획득 여부가 있다.
저장 선택은 새 문서의 URI와 빈 임시 파일을 제공하며, 이후 임시 파일을 URI에 자동으로
동기화하지 않는다. 호출자가 `ContentResolver` 또는 iiFileProvider로 URI를 기록한다.
선택기의 제목과 초기 `content://` 위치는 선택 사항이며 초기 위치는 Android 8 이상에서
제공자에 전달하는 힌트이다.

`AndroidSecondaryWindowHost`는 같은 Activity의 `Dialog` 또는 명시된 디스플레이의
`Presentation`을 만들고 표면 생성·크기 변경·파괴, 터치·키 입력, 종료를 이벤트로
제공한다. 표면 이벤트는 참조를 보유한 `ANativeWindow`를 포함한다. 표면 파괴 뒤의
렌더링은 금지되며 호출자가 이벤트를 자신의 렌더링 및 iiGUI 스레드로 전달한다.
독립 객체에서는 표면 파괴 콜백이 반환되기 전에 호출자가 렌더링 중단을 완료해야 한다.
Activity가 파괴되거나 디스플레이가 제거되면 창은 종료된다. 반환된 세션으로 명시적
닫기를 요청할 수 있다. 기존 `Host::show`는 Activity 내부 창을 열고 Android 전용
오버로드는 외부 디스플레이도 선택한다. 표면 파괴는 호스트가 렌더링을 중단한 뒤에
완료하며, 다중 포인터·물리 키와 IME를 위젯 표면으로 전달한다. Android 보조 창의
접근성 연결과 `Host::attach_external`은 지원하지 않는다.

기존 `Host::choose_file`은 열기 결과에 소유자가 정리할 임시 파일 경로를 반환하고,
저장과 폴더 결과에는 `content://` URI를 반환한다. 저장 URI는 iiFileProvider의 Android
문서 제공자 경로로 쓸 수 있다. 더 많은 정보가 필요하면 Android 전용 오버로드로 URI,
임시 경로와 권한 플래그를 함께 받는다. 콜백은 호스트 스레드에 전달되며 호스트가
닫히면 진행 중인 선택은 취소로 완료된다. 기존 확장자 필터는 MIME 변환 정보가 없어
명시적으로 거절하므로, Android 전용 요청의 MIME을 사용한다. 기존 초기 디렉터리는
`content://` URI만 허용한다.

Android 앱은 설치된 `share/iiGUI/android/AndroidDocumentPickerBridge.java`,
`AndroidSecondaryWindowBridge.java`, `AndroidImeBridge.java`와 각 `.pro` 규칙을 앱의 DEX와
축소 설정에 포함해야 한다. 독립 객체의 완료·창 이벤트는 Android UI 또는 문서 복사
작업자 스레드에서 발생할 수 있으므로 호출자가 직렬화한다. Host 오버로드는 소유
스레드에 직렬화한다. Activity 참조는 완료 또는 창 종료까지 유효해야 한다.

`MobilePresentationHostAdapter`는 빌린 부모, 플랫폼, 모달 상태와 화면·장면 기능을
확인하여 UIKit 표시자·장면 또는 Android Activity·외부 디스플레이 호스트 계획을
반환한다. 운영체제 호출은 하지 않으며 호출자가 핸들의 유효성을 다시 확인하고 실제
표시 순서를 제어한다.

## Python과 검증

데스크톱의 `IIGUI_BUILD_PYTHON` 옵션은 C ABI 라이브러리 `iiGUIPythonBridge`와
`lib/python/iigui.py`를 설치한다. Python `Library`에 라이브러리 경로를 명시한다.
현재 포커스 라우팅, 텍스트 명령 계획, 다중 클립보드 검증·선택, 모바일 표시 계획을
노출한다. iOS·Android 네이티브 선택기와 창의 Python 바인딩은 제공하지 않는다.

자동 검사는 포커스 변경과 보안 필드, UTF-16 선택, 붙여넣기 전달, 클립보드 표현,
모바일 요청 검증, 종료 경합, MIME 변환과 Java–JNI 서명·DEX 구성을 확인한다. macOS
클립보드 검사는 별도의 고유 페이스트보드를 사용한다. iOS SDK와 Windows MinGW에서
관련 소스를 구문 컴파일했다. Android NDK 28의 구문 검사에는 Core의 `stop_token`을
위해 libc++ 실험 옵션을 사용했으며 정식 대상 링크 검증은 아니다. Linux X11 API는
macOS의 X11 헤더로, Wayland API는 Debian 헤더와 Android NDK 헤더 조합으로 구문만
확인했다. 실제 Linux 빌드·링크의 증거는 아니다. 모바일 장치·에뮬레이터의 표시,
문서 제공자, 클립보드 권한, IME와 접근성은 실행 검증하지 않았다. 실제 X11·Wayland
클립보드 서버와 Windows 클립보드 동작도 실행 검증하지 않았다.

2026-11-26 macOS arm64에서 iiSDKBuilder로 기존 `build/` 전체 빌드와 설치
스테이징이 성공했다. GUI와 별도 빌드 경로를 요구하지 않는 자동 검사 439개 중
437개가 통과했고 Direct3D·WebGL 셰이더 검사 2개는 호스트 제약으로 건너뛰었다.

전체 빌드에서 발견된 테이블 헤더·셀·행 정책의 호환성도 유지한다. 정책에
타이포그래피가 있으면 검증과 표시를 계속 적용하고, 해당 속성이 없는 기존 정책은
다른 검증과 기본 글꼴 값을 사용한다.

LVRS 원본 체크아웃이 없을 때는 남아 있는 고정 글꼴 자산만 검증하고 원본 비교를
수행하지 않았다고 표시한다. 웹 서버 헤더 검사는 `resources/fixtures/web-server/`의
독립 fixture를 사용한다.
