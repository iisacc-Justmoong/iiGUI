#pragma once
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define IIGUI_PYTHON_EXPORT __declspec(dllexport)
#else
#define IIGUI_PYTHON_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* All spans are borrowed for the duration of the call; outputs are caller-owned. */
typedef struct iigui_bytes { const uint8_t* data; size_t size; } iigui_bytes;
typedef struct iigui_edit_target { iigui_bytes id; int kind; int focused; uint32_t actions; } iigui_edit_target;
typedef struct iigui_clipboard_format { iigui_bytes mime; iigui_bytes bytes; } iigui_clipboard_format;

IIGUI_PYTHON_EXPORT uint32_t iigui_editing_abi_version(void);
/* Return the shared tree limit without opening or inspecting a desktop. */
IIGUI_PYTHON_EXPORT size_t iigui_desktop_menu_capacity(void);
IIGUI_PYTHON_EXPORT int iigui_route_edit(const iigui_edit_target*, size_t, int, ptrdiff_t*, char*, size_t);
IIGUI_PYTHON_EXPORT int iigui_text_action(int, uint32_t, size_t, size_t, iigui_bytes, iigui_bytes,
    int*, int*, char*, size_t, char*, size_t);
IIGUI_PYTHON_EXPORT int iigui_clipboard_choose(iigui_bytes, iigui_bytes, iigui_bytes,
    const iigui_clipboard_format*, size_t, ptrdiff_t*, char*, size_t);
IIGUI_PYTHON_EXPORT int iigui_mobile_plan(int, int, void*, int, int, int, int, void*, int*, char*, size_t);
/* Value-only backend capability query; it does not open or inspect a desktop. */
IIGUI_PYTHON_EXPORT int iigui_desktop_indicator_capabilities(int, uint32_t*, char*, size_t);

#ifdef __cplusplus
}
#endif
