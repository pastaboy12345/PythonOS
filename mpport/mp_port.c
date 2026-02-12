#include <stdint.h>
#include <string.h>

#include "console.h"
#include "fs.h"
#include "keyboard.h"
#include "mouse.h"
#include "serial.h"

#include "py/compile.h"
#include "py/builtin.h"
#include "py/lexer.h"
#include "py/misc.h"
#include "py/obj.h"
#include "py/objlist.h"
#include "py/mperrno.h"
#include "py/mphal.h"
#include "py/qstr.h"
#include "py/runtime.h"
#include "py/stackctrl.h"
#include "shared/readline/readline.h"
#include "generated_py_sources.h"

static char *stack_top = NULL;
static const uint8_t *embedded_rootfs_data = NULL;
static size_t embedded_rootfs_size = 0;

void micropython_set_embedded_rootfs(const uint8_t *data, size_t size) {
    embedded_rootfs_data = data;
    embedded_rootfs_size = size;
}

typedef enum {
    SERIAL_KEY_IDLE = 0,
    SERIAL_KEY_ESC,
    SERIAL_KEY_CSI,
} serial_key_state_t;

static serial_key_state_t serial_key_state = SERIAL_KEY_IDLE;
static int serial_key_pending_char = -1;
static unsigned serial_key_csi_param = 0;

#define PIM_HEADER_SIZE 12u
#define IMAGE_CACHE_MAX_BYTES (5u * 1024u * 1024u)
#define BOOT_SCREEN_DURATION_MS 7000u

#define BOOT_LOGO_PATH "bootlogo.pim"
#define WALLPAPER_PATH "wallpaper.pim"
#define CURSOR_PATH "cursor.pim"
#define THEME_WINDOW_FRAME_PATH "theme_window_frame.pim"
#define THEME_WINDOW_TITLE_PATH "theme_window_title.pim"
#define THEME_WINDOW_BODY_PATH "theme_window_body.pim"
#define THEME_TASKBAR_PATH "theme_taskbar.pim"
#define THEME_START_MENU_PATH "theme_startmenu.pim"

typedef struct {
    int valid;
    char path[64];
    size_t size;
    uint8_t bytes[IMAGE_CACHE_MAX_BYTES];
} rootfs_image_cache_t;

static rootfs_image_cache_t rootfs_image_cache;
static uint8_t generated_pim_buf[IMAGE_CACHE_MAX_BYTES];

static void write_u16_le(uint8_t *dst, uint16_t value) {
    dst[0] = (uint8_t)(value & 0xFFu);
    dst[1] = (uint8_t)((value >> 8) & 0xFFu);
}

static int make_pim_header(uint8_t *dst, int w, int h, int channels, size_t *out_size) {
    if (dst == 0 || out_size == 0 || w <= 0 || h <= 0 || (channels != 3 && channels != 4)) {
        return 0;
    }

    size_t pixel_count = (size_t)w * (size_t)h;
    if (pixel_count > ((size_t)-1) / (size_t)channels) {
        return 0;
    }

    size_t pixel_bytes = pixel_count * (size_t)channels;
    size_t total_size = PIM_HEADER_SIZE + pixel_bytes;
    if (total_size > IMAGE_CACHE_MAX_BYTES) {
        return 0;
    }

    dst[0] = 'P';
    dst[1] = 'I';
    dst[2] = 'M';
    dst[3] = '1';
    write_u16_le(dst + 4, (uint16_t)w);
    write_u16_le(dst + 6, (uint16_t)h);
    dst[8] = (uint8_t)channels;
    dst[9] = 0;
    dst[10] = 0;
    dst[11] = 0;
    *out_size = total_size;
    return 1;
}

static void pim_set_pixel_rgb(uint8_t *img, int w, int h, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
    if (img == 0 || x < 0 || y < 0 || x >= w || y >= h) {
        return;
    }
    size_t idx = PIM_HEADER_SIZE + ((size_t)y * (size_t)w + (size_t)x) * 3u;
    img[idx + 0] = r;
    img[idx + 1] = g;
    img[idx + 2] = b;
}

static void pim_set_pixel_rgba(uint8_t *img, int w, int h, int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (img == 0 || x < 0 || y < 0 || x >= w || y >= h) {
        return;
    }
    size_t idx = PIM_HEADER_SIZE + ((size_t)y * (size_t)w + (size_t)x) * 4u;
    img[idx + 0] = r;
    img[idx + 1] = g;
    img[idx + 2] = b;
    img[idx + 3] = a;
}

static void create_default_bootlogo_asset(void) {
    if (fs_exists(BOOT_LOGO_PATH)) {
        return;
    }

    const int w = 120;
    const int h = 56;
    size_t total = 0;
    if (!make_pim_header(generated_pim_buf, w, h, 3, &total)) {
        return;
    }

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t r = (uint8_t)(14 + (x * 42) / w);
            uint8_t g = (uint8_t)(24 + (y * 56) / h);
            uint8_t b = (uint8_t)(40 + ((x + y) * 54) / (w + h));
            pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, r, g, b);
        }
    }

    for (int y = 6; y < h - 6; y++) {
        for (int x = 6; x < w - 6; x++) {
            if (x < 10 || x > w - 11 || y < 10 || y > h - 11) {
                pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, 228, 238, 250);
            }
        }
    }

    // Stylized "P" glyph.
    for (int y = 14; y < h - 14; y++) {
        for (int x = 16; x < 32; x++) {
            pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, 84, 172, 248);
        }
    }
    for (int y = 14; y < 30; y++) {
        for (int x = 32; x < 60; x++) {
            if (y < 18 || y > 25 || x < 36 || x > 55) {
                pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, 84, 172, 248);
            }
        }
    }

    // Stylized "OS".
    for (int y = 15; y < 43; y++) {
        for (int x = 70; x < 108; x++) {
            int cx = x - 78;
            int cy = y - 29;
            int d = cx * cx + cy * cy;
            if (d >= 90 && d <= 170) {
                pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, 160, 224, 176);
            }
            if (x >= 90 && x <= 104 && (y < 19 || y > 38 || (y >= 27 && y <= 31))) {
                pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, 160, 224, 176);
            }
        }
    }

    (void)fs_write(BOOT_LOGO_PATH, generated_pim_buf, total);
}

static int build_default_wallpaper_asset(size_t *out_total) {
    const int w = 160;
    const int h = 90;
    size_t total = 0;
    if (!make_pim_header(generated_pim_buf, w, h, 3, &total)) {
        return 0;
    }

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t r = (uint8_t)(12 + (x * 18) / w);
            uint8_t g = (uint8_t)(26 + (y * 24) / h);
            uint8_t b = (uint8_t)(42 + (x * 22 + y * 16) / (w + h));
            pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, r, g, b);
        }
    }

    for (int y = 0; y < h; y++) {
        int band = (y / 14) & 1;
        for (int x = 0; x < w; x++) {
            if (((x + y) % 17) == 0) {
                uint8_t r = band ? 56 : 44;
                uint8_t g = band ? 84 : 68;
                uint8_t b = band ? 122 : 106;
                pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, r, g, b);
            }
        }
    }

    for (int y = 18; y < 72; y++) {
        for (int x = 26; x < 134; x++) {
            if ((x + y) % 9 == 0) {
                pim_set_pixel_rgb(generated_pim_buf, w, h, x, y, 84, 132, 198);
            }
        }
    }

    if (out_total != NULL) {
        *out_total = total;
    }
    return 1;
}

static void create_default_wallpaper_asset(void) {
    if (fs_exists(WALLPAPER_PATH)) {
        return;
    }

    size_t total = 0;
    if (!build_default_wallpaper_asset(&total)) {
        return;
    }

    (void)fs_write(WALLPAPER_PATH, generated_pim_buf, total);
}

static void create_default_cursor_asset(void) {
    if (fs_exists(CURSOR_PATH)) {
        return;
    }

    static const char *outline_rows[] = {
        "10000000000000000",
        "11000000000000000",
        "10100000000000000",
        "10010000000000000",
        "10001000000000000",
        "10000100000000000",
        "10000010000000000",
        "10000001000000000",
        "10000000100000000",
        "10000000010000000",
        "10000000001000000",
        "10000011111110000",
        "10000110110100000",
        "10001100110010000",
        "00011000110001000",
        "00110000110000100",
        "00000000000000000",
    };

    static const char *fill_rows[] = {
        "10000000000000000",
        "11000000000000000",
        "11100000000000000",
        "11110000000000000",
        "11111000000000000",
        "11111100000000000",
        "11111110000000000",
        "11111111000000000",
        "11111111100000000",
        "11111111110000000",
        "11111111111000000",
        "11111111111110000",
        "11111101111100000",
        "11111001111000000",
        "01110001110000000",
        "00100001100000000",
        "00000000000000000",
    };

    const int w = 17;
    const int h = 17;
    size_t total = 0;
    if (!make_pim_header(generated_pim_buf, w, h, 4, &total)) {
        return;
    }

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            pim_set_pixel_rgba(generated_pim_buf, w, h, x, y, 0, 0, 0, 0);
        }
    }

    for (int y = 0; y < h; y++) {
        const char *orow = outline_rows[y];
        const char *frow = fill_rows[y];
        for (int x = 0; x < w; x++) {
            if (frow[x] == '1') {
                pim_set_pixel_rgba(generated_pim_buf, w, h, x, y, 248, 252, 255, 255);
            }
            if (orow[x] == '1') {
                pim_set_pixel_rgba(generated_pim_buf, w, h, x, y, 20, 26, 34, 255);
            }
        }
    }

    (void)fs_write(CURSOR_PATH, generated_pim_buf, total);
}

static void ensure_default_rootfs_assets(void) {
    create_default_bootlogo_asset();
    create_default_wallpaper_asset();
    create_default_cursor_asset();
}

static int load_rootfs_image_cached(const char *path, const uint8_t **out_data, size_t *out_len) {
    if (path == 0 || out_data == 0 || out_len == 0) {
        return 0;
    }

    if (rootfs_image_cache.valid && strcmp(rootfs_image_cache.path, path) == 0) {
        *out_data = rootfs_image_cache.bytes;
        *out_len = rootfs_image_cache.size;
        return 1;
    }

    size_t file_size = 0;
    int status = fs_size(path, &file_size);
    if (status != FS_OK || file_size == 0 || file_size > IMAGE_CACHE_MAX_BYTES) {
        return 0;
    }

    size_t out_size = 0;
    status = fs_read(path, rootfs_image_cache.bytes, sizeof(rootfs_image_cache.bytes), &out_size);
    if (status != FS_OK || out_size != file_size) {
        return 0;
    }

    size_t i = 0;
    for (; i < sizeof(rootfs_image_cache.path) - 1 && path[i] != '\0'; i++) {
        rootfs_image_cache.path[i] = path[i];
    }
    rootfs_image_cache.path[i] = '\0';
    rootfs_image_cache.size = out_size;
    rootfs_image_cache.valid = 1;

    *out_data = rootfs_image_cache.bytes;
    *out_len = rootfs_image_cache.size;
    return 1;
}

static int draw_rootfs_image_cached(const char *path, int x, int y, int scale) {
    const uint8_t *image_data = NULL;
    size_t image_len = 0;
    if (!load_rootfs_image_cached(path, &image_data, &image_len)) {
        return 0;
    }
    return console_graphics_draw_image(x, y, image_data, image_len, scale);
}

static void boot_delay_ms(unsigned ms) {
    for (unsigned i = 0; i < ms; i++) {
        for (volatile unsigned spin = 0; spin < 5000; spin++) {
        }
    }
}

