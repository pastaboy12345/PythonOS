#include "console.h"
#include "serial.h"

#include <stddef.h>
#include <stdint.h>

#include "font_petme128_8x8.h"

#define VGA_WIDTH 80
#define VGA_HEIGHT 25

#define FONT_BASE_WIDTH 8
#define FONT_BASE_HEIGHT 8
#define FB_TEXT_CELL_WIDTH 16
#define FB_TEXT_CELL_HEIGHT 16

#define VGA_DEFAULT_COLOR 0x0F
#define VGA_DEFAULT_FG (VGA_DEFAULT_COLOR & 0x0F)
#define VGA_DEFAULT_BG ((VGA_DEFAULT_COLOR >> 4) & 0x0F)

#define DEFAULT_FG_RGB 0xFFFFFFu
#define DEFAULT_BG_RGB 0x000000u

#define ANSI_MAX_PARAMS 16

#define CURSOR_MAX_W FB_TEXT_CELL_WIDTH
#define CURSOR_MAX_H FB_TEXT_CELL_HEIGHT
#define CURSOR_MAX_BYTES (CURSOR_MAX_W * CURSOR_MAX_H * 4)

#define FB_OVERLAY_MAX_W 32
#define FB_OVERLAY_MAX_H 32
#define FB_OVERLAY_MAX_BYTES (FB_OVERLAY_MAX_W * FB_OVERLAY_MAX_H * 4)

#define PIM_HEADER_SIZE 12u
#define PNG_IDAT_MAX_BYTES (5u * 1024u * 1024u)
#define PNG_INFLATE_MAX_BYTES (40u * 1024u * 1024u)
#define FB_IMAGE_CACHE_MAX_BYTES (16u * 1024u * 1024u)
#define HUFF_MAX_BITS 15u
#define HUFF_MAX_SYMBOLS 320u

typedef enum {
    CONSOLE_BACKEND_VGA,
    CONSOLE_BACKEND_FRAMEBUFFER,
} console_backend_t;

typedef enum {
    ANSI_NONE,
    ANSI_ESC,
    ANSI_CSI,
} ansi_state_t;

typedef struct {
    volatile uint8_t *addr;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t bpp;
    uint8_t bytes_per_pixel;
    uint8_t red_field_position;
    uint8_t red_mask_size;
    uint8_t green_field_position;
    uint8_t green_mask_size;
    uint8_t blue_field_position;
    uint8_t blue_mask_size;
} framebuffer_state_t;

static volatile uint16_t *const vga_buffer = (volatile uint16_t *)0xB8000;

static const uint8_t vga_palette_rgb[16][3] = {
    {0x00, 0x00, 0x00}, {0x00, 0x00, 0xAA}, {0x00, 0xAA, 0x00}, {0x00, 0xAA, 0xAA},
    {0xAA, 0x00, 0x00}, {0xAA, 0x00, 0xAA}, {0xAA, 0x55, 0x00}, {0xAA, 0xAA, 0xAA},
    {0x55, 0x55, 0x55}, {0x55, 0x55, 0xFF}, {0x55, 0xFF, 0x55}, {0x55, 0xFF, 0xFF},
    {0xFF, 0x55, 0x55}, {0xFF, 0x55, 0xFF}, {0xFF, 0xFF, 0x55}, {0xFF, 0xFF, 0xFF},
};

static console_backend_t backend = CONSOLE_BACKEND_VGA;
static framebuffer_state_t fb;

static size_t cursor_row = 0;
static size_t cursor_col = 0;
static size_t console_cols = VGA_WIDTH;
static size_t console_rows = VGA_HEIGHT;
static size_t cell_width = FONT_BASE_WIDTH;
static size_t cell_height = FONT_BASE_HEIGHT;

static uint8_t color_attr = VGA_DEFAULT_COLOR;
static uint32_t fg_rgb = DEFAULT_FG_RGB;
static uint32_t bg_rgb = DEFAULT_BG_RGB;

static int fb_cursor_drawn = 0;
static int fb_cursor_enabled = 1;
static size_t fb_cursor_col = 0;
static size_t fb_cursor_row = 0;
static uint8_t fb_cursor_save[CURSOR_MAX_BYTES];

typedef struct {
    int valid;
    int x;
    int y;
    int w;
    int h;
    size_t row_bytes;
    uint8_t bytes_per_pixel;
    uint8_t pixels[FB_OVERLAY_MAX_BYTES];
} fb_overlay_state_t;

static fb_overlay_state_t fb_overlay;
static int fb_clip_enabled = 0;
static int fb_clip_x0 = 0;
static int fb_clip_y0 = 0;
static int fb_clip_x1 = 0;
static int fb_clip_y1 = 0;
static uint8_t png_idat_buf[PNG_IDAT_MAX_BYTES];
static uint8_t png_inflate_buf[PNG_INFLATE_MAX_BYTES];
static uint8_t fb_image_cache_pixels[FB_IMAGE_CACHE_MAX_BYTES];
static int fb_image_cache_valid = 0;
static int fb_image_cache_w = 0;
static int fb_image_cache_h = 0;
static int fb_image_cache_channels = 0;

static ansi_state_t ansi_state = ANSI_NONE;
static unsigned ansi_params[ANSI_MAX_PARAMS];
static unsigned ansi_param_count = 0;
static unsigned ansi_current_param = 0;
static int ansi_current_has_digits = 0;

static uint16_t make_cell(char c, uint8_t fg_bg) {
    return ((uint16_t)fg_bg << 8) | (uint8_t)c;
}

static uint32_t rgb_pack(uint8_t r, uint8_t g, uint8_t b) {
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static uint32_t vga_index_to_rgb(uint8_t idx) {
    idx &= 0x0F;
    return rgb_pack(vga_palette_rgb[idx][0], vga_palette_rgb[idx][1], vga_palette_rgb[idx][2]);
}

static uint8_t ansi_rgb_to_vga(unsigned r, unsigned g, unsigned b) {
    unsigned best = 0;
    unsigned best_distance = 0xFFFFFFFFu;

    if (r > 255) {
        r = 255;
    }
    if (g > 255) {
        g = 255;
    }
    if (b > 255) {
        b = 255;
    }

    for (unsigned i = 0; i < 16; i++) {
        int dr = (int)r - (int)vga_palette_rgb[i][0];
        int dg = (int)g - (int)vga_palette_rgb[i][1];
        int db = (int)b - (int)vga_palette_rgb[i][2];
        unsigned distance = (unsigned)(dr * dr + dg * dg + db * db);
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
        }
    }

    return (uint8_t)best;
}

static void ansi_256_to_rgb(unsigned value, unsigned *r, unsigned *g, unsigned *b) {
    if (value < 16) {
        *r = vga_palette_rgb[value][0];
        *g = vga_palette_rgb[value][1];
        *b = vga_palette_rgb[value][2];
        return;
    }

    if (value >= 16 && value <= 231) {
        unsigned idx = value - 16;
        unsigned rr = idx / 36;
        unsigned gg = (idx / 6) % 6;
        unsigned bb = idx % 6;
        *r = rr * 51;
        *g = gg * 51;
        *b = bb * 51;
        return;
    }

    if (value >= 232 && value <= 255) {
        unsigned gray = 8 + (value - 232) * 10;
        *r = gray;
        *g = gray;
        *b = gray;
        return;
    }

    *r = 255;
    *g = 255;
    *b = 255;
}

static int ansi_code_to_vga_fg(unsigned value, uint8_t *out) {
    switch (value) {
        case 30: *out = 0x0; return 1;
        case 31: *out = 0x4; return 1;
        case 32: *out = 0x2; return 1;
        case 33: *out = 0x6; return 1;
        case 34: *out = 0x1; return 1;
        case 35: *out = 0x5; return 1;
        case 36: *out = 0x3; return 1;
        case 37: *out = 0x7; return 1;
        case 90: *out = 0x8; return 1;
        case 91: *out = 0xC; return 1;
        case 92: *out = 0xA; return 1;
        case 93: *out = 0xE; return 1;
        case 94: *out = 0x9; return 1;
        case 95: *out = 0xD; return 1;
        case 96: *out = 0xB; return 1;
        case 97: *out = 0xF; return 1;
        default: return 0;
    }
}

static int ansi_code_to_vga_bg(unsigned value, uint8_t *out) {
    switch (value) {
        case 40: *out = 0x0; return 1;
        case 41: *out = 0x4; return 1;
        case 42: *out = 0x2; return 1;
        case 43: *out = 0x6; return 1;
        case 44: *out = 0x1; return 1;
        case 45: *out = 0x5; return 1;
        case 46: *out = 0x3; return 1;
        case 47: *out = 0x7; return 1;
        case 100: *out = 0x8; return 1;
        case 101: *out = 0xC; return 1;
        case 102: *out = 0xA; return 1;
        case 103: *out = 0xE; return 1;
        case 104: *out = 0x9; return 1;
        case 105: *out = 0xD; return 1;
        case 106: *out = 0xB; return 1;
        case 107: *out = 0xF; return 1;
        default: return 0;
    }
}

static void ansi_parser_reset(void) {
    ansi_param_count = 0;
    ansi_current_param = 0;
    ansi_current_has_digits = 0;
}

static void ansi_push_param(unsigned value) {
    if (ansi_param_count < ANSI_MAX_PARAMS) {
        ansi_params[ansi_param_count++] = value;
    }
}

static void set_console_colors(uint8_t fg, uint8_t bg, uint32_t fg_color, uint32_t bg_color) {
    color_attr = (uint8_t)(((bg & 0x0F) << 4) | (fg & 0x0F));
    fg_rgb = fg_color;
    bg_rgb = bg_color;
}

static unsigned scale_channel_to_field(unsigned channel, unsigned bits) {
    if (bits == 0) {
        return 0;
    }
    if (bits > 8) {
        bits = 8;
    }
    unsigned max = (1u << bits) - 1u;
    return (channel * max + 127u) / 255u;
}

