#if 1

#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

/* 匹配开发板 /dev/fb0 实测色深 16bpp (RGB565) */
#define LV_COLOR_DEPTH 16
#define LV_COLOR_16_SWAP 0

/* 512KB 内部静态内存池 */
#define LV_MEM_CUSTOM 0
#define LV_MEM_SIZE (512U * 1024U)

#define LV_DISP_DEF_REFR_PERIOD 20
#define LV_INDEV_DEF_READ_PERIOD 20

/* 使用 CLOCK_MONOTONIC 单调时钟作为 LVGL 心跳 */
#define LV_TICK_CUSTOM 1
#define LV_TICK_CUSTOM_INCLUDE "lv_tick_custom.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (gw_lv_tick_get())

#define LV_USE_LOG 0

/* 开启清晰易读的内置字体（适配 800x480 工业屏） */
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_DEFAULT &lv_font_montserrat_16

#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 1

#endif /* LV_CONF_H */
#endif /* End of "Content enable" */