static void show_boot_screen(void) {
    if (!console_graphics_available()) {
        console_write("Booting PythonOS");
        for (int i = 0; i < 7; i++) {
            boot_delay_ms(1000);
            console_write(".");
        }
        console_write("\n");
        return;
    }

    uint32_t w = console_graphics_width();
    uint32_t h = console_graphics_height();
    if (w == 0 || h == 0) {
        return;
    }

    console_graphics_set_cursor_visible(0);

    // Layered background bands.
    for (uint32_t i = 0; i < 12; i++) {
        uint32_t y0 = (h * i) / 12;
        uint32_t y1 = (h * (i + 1)) / 12;
        uint8_t r = (uint8_t)(8 + i * 2);
        uint8_t g = (uint8_t)(14 + i * 3);
        uint8_t b = (uint8_t)(24 + i * 5);
        uint32_t color = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
        console_graphics_fill_rect(0, (int)y0, (int)w, (int)(y1 - y0 + 1), color);
    }

    int panel_w = (int)(w > 680 ? 600 : (w > 120 ? w - 80 : w));
    int panel_h = 190;
    if (panel_h > (int)h - 20) {
        panel_h = (int)h - 20;
    }
    int panel_x = ((int)w - panel_w) / 2;
    int panel_y = ((int)h - panel_h) / 2;

    console_graphics_fill_rect(panel_x, panel_y, panel_w, panel_h, 0x101826u);
    console_graphics_fill_rect(panel_x + 4, panel_y + 4, panel_w - 8, panel_h - 8, 0x162134u);
    console_graphics_draw_text(panel_x + 22, panel_y + 20, "PythonOS", 0xEAF2FFu, 3);
    console_graphics_draw_text(panel_x + 24, panel_y + 98, "Booting MicroPython runtime", 0xA0B9D8u, 1);

    int logo_drawn = 0;
    const uint8_t *logo_data = NULL;
    size_t logo_len = 0;
    if (load_rootfs_image_cached(BOOT_LOGO_PATH, &logo_data, &logo_len)) {
        int logo_w = 0;
        int logo_h = 0;
        int logo_channels = 0;
        if (console_graphics_image_info(logo_data, logo_len, &logo_w, &logo_h, &logo_channels)) {
            int scale = 1;
            if (logo_w > 0 && logo_h > 0 && logo_w * 2 <= panel_w - 60 && logo_h * 2 <= 58) {
                scale = 2;
            }
            int draw_w = logo_w * scale;
            int draw_x = panel_x + (panel_w - draw_w) / 2;
            int draw_y = panel_y + 36;
            logo_drawn = console_graphics_draw_image(draw_x, draw_y, logo_data, logo_len, scale);
            (void)logo_channels;
        }
    }
    if (!logo_drawn) {
        console_graphics_draw_text(panel_x + 30, panel_y + 52, "PYOS", 0x7CC2FFu, 2);
    }

    int bar_x = panel_x + 28;
    int bar_y = panel_y + 122;
    int bar_w = panel_w - 56;
    int bar_h = 20;

    console_graphics_fill_rect(bar_x - 2, bar_y - 2, bar_w + 4, bar_h + 4, 0x415A77u);
    console_graphics_fill_rect(bar_x, bar_y, bar_w, bar_h, 0x0A1422u);

    int steps = (int)(BOOT_SCREEN_DURATION_MS / 100u);
    if (steps < 1) {
        steps = 1;
    }
    for (int i = 0; i <= steps; i++) {
        int fill = (bar_w * i) / steps;
        if (fill > 0) {
            console_graphics_fill_rect(bar_x, bar_y, fill, bar_h, 0x5CA4F2u);
        }
        if (i < steps) {
            boot_delay_ms(100);
        }
    }

    console_graphics_draw_text(panel_x + 28, panel_y + 154, "Ready", 0x9AE0A5u, 1);

    console_graphics_clear(0x000000u);
    console_graphics_set_cursor_visible(1);
}

static int fs_status_to_errno(int status) {
    switch (status) {
        case FS_ERR_NOT_FOUND:
            return MP_ENOENT;
        case FS_ERR_EXISTS:
            return MP_EEXIST;
        case FS_ERR_NO_SPACE:
        case FS_ERR_TOO_LARGE:
            return MP_ENOSPC;
        case FS_ERR_BUFFER_TOO_SMALL:
            return MP_ENOMEM;
        case FS_ERR_INVALID:
        case FS_ERR_NAME_TOO_LONG:
        default:
            return MP_EINVAL;
    }
}

static MP_NORETURN void raise_fs_error(int status) {
    mp_raise_OSError(fs_status_to_errno(status));
}

static void fs_data_from_obj(mp_obj_t obj, const uint8_t **out_data, size_t *out_len) {
    if (mp_obj_is_str(obj)) {
        *out_data = (const uint8_t *)mp_obj_str_get_data(obj, out_len);
        return;
    }

    mp_buffer_info_t buf_info;
    mp_get_buffer_raise(obj, &buf_info, MP_BUFFER_READ);
    *out_data = (const uint8_t *)buf_info.buf;
    *out_len = buf_info.len;
}

static uint8_t clamp_u8(int value) {
    if (value < 0) {
        return 0;
    }
    if (value > 255) {
        return 255;
    }
    return (uint8_t)value;
}

static uint32_t rgb_from_args(const mp_obj_t *args, size_t start_index) {
    int r = mp_obj_get_int(args[start_index + 0]);
    int g = mp_obj_get_int(args[start_index + 1]);
    int b = mp_obj_get_int(args[start_index + 2]);
    return ((uint32_t)clamp_u8(r) << 16)
        | ((uint32_t)clamp_u8(g) << 8)
        | (uint32_t)clamp_u8(b);
}

static mp_obj_t mp_graphics_available(void) {
    return mp_obj_new_bool(console_graphics_available());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_graphics_available_obj, mp_graphics_available);

static mp_obj_t mp_graphics_size(void) {
    mp_obj_t tuple_items[2];
    tuple_items[0] = mp_obj_new_int((mp_int_t)console_graphics_width());
    tuple_items[1] = mp_obj_new_int((mp_int_t)console_graphics_height());
    return mp_obj_new_tuple(2, tuple_items);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_graphics_size_obj, mp_graphics_size);

static mp_obj_t mp_graphics_clear(mp_obj_t r_obj, mp_obj_t g_obj, mp_obj_t b_obj) {
    mp_obj_t args[3] = {r_obj, g_obj, b_obj};
    console_graphics_clear(rgb_from_args(args, 0));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(mp_graphics_clear_obj, mp_graphics_clear);

static mp_obj_t mp_graphics_pixel(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    int x = mp_obj_get_int(args[0]);
    int y = mp_obj_get_int(args[1]);
    console_graphics_set_pixel(x, y, rgb_from_args(args, 2));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_pixel_obj, 5, 5, mp_graphics_pixel);

static mp_obj_t mp_graphics_rect(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    int x = mp_obj_get_int(args[0]);
    int y = mp_obj_get_int(args[1]);
    int w = mp_obj_get_int(args[2]);
    int h = mp_obj_get_int(args[3]);
    console_graphics_fill_rect(x, y, w, h, rgb_from_args(args, 4));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_rect_obj, 7, 7, mp_graphics_rect);

static mp_obj_t mp_graphics_line(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    int x0 = mp_obj_get_int(args[0]);
    int y0 = mp_obj_get_int(args[1]);
    int x1 = mp_obj_get_int(args[2]);
    int y1 = mp_obj_get_int(args[3]);
    console_graphics_draw_line(x0, y0, x1, y1, rgb_from_args(args, 4));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_line_obj, 7, 7, mp_graphics_line);

static mp_obj_t mp_graphics_bitmap(size_t n_args, const mp_obj_t *args) {
    int x = mp_obj_get_int(args[0]);
    int y = mp_obj_get_int(args[1]);
    int w = mp_obj_get_int(args[2]);
    int h = mp_obj_get_int(args[3]);
    if (w <= 0 || h <= 0) {
        return mp_const_none;
    }
    if ((size_t)w > ((size_t)-1) / (size_t)h) {
        mp_raise_ValueError(MP_ERROR_TEXT("bitmap too large"));
    }

    size_t pixel_count = (size_t)w * (size_t)h;
    size_t needed_bytes = (pixel_count + 7u) / 8u;

    mp_buffer_info_t bits_buf;
    mp_get_buffer_raise(args[4], &bits_buf, MP_BUFFER_READ);
    if (bits_buf.len < needed_bytes) {
        mp_raise_ValueError(MP_ERROR_TEXT("bitmap too small"));
    }

    int scale = 1;
    if (n_args >= 9) {
        scale = mp_obj_get_int(args[8]);
    }

    console_graphics_draw_bitmap_1bpp(
        x,
        y,
        w,
        h,
        (const uint8_t *)bits_buf.buf,
        bits_buf.len,
        rgb_from_args(args, 5),
        scale
    );
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_bitmap_obj, 8, 9, mp_graphics_bitmap);

static mp_obj_t mp_graphics_text(size_t n_args, const mp_obj_t *args) {
    int x = mp_obj_get_int(args[0]);
    int y = mp_obj_get_int(args[1]);
    const char *text = mp_obj_str_get_str(args[2]);
    int scale = 1;
    if (n_args >= 7) {
        scale = mp_obj_get_int(args[6]);
    }

    console_graphics_draw_text(x, y, text, rgb_from_args(args, 3), scale);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_text_obj, 6, 7, mp_graphics_text);

static mp_obj_t mp_graphics_cursor(mp_obj_t visible_obj) {
    console_graphics_set_cursor_visible(mp_obj_is_true(visible_obj));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_graphics_cursor_obj, mp_graphics_cursor);

static mp_obj_t mp_graphics_overlay_capture(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    int x = mp_obj_get_int(args[0]);
    int y = mp_obj_get_int(args[1]);
    int w = mp_obj_get_int(args[2]);
    int h = mp_obj_get_int(args[3]);
    return mp_obj_new_bool(console_graphics_overlay_capture(x, y, w, h));
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_overlay_capture_obj, 4, 4, mp_graphics_overlay_capture);

static mp_obj_t mp_graphics_overlay_restore(void) {
    console_graphics_overlay_restore();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_graphics_overlay_restore_obj, mp_graphics_overlay_restore);

static mp_obj_t mp_graphics_clip(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    int x = mp_obj_get_int(args[0]);
    int y = mp_obj_get_int(args[1]);
    int w = mp_obj_get_int(args[2]);
    int h = mp_obj_get_int(args[3]);
    console_graphics_clip(x, y, w, h);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_clip_obj, 4, 4, mp_graphics_clip);

static mp_obj_t mp_graphics_clip_reset(void) {
    console_graphics_clip_reset();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_graphics_clip_reset_obj, mp_graphics_clip_reset);

static mp_obj_t mp_graphics_image(size_t n_args, const mp_obj_t *args) {
    const char *path = mp_obj_str_get_str(args[0]);
    int x = mp_obj_get_int(args[1]);
    int y = mp_obj_get_int(args[2]);
    int scale = 1;
    if (n_args >= 4) {
        scale = mp_obj_get_int(args[3]);
    }
    return mp_obj_new_bool(draw_rootfs_image_cached(path, x, y, scale));
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_image_obj, 3, 4, mp_graphics_image);

static mp_obj_t mp_graphics_draw_image(size_t n_args, const mp_obj_t *args) {
    return mp_graphics_image(n_args, args);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(mp_graphics_draw_image_obj, 3, 4, mp_graphics_draw_image);

static mp_obj_t mp_graphics_image_info(mp_obj_t path_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    const uint8_t *data = NULL;
    size_t data_len = 0;
    if (!load_rootfs_image_cached(path, &data, &data_len)) {
        return mp_const_none;
    }

    int w = 0;
    int h = 0;
    int channels = 0;
    if (!console_graphics_image_info(data, data_len, &w, &h, &channels)) {
        return mp_const_none;
    }

    mp_obj_t tuple_items[3];
    tuple_items[0] = mp_obj_new_int(w);
    tuple_items[1] = mp_obj_new_int(h);
    tuple_items[2] = mp_obj_new_int(channels);
    return mp_obj_new_tuple(3, tuple_items);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_graphics_image_info_obj, mp_graphics_image_info);

static const mp_rom_map_elem_t mp_graphics_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_graphics) },
    { MP_ROM_QSTR(MP_QSTR_available), MP_ROM_PTR(&mp_graphics_available_obj) },
    { MP_ROM_QSTR(MP_QSTR_size), MP_ROM_PTR(&mp_graphics_size_obj) },
    { MP_ROM_QSTR(MP_QSTR_clear), MP_ROM_PTR(&mp_graphics_clear_obj) },
    { MP_ROM_QSTR(MP_QSTR_pixel), MP_ROM_PTR(&mp_graphics_pixel_obj) },
    { MP_ROM_QSTR(MP_QSTR_rect), MP_ROM_PTR(&mp_graphics_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_line), MP_ROM_PTR(&mp_graphics_line_obj) },
    { MP_ROM_QSTR(MP_QSTR_bitmap), MP_ROM_PTR(&mp_graphics_bitmap_obj) },
    { MP_ROM_QSTR(MP_QSTR_text), MP_ROM_PTR(&mp_graphics_text_obj) },
    { MP_ROM_QSTR(MP_QSTR_image), MP_ROM_PTR(&mp_graphics_image_obj) },
    { MP_ROM_QSTR(MP_QSTR_draw_image), MP_ROM_PTR(&mp_graphics_draw_image_obj) },
    { MP_ROM_QSTR(MP_QSTR_image_info), MP_ROM_PTR(&mp_graphics_image_info_obj) },
    { MP_ROM_QSTR(MP_QSTR_clip), MP_ROM_PTR(&mp_graphics_clip_obj) },
    { MP_ROM_QSTR(MP_QSTR_clip_reset), MP_ROM_PTR(&mp_graphics_clip_reset_obj) },
    { MP_ROM_QSTR(MP_QSTR_cursor), MP_ROM_PTR(&mp_graphics_cursor_obj) },
    { MP_ROM_QSTR(MP_QSTR_overlay_capture), MP_ROM_PTR(&mp_graphics_overlay_capture_obj) },
    { MP_ROM_QSTR(MP_QSTR_overlay_restore), MP_ROM_PTR(&mp_graphics_overlay_restore_obj) },
};
static MP_DEFINE_CONST_DICT(mp_graphics_module_globals, mp_graphics_module_globals_table);

