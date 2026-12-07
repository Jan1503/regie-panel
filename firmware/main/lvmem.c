// LVGL's memory in PSRAM (LV_USE_CUSTOM_MALLOC): widgets, styles and glyph caches would otherwise fill the
// little internal RAM the network and audio need.
#include <stdlib.h>
#include "lvgl.h"
#include "esp_heap_caps.h"

#define CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

static size_t s_used_hint;

void lv_mem_init(void) { }
void lv_mem_deinit(void) { }
lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) { LV_UNUSED(mem); LV_UNUSED(bytes); return NULL; }
void lv_mem_remove_pool(lv_mem_pool_t pool) { LV_UNUSED(pool); }

void *lv_malloc_core(size_t size)
{
    void *p = heap_caps_malloc(size, CAPS);
    return p ? p : malloc(size);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    void *n = heap_caps_realloc(p, new_size, CAPS);
    return n ? n : realloc(p, new_size);
}

void lv_free_core(void *p) { free(p); }

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p) { LV_UNUSED(mon_p); }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }

// Referenced from main.c so the linker keeps this file (LVGL's library needs the functions above).
size_t lvmem_psram_free(void) { return heap_caps_get_free_size(CAPS) + s_used_hint; }