static uint32_t fb_pack_color(uint32_t rgb) {
    unsigned r = (rgb >> 16) & 0xFF;
    unsigned g = (rgb >> 8) & 0xFF;
    unsigned b = rgb & 0xFF;

    unsigned rv = scale_channel_to_field(r, fb.red_mask_size);
    unsigned gv = scale_channel_to_field(g, fb.green_mask_size);
    unsigned bv = scale_channel_to_field(b, fb.blue_mask_size);

    return (rv << fb.red_field_position)
        | (gv << fb.green_field_position)
        | (bv << fb.blue_field_position);
}

static void fb_put_pixel(uint32_t x, uint32_t y, uint32_t rgb) {
    if (x >= fb.width || y >= fb.height) {
        return;
    }
    if (fb_clip_enabled) {
        if ((int)x < fb_clip_x0 || (int)x >= fb_clip_x1 || (int)y < fb_clip_y0 || (int)y >= fb_clip_y1) {
            return;
        }
    }

    uint32_t packed = fb_pack_color(rgb);
    volatile uint8_t *dst = fb.addr + (size_t)y * fb.pitch + (size_t)x * fb.bytes_per_pixel;

    if (fb.bytes_per_pixel == 4) {
        *(volatile uint32_t *)dst = packed;
    } else if (fb.bytes_per_pixel == 3) {
        dst[0] = (uint8_t)(packed & 0xFF);
        dst[1] = (uint8_t)((packed >> 8) & 0xFF);
        dst[2] = (uint8_t)((packed >> 16) & 0xFF);
    }
}

static void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb) {
    if (w == 0 || h == 0 || x >= fb.width || y >= fb.height) {
        return;
    }

    int x0 = (int)x;
    int y0 = (int)y;
    int x1 = x0 + (int)w;
    int y1 = y0 + (int)h;

    if (x1 > (int)fb.width) {
        x1 = (int)fb.width;
    }
    if (y1 > (int)fb.height) {
        y1 = (int)fb.height;
    }

    if (fb_clip_enabled) {
        if (x0 < fb_clip_x0) {
            x0 = fb_clip_x0;
        }
        if (y0 < fb_clip_y0) {
            y0 = fb_clip_y0;
        }
        if (x1 > fb_clip_x1) {
            x1 = fb_clip_x1;
        }
        if (y1 > fb_clip_y1) {
            y1 = fb_clip_y1;
        }
    }

    if (x1 <= x0 || y1 <= y0) {
        return;
    }

    x = (uint32_t)x0;
    y = (uint32_t)y0;
    w = (uint32_t)(x1 - x0);
    h = (uint32_t)(y1 - y0);

    if (fb.bytes_per_pixel == 4) {
        uint32_t packed = fb_pack_color(rgb);
        for (uint32_t py = 0; py < h; py++) {
            volatile uint32_t *row = (volatile uint32_t *)(fb.addr + (size_t)(y + py) * fb.pitch + (size_t)x * 4);
            for (uint32_t px = 0; px < w; px++) {
                row[px] = packed;
            }
        }
        return;
    }

    for (uint32_t py = 0; py < h; py++) {
        for (uint32_t px = 0; px < w; px++) {
            fb_put_pixel(x + px, y + py, rgb);
        }
    }
}

static void fb_fill_rect_i(int x, int y, int w, int h, uint32_t rgb) {
    if (w <= 0 || h <= 0) {
        return;
    }

    int x0 = x;
    int y0 = y;
    int x1 = x + w;
    int y1 = y + h;

    if (x1 <= 0 || y1 <= 0 || x0 >= (int)fb.width || y0 >= (int)fb.height) {
        return;
    }

    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > (int)fb.width) {
        x1 = (int)fb.width;
    }
    if (y1 > (int)fb.height) {
        y1 = (int)fb.height;
    }

    if (x1 <= x0 || y1 <= y0) {
        return;
    }

    fb_fill_rect((uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0), rgb);
}

static void fb_copy_cell_to_save(size_t col, size_t row) {
    size_t row_px = row * cell_height;
    size_t col_px = col * cell_width;
    size_t row_bytes = cell_width * fb.bytes_per_pixel;

    for (size_t y = 0; y < cell_height; y++) {
        volatile uint8_t *src = fb.addr + (row_px + y) * fb.pitch + col_px * fb.bytes_per_pixel;
        uint8_t *dst = fb_cursor_save + y * row_bytes;
        for (size_t x = 0; x < row_bytes; x++) {
            dst[x] = src[x];
        }
    }
}

static void fb_restore_cell_from_save(size_t col, size_t row) {
    size_t row_px = row * cell_height;
    size_t col_px = col * cell_width;
    size_t row_bytes = cell_width * fb.bytes_per_pixel;

    for (size_t y = 0; y < cell_height; y++) {
        volatile uint8_t *dst = fb.addr + (row_px + y) * fb.pitch + col_px * fb.bytes_per_pixel;
        uint8_t *src = fb_cursor_save + y * row_bytes;
        for (size_t x = 0; x < row_bytes; x++) {
            dst[x] = src[x];
        }
    }
}

static void fb_cursor_hide(void) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || !fb_cursor_drawn) {
        return;
    }

    if (fb_cursor_col < console_cols && fb_cursor_row < console_rows) {
        fb_restore_cell_from_save(fb_cursor_col, fb_cursor_row);
    }
    fb_cursor_drawn = 0;
}

static void fb_cursor_show(void) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }
    if (!fb_cursor_enabled) {
        return;
    }

    if (cursor_col >= console_cols || cursor_row >= console_rows) {
        fb_cursor_drawn = 0;
        return;
    }

    if (fb_cursor_drawn && fb_cursor_col == cursor_col && fb_cursor_row == cursor_row) {
        return;
    }

    if (fb_cursor_drawn) {
        fb_cursor_hide();
    }

    fb_copy_cell_to_save(cursor_col, cursor_row);

    uint32_t cursor_h = cell_height >= 16 ? 3 : 2;
    uint32_t x = (uint32_t)(cursor_col * cell_width);
    uint32_t y = (uint32_t)(cursor_row * cell_height + (cell_height - cursor_h));
    uint32_t cursor_rgb = fg_rgb ^ 0x00FFFFFFu;
    if (cursor_rgb == bg_rgb) {
        cursor_rgb = 0xFFFFFFu;
    }

    fb_fill_rect(x, y, (uint32_t)cell_width, cursor_h, cursor_rgb);

    fb_cursor_col = cursor_col;
    fb_cursor_row = cursor_row;
    fb_cursor_drawn = 1;
}

static void fb_draw_char_cell(size_t col, size_t row, char c) {
    uint32_t x0 = (uint32_t)(col * cell_width);
    uint32_t y0 = (uint32_t)(row * cell_height);

    uint8_t chr = (uint8_t)c;
    if (chr < 32 || chr > 127) {
        chr = '?';
    }

    const uint8_t *chr_data = &font_petme128_8x8[(chr - 32) * 8];
    uint32_t scale_x = (uint32_t)(cell_width / FONT_BASE_WIDTH);
    uint32_t scale_y = (uint32_t)(cell_height / FONT_BASE_HEIGHT);

    if (scale_x == 0) {
        scale_x = 1;
    }
    if (scale_y == 0) {
        scale_y = 1;
    }

    for (uint32_t gx = 0; gx < FONT_BASE_WIDTH; gx++) {
        uint8_t col_bits = chr_data[gx];
        for (uint32_t gy = 0; gy < FONT_BASE_HEIGHT; gy++) {
            uint32_t rgb = (col_bits & (1u << gy)) ? fg_rgb : bg_rgb;
            uint32_t px0 = x0 + gx * scale_x;
            uint32_t py0 = y0 + gy * scale_y;
            fb_fill_rect(px0, py0, scale_x, scale_y, rgb);
        }
    }

    uint32_t used_w = FONT_BASE_WIDTH * scale_x;
    uint32_t used_h = FONT_BASE_HEIGHT * scale_y;
    if (used_w < cell_width) {
        fb_fill_rect(x0 + used_w, y0, (uint32_t)(cell_width - used_w), (uint32_t)cell_height, bg_rgb);
    }
    if (used_h < cell_height) {
        fb_fill_rect(x0, y0 + used_h, (uint32_t)cell_width, (uint32_t)(cell_height - used_h), bg_rgb);
    }
}

static void draw_char_cell(size_t col, size_t row, char c) {
    if (backend == CONSOLE_BACKEND_FRAMEBUFFER) {
        fb_draw_char_cell(col, row, c);
    } else {
        vga_buffer[row * VGA_WIDTH + col] = make_cell(c, color_attr);
    }
}

static void scroll_if_needed(void) {
    if (cursor_row < console_rows) {
        return;
    }

    if (backend == CONSOLE_BACKEND_FRAMEBUFFER) {
        if (fb.height > cell_height) {
            uint32_t move_rows = fb.height - (uint32_t)cell_height;
            for (uint32_t y = 0; y < move_rows; y++) {
                volatile uint8_t *dst = fb.addr + (size_t)y * fb.pitch;
                volatile uint8_t *src = fb.addr + (size_t)(y + cell_height) * fb.pitch;
                for (uint32_t x = 0; x < fb.pitch; x++) {
                    dst[x] = src[x];
                }
            }
            fb_fill_rect(0, move_rows, fb.width, (uint32_t)cell_height, bg_rgb);
        }
        cursor_row = console_rows - 1;
        return;
    }

    for (size_t y = 1; y < console_rows; y++) {
        for (size_t x = 0; x < console_cols; x++) {
            vga_buffer[(y - 1) * VGA_WIDTH + x] = vga_buffer[y * VGA_WIDTH + x];
        }
    }

    for (size_t x = 0; x < console_cols; x++) {
        vga_buffer[(console_rows - 1) * VGA_WIDTH + x] = make_cell(' ', color_attr);
    }

    cursor_row = console_rows - 1;
}