const mp_obj_module_t mp_module_graphics = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_graphics_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_graphics, mp_module_graphics);

static const char *key_name_from_event(int event) {
    switch (event) {
        case KEY_EVENT_UP:
            return "UP";
        case KEY_EVENT_DOWN:
            return "DOWN";
        case KEY_EVENT_LEFT:
            return "LEFT";
        case KEY_EVENT_RIGHT:
            return "RIGHT";
        case KEY_EVENT_HOME:
            return "HOME";
        case KEY_EVENT_END:
            return "END";
        case KEY_EVENT_PAGE_UP:
            return "PGUP";
        case KEY_EVENT_PAGE_DOWN:
            return "PGDN";
        case KEY_EVENT_DELETE:
            return "DELETE";
        case KEY_EVENT_ENTER:
            return "ENTER";
        case KEY_EVENT_ESCAPE:
            return "ESC";
        case KEY_EVENT_TAB:
            return "TAB";
        case KEY_EVENT_BACKSPACE:
            return "BACKSPACE";
        default:
            return NULL;
    }
}

static int serial_poll_key_event(void) {
    if (serial_key_pending_char >= 0) {
        int c = serial_key_pending_char;
        serial_key_pending_char = -1;
        if (c == '\n' || c == '\r') {
            return KEY_EVENT_ENTER;
        }
        if (c == '\t') {
            return KEY_EVENT_TAB;
        }
        if (c == 0x08 || c == 0x7F) {
            return KEY_EVENT_BACKSPACE;
        }
        return (unsigned char)c;
    }

    int c = serial_read_char_nonblocking();
    if (c < 0) {
        return KEY_EVENT_NONE;
    }

    if (serial_key_state == SERIAL_KEY_IDLE) {
        if (c == 0x1B) {
            serial_key_state = SERIAL_KEY_ESC;
            serial_key_csi_param = 0;
            return KEY_EVENT_NONE;
        }
        if (c == '\n' || c == '\r') {
            return KEY_EVENT_ENTER;
        }
        if (c == '\t') {
            return KEY_EVENT_TAB;
        }
        if (c == 0x08 || c == 0x7F) {
            return KEY_EVENT_BACKSPACE;
        }
        return (unsigned char)c;
    }

    if (serial_key_state == SERIAL_KEY_ESC) {
        if (c == '[') {
            serial_key_state = SERIAL_KEY_CSI;
            serial_key_csi_param = 0;
            return KEY_EVENT_NONE;
        }

        serial_key_state = SERIAL_KEY_IDLE;
        serial_key_pending_char = c;
        return KEY_EVENT_ESCAPE;
    }

    if (serial_key_state == SERIAL_KEY_CSI) {
        if (c >= '0' && c <= '9') {
            serial_key_csi_param = serial_key_csi_param * 10 + (unsigned)(c - '0');
            return KEY_EVENT_NONE;
        }
        if (c == ';') {
            serial_key_csi_param = 0;
            return KEY_EVENT_NONE;
        }

        serial_key_state = SERIAL_KEY_IDLE;
        switch (c) {
            case 'A':
                return KEY_EVENT_UP;
            case 'B':
                return KEY_EVENT_DOWN;
            case 'C':
                return KEY_EVENT_RIGHT;
            case 'D':
                return KEY_EVENT_LEFT;
            case 'H':
                return KEY_EVENT_HOME;
            case 'F':
                return KEY_EVENT_END;
            case '~':
                switch (serial_key_csi_param) {
                    case 1:
                    case 7:
                        return KEY_EVENT_HOME;
                    case 3:
                        return KEY_EVENT_DELETE;
                    case 4:
                    case 8:
                        return KEY_EVENT_END;
                    case 5:
                        return KEY_EVENT_PAGE_UP;
                    case 6:
                        return KEY_EVENT_PAGE_DOWN;
                    default:
                        return KEY_EVENT_NONE;
                }
            default:
                return KEY_EVENT_NONE;
        }
    }

    serial_key_state = SERIAL_KEY_IDLE;
    return KEY_EVENT_NONE;
}

static int poll_input_key_event(void) {
    int key_event = keyboard_poll_key_event();
    if (key_event != KEY_EVENT_NONE) {
        return key_event;
    }
    return serial_poll_key_event();
}

static int key_event_to_char(int key_event) {
    if (key_event < 0) {
        return -1;
    }

    if (key_event <= 0xFF) {
        return key_event;
    }
    if (key_event == KEY_EVENT_ENTER) {
        return '\r';
    }
    if (key_event == KEY_EVENT_TAB) {
        return '\t';
    }
    if (key_event == KEY_EVENT_BACKSPACE) {
        return '\b';
    }
    return -1;
}

static mp_obj_t key_event_to_obj(int key_event) {
    if (key_event < 0) {
        return mp_const_none;
    }

    const char *name = key_name_from_event(key_event);
    if (name != NULL) {
        return mp_obj_new_str(name, strlen(name));
    }

    if (key_event <= 0xFF) {
        char out[2];
        out[0] = (char)key_event;
        out[1] = '\0';
        return mp_obj_new_str(out, 1);
    }

    return mp_const_none;
}

static int poll_input_char(void) {
    int key_event = poll_input_key_event();
    return key_event_to_char(key_event);
}

static mp_obj_t mp_inputdev_poll(void) {
    int c = poll_input_char();
    if (c < 0) {
        return mp_const_none;
    }

    char out[2];
    out[0] = (char)c;
    out[1] = '\0';
    return mp_obj_new_str(out, 1);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_inputdev_poll_obj, mp_inputdev_poll);

static mp_obj_t mp_inputdev_read(void) {
    int c;
    do {
        c = poll_input_char();
    } while (c < 0);

    char out[2];
    out[0] = (char)c;
    out[1] = '\0';
    return mp_obj_new_str(out, 1);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_inputdev_read_obj, mp_inputdev_read);

static mp_obj_t mp_inputdev_poll_key(void) {
    return key_event_to_obj(poll_input_key_event());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_inputdev_poll_key_obj, mp_inputdev_poll_key);

static mp_obj_t mp_inputdev_read_key(void) {
    int key_event;
    do {
        key_event = poll_input_key_event();
    } while (key_event < 0);
    return key_event_to_obj(key_event);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_inputdev_read_key_obj, mp_inputdev_read_key);

static mp_obj_t mouse_event_to_obj(const mouse_event_t *event) {
    mp_obj_t tuple_items[3];
    tuple_items[0] = mp_obj_new_int(event->dx);
    tuple_items[1] = mp_obj_new_int(event->dy);
    tuple_items[2] = mp_obj_new_int_from_uint((mp_uint_t)event->buttons);
    return mp_obj_new_tuple(3, tuple_items);
}

static mp_obj_t mp_inputdev_poll_mouse(void) {
    mouse_event_t event;
    if (!mouse_poll_event(&event)) {
        return mp_const_none;
    }
    return mouse_event_to_obj(&event);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_inputdev_poll_mouse_obj, mp_inputdev_poll_mouse);

static mp_obj_t mp_inputdev_read_mouse(void) {
    mouse_event_t event;
    while (!mouse_poll_event(&event)) {
    }
    return mouse_event_to_obj(&event);
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_inputdev_read_mouse_obj, mp_inputdev_read_mouse);

static mp_obj_t mp_inputdev_sleep_ms(mp_obj_t ms_obj) {
    int ms = mp_obj_get_int(ms_obj);
    if (ms < 0) {
        ms = 0;
    }
    mp_hal_delay_ms((mp_uint_t)ms);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_inputdev_sleep_ms_obj, mp_inputdev_sleep_ms);

static const mp_rom_map_elem_t mp_inputdev_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_inputdev) },
    { MP_ROM_QSTR(MP_QSTR_poll), MP_ROM_PTR(&mp_inputdev_poll_obj) },
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&mp_inputdev_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_poll_key), MP_ROM_PTR(&mp_inputdev_poll_key_obj) },
    { MP_ROM_QSTR(MP_QSTR_read_key), MP_ROM_PTR(&mp_inputdev_read_key_obj) },
    { MP_ROM_QSTR(MP_QSTR_poll_mouse), MP_ROM_PTR(&mp_inputdev_poll_mouse_obj) },
    { MP_ROM_QSTR(MP_QSTR_read_mouse), MP_ROM_PTR(&mp_inputdev_read_mouse_obj) },
    { MP_ROM_QSTR(MP_QSTR_sleep_ms), MP_ROM_PTR(&mp_inputdev_sleep_ms_obj) },
    { MP_ROM_QSTR(MP_QSTR_MOUSE_LEFT), MP_ROM_INT(MOUSE_BUTTON_LEFT) },
    { MP_ROM_QSTR(MP_QSTR_MOUSE_RIGHT), MP_ROM_INT(MOUSE_BUTTON_RIGHT) },
    { MP_ROM_QSTR(MP_QSTR_MOUSE_MIDDLE), MP_ROM_INT(MOUSE_BUTTON_MIDDLE) },
};
static MP_DEFINE_CONST_DICT(mp_inputdev_module_globals, mp_inputdev_module_globals_table);

const mp_obj_module_t mp_module_inputdev = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_inputdev_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_inputdev, mp_module_inputdev);

// ---------- C Window Manager (wm module) ----------

#define WM_TASKBAR_H 34
#define WM_TITLE_H 22
#define WM_WIN_BORDER 2
#define WM_ICON_X0 52
#define WM_ICON_Y 72
#define WM_ICON_W 112
#define WM_ICON_H 118
#define WM_ICON_STEP 148
#define WM_MAX_WINDOWS 10
#define WM_MAX_TITLE 31
#define WM_MAX_LINES 40
#define WM_MAX_LINE_LEN 95
#define WM_MAX_EVENT_TEXT 95

typedef enum {
    WM_KIND_TERMINAL = 1,
    WM_KIND_FILES = 2,
    WM_KIND_DEMO = 3,
} wm_kind_t;

typedef enum {
    WM_EVT_NONE = 0,
    WM_EVT_QUIT = 1,
    WM_EVT_TERMINAL_ENTER = 2,
} wm_event_type_t;

typedef struct {
    int id;
    wm_kind_t kind;
    int x;
    int y;
    int w;
    int h;
    char title[WM_MAX_TITLE + 1];
    int line_count;
    char lines[WM_MAX_LINES][WM_MAX_LINE_LEN + 1];
    char input[WM_MAX_LINE_LEN + 1];
} wm_window_t;

static wm_window_t wm_windows[WM_MAX_WINDOWS];
static int wm_window_count = 0;
static int wm_next_id = 1;
static int wm_focused = -1;
static int wm_dragging = 0;
static int wm_drag_offset_x = 0;
static int wm_drag_offset_y = 0;
static int wm_start_menu_open = 0;
static int wm_cursor_x = 0;
static int wm_cursor_y = 0;
static int wm_screen_w = 0;
static int wm_screen_h = 0;
static int wm_overlay_enabled = 0;
static uint32_t wm_mouse_buttons = 0;
static int wm_running = 0;

