#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifndef small
#error Expected the Windows RPC small macro before including iiGUI
#endif
#include <iiGUI>
#ifndef small
#error iiGUI must restore the caller's Windows RPC small macro
#endif
#undef small

static_assert(ii::gui::AvatarSize::small != ii::gui::AvatarSize::large);

int main() { return 0; }