static void erase_to_eol(void) {
    if (backend == CONSOLE_BACKEND_FRAMEBUFFER) {
        uint32_t x = (uint32_t)(cursor_col * cell_width);
        uint32_t y = (uint32_t)(cursor_row * cell_height);
        fb_fill_rect(x, y, fb.width - x, (uint32_t)cell_height, bg_rgb);
        return;
    }

    for (size_t x = cursor_col; x < console_cols; x++) {
        vga_buffer[cursor_row * VGA_WIDTH + x] = make_cell(' ', color_attr);
    }
}

static void erase_from_bol(void) {
    if (backend == CONSOLE_BACKEND_FRAMEBUFFER) {
        uint32_t y = (uint32_t)(cursor_row * cell_height);
        uint32_t w = (uint32_t)((cursor_col + 1) * cell_width);
        fb_fill_rect(0, y, w, (uint32_t)cell_height, bg_rgb);
        return;
    }

    for (size_t x = 0; x <= cursor_col && x < console_cols; x++) {
        vga_buffer[cursor_row * VGA_WIDTH + x] = make_cell(' ', color_attr);
    }
}

static void erase_entire_line(void) {
    if (backend == CONSOLE_BACKEND_FRAMEBUFFER) {
        uint32_t y = (uint32_t)(cursor_row * cell_height);
        fb_fill_rect(0, y, fb.width, (uint32_t)cell_height, bg_rgb);
        return;
    }

    for (size_t x = 0; x < console_cols; x++) {
        vga_buffer[cursor_row * VGA_WIDTH + x] = make_cell(' ', color_attr);
    }
}

static void ansi_apply_sgr(void) {
    uint8_t fg = color_attr & 0x0F;
    uint8_t bg = (color_attr >> 4) & 0x0F;
    uint32_t fg_color = fg_rgb;
    uint32_t bg_color = bg_rgb;

    if (ansi_param_count == 0) {
        set_console_colors(VGA_DEFAULT_FG, VGA_DEFAULT_BG, DEFAULT_FG_RGB, DEFAULT_BG_RGB);
        return;
    }

    for (unsigned i = 0; i < ansi_param_count; i++) {
        unsigned value = ansi_params[i];
        uint8_t mapped = 0;

        if (value == 0) {
            fg = VGA_DEFAULT_FG;
            bg = VGA_DEFAULT_BG;
            fg_color = DEFAULT_FG_RGB;
            bg_color = DEFAULT_BG_RGB;
            continue;
        }

        if (value == 1) {
            if (fg < 8) {
                fg += 8;
                fg_color = vga_index_to_rgb(fg);
            }
            continue;
        }

        if (value == 22) {
            if (fg >= 8) {
                fg -= 8;
                fg_color = vga_index_to_rgb(fg);
            }
            continue;
        }

        if (value == 39) {
            fg = VGA_DEFAULT_FG;
            fg_color = DEFAULT_FG_RGB;
            continue;
        }

        if (value == 49) {
            bg = VGA_DEFAULT_BG;
            bg_color = DEFAULT_BG_RGB;
            continue;
        }

        if (ansi_code_to_vga_fg(value, &mapped)) {
            fg = mapped;
            fg_color = vga_index_to_rgb(mapped);
            continue;
        }

        if (ansi_code_to_vga_bg(value, &mapped)) {
            bg = mapped;
            bg_color = vga_index_to_rgb(mapped);
            continue;
        }

        if ((value == 38 || value == 48) && (i + 1) < ansi_param_count) {
            unsigned mode = ansi_params[i + 1];

            if (mode == 2 && (i + 4) < ansi_param_count) {
                unsigned r = ansi_params[i + 2];
                unsigned g = ansi_params[i + 3];
                unsigned b = ansi_params[i + 4];
                uint8_t nearest = ansi_rgb_to_vga(r, g, b);
                uint32_t rgb = rgb_pack((uint8_t)r, (uint8_t)g, (uint8_t)b);

                if (value == 38) {
                    fg = nearest;
                    fg_color = rgb;
                } else {
                    bg = nearest;
                    bg_color = rgb;
                }

                i += 4;
                continue;
            }

            if (mode == 5 && (i + 2) < ansi_param_count) {
                unsigned r = 255;
                unsigned g = 255;
                unsigned b = 255;
                ansi_256_to_rgb(ansi_params[i + 2], &r, &g, &b);
                uint8_t nearest = ansi_rgb_to_vga(r, g, b);
                uint32_t rgb = rgb_pack((uint8_t)r, (uint8_t)g, (uint8_t)b);

                if (value == 38) {
                    fg = nearest;
                    fg_color = rgb;
                } else {
                    bg = nearest;
                    bg_color = rgb;
                }

                i += 2;
            }
        }
    }

    set_console_colors(fg, bg, fg_color, bg_color);
}

static void handle_ansi_csi_final(char final_char) {
    unsigned value = 0;

    if (ansi_param_count == 0) {
        value = 1;
    } else {
        value = ansi_params[0];
        if (value == 0) {
            value = 1;
        }
    }

    if (final_char == 'D') {
        while (value > 0 && cursor_col > 0) {
            cursor_col--;
            value--;
        }
    } else if (final_char == 'K') {
        unsigned mode = ansi_param_count == 0 ? 0 : ansi_params[0];
        if (mode == 0) {
            erase_to_eol();
        } else if (mode == 1) {
            erase_from_bol();
        } else if (mode == 2) {
            erase_entire_line();
        }
    } else if (final_char == 'm') {
        ansi_apply_sgr();
    }
}

static int handle_ansi(char c) {
    if (ansi_state == ANSI_NONE) {
        if (c == 0x1B) {
            ansi_state = ANSI_ESC;
            ansi_parser_reset();
            return 1;
        }
        return 0;
    }

    if (ansi_state == ANSI_ESC) {
        if (c == '[') {
            ansi_state = ANSI_CSI;
            ansi_parser_reset();
        } else {
            ansi_state = ANSI_NONE;
            ansi_parser_reset();
        }
        return 1;
    }

    if (ansi_state == ANSI_CSI) {
        if (c >= '0' && c <= '9') {
            ansi_current_param = (ansi_current_param * 10) + (unsigned)(c - '0');
            ansi_current_has_digits = 1;
            return 1;
        }

        if (c == ';') {
            ansi_push_param(ansi_current_has_digits ? ansi_current_param : 0);
            ansi_current_param = 0;
            ansi_current_has_digits = 0;
            return 1;
        }

        if (c >= 0x20 && c <= 0x3F) {
            return 1;
        }

        if (c >= 0x40 && c <= 0x7E) {
            if (ansi_current_has_digits || ansi_param_count > 0) {
                ansi_push_param(ansi_current_has_digits ? ansi_current_param : 0);
            }
            handle_ansi_csi_final(c);
        }

        ansi_state = ANSI_NONE;
        ansi_parser_reset();
        return 1;
    }

    ansi_state = ANSI_NONE;
    ansi_parser_reset();
    return 1;
}

void console_init(const console_framebuffer_info_t *fb_info) {
    backend = CONSOLE_BACKEND_VGA;
    console_cols = VGA_WIDTH;
    console_rows = VGA_HEIGHT;
    cell_width = FONT_BASE_WIDTH;
    cell_height = FONT_BASE_HEIGHT;

    set_console_colors(VGA_DEFAULT_FG, VGA_DEFAULT_BG, DEFAULT_FG_RGB, DEFAULT_BG_RGB);
    ansi_state = ANSI_NONE;
    ansi_parser_reset();
    fb_cursor_drawn = 0;
    fb_cursor_enabled = 1;
    fb_overlay.valid = 0;
    fb_clip_enabled = 0;

    if (fb_info != 0
        && fb_info->type == 1
        && (fb_info->bpp == 24 || fb_info->bpp == 32)
        && fb_info->width >= FONT_BASE_WIDTH
        && fb_info->height >= FONT_BASE_HEIGHT) {
        fb.addr = (volatile uint8_t *)(uintptr_t)fb_info->address;
        fb.pitch = fb_info->pitch;
        fb.width = fb_info->width;
        fb.height = fb_info->height;
        fb.bpp = fb_info->bpp;
        fb.bytes_per_pixel = (uint8_t)(fb_info->bpp / 8);
        fb.red_field_position = fb_info->red_field_position;
        fb.red_mask_size = fb_info->red_mask_size;
        fb.green_field_position = fb_info->green_field_position;
        fb.green_mask_size = fb_info->green_mask_size;
        fb.blue_field_position = fb_info->blue_field_position;
        fb.blue_mask_size = fb_info->blue_mask_size;

        if (fb.addr != 0
            && (fb.bytes_per_pixel == 3 || fb.bytes_per_pixel == 4)
            && fb.pitch >= fb.width * fb.bytes_per_pixel) {
            size_t preferred_w = FB_TEXT_CELL_WIDTH;
            size_t preferred_h = FB_TEXT_CELL_HEIGHT;
            if (fb.width < preferred_w || fb.height < preferred_h) {
                preferred_w = FONT_BASE_WIDTH;
                preferred_h = FONT_BASE_HEIGHT;
            }

            size_t cols = fb.width / preferred_w;
            size_t rows = fb.height / preferred_h;
            if (cols > 0 && rows > 0) {
                backend = CONSOLE_BACKEND_FRAMEBUFFER;
                console_cols = cols;
                console_rows = rows;
                cell_width = preferred_w;
                cell_height = preferred_h;
            }
        }
    }

    console_clear();
}

void console_clear(void) {
    fb_cursor_hide();
    fb_overlay.valid = 0;
    fb_clip_enabled = 0;

    if (backend == CONSOLE_BACKEND_FRAMEBUFFER) {
        fb_fill_rect(0, 0, fb.width, fb.height, bg_rgb);
    } else {
        for (size_t y = 0; y < console_rows; y++) {
            for (size_t x = 0; x < console_cols; x++) {
                vga_buffer[y * VGA_WIDTH + x] = make_cell(' ', color_attr);
            }
        }
    }

    cursor_row = 0;
    cursor_col = 0;

    fb_cursor_show();
}