static int wm_wallpaper_enabled = 0;
static int wm_wallpaper_w = 0;
static int wm_wallpaper_h = 0;
static int wm_cursor_image_enabled = 0;
static int wm_cursor_image_w = 17;
static int wm_cursor_image_h = 17;
static int wm_cursor_draw_w = 17;
static int wm_cursor_draw_h = 17;
static int wm_theme_window_frame_enabled = 0;
static int wm_theme_window_frame_w = 0;
static int wm_theme_window_frame_h = 0;
static int wm_theme_window_title_enabled = 0;
static int wm_theme_window_title_w = 0;
static int wm_theme_window_title_h = 0;
static int wm_theme_window_body_enabled = 0;
static int wm_theme_window_body_w = 0;
static int wm_theme_window_body_h = 0;
static int wm_theme_taskbar_enabled = 0;
static int wm_theme_taskbar_w = 0;
static int wm_theme_taskbar_h = 0;
static int wm_theme_start_menu_enabled = 0;
static int wm_theme_start_menu_w = 0;
static int wm_theme_start_menu_h = 0;
static int wm_draw_x0 = 0;
static int wm_draw_y0 = 0;
static int wm_draw_x1 = 0;
static int wm_draw_y1 = 0;

static wm_event_type_t wm_pending_event = WM_EVT_NONE;
static int wm_pending_window_id = -1;
static char wm_pending_text[WM_MAX_EVENT_TEXT + 1];

static void wm_set_event_quit(void) {
    wm_pending_event = WM_EVT_QUIT;
    wm_pending_window_id = -1;
    wm_pending_text[0] = '\0';
}

static void wm_set_event_terminal_enter(int window_id, const char *text) {
    wm_pending_event = WM_EVT_TERMINAL_ENTER;
    wm_pending_window_id = window_id;
    size_t i = 0;
    if (text != NULL) {
        for (; i < WM_MAX_EVENT_TEXT && text[i] != '\0'; i++) {
            wm_pending_text[i] = text[i];
        }
    }
    wm_pending_text[i] = '\0';
}

static int wm_rect_intersects_draw(int x, int y, int w, int h) {
    int x1 = x + w;
    int y1 = y + h;
    if (x1 <= wm_draw_x0 || y1 <= wm_draw_y0 || x >= wm_draw_x1 || y >= wm_draw_y1) {
        return 0;
    }
    return 1;
}

static int wm_floor_div(int a, int b) {
    if (b <= 0) {
        return 0;
    }
    if (a >= 0) {
        return a / b;
    }
    return -(((-a) + b - 1) / b);
}

static void wm_tile_image(
    const char *path,
    int tile_w,
    int tile_h,
    int x,
    int y,
    int w,
    int h
) {
    if (path == NULL || tile_w <= 0 || tile_h <= 0 || w <= 0 || h <= 0) {
        return;
    }
    if (!wm_rect_intersects_draw(x, y, w, h)) {
        return;
    }

    int rx0 = x;
    int ry0 = y;
    int rx1 = x + w;
    int ry1 = y + h;
    if (rx0 < wm_draw_x0) {
        rx0 = wm_draw_x0;
    }
    if (ry0 < wm_draw_y0) {
        ry0 = wm_draw_y0;
    }
    if (rx1 > wm_draw_x1) {
        rx1 = wm_draw_x1;
    }
    if (ry1 > wm_draw_y1) {
        ry1 = wm_draw_y1;
    }
    if (rx1 <= rx0 || ry1 <= ry0) {
        return;
    }

    int start_x = x + wm_floor_div(rx0 - x, tile_w) * tile_w;
    int start_y = y + wm_floor_div(ry0 - y, tile_h) * tile_h;
    for (int ty = start_y; ty < ry1; ty += tile_h) {
        for (int tx = start_x; tx < rx1; tx += tile_w) {
            (void)draw_rootfs_image_cached(path, tx, ty, 1);
        }
    }
}

static void wm_try_load_theme_image(
    const char *path,
    int max_pixels,
    int *enabled,
    int *out_w,
    int *out_h
) {
    *enabled = 0;
    *out_w = 0;
    *out_h = 0;

    const uint8_t *img_data = NULL;
    size_t img_len = 0;
    int iw = 0;
    int ih = 0;
    int channels = 0;
    if (load_rootfs_image_cached(path, &img_data, &img_len)
        && console_graphics_image_info(img_data, img_len, &iw, &ih, &channels)
        && iw > 0
        && ih > 0
        && (iw * ih) <= max_pixels) {
        *enabled = 1;
        *out_w = iw;
        *out_h = ih;
        (void)channels;
    }
}

static int wm_color(int r, int g, int b) {
    if (r < 0) { r = 0; } else if (r > 255) { r = 255; }
    if (g < 0) { g = 0; } else if (g > 255) { g = 255; }
    if (b < 0) { b = 0; } else if (b > 255) { b = 255; }
    return (r << 16) | (g << 8) | b;
}

static void wm_text(int x, int y, const char *text, int rgb, int scale) {
    console_graphics_draw_text(x, y, text, (uint32_t)rgb, scale);
}

static int wm_clamp(int v, int lo, int hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static int wm_icon_x(int index) {
    return WM_ICON_X0 + index * WM_ICON_STEP;
}

static int wm_icon_hit(int x, int y) {
    for (int i = 0; i < 3; i++) {
        int ix = wm_icon_x(i);
        if (x >= ix && x < ix + WM_ICON_W && y >= WM_ICON_Y && y < WM_ICON_Y + WM_ICON_H) {
            return i;
        }
    }
    return -1;
}

static void wm_start_button_rect(int *x, int *y, int *w, int *h) {
    *x = 8;
    *y = wm_screen_h - WM_TASKBAR_H + 5;
    *w = 76;
    *h = 24;
}

static void wm_start_menu_rect(int *x, int *y, int *w, int *h) {
    *w = 220;
    *h = 8 + 4 * 24 + 8;
    *x = 8;
    *y = wm_screen_h - WM_TASKBAR_H - *h - 4;
    if (*x + *w > wm_screen_w) {
        *x = wm_screen_w - *w;
    }
    if (*x < 0) {
        *x = 0;
    }
    if (*y < 0) {
        *y = 0;
    }
}

static int wm_start_menu_hit(int x, int y) {
    int mx, my, mw, mh;
    wm_start_menu_rect(&mx, &my, &mw, &mh);
    if (x < mx || y < my || x >= mx + mw || y >= my + mh) {
        return -1;
    }
    int rel_y = y - my - 8;
    if (rel_y < 0) {
        return -1;
    }
    int idx = rel_y / 24;
    if (idx < 0 || idx > 3) {
        return -1;
    }
    return idx;
}

static void wm_copy_text(char *dst, size_t dst_len, const char *src) {
    if (dst_len == 0) {
        return;
    }
    size_t i = 0;
    if (src != NULL) {
        for (; i + 1 < dst_len && src[i] != '\0'; i++) {
            dst[i] = src[i];
        }
    }
    dst[i] = '\0';
}

static void wm_append_text(char *dst, size_t dst_len, const char *src) {
    if (dst_len == 0) {
        return;
    }
    size_t n = strlen(dst);
    if (n >= dst_len) {
        dst[dst_len - 1] = '\0';
        return;
    }
    size_t i = 0;
    if (src != NULL) {
        for (; n + i + 1 < dst_len && src[i] != '\0'; i++) {
            dst[n + i] = src[i];
        }
    }
    dst[n + i] = '\0';
}

static void wm_append_u32(char *dst, size_t dst_len, uint32_t value) {
    char tmp[12];
    int n = 0;
    if (value == 0) {
        wm_append_text(dst, dst_len, "0");
        return;
    }
    while (value > 0 && n < (int)sizeof(tmp)) {
        tmp[n++] = (char)('0' + (value % 10u));
        value /= 10u;
    }
    while (n > 0) {
        char one[2] = {tmp[n - 1], '\0'};
        wm_append_text(dst, dst_len, one);
        n--;
    }
}

static void wm_window_push_line(wm_window_t *win, const char *text) {
    if (win == NULL) {
        return;
    }
    if (win->line_count >= WM_MAX_LINES) {
        for (int i = 1; i < WM_MAX_LINES; i++) {
            memcpy(win->lines[i - 1], win->lines[i], WM_MAX_LINE_LEN + 1);
        }
        win->line_count = WM_MAX_LINES - 1;
    }
    wm_copy_text(win->lines[win->line_count], WM_MAX_LINE_LEN + 1, text);
    win->line_count++;
}

static void wm_populate_files_lines(wm_window_t *win) {
    if (win == NULL) {
        return;
    }
    win->line_count = 0;
    size_t count = fs_entry_count();
    if (count == 0) {
        wm_window_push_line(win, "(empty)");
        return;
    }

    for (size_t i = 0; i < count && i < 20; i++) {
        char name[64];
        size_t size = 0;
        int status = fs_list_entry(i, name, sizeof(name), &size);
        if (status != FS_OK) {
            continue;
        }
        char line[WM_MAX_LINE_LEN + 1];
        line[0] = '\0';
        wm_append_text(line, sizeof(line), name);
        wm_append_text(line, sizeof(line), "  ");
        wm_append_u32(line, sizeof(line), (uint32_t)size);
        wm_append_text(line, sizeof(line), " B");
        wm_window_push_line(win, line);
    }
    if (count > 20) {
        char line[WM_MAX_LINE_LEN + 1];
        line[0] = '\0';
        wm_append_text(line, sizeof(line), "... and ");
        wm_append_u32(line, sizeof(line), (uint32_t)(count - 20));
        wm_append_text(line, sizeof(line), " more");
        wm_window_push_line(win, line);
    }
}

static void wm_clamp_window(wm_window_t *win) {
    int max_x = wm_screen_w - win->w;
    int max_y = wm_screen_h - WM_TASKBAR_H - win->h;
    if (max_x < 0) {
        max_x = 0;
    }
    if (max_y < 0) {
        max_y = 0;
    }
    win->x = wm_clamp(win->x, 0, max_x);
    win->y = wm_clamp(win->y, 0, max_y);
}

static void wm_window_outer_rect_from(const wm_window_t *win, int *x, int *y, int *w, int *h) {
    *x = win->x - WM_WIN_BORDER;
    *y = win->y - WM_WIN_BORDER;
    *w = win->w + WM_WIN_BORDER * 2;
    *h = win->h + WM_WIN_BORDER * 2;
}

static void wm_union_rect(int *ax, int *ay, int *aw, int *ah, int bx, int by, int bw, int bh) {
    if (bw <= 0 || bh <= 0) {
        return;
    }
    if (*aw <= 0 || *ah <= 0) {
        *ax = bx;
        *ay = by;
        *aw = bw;
        *ah = bh;
        return;
    }
    int ax1 = *ax + *aw;
    int ay1 = *ay + *ah;
    int bx1 = bx + bw;
    int by1 = by + bh;
    int x0 = *ax < bx ? *ax : bx;
    int y0 = *ay < by ? *ay : by;
    int x1 = ax1 > bx1 ? ax1 : bx1;
    int y1 = ay1 > by1 ? ay1 : by1;
    *ax = x0;
    *ay = y0;
    *aw = x1 - x0;
    *ah = y1 - y0;
}

static int wm_focus_window(int index) {
    if (index < 0 || index >= wm_window_count) {
        return -1;
    }
    if (index != wm_window_count - 1) {
        wm_window_t moved = wm_windows[index];
        for (int i = index; i < wm_window_count - 1; i++) {
            wm_windows[i] = wm_windows[i + 1];
        }
        wm_windows[wm_window_count - 1] = moved;
    }
    return wm_window_count - 1;
}

static int wm_close_window_index(int index) {
    if (index < 0 || index >= wm_window_count) {
        return wm_focused;
    }
    for (int i = index; i < wm_window_count - 1; i++) {
        wm_windows[i] = wm_windows[i + 1];
    }
    wm_window_count--;
    if (wm_window_count <= 0) {
        wm_focused = -1;
        return -1;
    }
    if (index >= wm_window_count) {
        wm_focused = wm_window_count - 1;
    } else {
        wm_focused = index;
    }
    return wm_focused;
}

static int wm_find_window_index_by_id(int id) {
    for (int i = 0; i < wm_window_count; i++) {
        if (wm_windows[i].id == id) {
            return i;
        }
    }
    return -1;
}

static int wm_open_window_kind(wm_kind_t kind) {
    if (wm_window_count >= WM_MAX_WINDOWS) {
        return -1;
    }

    wm_window_t *win = &wm_windows[wm_window_count];
    memset(win, 0, sizeof(*win));
    win->id = wm_next_id++;
    win->kind = kind;

    int offset = (wm_window_count % 5) * 18;
    win->x = 120 + offset;
    win->y = 110 + offset;

    if (kind == WM_KIND_TERMINAL) {
        win->w = 520;
        win->h = 280;
        wm_copy_text(win->title, sizeof(win->title), "Terminal");
        wm_window_push_line(win, "PythonOS desktop terminal");
        wm_window_push_line(win, "Type 'help' for commands.");
    } else if (kind == WM_KIND_FILES) {
        win->w = 430;
        win->h = 280;
        wm_copy_text(win->title, sizeof(win->title), "Files");
        wm_populate_files_lines(win);
    } else {
        win->w = 420;
        win->h = 270;
        wm_copy_text(win->title, sizeof(win->title), "Demo");
        wm_window_push_line(win, "Graphics sandbox window");
    }

    wm_clamp_window(win);
    wm_window_count++;
    wm_focused = wm_focus_window(wm_window_count - 1);
    return wm_windows[wm_focused].id;
}

static void wm_draw_background(void) {
    if (wm_wallpaper_enabled && wm_wallpaper_w > 0 && wm_wallpaper_h > 0) {
        int x0 = wm_draw_x0;
        int y0 = wm_draw_y0;
        int x1 = wm_draw_x1;
        int y1 = wm_draw_y1;
        if (y1 > wm_screen_h - WM_TASKBAR_H) {
            y1 = wm_screen_h - WM_TASKBAR_H;
        }
        (void)console_graphics_draw_cached_image_tiled_region(x0, y0, x1, y1);
        return;
    }

    if (wm_draw_x0 == 0 && wm_draw_y0 == 0 && wm_draw_x1 >= wm_screen_w && wm_draw_y1 >= wm_screen_h) {
        console_graphics_clear((uint32_t)wm_color(12, 20, 34));
    }
    int y = (wm_draw_y0 / 46) * 46;
    if (y < 0) {
        y = 0;
    }
    int shade = y / 46;
    while (y < wm_screen_h - WM_TASKBAR_H && y < wm_draw_y1) {
        int base = 20 + (shade % 6) * 7;
        console_graphics_fill_rect(0, y, wm_screen_w, 46, (uint32_t)wm_color(base, base + 10, base + 22));
        y += 46;
        shade++;
    }
}

static void wm_draw_icons(void) {
    static const char *names[3] = {"Terminal", "Files", "Demo"};
    static const int colors[3][3] = {{82, 130, 210}, {96, 176, 126}, {206, 122, 82}};
    for (int i = 0; i < 3; i++) {
        int x = wm_icon_x(i);
        int y = WM_ICON_Y;
        if (!wm_rect_intersects_draw(x - 5, y - 5, WM_ICON_W + 10, WM_ICON_H + 10)) {
            continue;
        }
        console_graphics_fill_rect(x - 5, y - 5, WM_ICON_W + 10, WM_ICON_H + 10, (uint32_t)wm_color(34, 44, 60));
        console_graphics_fill_rect(x, y, WM_ICON_W, WM_ICON_H, (uint32_t)wm_color(24, 34, 46));
        console_graphics_fill_rect(x + 14, y + 14, 82, 72, (uint32_t)wm_color(colors[i][0], colors[i][1], colors[i][2]));
        char c[2] = {names[i][0], '\0'};
        wm_text(x + 44, y + 38, c, wm_color(244, 248, 255), 2);
        wm_text(x + 16, y + 94, names[i], wm_color(214, 226, 242), 1);
    }
}

static void wm_draw_lines(const wm_window_t *win, int x, int y, int limit) {
    int count = win->line_count < limit ? win->line_count : limit;
    for (int i = 0; i < count; i++) {
        wm_text(x, y + i * 12, win->lines[i], wm_color(214, 224, 238), 1);
    }
}

static void wm_draw_terminal(const wm_window_t *win, int body_x, int body_y, int body_w, int body_h, int focused) {
    int line_h = 12;
    if (body_h < line_h * 2) {
        return;
    }
    int max_lines = (body_h / line_h) - 1;
    if (max_lines < 1) {
        max_lines = 1;
    }
    int start = win->line_count - max_lines;
    if (start < 0) {
        start = 0;
    }
    int row = 0;
    for (int i = start; i < win->line_count && row < max_lines; i++, row++) {
        wm_text(body_x + 8, body_y + 6 + row * line_h, win->lines[i], wm_color(210, 230, 210), 1);
    }

    char prompt_line[WM_MAX_LINE_LEN + 8];
    prompt_line[0] = '\0';
    wm_append_text(prompt_line, sizeof(prompt_line), "pyos$ ");
    wm_append_text(prompt_line, sizeof(prompt_line), win->input);
    wm_text(body_x + 8, body_y + 6 + max_lines * line_h, prompt_line, wm_color(240, 248, 255), 1);

    if (focused) {
        int cx = body_x + 8 + (int)strlen(prompt_line) * 8;
        int cy = body_y + 6 + max_lines * line_h + 10;
        if (cx < body_x + body_w - 2) {
            console_graphics_fill_rect(cx, cy, 7, 2, (uint32_t)wm_color(220, 228, 238));
        }
    }
}

static void wm_fill_round_rect2(int x, int y, int w, int h, uint32_t rgb) {
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w < 5 || h < 5) {
        console_graphics_fill_rect(x, y, w, h, rgb);
        return;
    }
    console_graphics_fill_rect(x + 2, y, w - 4, 1, rgb);
    console_graphics_fill_rect(x + 1, y + 1, w - 2, 1, rgb);
    console_graphics_fill_rect(x, y + 2, w, h - 4, rgb);
    console_graphics_fill_rect(x + 1, y + h - 2, w - 2, 1, rgb);
    console_graphics_fill_rect(x + 2, y + h - 1, w - 4, 1, rgb);
}

