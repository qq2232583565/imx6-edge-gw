#ifndef IMX6_EDGE_GW_FB_EVDEV_HAL_H_
#define IMX6_EDGE_GW_FB_EVDEV_HAL_H_

#include <cstdint>

#include "lvgl.h"

namespace gw_ui {

// 直接操作 Linux /dev/fb0 (mmap 显存映射 + 退出无痕恢复) 与 goodix-ts 触摸屏
class FbEvdevHal {
public:
    FbEvdevHal();
    ~FbEvdevHal();

    bool init();
    void shutdown();

    int width() const {
        return width_;
    }
    int height() const {
        return height_;
    }

private:
    static void disp_flush_cb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* color_p);
    static void touch_read_cb(lv_indev_drv_t* drv, lv_indev_data_t* data);

    void flush_pixels(const lv_area_t* area, const lv_color_t* color_p);
    void poll_touch(lv_indev_data_t* data);
    int open_touch_device();

    int fb_fd_;
    uint8_t* fb_mem_;
    uint32_t fb_size_;
    uint32_t line_len_;
    int width_;
    int height_;
    int bpp_;
    uint32_t xoffset_;
    uint32_t yoffset_;

    // 显存快照：进入前备份出厂桌面像素，退出时无痕恢复防残影
    uint8_t* saved_fb_;
    uint32_t saved_fb_offset_;
    uint32_t saved_fb_size_;

    int touch_fd_;
    int touch_min_x_;
    int touch_max_x_;
    int touch_min_y_;
    int touch_max_y_;
    int last_x_;
    int last_y_;
    bool pressed_;

    lv_disp_draw_buf_t draw_buf_;
    lv_color_t* buf1_;
    lv_color_t* buf2_;
    lv_disp_drv_t disp_drv_;
    lv_indev_drv_t indev_drv_;
};

}  // namespace gw_ui

#endif  // IMX6_EDGE_GW_FB_EVDEV_HAL_H_