void console_putc(char c) {
    fb_cursor_hide();

    if (handle_ansi(c)) {
        fb_cursor_show();
        return;
    }

    if (c == '\r') {
        cursor_col = 0;
        serial_putc('\r');
        fb_cursor_show();
        return;
    }

    if (c == '\n') {
        cursor_col = 0;
        cursor_row++;
        scroll_if_needed();
        serial_putc('\r');
        serial_putc('\n');
        fb_cursor_show();
        return;
    }

    if (c == '\b') {
        if (cursor_col > 0) {
            cursor_col--;
            draw_char_cell(cursor_col, cursor_row, ' ');
        }
        serial_putc('\b');
        serial_putc(' ');
        serial_putc('\b');
        fb_cursor_show();
        return;
    }

    draw_char_cell(cursor_col, cursor_row, c);
    cursor_col++;

    if (cursor_col >= console_cols) {
        cursor_col = 0;
        cursor_row++;
        scroll_if_needed();
    }

    serial_putc(c);
    fb_cursor_show();
}

void console_write(const char *s) {
    while (*s) {
        console_putc(*s++);
    }
}

void console_write_int(long value) {
    char buf[32];
    int i = 0;
    unsigned long magnitude;

    if (value == 0) {
        console_putc('0');
        return;
    }

    if (value < 0) {
        console_putc('-');
        magnitude = (unsigned long)(-value);
    } else {
        magnitude = (unsigned long)value;
    }

    while (magnitude > 0 && i < (int)sizeof(buf)) {
        buf[i++] = (char)('0' + (magnitude % 10));
        magnitude /= 10;
    }

    while (i > 0) {
        console_putc(buf[--i]);
    }
}

int console_graphics_available(void) {
    return backend == CONSOLE_BACKEND_FRAMEBUFFER;
}

uint32_t console_graphics_width(void) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return 0;
    }
    return fb.width;
}

uint32_t console_graphics_height(void) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return 0;
    }
    return fb.height;
}

void console_graphics_clear(uint32_t rgb) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }

    fb_cursor_hide();
    fb_fill_rect(0, 0, fb.width, fb.height, rgb);
    fb_cursor_show();
}

void console_graphics_set_pixel(int x, int y, uint32_t rgb) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }

    fb_cursor_hide();
    fb_put_pixel((uint32_t)x, (uint32_t)y, rgb);
    fb_cursor_show();
}

void console_graphics_fill_rect(int x, int y, int w, int h, uint32_t rgb) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }

    fb_cursor_hide();
    fb_fill_rect_i(x, y, w, h, rgb);
    fb_cursor_show();
}

void console_graphics_clip(int x, int y, int w, int h) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }

    int x0 = x;
    int y0 = y;
    int x1 = x + w;
    int y1 = y + h;

    if (w <= 0 || h <= 0 || x1 <= 0 || y1 <= 0 || x0 >= (int)fb.width || y0 >= (int)fb.height) {
        fb_clip_enabled = 1;
        fb_clip_x0 = 0;
        fb_clip_y0 = 0;
        fb_clip_x1 = 0;
        fb_clip_y1 = 0;
        return;
    }

    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > (int)fb.width) {
        x1 = (int)fb.width;
    }
    if (y1 > (int)fb.height) {
        y1 = (int)fb.height;
    }

    if (x1 <= x0 || y1 <= y0) {
        fb_clip_enabled = 1;
        fb_clip_x0 = 0;
        fb_clip_y0 = 0;
        fb_clip_x1 = 0;
        fb_clip_y1 = 0;
        return;
    }

    fb_clip_enabled = 1;
    fb_clip_x0 = x0;
    fb_clip_y0 = y0;
    fb_clip_x1 = x1;
    fb_clip_y1 = y1;
}

void console_graphics_clip_reset(void) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }
    fb_clip_enabled = 0;
}

static int int_abs(int v) {
    return v < 0 ? -v : v;
}

void console_graphics_draw_line(int x0, int y0, int x1, int y1, uint32_t rgb) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }

    fb_cursor_hide();

    int dx = int_abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -int_abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        if (x0 >= 0 && y0 >= 0 && x0 < (int)fb.width && y0 < (int)fb.height) {
            fb_put_pixel((uint32_t)x0, (uint32_t)y0, rgb);
        }

        if (x0 == x1 && y0 == y1) {
            break;
        }

        int e2 = err * 2;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }

    fb_cursor_show();
}

void console_graphics_draw_bitmap_1bpp(
    int x,
    int y,
    int w,
    int h,
    const uint8_t *bits,
    size_t bits_len,
    uint32_t rgb,
    int scale
) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || bits == 0 || w <= 0 || h <= 0) {
        return;
    }

    if (scale < 1) {
        scale = 1;
    }

    size_t pixel_count = (size_t)w * (size_t)h;
    size_t needed_bytes = (pixel_count + 7u) / 8u;
    if (bits_len < needed_bytes) {
        return;
    }

    fb_cursor_hide();

    size_t bit_index = 0;
    for (int row = 0; row < h; row++) {
        int py = y + row * scale;

        for (int col = 0; col < w; col++) {
            uint8_t byte = bits[bit_index >> 3];
            uint8_t mask = (uint8_t)(0x80u >> (bit_index & 7u));
            bit_index++;

            if (!(byte & mask)) {
                continue;
            }

            int px = x + col * scale;
            if (scale == 1) {
                if (px >= 0 && py >= 0 && px < (int)fb.width && py < (int)fb.height) {
                    fb_put_pixel((uint32_t)px, (uint32_t)py, rgb);
                }
            } else {
                fb_fill_rect_i(px, py, scale, scale, rgb);
            }
        }
    }

    fb_cursor_show();
}

static void fb_draw_char_at(int x, int y, char c, uint32_t rgb, int scale) {
    uint8_t chr = (uint8_t)c;
    if (chr < 32 || chr > 127) {
        chr = '?';
    }

    if (scale < 1) {
        scale = 1;
    }

    const uint8_t *chr_data = &font_petme128_8x8[(chr - 32) * 8];

    for (uint32_t gx = 0; gx < FONT_BASE_WIDTH; gx++) {
        uint8_t col_bits = chr_data[gx];
        for (uint32_t gy = 0; gy < FONT_BASE_HEIGHT; gy++) {
            if (!(col_bits & (1u << gy))) {
                continue;
            }

            int px = x + (int)gx * scale;
            int py = y + (int)gy * scale;

            if (scale == 1) {
                if (px >= 0 && py >= 0 && px < (int)fb.width && py < (int)fb.height) {
                    fb_put_pixel((uint32_t)px, (uint32_t)py, rgb);
                }
            } else {
                fb_fill_rect_i(px, py, scale, scale, rgb);
            }
        }
    }
}

static uint16_t read_u16_le(const uint8_t *data) {
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t read_u32_le(const uint8_t *data) {
    return (uint32_t)data[0]
        | ((uint32_t)data[1] << 8)
        | ((uint32_t)data[2] << 16)
        | ((uint32_t)data[3] << 24);
}

static int32_t read_s32_le(const uint8_t *data) {
    return (int32_t)read_u32_le(data);
}

static uint32_t read_u32_be(const uint8_t *data) {
    return ((uint32_t)data[0] << 24)
        | ((uint32_t)data[1] << 16)
        | ((uint32_t)data[2] << 8)
        | (uint32_t)data[3];
}

static int parse_pim_image(
    const uint8_t *data,
    size_t data_len,
    int *out_w,
    int *out_h,
    int *out_channels,
    size_t *out_pixels_offset,
    size_t *out_pixel_bytes
) {
    if (data == 0 || data_len < PIM_HEADER_SIZE) {
        return 0;
    }

    if (data[0] != 'P' || data[1] != 'I' || data[2] != 'M' || data[3] != '1') {
        return 0;
    }

    uint16_t width = read_u16_le(data + 4);
    uint16_t height = read_u16_le(data + 6);
    uint8_t channels = data[8];

    if (width == 0 || height == 0) {
        return 0;
    }
    if (channels != 3 && channels != 4) {
        return 0;
    }

    size_t pixel_count = (size_t)width * (size_t)height;
    if (pixel_count > ((size_t)-1) / (size_t)channels) {
        return 0;
    }

    size_t pixel_bytes = pixel_count * (size_t)channels;
    if (pixel_bytes > data_len - PIM_HEADER_SIZE) {
        return 0;
    }

    if (out_w != 0) {
        *out_w = (int)width;
    }
    if (out_h != 0) {
        *out_h = (int)height;
    }
    if (out_channels != 0) {
        *out_channels = (int)channels;
    }
    if (out_pixels_offset != 0) {
        *out_pixels_offset = PIM_HEADER_SIZE;
    }
    if (out_pixel_bytes != 0) {
        *out_pixel_bytes = pixel_bytes;
    }

    return 1;
}

typedef struct {
    int width;
    int height;
    int channels;
    int bytes_per_pixel;
    int top_down;
    size_t pixel_offset;
    size_t row_stride;
} bmp_info_t;

typedef struct {
    int width;
    int height;
    int channels;
    int color_type;
    size_t row_bytes;
    size_t expected_inflate_size;
    size_t idat_size;
} png_info_t;

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t byte_pos;
    uint32_t bitbuf;
    unsigned bitcount;
} bitstream_t;

typedef struct {
    unsigned symbol_count;
    int has_symbol;
    uint8_t lengths[HUFF_MAX_SYMBOLS];
    uint16_t codes[HUFF_MAX_SYMBOLS];
} huffman_t;

static int bytes_match_4(const uint8_t *p, char a, char b, char c, char d) {
    return p[0] == (uint8_t)a && p[1] == (uint8_t)b && p[2] == (uint8_t)c && p[3] == (uint8_t)d;
}

static int is_png_signature(const uint8_t *data, size_t data_len) {
    if (data == 0 || data_len < 8) {
        return 0;
    }
    return data[0] == 0x89
        && data[1] == 0x50
        && data[2] == 0x4E
        && data[3] == 0x47
        && data[4] == 0x0D
        && data[5] == 0x0A
        && data[6] == 0x1A
        && data[7] == 0x0A;
}