static void wm_fill_round_top_rect2(int x, int y, int w, int h, uint32_t rgb) {
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w < 5 || h < 3) {
        console_graphics_fill_rect(x, y, w, h, rgb);
        return;
    }
    console_graphics_fill_rect(x + 2, y, w - 4, 1, rgb);
    console_graphics_fill_rect(x + 1, y + 1, w - 2, 1, rgb);
    if (h > 2) {
        console_graphics_fill_rect(x, y + 2, w, h - 2, rgb);
    }
}

static void wm_tile_round_rect2(
    const char *path,
    int tile_w,
    int tile_h,
    int x,
    int y,
    int w,
    int h
) {
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w < 5 || h < 5) {
        wm_tile_image(path, tile_w, tile_h, x, y, w, h);
        return;
    }
    wm_tile_image(path, tile_w, tile_h, x + 2, y, w - 4, 1);
    wm_tile_image(path, tile_w, tile_h, x + 1, y + 1, w - 2, 1);
    wm_tile_image(path, tile_w, tile_h, x, y + 2, w, h - 4);
    wm_tile_image(path, tile_w, tile_h, x + 1, y + h - 2, w - 2, 1);
    wm_tile_image(path, tile_w, tile_h, x + 2, y + h - 1, w - 4, 1);
}

static void wm_tile_round_top_rect2(
    const char *path,
    int tile_w,
    int tile_h,
    int x,
    int y,
    int w,
    int h
) {
    if (w <= 0 || h <= 0) {
        return;
    }
    if (w < 5 || h < 3) {
        wm_tile_image(path, tile_w, tile_h, x, y, w, h);
        return;
    }
    wm_tile_image(path, tile_w, tile_h, x + 2, y, w - 4, 1);
    wm_tile_image(path, tile_w, tile_h, x + 1, y + 1, w - 2, 1);
    if (h > 2) {
        wm_tile_image(path, tile_w, tile_h, x, y + 2, w, h - 2);
    }
}

static void wm_draw_window(const wm_window_t *win, int focused) {
    int border = focused ? wm_color(236, 244, 255) : wm_color(58, 76, 98);
    int title = focused ? wm_color(72, 112, 162) : wm_color(44, 64, 88);
    int x = win->x;
    int y = win->y;
    int w = win->w;
    int h = win->h;
    if (!wm_rect_intersects_draw(x - WM_WIN_BORDER, y - WM_WIN_BORDER, w + WM_WIN_BORDER * 2, h + WM_WIN_BORDER * 2)) {
        return;
    }

    wm_fill_round_rect2(
        x - WM_WIN_BORDER,
        y - WM_WIN_BORDER,
        w + WM_WIN_BORDER * 2,
        h + WM_WIN_BORDER * 2,
        (uint32_t)border
    );

    wm_fill_round_rect2(x, y, w, h, (uint32_t)wm_color(24, 34, 48));
    if (wm_theme_window_frame_enabled) {
        wm_tile_round_rect2(
            THEME_WINDOW_FRAME_PATH,
            wm_theme_window_frame_w,
            wm_theme_window_frame_h,
            x,
            y,
            w,
            h
        );
    }

    if (wm_theme_window_title_enabled) {
        wm_tile_round_top_rect2(
            THEME_WINDOW_TITLE_PATH,
            wm_theme_window_title_w,
            wm_theme_window_title_h,
            x,
            y,
            w,
            WM_TITLE_H
        );
    } else {
        wm_fill_round_top_rect2(x, y, w, WM_TITLE_H, (uint32_t)title);
    }

    int close_x = x + w - 18;
    int close_y = y + 4;
    console_graphics_fill_rect(close_x, close_y, 12, 12, (uint32_t)wm_color(190, 70, 70));
    wm_text(close_x + 2, close_y + 2, "X", wm_color(250, 250, 250), 1);
    wm_text(x + 8, y + 7, win->title, wm_color(236, 244, 252), 1);

    int body_x = x + 6;
    int body_y = y + WM_TITLE_H + 6;
    int body_w = w - 12;
    int body_h = h - WM_TITLE_H - 12;
    if (body_w > 0 && body_h > 0) {
        if (wm_theme_window_body_enabled) {
            wm_tile_image(
                THEME_WINDOW_BODY_PATH,
                wm_theme_window_body_w,
                wm_theme_window_body_h,
                body_x,
                body_y,
                body_w,
                body_h
            );
        } else {
            console_graphics_fill_rect(body_x, body_y, body_w, body_h, (uint32_t)wm_color(16, 24, 36));
        }
    }

    if (win->kind == WM_KIND_DEMO) {
        console_graphics_fill_rect(body_x + 4, body_y + 4, body_w - 8, body_h - 8, (uint32_t)wm_color(14, 22, 34));
        console_graphics_draw_line(body_x + 8, body_y + 8, body_x + body_w - 8, body_y + body_h - 8, (uint32_t)wm_color(244, 136, 92));
        console_graphics_draw_line(body_x + body_w - 8, body_y + 8, body_x + 8, body_y + body_h - 8, (uint32_t)wm_color(96, 186, 244));
        wm_text(body_x + 18, body_y + 14, "Demo Scene", wm_color(236, 244, 252), 1);
    } else if (win->kind == WM_KIND_TERMINAL) {
        wm_draw_terminal(win, body_x, body_y, body_w, body_h, focused);
    } else {
        wm_draw_lines(win, body_x + 8, body_y + 8, 16);
    }
}

static void wm_draw_start_menu(void) {
    static const char *items[4] = {"Terminal", "Files", "Demo", "Close all"};
    int x, y, w, h;
    wm_start_menu_rect(&x, &y, &w, &h);
    if (!wm_rect_intersects_draw(x, y, w, h)) {
        return;
    }
    if (wm_theme_start_menu_enabled) {
        wm_tile_image(
            THEME_START_MENU_PATH,
            wm_theme_start_menu_w,
            wm_theme_start_menu_h,
            x,
            y,
            w,
            h
        );
    } else {
        console_graphics_fill_rect(x, y, w, h, (uint32_t)wm_color(24, 34, 48));
        console_graphics_fill_rect(x, y, w, 24, (uint32_t)wm_color(52, 80, 120));
    }
    wm_text(x + 8, y + 8, "Start", wm_color(240, 248, 255), 1);
    for (int i = 0; i < 4; i++) {
        int ey = y + 8 + i * 24;
        console_graphics_fill_rect(x + 6, ey, w - 12, 20, (uint32_t)wm_color(28, 42, 62));
        wm_text(x + 12, ey + 6, items[i], wm_color(224, 236, 248), 1);
    }
}

