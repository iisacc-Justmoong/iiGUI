#pragma once
#include <iiGUI/Export.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Query an explicitly supplied, borrowed ii::gui::Host on its owner thread.
   The caller owns the host and its lifetime. All output values are written
   together on success; unsupported or closed displays leave them untouched.
   This function creates no window and retains no pointer after returning. */
IIGUI_EXPORT int iigui_host_display_physical(void *host,int32_t *pixel_width,int32_t *pixel_height,
    double *width_mm,double *height_mm,char *error,size_t error_capacity);
/* Read the output profile of a caller-owned Host. A null buffer queries the
   required byte count; standard_srgb indicates an explicit sRGB descriptor
   instead of ICC bytes. A second call may fail if the output changed. The
   byte limit, buffer and Host lifetime are owned by the caller. */
IIGUI_EXPORT int iigui_host_display_color_profile(void *host,size_t maximum_bytes,
    uint8_t *buffer,size_t buffer_capacity,size_t *size,int *standard_srgb,char *error,size_t error_capacity);
#ifdef __cplusplus
}
#endif