static int parse_bmp_image(const uint8_t *data, size_t data_len, bmp_info_t *out_info) {
    if (data == 0 || out_info == 0 || data_len < 54) {
        return 0;
    }
    if (!(data[0] == 'B' && data[1] == 'M')) {
        return 0;
    }

    uint32_t dib_header_size = read_u32_le(data + 14);
    if (dib_header_size < 40 || data_len < 14u + (size_t)dib_header_size) {
        return 0;
    }

    int32_t width = read_s32_le(data + 18);
    int32_t height_signed = read_s32_le(data + 22);
    uint16_t planes = read_u16_le(data + 26);
    uint16_t bits_per_pixel = read_u16_le(data + 28);
    uint32_t compression = read_u32_le(data + 30);
    uint32_t pixel_offset = read_u32_le(data + 10);

    if (width <= 0 || height_signed == 0 || planes != 1 || compression != 0) {
        return 0;
    }
    if (bits_per_pixel != 24 && bits_per_pixel != 32) {
        return 0;
    }
    if (pixel_offset >= data_len) {
        return 0;
    }

    int top_down = 0;
    int32_t height = height_signed;
    if (height_signed < 0) {
        top_down = 1;
        height = -height_signed;
    }

    size_t w = (size_t)width;
    size_t h = (size_t)height;
    size_t row_bits = w * (size_t)bits_per_pixel;
    size_t row_stride = ((row_bits + 31u) / 32u) * 4u;
    if (row_stride == 0) {
        return 0;
    }
    if (h > ((size_t)-1) / row_stride) {
        return 0;
    }
    size_t pixel_bytes = row_stride * h;
    if (pixel_bytes > data_len - (size_t)pixel_offset) {
        return 0;
    }

    out_info->width = (int)w;
    out_info->height = (int)h;
    out_info->channels = bits_per_pixel == 24 ? 3 : 4;
    out_info->bytes_per_pixel = bits_per_pixel / 8;
    out_info->top_down = top_down;
    out_info->pixel_offset = (size_t)pixel_offset;
    out_info->row_stride = row_stride;
    return 1;
}

static int parse_png_image(const uint8_t *data, size_t data_len, int collect_idat, png_info_t *out_info) {
    if (!is_png_signature(data, data_len) || out_info == 0) {
        return 0;
    }

    size_t offset = 8;
    int has_ihdr = 0;
    int has_iend = 0;

    int width = 0;
    int height = 0;
    int channels = 0;
    int color_type = 0;
    size_t row_bytes = 0;
    size_t expected_inflate_size = 0;
    size_t idat_size = 0;

    while (offset + 12u <= data_len) {
        uint32_t chunk_len_u32 = read_u32_be(data + offset);
        size_t chunk_len = (size_t)chunk_len_u32;
        if (offset + 12u + chunk_len < offset || offset + 12u + chunk_len > data_len) {
            return 0;
        }

        const uint8_t *chunk_type = data + offset + 4;
        const uint8_t *chunk_data = data + offset + 8;

        if (bytes_match_4(chunk_type, 'I', 'H', 'D', 'R')) {
            if (has_ihdr || chunk_len != 13u) {
                return 0;
            }

            uint32_t w = read_u32_be(chunk_data + 0);
            uint32_t h = read_u32_be(chunk_data + 4);
            uint8_t bit_depth = chunk_data[8];
            uint8_t png_color_type = chunk_data[9];
            uint8_t compression = chunk_data[10];
            uint8_t filter = chunk_data[11];
            uint8_t interlace = chunk_data[12];

            if (w == 0 || h == 0 || w > (uint32_t)0x7FFFFFFF || h > (uint32_t)0x7FFFFFFF) {
                return 0;
            }
            if (bit_depth != 8 || compression != 0 || filter != 0 || interlace != 0) {
                return 0;
            }

            if (png_color_type == 0) {
                channels = 1;
            } else if (png_color_type == 2) {
                channels = 3;
            } else if (png_color_type == 6) {
                channels = 4;
            } else {
                return 0;
            }

            size_t row = (size_t)w * (size_t)channels;
            if (row == 0) {
                return 0;
            }
            if (row > ((size_t)-1) - 1u) {
                return 0;
            }
            size_t with_filter = row + 1u;
            if ((size_t)h > ((size_t)-1) / with_filter) {
                return 0;
            }
            size_t expected = with_filter * (size_t)h;
            if (expected > PNG_INFLATE_MAX_BYTES) {
                return 0;
            }

            width = (int)w;
            height = (int)h;
            color_type = (int)png_color_type;
            row_bytes = row;
            expected_inflate_size = expected;
            has_ihdr = 1;
        } else if (bytes_match_4(chunk_type, 'I', 'D', 'A', 'T')) {
            if (!has_ihdr) {
                return 0;
            }
            if (chunk_len > 0) {
                if (idat_size > PNG_IDAT_MAX_BYTES - chunk_len) {
                    return 0;
                }
                if (collect_idat) {
                    for (size_t i = 0; i < chunk_len; i++) {
                        png_idat_buf[idat_size + i] = chunk_data[i];
                    }
                }
                idat_size += chunk_len;
            }
        } else if (bytes_match_4(chunk_type, 'I', 'E', 'N', 'D')) {
            has_iend = 1;
            break;
        }

        offset += 12u + chunk_len;
    }

    if (!has_ihdr || !has_iend || idat_size == 0) {
        return 0;
    }

    out_info->width = width;
    out_info->height = height;
    out_info->channels = channels;
    out_info->color_type = color_type;
    out_info->row_bytes = row_bytes;
    out_info->expected_inflate_size = expected_inflate_size;
    out_info->idat_size = idat_size;
    return 1;
}

static void bitstream_init(bitstream_t *bs, const uint8_t *data, size_t size) {
    bs->data = data;
    bs->size = size;
    bs->byte_pos = 0;
    bs->bitbuf = 0;
    bs->bitcount = 0;
}

static int bitstream_read_bits(bitstream_t *bs, unsigned count, unsigned *out_value) {
    if (count > 24 || out_value == 0) {
        return 0;
    }

    while (bs->bitcount < count) {
        if (bs->byte_pos >= bs->size) {
            return 0;
        }
        bs->bitbuf |= (uint32_t)bs->data[bs->byte_pos++] << bs->bitcount;
        bs->bitcount += 8;
    }

    uint32_t mask = count == 0 ? 0u : ((1u << count) - 1u);
    *out_value = (unsigned)(bs->bitbuf & mask);
    bs->bitbuf >>= count;
    bs->bitcount -= count;
    return 1;
}

static void bitstream_align_byte(bitstream_t *bs) {
    bs->bitbuf = 0;
    bs->bitcount = 0;
}

static uint16_t reverse_bits(uint16_t value, unsigned bits) {
    uint16_t out = 0;
    for (unsigned i = 0; i < bits; i++) {
        out = (uint16_t)((out << 1) | (value & 1u));
        value >>= 1;
    }
    return out;
}

static void huffman_set_empty(huffman_t *h) {
    h->symbol_count = 1;
    h->has_symbol = 0;
    h->lengths[0] = 0;
    h->codes[0] = 0;
}

static int huffman_build(huffman_t *h, const uint8_t *lengths, unsigned symbol_count) {
    if (h == 0 || lengths == 0 || symbol_count == 0 || symbol_count > HUFF_MAX_SYMBOLS) {
        return 0;
    }

    unsigned bl_count[HUFF_MAX_BITS + 1];
    unsigned next_code[HUFF_MAX_BITS + 1];
    for (unsigned i = 0; i <= HUFF_MAX_BITS; i++) {
        bl_count[i] = 0;
        next_code[i] = 0;
    }

    int has_symbol = 0;
    for (unsigned sym = 0; sym < symbol_count; sym++) {
        uint8_t len = lengths[sym];
        if (len > HUFF_MAX_BITS) {
            return 0;
        }
        h->lengths[sym] = len;
        h->codes[sym] = 0;
        if (len != 0) {
            bl_count[len]++;
            has_symbol = 1;
        }
    }
    h->symbol_count = symbol_count;
    h->has_symbol = has_symbol;
    if (!has_symbol) {
        return 1;
    }

    unsigned code = 0;
    for (unsigned bits = 1; bits <= HUFF_MAX_BITS; bits++) {
        code = (code + bl_count[bits - 1]) << 1;
        if (code + bl_count[bits] > (1u << bits)) {
            return 0;
        }
        next_code[bits] = code;
    }

    for (unsigned sym = 0; sym < symbol_count; sym++) {
        unsigned len = h->lengths[sym];
        if (len == 0) {
            continue;
        }
        uint16_t canonical = (uint16_t)next_code[len];
        next_code[len]++;
        h->codes[sym] = reverse_bits(canonical, len);
    }

    return 1;
}

static int huffman_decode_symbol(bitstream_t *bs, const huffman_t *h, int *out_symbol) {
    if (bs == 0 || h == 0 || out_symbol == 0 || !h->has_symbol) {
        return 0;
    }

    unsigned code = 0;
    for (unsigned len = 1; len <= HUFF_MAX_BITS; len++) {
        unsigned bit = 0;
        if (!bitstream_read_bits(bs, 1, &bit)) {
            return 0;
        }
        code |= bit << (len - 1);

        for (unsigned sym = 0; sym < h->symbol_count; sym++) {
            if (h->lengths[sym] == len && h->codes[sym] == code) {
                *out_symbol = (int)sym;
                return 1;
            }
        }
    }

    return 0;
}

static int build_fixed_huffman(huffman_t *litlen, huffman_t *dist) {
    uint8_t lit_lengths[288];
    uint8_t dist_lengths[32];

    for (unsigned i = 0; i <= 143; i++) {
        lit_lengths[i] = 8;
    }
    for (unsigned i = 144; i <= 255; i++) {
        lit_lengths[i] = 9;
    }
    for (unsigned i = 256; i <= 279; i++) {
        lit_lengths[i] = 7;
    }
    for (unsigned i = 280; i <= 287; i++) {
        lit_lengths[i] = 8;
    }
    for (unsigned i = 0; i < 32; i++) {
        dist_lengths[i] = 5;
    }

    if (!huffman_build(litlen, lit_lengths, 288)) {
        return 0;
    }
    if (!huffman_build(dist, dist_lengths, 32)) {
        return 0;
    }
    return 1;
}

