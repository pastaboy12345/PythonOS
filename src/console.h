#ifndef CONSOLE_H
#define CONSOLE_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t address;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t bpp;
    uint8_t type;
    uint8_t red_field_position;
    uint8_t red_mask_size;
    uint8_t green_field_position;
    uint8_t green_mask_size;
    uint8_t blue_field_position;
    uint8_t blue_mask_size;
} console_framebuffer_info_t;

void console_init(const console_framebuffer_info_t *fb_info);
void console_clear(void);
void console_putc(char c);
void console_write(const char *s);
void console_write_int(long value);

int console_graphics_available(void);
uint32_t console_graphics_width(void);
uint32_t console_graphics_height(void);
void console_graphics_clear(uint32_t rgb);
void console_graphics_set_pixel(int x, int y, uint32_t rgb);
void console_graphics_fill_rect(int x, int y, int w, int h, uint32_t rgb);
void console_graphics_draw_line(int x0, int y0, int x1, int y1, uint32_t rgb);
void console_graphics_draw_bitmap_1bpp(
    int x,
    int y,
    int w,
    int h,
    const uint8_t *bits,
    size_t bits_len,
    uint32_t rgb,
    int scale
);
void console_graphics_draw_text(int x, int y, const char *text, uint32_t rgb, int scale);
int console_graphics_pim_info(
    const uint8_t *data,
    size_t data_len,
    int *out_w,
    int *out_h,
    int *out_channels
);
int console_graphics_draw_pim_image(int x, int y, const uint8_t *data, size_t data_len, int scale);
int console_graphics_image_info(
    const uint8_t *data,
    size_t data_len,
    int *out_w,
    int *out_h,
    int *out_channels
);
int console_graphics_draw_image(int x, int y, const uint8_t *data, size_t data_len, int scale);
int console_graphics_cache_image(const uint8_t *data, size_t data_len);
void console_graphics_cache_image_clear(void);
int console_graphics_cache_image_info(int *out_w, int *out_h, int *out_channels);
int console_graphics_draw_cached_image_tiled_region(int x0, int y0, int x1, int y1);
void console_graphics_clip(int x, int y, int w, int h);
void console_graphics_clip_reset(void);
void console_graphics_set_cursor_visible(int visible);
int console_graphics_overlay_capture(int x, int y, int w, int h);
void console_graphics_overlay_restore(void);

#endif