static void wm_draw_taskbar(void) {
    int y = wm_screen_h - WM_TASKBAR_H;
    if (!wm_rect_intersects_draw(0, y, wm_screen_w, WM_TASKBAR_H)) {
        return;
    }
    if (wm_theme_taskbar_enabled) {
        wm_tile_image(
            THEME_TASKBAR_PATH,
            wm_theme_taskbar_w,
            wm_theme_taskbar_h,
            0,
            y,
            wm_screen_w,
            WM_TASKBAR_H
        );
    } else {
        console_graphics_fill_rect(0, y, wm_screen_w, WM_TASKBAR_H, (uint32_t)wm_color(18, 24, 32));
    }
    console_graphics_draw_line(0, y, wm_screen_w - 1, y, (uint32_t)wm_color(58, 84, 108));

    int sx, sy, sw, sh;
    wm_start_button_rect(&sx, &sy, &sw, &sh);
    if (wm_start_menu_open) {
        console_graphics_fill_rect(sx, sy, sw, sh, (uint32_t)wm_color(66, 102, 146));
    } else {
        console_graphics_fill_rect(sx, sy, sw, sh, (uint32_t)wm_color(34, 52, 74));
    }
    wm_text(sx + 20, sy + 8, "Start", wm_color(232, 240, 248), 1);
    wm_text(96, y + 10, wm_dragging ? "PythonOS WM [drag]" : "PythonOS WM [idle]", wm_color(216, 228, 242), 1);

    int tx = 250;
    for (int i = 0; i < wm_window_count && tx < wm_screen_w - 120; i++) {
        if (i == wm_focused) {
            console_graphics_fill_rect(tx - 4, y + 6, 96, 22, (uint32_t)wm_color(60, 96, 138));
        } else {
            console_graphics_fill_rect(tx - 4, y + 6, 96, 22, (uint32_t)wm_color(34, 50, 70));
        }
        wm_text(tx, y + 12, wm_windows[i].title, wm_color(230, 238, 248), 1);
        tx += 102;
    }
}

static void wm_draw_cursor(int x, int y) {
    if (wm_cursor_image_enabled) {
        (void)draw_rootfs_image_cached(CURSOR_PATH, x, y, 1);
        return;
    }
    console_graphics_fill_rect(x, y, 2, 14, (uint32_t)wm_color(246, 250, 255));
    console_graphics_fill_rect(x + 2, y + 12, 7, 2, (uint32_t)wm_color(246, 250, 255));
}

static void wm_draw_scene(void) {
    wm_draw_background();
    wm_draw_icons();
    for (int i = 0; i < wm_window_count; i++) {
        wm_draw_window(&wm_windows[i], i == wm_focused);
    }
    wm_draw_taskbar();
    if (wm_start_menu_open) {
        wm_draw_start_menu();
    }
}

static void wm_overlay_restore(void) {
    if (!wm_overlay_enabled) {
        return;
    }
    console_graphics_overlay_restore();
}

static int wm_overlay_draw_cursor(void) {
    if (!wm_overlay_enabled) {
        wm_draw_cursor(wm_cursor_x, wm_cursor_y);
        return 1;
    }
    if (!console_graphics_overlay_capture(wm_cursor_x, wm_cursor_y, wm_cursor_draw_w, wm_cursor_draw_h)) {
        return 0;
    }
    wm_draw_cursor(wm_cursor_x, wm_cursor_y);
    return 1;
}

static void wm_full_redraw(void) {
    wm_draw_x0 = 0;
    wm_draw_y0 = 0;
    wm_draw_x1 = wm_screen_w;
    wm_draw_y1 = wm_screen_h;
    wm_overlay_restore();
    wm_draw_scene();
    if (!wm_overlay_draw_cursor()) {
        wm_draw_cursor(wm_cursor_x, wm_cursor_y);
    }
}

static int wm_partial_redraw(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) {
        return 1;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > wm_screen_w) {
        w = wm_screen_w - x;
    }
    if (y + h > wm_screen_h) {
        h = wm_screen_h - y;
    }
    if (w <= 0 || h <= 0) {
        return 1;
    }

    wm_draw_x0 = x;
    wm_draw_y0 = y;
    wm_draw_x1 = x + w;
    wm_draw_y1 = y + h;

    wm_overlay_restore();
    console_graphics_clip(x, y, w, h);
    wm_draw_scene();
    console_graphics_clip_reset();
    if (!wm_overlay_draw_cursor()) {
        wm_draw_cursor(wm_cursor_x, wm_cursor_y);
    }
    return 1;
}

static void wm_redraw_window_by_index(int index) {
    if (index < 0 || index >= wm_window_count) {
        wm_full_redraw();
        return;
    }
    int x, y, w, h;
    wm_window_outer_rect_from(&wm_windows[index], &x, &y, &w, &h);
    if (!wm_partial_redraw(x, y, w, h)) {
        wm_full_redraw();
    }
}

static int wm_window_hit_test(int x, int y, int *out_index, int *out_region) {
    // region: 0=body, 1=title, 2=close
    for (int i = wm_window_count - 1; i >= 0; i--) {
        wm_window_t *win = &wm_windows[i];
        if (x >= win->x && x < win->x + win->w && y >= win->y && y < win->y + win->h) {
            int close_x = win->x + win->w - 18;
            int close_y = win->y + 4;
            *out_index = i;
            if (x >= close_x && x < close_x + 12 && y >= close_y && y < close_y + 12) {
                *out_region = 2;
            } else if (y < win->y + WM_TITLE_H) {
                *out_region = 1;
            } else {
                *out_region = 0;
            }
            return 1;
        }
    }
    return 0;
}

static void wm_clamp_cursor(void) {
    int max_x = wm_screen_w - wm_cursor_draw_w;
    int max_y = wm_screen_h - wm_cursor_draw_h;
    if (max_x < 0) {
        max_x = 0;
    }
    if (max_y < 0) {
        max_y = 0;
    }
    wm_cursor_x = wm_clamp(wm_cursor_x, 0, max_x);
    wm_cursor_y = wm_clamp(wm_cursor_y, 0, max_y);
}

static void wm_terminal_handle_key(wm_window_t *win, int key_event, int *out_dirty) {
    if (win == NULL || win->kind != WM_KIND_TERMINAL) {
        return;
    }

    if (key_event == KEY_EVENT_BACKSPACE) {
        size_t n = strlen(win->input);
        if (n > 0) {
            win->input[n - 1] = '\0';
            *out_dirty = 1;
        }
        return;
    }

    if (key_event == KEY_EVENT_ENTER) {
        char prompt_line[WM_MAX_LINE_LEN + 8];
        prompt_line[0] = '\0';
        wm_append_text(prompt_line, sizeof(prompt_line), "pyos$ ");
        wm_append_text(prompt_line, sizeof(prompt_line), win->input);
        wm_window_push_line(win, prompt_line);
        wm_set_event_terminal_enter(win->id, win->input);
        win->input[0] = '\0';
        *out_dirty = 1;
        return;
    }

    if (key_event >= 32 && key_event <= 126) {
        size_t n = strlen(win->input);
        if (n < WM_MAX_LINE_LEN) {
            win->input[n] = (char)key_event;
            win->input[n + 1] = '\0';
            *out_dirty = 1;
        }
    }
}

static void wm_handle_activate(int *dirty_x, int *dirty_y, int *dirty_w, int *dirty_h) {
    if (wm_dragging) {
        wm_dragging = 0;
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
        return;
    }

    int sx, sy, sw, sh;
    wm_start_button_rect(&sx, &sy, &sw, &sh);
    if (wm_cursor_x >= sx && wm_cursor_x < sx + sw && wm_cursor_y >= sy && wm_cursor_y < sy + sh) {
        wm_start_menu_open = !wm_start_menu_open;
        int mx, my, mw, mh;
        wm_start_menu_rect(&mx, &my, &mw, &mh);
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, mx, my, mw, mh);
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
        return;
    }

    if (wm_start_menu_open) {
        int hit = wm_start_menu_hit(wm_cursor_x, wm_cursor_y);
        int mx, my, mw, mh;
        wm_start_menu_rect(&mx, &my, &mw, &mh);
        wm_start_menu_open = 0;
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, mx, my, mw, mh);
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);

        if (hit == 0) {
            (void)wm_open_window_kind(WM_KIND_TERMINAL);
            wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, 0, wm_screen_w, wm_screen_h);
            return;
        } else if (hit == 1) {
            (void)wm_open_window_kind(WM_KIND_FILES);
            wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, 0, wm_screen_w, wm_screen_h);
            return;
        } else if (hit == 2) {
            (void)wm_open_window_kind(WM_KIND_DEMO);
            wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, 0, wm_screen_w, wm_screen_h);
            return;
        } else if (hit == 3) {
            wm_window_count = 0;
            wm_focused = -1;
            wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, 0, wm_screen_w, wm_screen_h);
            return;
        }
    }

    int idx = -1;
    int region = 0;
    if (wm_window_hit_test(wm_cursor_x, wm_cursor_y, &idx, &region)) {
        int old_rect_x = 0, old_rect_y = 0, old_rect_w = 0, old_rect_h = 0;
        wm_window_outer_rect_from(&wm_windows[idx], &old_rect_x, &old_rect_y, &old_rect_w, &old_rect_h);

        wm_focused = wm_focus_window(idx);
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, old_rect_x, old_rect_y, old_rect_w, old_rect_h);

        if (region == 2) {
            wm_window_t closing = wm_windows[wm_focused];
            int cx, cy, cw, ch;
            wm_window_outer_rect_from(&closing, &cx, &cy, &cw, &ch);
            (void)wm_close_window_index(wm_focused);
            wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, cx, cy, cw, ch);
            wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
            return;
        }
        if (region == 1) {
            wm_dragging = 1;
            wm_drag_offset_x = wm_cursor_x - wm_windows[wm_focused].x;
            wm_drag_offset_y = wm_cursor_y - wm_windows[wm_focused].y;
            wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
        }
        int nx, ny, nw, nh;
        wm_window_outer_rect_from(&wm_windows[wm_focused], &nx, &ny, &nw, &nh);
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, nx, ny, nw, nh);
        return;
    }

    int icon_idx = wm_icon_hit(wm_cursor_x, wm_cursor_y);
    if (icon_idx >= 0) {
        if (icon_idx == 0) {
            (void)wm_open_window_kind(WM_KIND_TERMINAL);
        } else if (icon_idx == 1) {
            (void)wm_open_window_kind(WM_KIND_FILES);
        } else {
            (void)wm_open_window_kind(WM_KIND_DEMO);
        }
        wm_union_rect(dirty_x, dirty_y, dirty_w, dirty_h, 0, 0, wm_screen_w, wm_screen_h);
    }
}

static int wm_move_delta_from_key(int key_event, int *dx, int *dy) {
    *dx = 0;
    *dy = 0;
    int step = 8;
    if (key_event == KEY_EVENT_LEFT || key_event == 'a' || key_event == 'A' || key_event == 'j' || key_event == 'J') {
        *dx = -step;
        return 1;
    }
    if (key_event == KEY_EVENT_RIGHT || key_event == 'd' || key_event == 'D' || key_event == 'l' || key_event == 'L') {
        *dx = step;
        return 1;
    }
    if (key_event == KEY_EVENT_UP || key_event == 'w' || key_event == 'W' || key_event == 'i' || key_event == 'I') {
        *dy = -step;
        return 1;
    }
    if (key_event == KEY_EVENT_DOWN || key_event == 's' || key_event == 'S' || key_event == 'k' || key_event == 'K') {
        *dy = step;
        return 1;
    }
    return 0;
}