static int read_dynamic_huffman(bitstream_t *bs, huffman_t *litlen, huffman_t *dist) {
    static const uint8_t cl_order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    unsigned hlit_bits = 0;
    unsigned hdist_bits = 0;
    unsigned hclen_bits = 0;
    if (!bitstream_read_bits(bs, 5, &hlit_bits)
        || !bitstream_read_bits(bs, 5, &hdist_bits)
        || !bitstream_read_bits(bs, 4, &hclen_bits)) {
        return 0;
    }

    unsigned hlit = hlit_bits + 257u;
    unsigned hdist = hdist_bits + 1u;
    unsigned hclen = hclen_bits + 4u;
    if (hlit > 286u || hdist > 32u) {
        return 0;
    }

    uint8_t cl_lengths[19];
    for (unsigned i = 0; i < 19; i++) {
        cl_lengths[i] = 0;
    }
    for (unsigned i = 0; i < hclen; i++) {
        unsigned v = 0;
        if (!bitstream_read_bits(bs, 3, &v)) {
            return 0;
        }
        cl_lengths[cl_order[i]] = (uint8_t)v;
    }

    huffman_t cl_huffman;
    if (!huffman_build(&cl_huffman, cl_lengths, 19)) {
        return 0;
    }

    unsigned total = hlit + hdist;
    if (total > HUFF_MAX_SYMBOLS) {
        return 0;
    }

    uint8_t ll_lengths[HUFF_MAX_SYMBOLS];
    for (unsigned i = 0; i < total; i++) {
        ll_lengths[i] = 0;
    }

    unsigned idx = 0;
    while (idx < total) {
        int sym = 0;
        if (!huffman_decode_symbol(bs, &cl_huffman, &sym)) {
            return 0;
        }

        if (sym <= 15) {
            ll_lengths[idx++] = (uint8_t)sym;
            continue;
        }

        if (sym == 16) {
            if (idx == 0) {
                return 0;
            }
            unsigned repeat_bits = 0;
            if (!bitstream_read_bits(bs, 2, &repeat_bits)) {
                return 0;
            }
            unsigned repeat = 3u + repeat_bits;
            uint8_t previous = ll_lengths[idx - 1];
            if (repeat > total - idx) {
                return 0;
            }
            for (unsigned i = 0; i < repeat; i++) {
                ll_lengths[idx++] = previous;
            }
            continue;
        }

        if (sym == 17) {
            unsigned repeat_bits = 0;
            if (!bitstream_read_bits(bs, 3, &repeat_bits)) {
                return 0;
            }
            unsigned repeat = 3u + repeat_bits;
            if (repeat > total - idx) {
                return 0;
            }
            for (unsigned i = 0; i < repeat; i++) {
                ll_lengths[idx++] = 0;
            }
            continue;
        }

        if (sym == 18) {
            unsigned repeat_bits = 0;
            if (!bitstream_read_bits(bs, 7, &repeat_bits)) {
                return 0;
            }
            unsigned repeat = 11u + repeat_bits;
            if (repeat > total - idx) {
                return 0;
            }
            for (unsigned i = 0; i < repeat; i++) {
                ll_lengths[idx++] = 0;
            }
            continue;
        }

        return 0;
    }

    if (!huffman_build(litlen, ll_lengths, hlit)) {
        return 0;
    }

    int dist_has_symbol = 0;
    for (unsigned i = 0; i < hdist; i++) {
        if (ll_lengths[hlit + i] != 0) {
            dist_has_symbol = 1;
            break;
        }
    }
    if (!dist_has_symbol) {
        huffman_set_empty(dist);
        return 1;
    }
    if (!huffman_build(dist, ll_lengths + hlit, hdist)) {
        return 0;
    }
    return 1;
}

