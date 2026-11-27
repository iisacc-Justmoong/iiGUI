#include <iiGUI/MobilePresentationHostAdapter.h>
#include <stdexcept>

namespace {
using namespace ii::gui;
void check(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
void run() {
    MobilePresentationHostAdapter adapter;
    MobilePresentationRequest request;
    request.platform=MobileHostPlatform::android;request.kind=MobilePresentationKind::secondary_window;
    request.parent=reinterpret_cast<void*>(1);request.parent_attached=true;
    auto plan=adapter.execute(request);
    check(plan && plan->host==MobilePresentationHost::android_activity_window,
          "An Android secondary window belongs to the Activity");
    request.kind=MobilePresentationKind::external_display;
    check(!adapter.execute(request),"An external Android display requires an identifier");
    request.android_display_id=3;plan=adapter.execute(request);
    check(plan && plan->host==MobilePresentationHost::android_external_display && plan->android_display_id==3,
          "The selected external display must reach the host");
    request.platform=MobileHostPlatform::ios;request.kind=MobilePresentationKind::modal;
    request.parent_busy=true;
    check(!adapter.execute(request),"A busy presenter must not accept another modal");
    request.parent_busy=false;plan=adapter.execute(request);
    check(plan && plan->host==MobilePresentationHost::uikit_presenter,"iOS modal must use its presenter");
    request.kind=MobilePresentationKind::secondary_window;request.supports_scenes=false;
    check(!adapter.execute(request),"A new iOS window requires scene support");
    request.supports_scenes=true;plan=adapter.execute(request);
    check(plan && plan->host==MobilePresentationHost::uikit_scene,"A supported iOS secondary window uses a scene");
    request.parent_attached=false;
    check(!adapter.execute(request),"Detached parents cannot own mobile presentations");
}
}
int main() { run(); }
