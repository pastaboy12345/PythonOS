#include "console.h"
#include "keyboard.h"
#include "micropython_port.h"
#include "mouse.h"
#include "serial.h"

#include <stddef.h>
#include <stdint.h>

#define MULTIBOOT2_BOOTLOADER_MAGIC 0x36D76289u
#define MULTIBOOT_TAG_TYPE_END 0u
#define MULTIBOOT_TAG_TYPE_MODULE 3u
#define MULTIBOOT_TAG_TYPE_FRAMEBUFFER 8u
#define MULTIBOOT_FRAMEBUFFER_TYPE_RGB 1u

typedef struct __attribute__((packed)) {
    uint32_t total_size;
    uint32_t reserved;
} mb2_info_header_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t size;
} mb2_tag_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t size;
    uint64_t framebuffer_addr;
    uint32_t framebuffer_pitch;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    uint8_t framebuffer_bpp;
    uint8_t framebuffer_type;
    uint16_t reserved;
    uint8_t framebuffer_red_field_position;
    uint8_t framebuffer_red_mask_size;
    uint8_t framebuffer_green_field_position;
    uint8_t framebuffer_green_mask_size;
    uint8_t framebuffer_blue_field_position;
    uint8_t framebuffer_blue_mask_size;
} mb2_tag_framebuffer_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t size;
    uint32_t mod_start;
    uint32_t mod_end;
    char string[0];
} mb2_tag_module_t;

static int str_contains(const char *text, const char *needle) {
    if (text == 0 || needle == 0) {
        return 0;
    }

    if (*needle == '\0') {
        return 1;
    }

    for (size_t i = 0; text[i] != '\0'; i++) {
        size_t j = 0;
        while (needle[j] != '\0' && text[i + j] == needle[j]) {
            j++;
        }
        if (needle[j] == '\0') {
            return 1;
        }
    }
    return 0;
}

static int detect_rootfs_module(
    uint32_t magic,
    uint64_t mb2_info_addr,
    const uint8_t **out_data,
    size_t *out_size
) {
    if (out_data == 0 || out_size == 0) {
        return 0;
    }
    if (magic != MULTIBOOT2_BOOTLOADER_MAGIC || mb2_info_addr == 0) {
        return 0;
    }

    const mb2_info_header_t *header = (const mb2_info_header_t *)(uintptr_t)mb2_info_addr;
    if (header->total_size < sizeof(mb2_info_header_t)) {
        return 0;
    }

    uintptr_t cursor = (uintptr_t)header + sizeof(mb2_info_header_t);
    uintptr_t end = (uintptr_t)header + header->total_size;

    while (cursor + sizeof(mb2_tag_t) <= end) {
        const mb2_tag_t *tag = (const mb2_tag_t *)cursor;
        if (tag->size < sizeof(mb2_tag_t) || cursor + tag->size > end) {
            return 0;
        }

        if (tag->type == MULTIBOOT_TAG_TYPE_END) {
            break;
        }

        if (tag->type == MULTIBOOT_TAG_TYPE_MODULE && tag->size >= sizeof(mb2_tag_module_t) + 1u) {
            const mb2_tag_module_t *mod = (const mb2_tag_module_t *)tag;
            if (mod->mod_end > mod->mod_start && str_contains(mod->string, "rootfs.img")) {
                *out_data = (const uint8_t *)(uintptr_t)mod->mod_start;
                *out_size = (size_t)(mod->mod_end - mod->mod_start);
                return 1;
            }
        }

        cursor += (tag->size + 7u) & ~7u;
    }

    return 0;
}

static int detect_framebuffer(uint32_t magic, uint64_t mb2_info_addr, console_framebuffer_info_t *out) {
    if (magic != MULTIBOOT2_BOOTLOADER_MAGIC || mb2_info_addr == 0) {
        return 0;
    }

    const mb2_info_header_t *header = (const mb2_info_header_t *)(uintptr_t)mb2_info_addr;
    if (header->total_size < sizeof(mb2_info_header_t)) {
        return 0;
    }

    uintptr_t cursor = (uintptr_t)header + sizeof(mb2_info_header_t);
    uintptr_t end = (uintptr_t)header + header->total_size;

    while (cursor + sizeof(mb2_tag_t) <= end) {
        const mb2_tag_t *tag = (const mb2_tag_t *)cursor;
        if (tag->size < sizeof(mb2_tag_t) || cursor + tag->size > end) {
            return 0;
        }

        if (tag->type == MULTIBOOT_TAG_TYPE_END) {
            break;
        }

        if (tag->type == MULTIBOOT_TAG_TYPE_FRAMEBUFFER && tag->size >= sizeof(mb2_tag_framebuffer_t)) {
            const mb2_tag_framebuffer_t *fb = (const mb2_tag_framebuffer_t *)tag;
            if (fb->framebuffer_type != MULTIBOOT_FRAMEBUFFER_TYPE_RGB) {
                return 0;
            }

            if (fb->framebuffer_width < 8 || fb->framebuffer_height < 8) {
                return 0;
            }

            if (fb->framebuffer_bpp != 24 && fb->framebuffer_bpp != 32) {
                return 0;
            }

            out->address = fb->framebuffer_addr;
            out->pitch = fb->framebuffer_pitch;
            out->width = fb->framebuffer_width;
            out->height = fb->framebuffer_height;
            out->bpp = fb->framebuffer_bpp;
            out->type = fb->framebuffer_type;
            out->red_field_position = fb->framebuffer_red_field_position;
            out->red_mask_size = fb->framebuffer_red_mask_size;
            out->green_field_position = fb->framebuffer_green_field_position;
            out->green_mask_size = fb->framebuffer_green_mask_size;
            out->blue_field_position = fb->framebuffer_blue_field_position;
            out->blue_mask_size = fb->framebuffer_blue_mask_size;
            return 1;
        }

        cursor += (tag->size + 7u) & ~7u;
    }

    return 0;
}

__attribute__((noreturn)) void kernel_main(uint32_t mb_magic, uint64_t mb_info_addr) {
    serial_init();
    console_framebuffer_info_t fb_info;
    int has_framebuffer = detect_framebuffer(mb_magic, mb_info_addr, &fb_info);
    console_init(has_framebuffer ? &fb_info : 0);
    keyboard_init();
    mouse_init();

    if (has_framebuffer) {
        console_write("PythonOS kernel (x86_64, GRUB, framebuffer)\n");
    } else {
        console_write("PythonOS kernel (x86_64, GRUB, VGA fallback)\n");
    }
    console_write("Initializing MicroPython...\n\n");

    const uint8_t *rootfs_data = 0;
    size_t rootfs_size = 0;
    if (detect_rootfs_module(mb_magic, mb_info_addr, &rootfs_data, &rootfs_size)) {
        micropython_set_embedded_rootfs(rootfs_data, rootfs_size);
    }

    micropython_start();

    for (;;) {
        __asm__ volatile ("hlt");
    }
}