static void wm_process_once(void) {
    int dirty_x = 0;
    int dirty_y = 0;
    int dirty_w = 0;
    int dirty_h = 0;
    int scene_dirty = 0;
    int cursor_moved = 0;

    mouse_event_t mouse_event;
    if (mouse_poll_event(&mouse_event)) {
        int mdx = mouse_event.dx;
        int mdy = mouse_event.dy;
        uint32_t next_buttons = mouse_event.buttons;
        if (mdx != 0 || mdy != 0) {
            wm_cursor_x += mdx;
            wm_cursor_y += mdy;
            wm_clamp_cursor();
            cursor_moved = 1;

            if (wm_dragging && wm_focused >= 0 && wm_focused < wm_window_count) {
                wm_window_t *win = &wm_windows[wm_focused];
                int ox, oy, ow, oh;
                wm_window_outer_rect_from(win, &ox, &oy, &ow, &oh);
                win->x = wm_cursor_x - wm_drag_offset_x;
                win->y = wm_cursor_y - wm_drag_offset_y;
                wm_clamp_window(win);
                int nx, ny, nw, nh;
                wm_window_outer_rect_from(win, &nx, &ny, &nw, &nh);
                wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, ox, oy, ow, oh);
                wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, nx, ny, nw, nh);
                scene_dirty = 1;
            }
        }

        int left_was = (wm_mouse_buttons & MOUSE_BUTTON_LEFT) != 0;
        int left_is = (next_buttons & MOUSE_BUTTON_LEFT) != 0;

        if (left_is && !left_was) {
            wm_handle_activate(&dirty_x, &dirty_y, &dirty_w, &dirty_h);
            scene_dirty = 1;
        } else if (!left_is && left_was && wm_dragging) {
            wm_dragging = 0;
            wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
            scene_dirty = 1;
        }

        wm_mouse_buttons = next_buttons;
    }

    int key_event = poll_input_key_event();
    if (key_event != KEY_EVENT_NONE) {
        if (wm_focused >= 0 && wm_focused < wm_window_count) {
            int before_count = wm_windows[wm_focused].line_count;
            size_t before_len = strlen(wm_windows[wm_focused].input);
            wm_terminal_handle_key(&wm_windows[wm_focused], key_event, &scene_dirty);
            if (scene_dirty && wm_windows[wm_focused].kind == WM_KIND_TERMINAL) {
                int wx, wy, ww, wh;
                wm_window_outer_rect_from(&wm_windows[wm_focused], &wx, &wy, &ww, &wh);
                wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, wx, wy, ww, wh);
            }
            (void)before_count;
            (void)before_len;
        }

        if (!scene_dirty || key_event == KEY_EVENT_TAB || key_event == KEY_EVENT_DELETE || key_event == KEY_EVENT_ESCAPE || key_event == 'q' || key_event == 'Q' || key_event == KEY_EVENT_ENTER || key_event == ' ') {
            int dx = 0;
            int dy = 0;
            if (wm_move_delta_from_key(key_event, &dx, &dy)) {
                wm_cursor_x += dx;
                wm_cursor_y += dy;
                wm_clamp_cursor();
                cursor_moved = 1;
                if (wm_dragging && wm_focused >= 0 && wm_focused < wm_window_count) {
                    wm_window_t *win = &wm_windows[wm_focused];
                    int ox, oy, ow, oh;
                    wm_window_outer_rect_from(win, &ox, &oy, &ow, &oh);
                    win->x = wm_cursor_x - wm_drag_offset_x;
                    win->y = wm_cursor_y - wm_drag_offset_y;
                    wm_clamp_window(win);
                    int nx, ny, nw, nh;
                    wm_window_outer_rect_from(win, &nx, &ny, &nw, &nh);
                    wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, ox, oy, ow, oh);
                    wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, nx, ny, nw, nh);
                    scene_dirty = 1;
                }
            } else if (key_event == KEY_EVENT_TAB) {
                if (wm_window_count > 0) {
                    int old = wm_focused;
                    wm_focused = (wm_focused + 1) % wm_window_count;
                    wm_focused = wm_focus_window(wm_focused);
                    wm_dragging = 0;
                    if (old >= 0 && old < wm_window_count) {
                        int ox, oy, ow, oh;
                        wm_window_outer_rect_from(&wm_windows[old], &ox, &oy, &ow, &oh);
                        wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, ox, oy, ow, oh);
                    }
                    if (wm_focused >= 0 && wm_focused < wm_window_count) {
                        int nx, ny, nw, nh;
                        wm_window_outer_rect_from(&wm_windows[wm_focused], &nx, &ny, &nw, &nh);
                        wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, nx, ny, nw, nh);
                    }
                    wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
                    scene_dirty = 1;
                }
            } else if (key_event == 'x' || key_event == 'X' || key_event == KEY_EVENT_DELETE) {
                if (wm_focused >= 0 && wm_focused < wm_window_count) {
                    int cx, cy, cw, ch;
                    wm_window_outer_rect_from(&wm_windows[wm_focused], &cx, &cy, &cw, &ch);
                    (void)wm_close_window_index(wm_focused);
                    wm_dragging = 0;
                    wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, cx, cy, cw, ch);
                    wm_union_rect(&dirty_x, &dirty_y, &dirty_w, &dirty_h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
                    scene_dirty = 1;
                }
            } else if (key_event == KEY_EVENT_ESCAPE || key_event == 'q' || key_event == 'Q') {
                wm_set_event_quit();
            } else if (key_event == KEY_EVENT_ENTER || key_event == ' ') {
                wm_handle_activate(&dirty_x, &dirty_y, &dirty_w, &dirty_h);
                scene_dirty = 1;
            }
        }
    }

    if (scene_dirty) {
        if (dirty_w > 0 && dirty_h > 0) {
            if (!wm_partial_redraw(dirty_x, dirty_y, dirty_w, dirty_h)) {
                wm_full_redraw();
            }
        } else {
            wm_full_redraw();
        }
    } else if (cursor_moved) {
        wm_overlay_restore();
        if (!wm_overlay_draw_cursor()) {
            wm_full_redraw();
        }
    }
}

static mp_obj_t mp_wm_available(void) {
    return mp_obj_new_bool(console_graphics_available());
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_wm_available_obj, mp_wm_available);

static mp_obj_t mp_wm_start(void) {
    if (!console_graphics_available()) {
        mp_raise_msg(&mp_type_RuntimeError, MP_ERROR_TEXT("graphics unavailable"));
    }
    wm_screen_w = (int)console_graphics_width();
    wm_screen_h = (int)console_graphics_height();
    wm_window_count = 0;
    wm_next_id = 1;
    wm_focused = -1;
    wm_dragging = 0;
    wm_drag_offset_x = 0;
    wm_drag_offset_y = 0;
    wm_start_menu_open = 0;
    wm_mouse_buttons = 0;
    wm_pending_event = WM_EVT_NONE;
    wm_pending_window_id = -1;
    wm_pending_text[0] = '\0';

    wm_cursor_x = wm_icon_x(0) + 20;
    wm_cursor_y = WM_ICON_Y + 24;

    wm_wallpaper_enabled = 0;
    wm_wallpaper_w = 0;
    wm_wallpaper_h = 0;
    wm_cursor_image_enabled = 0;
    wm_cursor_image_w = 17;
    wm_cursor_image_h = 17;
    wm_cursor_draw_w = 17;
    wm_cursor_draw_h = 17;
    wm_theme_window_frame_enabled = 0;
    wm_theme_window_frame_w = 0;
    wm_theme_window_frame_h = 0;
    wm_theme_window_title_enabled = 0;
    wm_theme_window_title_w = 0;
    wm_theme_window_title_h = 0;
    wm_theme_window_body_enabled = 0;
    wm_theme_window_body_w = 0;
    wm_theme_window_body_h = 0;
    wm_theme_taskbar_enabled = 0;
    wm_theme_taskbar_w = 0;
    wm_theme_taskbar_h = 0;
    wm_theme_start_menu_enabled = 0;
    wm_theme_start_menu_w = 0;
    wm_theme_start_menu_h = 0;

    const uint8_t *img_data = NULL;
    size_t img_len = 0;
    int iw = 0, ih = 0, channels = 0;

    console_graphics_cache_image_clear();
    if (load_rootfs_image_cached(WALLPAPER_PATH, &img_data, &img_len) &&
        console_graphics_cache_image(img_data, img_len) &&
        console_graphics_cache_image_info(&iw, &ih, &channels) &&
        iw > 0 && ih > 0) {
        wm_wallpaper_enabled = 1;
        wm_wallpaper_w = iw;
        wm_wallpaper_h = ih;
    } else {
        size_t default_len = 0;
        if (build_default_wallpaper_asset(&default_len) &&
            console_graphics_cache_image(generated_pim_buf, default_len) &&
            console_graphics_cache_image_info(&iw, &ih, &channels) &&
            iw > 0 && ih > 0) {
            wm_wallpaper_enabled = 1;
            wm_wallpaper_w = iw;
            wm_wallpaper_h = ih;
        } else {
            console_graphics_cache_image_clear();
        }
    }

    if (load_rootfs_image_cached(CURSOR_PATH, &img_data, &img_len) &&
        console_graphics_image_info(img_data, img_len, &iw, &ih, &channels) &&
        iw > 0 && ih > 0 && (iw * ih) <= (128 * 128)) {
        wm_cursor_image_enabled = 1;
        wm_cursor_image_w = iw;
        wm_cursor_image_h = ih;
        wm_cursor_draw_w = iw;
        wm_cursor_draw_h = ih;
    }

    wm_try_load_theme_image(
        THEME_WINDOW_FRAME_PATH,
        1024 * 1024,
        &wm_theme_window_frame_enabled,
        &wm_theme_window_frame_w,
        &wm_theme_window_frame_h
    );
    wm_try_load_theme_image(
        THEME_WINDOW_TITLE_PATH,
        1024 * 1024,
        &wm_theme_window_title_enabled,
        &wm_theme_window_title_w,
        &wm_theme_window_title_h
    );
    wm_try_load_theme_image(
        THEME_WINDOW_BODY_PATH,
        1024 * 1024,
        &wm_theme_window_body_enabled,
        &wm_theme_window_body_w,
        &wm_theme_window_body_h
    );
    wm_try_load_theme_image(
        THEME_TASKBAR_PATH,
        1024 * 1024,
        &wm_theme_taskbar_enabled,
        &wm_theme_taskbar_w,
        &wm_theme_taskbar_h
    );
    wm_try_load_theme_image(
        THEME_START_MENU_PATH,
        1024 * 1024,
        &wm_theme_start_menu_enabled,
        &wm_theme_start_menu_w,
        &wm_theme_start_menu_h
    );

    wm_clamp_cursor();
    wm_overlay_enabled = 1;
    console_graphics_set_cursor_visible(0);
    wm_running = 1;
    wm_full_redraw();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_wm_start_obj, mp_wm_start);