static int inflate_huffman_block(
    bitstream_t *bs,
    const huffman_t *litlen,
    const huffman_t *dist,
    uint8_t *out,
    size_t out_capacity,
    size_t *inout_size
) {
    static const uint16_t length_base[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t length_extra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dist_base[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static const uint8_t dist_extra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    size_t out_size = *inout_size;
    for (;;) {
        int symbol = 0;
        if (!huffman_decode_symbol(bs, litlen, &symbol)) {
            return 0;
        }

        if (symbol < 256) {
            if (out_size >= out_capacity) {
                return 0;
            }
            out[out_size++] = (uint8_t)symbol;
            continue;
        }

        if (symbol == 256) {
            *inout_size = out_size;
            return 1;
        }

        if (symbol < 257 || symbol > 285) {
            return 0;
        }

        unsigned len_index = (unsigned)(symbol - 257);
        unsigned length = length_base[len_index];
        unsigned len_extra_bits = length_extra[len_index];
        if (len_extra_bits != 0) {
            unsigned extra = 0;
            if (!bitstream_read_bits(bs, len_extra_bits, &extra)) {
                return 0;
            }
            length += extra;
        }

        int dist_symbol = 0;
        if (!huffman_decode_symbol(bs, dist, &dist_symbol)) {
            return 0;
        }
        if (dist_symbol < 0 || dist_symbol > 29) {
            return 0;
        }

        unsigned distance = dist_base[dist_symbol];
        unsigned dist_extra_bits_count = dist_extra[dist_symbol];
        if (dist_extra_bits_count != 0) {
            unsigned extra = 0;
            if (!bitstream_read_bits(bs, dist_extra_bits_count, &extra)) {
                return 0;
            }
            distance += extra;
        }

        if (distance == 0 || (size_t)distance > out_size) {
            return 0;
        }
        if ((size_t)length > out_capacity - out_size) {
            return 0;
        }

        for (unsigned i = 0; i < length; i++) {
            out[out_size] = out[out_size - distance];
            out_size++;
        }
    }
}

static int inflate_zlib(
    const uint8_t *compressed,
    size_t compressed_len,
    uint8_t *out,
    size_t out_capacity,
    size_t *out_size
) {
    if (compressed == 0 || out == 0 || out_size == 0 || compressed_len < 6) {
        return 0;
    }

    uint8_t cmf = compressed[0];
    uint8_t flg = compressed[1];
    uint16_t cmf_flg = ((uint16_t)cmf << 8) | flg;
    if ((cmf & 0x0Fu) != 8u) {
        return 0;
    }
    if ((cmf >> 4) > 7u) {
        return 0;
    }
    if (cmf_flg % 31u != 0u) {
        return 0;
    }
    if ((flg & 0x20u) != 0u) {
        return 0;
    }

    bitstream_t bs;
    bitstream_init(&bs, compressed + 2, compressed_len - 2);

    size_t produced = 0;
    int final_block = 0;
    while (!final_block) {
        unsigned final_bit = 0;
        unsigned block_type = 0;
        if (!bitstream_read_bits(&bs, 1, &final_bit) || !bitstream_read_bits(&bs, 2, &block_type)) {
            return 0;
        }
        final_block = (int)final_bit;

        if (block_type == 0) {
            bitstream_align_byte(&bs);
            if (bs.byte_pos + 4 > bs.size) {
                return 0;
            }

            const uint8_t *p = bs.data + bs.byte_pos;
            unsigned len = (unsigned)p[0] | ((unsigned)p[1] << 8);
            unsigned nlen = (unsigned)p[2] | ((unsigned)p[3] << 8);
            bs.byte_pos += 4;

            if ((len ^ 0xFFFFu) != nlen) {
                return 0;
            }
            if (bs.byte_pos + (size_t)len > bs.size) {
                return 0;
            }
            if ((size_t)len > out_capacity - produced) {
                return 0;
            }

            for (unsigned i = 0; i < len; i++) {
                out[produced + i] = bs.data[bs.byte_pos + i];
            }
            produced += (size_t)len;
            bs.byte_pos += (size_t)len;
            continue;
        }

        if (block_type == 3) {
            return 0;
        }

        huffman_t litlen_h;
        huffman_t dist_h;
        if (block_type == 1) {
            if (!build_fixed_huffman(&litlen_h, &dist_h)) {
                return 0;
            }
        } else {
            if (!read_dynamic_huffman(&bs, &litlen_h, &dist_h)) {
                return 0;
            }
        }

        if (!inflate_huffman_block(&bs, &litlen_h, &dist_h, out, out_capacity, &produced)) {
            return 0;
        }
    }

    *out_size = produced;
    return 1;
}

static uint8_t paeth_predictor(uint8_t a, uint8_t b, uint8_t c) {
    int p = (int)a + (int)b - (int)c;
    int pa = p > (int)a ? p - (int)a : (int)a - p;
    int pb = p > (int)b ? p - (int)b : (int)b - p;
    int pc = p > (int)c ? p - (int)c : (int)c - p;
    if (pa <= pb && pa <= pc) {
        return a;
    }
    if (pb <= pc) {
        return b;
    }
    return c;
}

static int png_unfilter_row(uint8_t filter, uint8_t *row, const uint8_t *prev, size_t row_bytes, size_t bpp) {
    if (row == 0 || bpp == 0) {
        return 0;
    }

    if (filter == 0) {
        return 1;
    }
    if (filter == 1) {
        for (size_t i = 0; i < row_bytes; i++) {
            uint8_t left = i >= bpp ? row[i - bpp] : 0;
            row[i] = (uint8_t)(row[i] + left);
        }
        return 1;
    }
    if (filter == 2) {
        for (size_t i = 0; i < row_bytes; i++) {
            uint8_t up = prev != 0 ? prev[i] : 0;
            row[i] = (uint8_t)(row[i] + up);
        }
        return 1;
    }
    if (filter == 3) {
        for (size_t i = 0; i < row_bytes; i++) {
            uint8_t left = i >= bpp ? row[i - bpp] : 0;
            uint8_t up = prev != 0 ? prev[i] : 0;
            row[i] = (uint8_t)(row[i] + ((uint8_t)(((unsigned)left + (unsigned)up) >> 1)));
        }
        return 1;
    }
    if (filter == 4) {
        for (size_t i = 0; i < row_bytes; i++) {
            uint8_t left = i >= bpp ? row[i - bpp] : 0;
            uint8_t up = prev != 0 ? prev[i] : 0;
            uint8_t up_left = (prev != 0 && i >= bpp) ? prev[i - bpp] : 0;
            row[i] = (uint8_t)(row[i] + paeth_predictor(left, up, up_left));
        }
        return 1;
    }
    return 0;
}

static int draw_bmp_image(int x, int y, const uint8_t *data, size_t data_len, int scale) {
    bmp_info_t info;
    if (!parse_bmp_image(data, data_len, &info)) {
        return 0;
    }

    if (scale < 1) {
        scale = 1;
    }

    const uint8_t *pixels = data + info.pixel_offset;
    fb_cursor_hide();

    for (int row = 0; row < info.height; row++) {
        int src_row = info.top_down ? row : (info.height - 1 - row);
        const uint8_t *src = pixels + (size_t)src_row * info.row_stride;
        int py = y + row * scale;

        for (int col = 0; col < info.width; col++) {
            size_t px_off = (size_t)col * (size_t)info.bytes_per_pixel;
            uint8_t b = src[px_off + 0];
            uint8_t g = src[px_off + 1];
            uint8_t r = src[px_off + 2];
            uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            int px = x + col * scale;

            if (scale == 1) {
                if (px >= 0 && py >= 0 && px < (int)fb.width && py < (int)fb.height) {
                    fb_put_pixel((uint32_t)px, (uint32_t)py, rgb);
                }
            } else {
                fb_fill_rect_i(px, py, scale, scale, rgb);
            }
        }
    }

    fb_cursor_show();
    return 1;
}

static int draw_png_image(int x, int y, const uint8_t *data, size_t data_len, int scale) {
    png_info_t info;
    if (!parse_png_image(data, data_len, 1, &info)) {
        return 0;
    }
    if (scale < 1) {
        scale = 1;
    }

    size_t inflate_size = 0;
    if (!inflate_zlib(png_idat_buf, info.idat_size, png_inflate_buf, info.expected_inflate_size, &inflate_size)) {
        return 0;
    }
    if (inflate_size < info.expected_inflate_size) {
        return 0;
    }

    size_t stride = info.row_bytes + 1u;
    size_t bpp = (size_t)info.channels;

    fb_cursor_hide();

    for (int row = 0; row < info.height; row++) {
        uint8_t *scanline = png_inflate_buf + (size_t)row * stride;
        uint8_t filter = scanline[0];
        uint8_t *row_data = scanline + 1;
        uint8_t *prev_data = row > 0 ? (png_inflate_buf + (size_t)(row - 1) * stride + 1u) : 0;
        if (!png_unfilter_row(filter, row_data, prev_data, info.row_bytes, bpp)) {
            fb_cursor_show();
            return 0;
        }

        int py = y + row * scale;
        if (info.color_type == 0) {
            for (int col = 0; col < info.width; col++) {
                uint8_t v = row_data[col];
                uint32_t rgb = ((uint32_t)v << 16) | ((uint32_t)v << 8) | v;
                int px = x + col * scale;
                if (scale == 1) {
                    if (px >= 0 && py >= 0 && px < (int)fb.width && py < (int)fb.height) {
                        fb_put_pixel((uint32_t)px, (uint32_t)py, rgb);
                    }
                } else {
                    fb_fill_rect_i(px, py, scale, scale, rgb);
                }
            }
            continue;
        }

        for (int col = 0; col < info.width; col++) {
            size_t off = (size_t)col * bpp;
            uint8_t r = row_data[off + 0];
            uint8_t g = row_data[off + 1];
            uint8_t b = row_data[off + 2];
            if (info.channels == 4) {
                uint8_t a = row_data[off + 3];
                if (a == 0) {
                    continue;
                }
            }

            uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            int px = x + col * scale;
            if (scale == 1) {
                if (px >= 0 && py >= 0 && px < (int)fb.width && py < (int)fb.height) {
                    fb_put_pixel((uint32_t)px, (uint32_t)py, rgb);
                }
            } else {
                fb_fill_rect_i(px, py, scale, scale, rgb);
            }
        }
    }

    fb_cursor_show();
    return 1;
}

static int cache_image_from_pim(const uint8_t *data, size_t data_len) {
    int w = 0;
    int h = 0;
    int channels = 0;
    size_t pixels_offset = 0;
    size_t pixel_bytes = 0;
    if (!parse_pim_image(data, data_len, &w, &h, &channels, &pixels_offset, &pixel_bytes)) {
        return 0;
    }

    size_t pixel_count = (size_t)w * (size_t)h;
    if (pixel_count > FB_IMAGE_CACHE_MAX_BYTES / 4u) {
        return 0;
    }
    const uint8_t *src = data + pixels_offset;
    uint8_t *dst = fb_image_cache_pixels;
    if (channels == 4) {
        for (size_t i = 0; i < pixel_count * 4u; i++) {
            dst[i] = src[i];
        }
    } else {
        for (size_t i = 0; i < pixel_count; i++) {
            dst[i * 4u + 0] = src[i * 3u + 0];
            dst[i * 4u + 1] = src[i * 3u + 1];
            dst[i * 4u + 2] = src[i * 3u + 2];
            dst[i * 4u + 3] = 255;
        }
    }

    fb_image_cache_valid = 1;
    fb_image_cache_w = w;
    fb_image_cache_h = h;
    fb_image_cache_channels = channels;
    return 1;
}

static int cache_image_from_bmp(const uint8_t *data, size_t data_len) {
    bmp_info_t info;
    if (!parse_bmp_image(data, data_len, &info)) {
        return 0;
    }

    size_t pixel_count = (size_t)info.width * (size_t)info.height;
    if (pixel_count > FB_IMAGE_CACHE_MAX_BYTES / 4u) {
        return 0;
    }

    const uint8_t *pixels = data + info.pixel_offset;
    uint8_t *dst = fb_image_cache_pixels;
    for (int row = 0; row < info.height; row++) {
        int src_row = info.top_down ? row : (info.height - 1 - row);
        const uint8_t *src = pixels + (size_t)src_row * info.row_stride;
        for (int col = 0; col < info.width; col++) {
            size_t src_off = (size_t)col * (size_t)info.bytes_per_pixel;
            size_t dst_off = ((size_t)row * (size_t)info.width + (size_t)col) * 4u;
            dst[dst_off + 0] = src[src_off + 2];
            dst[dst_off + 1] = src[src_off + 1];
            dst[dst_off + 2] = src[src_off + 0];
            if (info.bytes_per_pixel == 4) {
                dst[dst_off + 3] = src[src_off + 3];
            } else {
                dst[dst_off + 3] = 255;
            }
        }
    }

    fb_image_cache_valid = 1;
    fb_image_cache_w = info.width;
    fb_image_cache_h = info.height;
    fb_image_cache_channels = info.channels;
    return 1;
}

static int cache_image_from_png(const uint8_t *data, size_t data_len) {
    png_info_t info;
    if (!parse_png_image(data, data_len, 1, &info)) {
        return 0;
    }

    size_t pixel_count = (size_t)info.width * (size_t)info.height;
    if (pixel_count > FB_IMAGE_CACHE_MAX_BYTES / 4u) {
        return 0;
    }

    size_t inflate_size = 0;
    if (!inflate_zlib(png_idat_buf, info.idat_size, png_inflate_buf, info.expected_inflate_size, &inflate_size)) {
        return 0;
    }
    if (inflate_size < info.expected_inflate_size) {
        return 0;
    }

    size_t stride = info.row_bytes + 1u;
    size_t bpp = (size_t)info.channels;
    uint8_t *dst = fb_image_cache_pixels;

    for (int row = 0; row < info.height; row++) {
        uint8_t *scanline = png_inflate_buf + (size_t)row * stride;
        uint8_t filter = scanline[0];
        uint8_t *row_data = scanline + 1;
        uint8_t *prev_data = row > 0 ? (png_inflate_buf + (size_t)(row - 1) * stride + 1u) : 0;
        if (!png_unfilter_row(filter, row_data, prev_data, info.row_bytes, bpp)) {
            return 0;
        }

        if (info.color_type == 0) {
            for (int col = 0; col < info.width; col++) {
                uint8_t v = row_data[col];
                size_t dst_off = ((size_t)row * (size_t)info.width + (size_t)col) * 4u;
                dst[dst_off + 0] = v;
                dst[dst_off + 1] = v;
                dst[dst_off + 2] = v;
                dst[dst_off + 3] = 255;
            }
            continue;
        }

        for (int col = 0; col < info.width; col++) {
            size_t src_off = (size_t)col * bpp;
            size_t dst_off = ((size_t)row * (size_t)info.width + (size_t)col) * 4u;
            dst[dst_off + 0] = row_data[src_off + 0];
            dst[dst_off + 1] = row_data[src_off + 1];
            dst[dst_off + 2] = row_data[src_off + 2];
            dst[dst_off + 3] = (info.channels == 4) ? row_data[src_off + 3] : 255;
        }
    }

    fb_image_cache_valid = 1;
    fb_image_cache_w = info.width;
    fb_image_cache_h = info.height;
    fb_image_cache_channels = info.channels;
    return 1;
}

void console_graphics_draw_text(int x, int y, const char *text, uint32_t rgb, int scale) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || text == 0) {
        return;
    }

    if (scale < 1) {
        scale = 1;
    }
    if (scale > 8) {
        scale = 8;
    }

    int origin_x = x;
    int advance_x = FONT_BASE_WIDTH * scale;
    int advance_y = FONT_BASE_HEIGHT * scale + scale;

    fb_cursor_hide();

    while (*text) {
        char c = *text++;

        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            x = origin_x;
            y += advance_y;
            continue;
        }
        if (c == '\t') {
            x += advance_x * 4;
            continue;
        }

        fb_draw_char_at(x, y, c, rgb, scale);
        x += advance_x;
    }

    fb_cursor_show();
}

