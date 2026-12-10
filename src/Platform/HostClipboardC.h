#pragma once
#include <iiGUI/Export.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
/* The caller supplies a live Host on its owner thread. Read copies at most
   capacity bytes of one requested MIME representation and reports its full
   size and presence; an absent format is a successful result with found=0.
   A null output with zero capacity is a size query. Results are never retained. */
IIGUI_EXPORT int iigui_host_clipboard_read_custom(void *host,const char *mime,uint8_t *output,size_t capacity,
    size_t *required,int *found,char *error,size_t error_capacity);
/* Replaces the clipboard with one caller-owned custom MIME representation.
   No bytes or host pointer are retained beyond the synchronous call. */
IIGUI_EXPORT int iigui_host_clipboard_write_custom(void *host,const char *mime,const uint8_t *bytes,size_t size,
    char *error,size_t error_capacity);
#ifdef __cplusplus
}
#endif