static mp_obj_t mp_wm_stop(void) {
    if (wm_running) {
        wm_overlay_restore();
        console_graphics_set_cursor_visible(1);
        console_graphics_clear(0x000000u);
        console_graphics_cache_image_clear();
        wm_running = 0;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_wm_stop_obj, mp_wm_stop);

static mp_obj_t mp_wm_poll(void) {
    if (!wm_running) {
        return mp_const_none;
    }

    wm_process_once();
    if (wm_pending_event == WM_EVT_NONE) {
        return mp_const_none;
    }

    mp_obj_t out = mp_const_none;
    if (wm_pending_event == WM_EVT_QUIT) {
        mp_obj_t items[1];
        items[0] = mp_obj_new_str("quit", 4);
        out = mp_obj_new_tuple(1, items);
    } else if (wm_pending_event == WM_EVT_TERMINAL_ENTER) {
        mp_obj_t items[3];
        items[0] = mp_obj_new_str("terminal_enter", 14);
        items[1] = mp_obj_new_int(wm_pending_window_id);
        items[2] = mp_obj_new_str(wm_pending_text, strlen(wm_pending_text));
        out = mp_obj_new_tuple(3, items);
    }

    wm_pending_event = WM_EVT_NONE;
    wm_pending_window_id = -1;
    wm_pending_text[0] = '\0';
    return out;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_wm_poll_obj, mp_wm_poll);

static wm_kind_t wm_kind_from_str(const char *kind) {
    if (strcmp(kind, "terminal") == 0) {
        return WM_KIND_TERMINAL;
    }
    if (strcmp(kind, "files") == 0) {
        return WM_KIND_FILES;
    }
    return WM_KIND_DEMO;
}

static mp_obj_t mp_wm_open(mp_obj_t kind_obj) {
    const char *kind = mp_obj_str_get_str(kind_obj);
    int id = wm_open_window_kind(wm_kind_from_str(kind));
    wm_full_redraw();
    if (id < 0) {
        return mp_const_none;
    }
    return mp_obj_new_int(id);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_wm_open_obj, mp_wm_open);

static mp_obj_t mp_wm_close(mp_obj_t id_obj) {
    int id = mp_obj_get_int(id_obj);
    int index = wm_find_window_index_by_id(id);
    if (index >= 0) {
        int x, y, w, h;
        wm_window_outer_rect_from(&wm_windows[index], &x, &y, &w, &h);
        (void)wm_close_window_index(index);
        wm_union_rect(&x, &y, &w, &h, 0, wm_screen_h - WM_TASKBAR_H, wm_screen_w, WM_TASKBAR_H);
        if (!wm_partial_redraw(x, y, w, h)) {
            wm_full_redraw();
        }
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_wm_close_obj, mp_wm_close);

static mp_obj_t mp_wm_term_write(mp_obj_t id_obj, mp_obj_t line_obj) {
    int id = mp_obj_get_int(id_obj);
    int index = wm_find_window_index_by_id(id);
    if (index < 0) {
        return mp_const_none;
    }
    wm_window_t *win = &wm_windows[index];
    if (win->kind != WM_KIND_TERMINAL) {
        return mp_const_none;
    }
    wm_window_push_line(win, mp_obj_str_get_str(line_obj));
    wm_redraw_window_by_index(index);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(mp_wm_term_write_obj, mp_wm_term_write);

static mp_obj_t mp_wm_term_clear(mp_obj_t id_obj) {
    int id = mp_obj_get_int(id_obj);
    int index = wm_find_window_index_by_id(id);
    if (index < 0) {
        return mp_const_none;
    }
    wm_window_t *win = &wm_windows[index];
    if (win->kind != WM_KIND_TERMINAL) {
        return mp_const_none;
    }
    win->line_count = 0;
    win->input[0] = '\0';
    wm_redraw_window_by_index(index);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_wm_term_clear_obj, mp_wm_term_clear);

static mp_obj_t mp_wm_set_lines(mp_obj_t id_obj, mp_obj_t lines_obj) {
    int id = mp_obj_get_int(id_obj);
    int index = wm_find_window_index_by_id(id);
    if (index < 0) {
        return mp_const_none;
    }
    wm_window_t *win = &wm_windows[index];
    size_t len = 0;
    mp_obj_t *items = NULL;
    mp_obj_get_array(lines_obj, &len, &items);
    win->line_count = 0;
    size_t limit = len < WM_MAX_LINES ? len : WM_MAX_LINES;
    for (size_t i = 0; i < limit; i++) {
        const char *s = mp_obj_str_get_str(items[i]);
        wm_window_push_line(win, s);
    }
    wm_redraw_window_by_index(index);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(mp_wm_set_lines_obj, mp_wm_set_lines);

static const mp_rom_map_elem_t mp_wm_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_wm) },
    { MP_ROM_QSTR(MP_QSTR_available), MP_ROM_PTR(&mp_wm_available_obj) },
    { MP_ROM_QSTR(MP_QSTR_start), MP_ROM_PTR(&mp_wm_start_obj) },
    { MP_ROM_QSTR(MP_QSTR_stop), MP_ROM_PTR(&mp_wm_stop_obj) },
    { MP_ROM_QSTR(MP_QSTR_poll), MP_ROM_PTR(&mp_wm_poll_obj) },
    { MP_ROM_QSTR(MP_QSTR_open), MP_ROM_PTR(&mp_wm_open_obj) },
    { MP_ROM_QSTR(MP_QSTR_close), MP_ROM_PTR(&mp_wm_close_obj) },
    { MP_ROM_QSTR(MP_QSTR_term_write), MP_ROM_PTR(&mp_wm_term_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_term_clear), MP_ROM_PTR(&mp_wm_term_clear_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_lines), MP_ROM_PTR(&mp_wm_set_lines_obj) },
};
static MP_DEFINE_CONST_DICT(mp_wm_module_globals, mp_wm_module_globals_table);

const mp_obj_module_t mp_module_wm = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_wm_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_wm, mp_module_wm);

static mp_obj_t mp_fs_ls(void) {
    mp_obj_t list_obj = mp_obj_new_list(0, NULL);
    size_t count = fs_entry_count();

    for (size_t i = 0; i < count; i++) {
        char name[64];
        size_t size = 0;
        int status = fs_list_entry(i, name, sizeof(name), &size);
        if (status != FS_OK) {
            continue;
        }

        mp_obj_t tuple_items[2];
        tuple_items[0] = mp_obj_new_str(name, strlen(name));
        tuple_items[1] = mp_obj_new_int_from_uint((mp_uint_t)size);
        mp_obj_list_append(list_obj, mp_obj_new_tuple(2, tuple_items));
    }

    return list_obj;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_fs_ls_obj, mp_fs_ls);

static mp_obj_t mp_fs_read(mp_obj_t path_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    size_t file_size = 0;
    int status = fs_size(path, &file_size);
    if (status != FS_OK) {
        raise_fs_error(status);
    }

    vstr_t vstr;
    vstr_init_len(&vstr, file_size);
    size_t out_size = 0;
    status = fs_read(path, (uint8_t *)vstr.buf, file_size, &out_size);
    if (status != FS_OK) {
        raise_fs_error(status);
    }
    vstr.len = out_size;
    return mp_obj_new_str_from_vstr(&vstr);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_fs_read_obj, mp_fs_read);

static mp_obj_t mp_fs_write(mp_obj_t path_obj, mp_obj_t data_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    const uint8_t *data = NULL;
    size_t len = 0;
    fs_data_from_obj(data_obj, &data, &len);

    int status = fs_write(path, data, len);
    if (status != FS_OK) {
        raise_fs_error(status);
    }
    rootfs_image_cache.valid = 0;
    return mp_obj_new_int_from_uint((mp_uint_t)len);
}
static MP_DEFINE_CONST_FUN_OBJ_2(mp_fs_write_obj, mp_fs_write);

static mp_obj_t mp_fs_append(mp_obj_t path_obj, mp_obj_t data_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    const uint8_t *data = NULL;
    size_t len = 0;
    fs_data_from_obj(data_obj, &data, &len);

    int status = fs_append(path, data, len);
    if (status != FS_OK) {
        raise_fs_error(status);
    }
    rootfs_image_cache.valid = 0;
    return mp_obj_new_int_from_uint((mp_uint_t)len);
}
static MP_DEFINE_CONST_FUN_OBJ_2(mp_fs_append_obj, mp_fs_append);

static mp_obj_t mp_fs_rm(mp_obj_t path_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    int status = fs_delete(path);
    if (status != FS_OK) {
        raise_fs_error(status);
    }
    rootfs_image_cache.valid = 0;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_fs_rm_obj, mp_fs_rm);

static mp_obj_t mp_fs_exists(mp_obj_t path_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    return mp_obj_new_bool(fs_exists(path));
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_fs_exists_obj, mp_fs_exists);

static mp_obj_t mp_fs_size(mp_obj_t path_obj) {
    const char *path = mp_obj_str_get_str(path_obj);
    size_t file_size = 0;
    int status = fs_size(path, &file_size);
    if (status != FS_OK) {
        raise_fs_error(status);
    }
    return mp_obj_new_int_from_uint((mp_uint_t)file_size);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mp_fs_size_obj, mp_fs_size);

static mp_obj_t mp_fs_format(void) {
    fs_format();
    rootfs_image_cache.valid = 0;
    ensure_default_rootfs_assets();
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mp_fs_format_obj, mp_fs_format);

static const mp_rom_map_elem_t mp_fs_module_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__), MP_ROM_QSTR(MP_QSTR_fs) },
    { MP_ROM_QSTR(MP_QSTR_ls), MP_ROM_PTR(&mp_fs_ls_obj) },
    { MP_ROM_QSTR(MP_QSTR_read), MP_ROM_PTR(&mp_fs_read_obj) },
    { MP_ROM_QSTR(MP_QSTR_write), MP_ROM_PTR(&mp_fs_write_obj) },
    { MP_ROM_QSTR(MP_QSTR_append), MP_ROM_PTR(&mp_fs_append_obj) },
    { MP_ROM_QSTR(MP_QSTR_rm), MP_ROM_PTR(&mp_fs_rm_obj) },
    { MP_ROM_QSTR(MP_QSTR_exists), MP_ROM_PTR(&mp_fs_exists_obj) },
    { MP_ROM_QSTR(MP_QSTR_size), MP_ROM_PTR(&mp_fs_size_obj) },
    { MP_ROM_QSTR(MP_QSTR_format), MP_ROM_PTR(&mp_fs_format_obj) },
};
static MP_DEFINE_CONST_DICT(mp_fs_module_globals, mp_fs_module_globals_table);

const mp_obj_module_t mp_module_fs = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_fs_module_globals,
};

MP_REGISTER_MODULE(MP_QSTR_fs, mp_module_fs);

static int run_python_source(const char *source_name, const char *source) {
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_lexer_t *lex = mp_lexer_new_from_str_len(
            qstr_from_str(source_name),
            source,
            strlen(source),
            0
        );
        qstr source_name_qstr = lex->source_name;
        mp_parse_tree_t parse_tree = mp_parse(lex, MP_PARSE_FILE_INPUT);
        mp_obj_t module_fun = mp_compile(&parse_tree, source_name_qstr, false);
        mp_call_function_0(module_fun);
        nlr_pop();
        return 0;
    }

    mp_obj_print_exception(&mp_plat_print, MP_OBJ_FROM_PTR(nlr.ret_val));
    return -1;
}

void micropython_start(void) {
    int stack_dummy = 0;
    stack_top = (char *)&stack_dummy;

    fs_set_embedded_image(embedded_rootfs_data, embedded_rootfs_size);
    fs_init();
    rootfs_image_cache.valid = 0;
    if (!fs_is_writable() && embedded_rootfs_data != NULL && embedded_rootfs_size > 0) {
        console_write("Rootfs: embedded ISO snapshot (read-only)\n");
    }
    if (!fs_exists("README.txt")) {
        const char *readme = "PythonOS root filesystem\nUse: ls, cat, write, append, rm\n";
        fs_write("README.txt", (const uint8_t *)readme, strlen(readme));
    }
    ensure_default_rootfs_assets();
    show_boot_screen();

    mp_stack_ctrl_init();
    mp_stack_set_top((void *)stack_top);
    mp_stack_set_limit(64 * 1024);

    mp_init();
    readline_init0();

    console_write("MicroPython shell runtime ready\n");

    if (run_python_source("colorlib.py", py_colorlib_source) != 0) {
        console_write("\nColor library failed.\n");
        for (;;) {
            __asm__ volatile ("hlt");
        }
    }

    if (run_python_source("desktop.py", py_desktop_source) != 0) {
        console_write("\nDesktop module failed.\n");
    }

    if (run_python_source("image_viewer.py", py_image_viewer_source) != 0) {
        console_write("\nImage viewer module failed.\n");
    }

    int exit_code = run_python_source("shell.py", py_shell_source);
    if (exit_code != 0) {
        console_write("\nShell crashed.\n");
    } else {
        console_write("\nShell exited.\n");
    }

    for (;;) {
        __asm__ volatile ("hlt");
    }
}

int mp_hal_stdin_rx_chr(void) {
    mouse_event_t ignored_mouse_event;
    for (;;) {
        int c = serial_read_char_nonblocking();
        if (c >= 0) {
            if (c == '\n') {
                c = '\r';
            }
            return c;
        }

        // Keep shared PS/2 output buffer flowing while shell waits for keyboard input.
        (void)mouse_poll_event(&ignored_mouse_event);

        c = keyboard_poll_char();
        if (c >= 0) {
            if (c == '\n') {
                c = '\r';
            }
            return c;
        }
    }
}

mp_uint_t mp_hal_stdout_tx_strn(const char *str, size_t len) {
    for (size_t i = 0; i < len; i++) {
        console_putc(str[i]);
    }
    return len;
}

void mp_hal_delay_ms(mp_uint_t ms) {
    for (mp_uint_t i = 0; i < ms; i++) {
        for (volatile mp_uint_t spin = 0; spin < 5000; spin++) {
        }
    }
}

void mp_hal_delay_us(mp_uint_t us) {
    for (mp_uint_t i = 0; i < us; i++) {
        for (volatile mp_uint_t spin = 0; spin < 5; spin++) {
        }
    }
}

uint64_t mp_hal_time_ns(void) {
    return 0;
}

mp_lexer_t *mp_lexer_new_from_file(qstr filename) {
    (void)filename;
    mp_raise_OSError(MP_ENOENT);
}

mp_import_stat_t mp_import_stat(const char *path) {
    (void)path;
    return MP_IMPORT_STAT_NO_EXIST;
}

MP_NORETURN void nlr_jump_fail(void *val) {
    (void)val;
    for (;;) {
        __asm__ volatile ("hlt");
    }
}

MP_NORETURN void __fatal_error(const char *msg) {
    console_write("Fatal error: ");
    console_write(msg);
    console_write("\n");
    for (;;) {
        __asm__ volatile ("hlt");
    }
}