int console_graphics_pim_info(
    const uint8_t *data,
    size_t data_len,
    int *out_w,
    int *out_h,
    int *out_channels
) {
    return parse_pim_image(data, data_len, out_w, out_h, out_channels, 0, 0);
}

int console_graphics_draw_pim_image(int x, int y, const uint8_t *data, size_t data_len, int scale) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return 0;
    }

    if (scale < 1) {
        scale = 1;
    }

    int w = 0;
    int h = 0;
    int channels = 0;
    size_t pixels_offset = 0;
    if (!parse_pim_image(data, data_len, &w, &h, &channels, &pixels_offset, 0)) {
        return 0;
    }

    const uint8_t *pixels = data + pixels_offset;
    fb_cursor_hide();

    for (int row = 0; row < h; row++) {
        int py = y + row * scale;
        for (int col = 0; col < w; col++) {
            uint8_t r = *pixels++;
            uint8_t g = *pixels++;
            uint8_t b = *pixels++;
            uint8_t a = 255;
            if (channels == 4) {
                a = *pixels++;
                if (a == 0) {
                    continue;
                }
            }

            uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            int px = x + col * scale;
            if (scale == 1) {
                if (px >= 0 && py >= 0 && px < (int)fb.width && py < (int)fb.height) {
                    fb_put_pixel((uint32_t)px, (uint32_t)py, rgb);
                }
            } else {
                fb_fill_rect_i(px, py, scale, scale, rgb);
            }
        }
    }

    fb_cursor_show();
    return 1;
}

int console_graphics_image_info(
    const uint8_t *data,
    size_t data_len,
    int *out_w,
    int *out_h,
    int *out_channels
) {
    if (parse_pim_image(data, data_len, out_w, out_h, out_channels, 0, 0)) {
        return 1;
    }

    bmp_info_t bmp;
    if (parse_bmp_image(data, data_len, &bmp)) {
        if (out_w != 0) {
            *out_w = bmp.width;
        }
        if (out_h != 0) {
            *out_h = bmp.height;
        }
        if (out_channels != 0) {
            *out_channels = bmp.channels;
        }
        return 1;
    }

    png_info_t png;
    if (parse_png_image(data, data_len, 0, &png)) {
        if (out_w != 0) {
            *out_w = png.width;
        }
        if (out_h != 0) {
            *out_h = png.height;
        }
        if (out_channels != 0) {
            *out_channels = png.channels;
        }
        return 1;
    }

    return 0;
}

int console_graphics_draw_image(int x, int y, const uint8_t *data, size_t data_len, int scale) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || data == 0) {
        return 0;
    }

    if (data_len >= 4 && data[0] == 'P' && data[1] == 'I' && data[2] == 'M' && data[3] == '1') {
        return console_graphics_draw_pim_image(x, y, data, data_len, scale);
    }
    if (data_len >= 2 && data[0] == 'B' && data[1] == 'M') {
        return draw_bmp_image(x, y, data, data_len, scale);
    }
    if (is_png_signature(data, data_len)) {
        return draw_png_image(x, y, data, data_len, scale);
    }

    return 0;
}

int console_graphics_cache_image(const uint8_t *data, size_t data_len) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || data == 0 || data_len == 0) {
        return 0;
    }
    fb_image_cache_valid = 0;
    fb_image_cache_w = 0;
    fb_image_cache_h = 0;
    fb_image_cache_channels = 0;

    if (data_len >= 4 && data[0] == 'P' && data[1] == 'I' && data[2] == 'M' && data[3] == '1') {
        return cache_image_from_pim(data, data_len);
    }
    if (data_len >= 2 && data[0] == 'B' && data[1] == 'M') {
        return cache_image_from_bmp(data, data_len);
    }
    if (is_png_signature(data, data_len)) {
        return cache_image_from_png(data, data_len);
    }
    return 0;
}

void console_graphics_cache_image_clear(void) {
    fb_image_cache_valid = 0;
    fb_image_cache_w = 0;
    fb_image_cache_h = 0;
    fb_image_cache_channels = 0;
}

int console_graphics_cache_image_info(int *out_w, int *out_h, int *out_channels) {
    if (!fb_image_cache_valid) {
        return 0;
    }
    if (out_w != 0) {
        *out_w = fb_image_cache_w;
    }
    if (out_h != 0) {
        *out_h = fb_image_cache_h;
    }
    if (out_channels != 0) {
        *out_channels = fb_image_cache_channels;
    }
    return 1;
}

int console_graphics_draw_cached_image_tiled_region(int x0, int y0, int x1, int y1) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || !fb_image_cache_valid) {
        return 0;
    }
    if (x1 <= x0 || y1 <= y0) {
        return 1;
    }
    if (fb_image_cache_w <= 0 || fb_image_cache_h <= 0) {
        return 0;
    }

    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > (int)fb.width) {
        x1 = (int)fb.width;
    }
    if (y1 > (int)fb.height) {
        y1 = (int)fb.height;
    }
    if (x1 <= x0 || y1 <= y0) {
        return 1;
    }

    int start_tile_y = (y0 / fb_image_cache_h) * fb_image_cache_h;
    int start_tile_x = (x0 / fb_image_cache_w) * fb_image_cache_w;
    if (start_tile_y < 0) {
        start_tile_y = 0;
    }
    if (start_tile_x < 0) {
        start_tile_x = 0;
    }

    fb_cursor_hide();
    for (int tile_y = start_tile_y; tile_y < y1; tile_y += fb_image_cache_h) {
        for (int tile_x = start_tile_x; tile_x < x1; tile_x += fb_image_cache_w) {
            int sx0 = x0 - tile_x;
            int sy0 = y0 - tile_y;
            int sx1 = x1 - tile_x;
            int sy1 = y1 - tile_y;
            if (sx0 < 0) {
                sx0 = 0;
            }
            if (sy0 < 0) {
                sy0 = 0;
            }
            if (sx1 > fb_image_cache_w) {
                sx1 = fb_image_cache_w;
            }
            if (sy1 > fb_image_cache_h) {
                sy1 = fb_image_cache_h;
            }
            if (sx1 <= sx0 || sy1 <= sy0) {
                continue;
            }

            for (int sy = sy0; sy < sy1; sy++) {
                int py = tile_y + sy;
                for (int sx = sx0; sx < sx1; sx++) {
                    size_t off = ((size_t)sy * (size_t)fb_image_cache_w + (size_t)sx) * 4u;
                    uint8_t a = fb_image_cache_pixels[off + 3];
                    if (a == 0) {
                        continue;
                    }
                    uint8_t r = fb_image_cache_pixels[off + 0];
                    uint8_t g = fb_image_cache_pixels[off + 1];
                    uint8_t b = fb_image_cache_pixels[off + 2];
                    int px = tile_x + sx;
                    uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                    fb_put_pixel((uint32_t)px, (uint32_t)py, rgb);
                }
            }
        }
    }
    fb_cursor_show();
    return 1;
}

int console_graphics_overlay_capture(int x, int y, int w, int h) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || w <= 0 || h <= 0) {
        return 0;
    }

    int x0 = x;
    int y0 = y;
    int x1 = x + w;
    int y1 = y + h;

    if (x1 <= 0 || y1 <= 0 || x0 >= (int)fb.width || y0 >= (int)fb.height) {
        fb_overlay.valid = 0;
        return 0;
    }

    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > (int)fb.width) {
        x1 = (int)fb.width;
    }
    if (y1 > (int)fb.height) {
        y1 = (int)fb.height;
    }

    int cw = x1 - x0;
    int ch = y1 - y0;
    if (cw <= 0 || ch <= 0) {
        fb_overlay.valid = 0;
        return 0;
    }

    size_t row_bytes = (size_t)cw * fb.bytes_per_pixel;
    size_t total_bytes = row_bytes * (size_t)ch;
    if (row_bytes == 0 || total_bytes > FB_OVERLAY_MAX_BYTES) {
        fb_overlay.valid = 0;
        return 0;
    }

    fb_cursor_hide();

    for (int row = 0; row < ch; row++) {
        volatile uint8_t *src = fb.addr + (size_t)(y0 + row) * fb.pitch + (size_t)x0 * fb.bytes_per_pixel;
        uint8_t *dst = fb_overlay.pixels + (size_t)row * row_bytes;
        for (size_t i = 0; i < row_bytes; i++) {
            dst[i] = src[i];
        }
    }

    fb_overlay.valid = 1;
    fb_overlay.x = x0;
    fb_overlay.y = y0;
    fb_overlay.w = cw;
    fb_overlay.h = ch;
    fb_overlay.row_bytes = row_bytes;
    fb_overlay.bytes_per_pixel = fb.bytes_per_pixel;

    fb_cursor_show();
    return 1;
}

void console_graphics_overlay_restore(void) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER || !fb_overlay.valid) {
        return;
    }

    fb_cursor_hide();

    for (int row = 0; row < fb_overlay.h; row++) {
        volatile uint8_t *dst = fb.addr
            + (size_t)(fb_overlay.y + row) * fb.pitch
            + (size_t)fb_overlay.x * fb_overlay.bytes_per_pixel;
        uint8_t *src = fb_overlay.pixels + (size_t)row * fb_overlay.row_bytes;
        for (size_t i = 0; i < fb_overlay.row_bytes; i++) {
            dst[i] = src[i];
        }
    }

    fb_overlay.valid = 0;
    fb_cursor_show();
}

void console_graphics_set_cursor_visible(int visible) {
    if (backend != CONSOLE_BACKEND_FRAMEBUFFER) {
        return;
    }

    if (visible) {
        if (!fb_cursor_enabled) {
            fb_cursor_enabled = 1;
            fb_cursor_show();
        }
    } else {
        fb_cursor_hide();
        fb_cursor_enabled = 0;
    }
}
