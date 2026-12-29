#pragma once
#define LV_CONF_H
#define LV_COLOR_DEPTH 16
#define LV_USE_QRCODE 1
#ifdef ARDUINO
#define LV_MEM_CUSTOM 1
#define LV_MEM_CUSTOM_INCLUDE <stdlib.h>
#define LV_MEM_CUSTOM_ALLOC malloc
#define LV_MEM_CUSTOM_FREE free
#define LV_MEM_CUSTOM_REALLOC realloc
#else
#define LV_MEM_CUSTOM 0
#endif
#define LV_MEM_SIZE (256U * 1024U)
#define LV_TICK_CUSTOM 0
#define LV_USE_LOG 0
#define LV_FONT_MONTSERRAT_14 1
#define LV_USE_THEME_DEFAULT 1
#define LV_USE_PERF_MONITOR 0
#define LV_USE_MEM_MONITOR 0
#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#define LV_USE_USER_DATA 1
