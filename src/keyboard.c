#include "keyboard.h"
#include "io.h"
#include "mouse.h"

#include <stdint.h>

#define PS2_DATA_PORT 0x60
#define PS2_STATUS_PORT 0x64
#define PS2_COMMAND_PORT 0x64

#define PS2_STATUS_OUTPUT_FULL 0x01
#define PS2_STATUS_INPUT_FULL 0x02
#define PS2_STATUS_AUX_DATA 0x20

#define PS2_CMD_ENABLE_FIRST_PORT 0xAE
#define PS2_CMD_READ_CONFIG 0x20
#define PS2_CMD_WRITE_CONFIG 0x60

#define PS2_WAIT_LOOPS 100000u

enum {
    KEYBOARD_SCAN_SET1 = 1,
    KEYBOARD_SCAN_SET2 = 2,
};

static int shift_down = 0;
static int set1_extended_prefix = 0;
static int set2_extended_prefix = 0;
static int set2_break_prefix = 0;
static int keyboard_scan_set = KEYBOARD_SCAN_SET1;

static const char normal_map_set1[128] = {
    [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
    [0x06] = '5', [0x07] = '6', [0x08] = '7', [0x09] = '8',
    [0x0A] = '9', [0x0B] = '0', [0x0C] = '-', [0x0D] = '=',
    [0x0E] = '\b',
    [0x0F] = '\t',
    [0x10] = 'q', [0x11] = 'w', [0x12] = 'e', [0x13] = 'r',
    [0x14] = 't', [0x15] = 'y', [0x16] = 'u', [0x17] = 'i',
    [0x18] = 'o', [0x19] = 'p', [0x1A] = '[', [0x1B] = ']',
    [0x1C] = '\r',
    [0x1E] = 'a', [0x1F] = 's', [0x20] = 'd', [0x21] = 'f',
    [0x22] = 'g', [0x23] = 'h', [0x24] = 'j', [0x25] = 'k',
    [0x26] = 'l', [0x27] = ';', [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\',
    [0x2C] = 'z', [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v',
    [0x30] = 'b', [0x31] = 'n', [0x32] = 'm', [0x33] = ',',
    [0x34] = '.', [0x35] = '/',
    [0x39] = ' '
};

static const char shifted_map_set1[128] = {
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%', [0x07] = '^', [0x08] = '&', [0x09] = '*',
    [0x0A] = '(', [0x0B] = ')', [0x0C] = '_', [0x0D] = '+',
    [0x0E] = '\b',
    [0x0F] = '\t',
    [0x10] = 'Q', [0x11] = 'W', [0x12] = 'E', [0x13] = 'R',
    [0x14] = 'T', [0x15] = 'Y', [0x16] = 'U', [0x17] = 'I',
    [0x18] = 'O', [0x19] = 'P', [0x1A] = '{', [0x1B] = '}',
    [0x1C] = '\r',
    [0x1E] = 'A', [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F',
    [0x22] = 'G', [0x23] = 'H', [0x24] = 'J', [0x25] = 'K',
    [0x26] = 'L', [0x27] = ':', [0x28] = '"', [0x29] = '~',
    [0x2B] = '|',
    [0x2C] = 'Z', [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V',
    [0x30] = 'B', [0x31] = 'N', [0x32] = 'M', [0x33] = '<',
    [0x34] = '>', [0x35] = '?',
    [0x39] = ' '
};

static const char normal_map_set2[256] = {
    [0x16] = '1', [0x1E] = '2', [0x26] = '3', [0x25] = '4',
    [0x2E] = '5', [0x36] = '6', [0x3D] = '7', [0x3E] = '8',
    [0x46] = '9', [0x45] = '0', [0x4E] = '-', [0x55] = '=',
    [0x66] = '\b',
    [0x0D] = '\t',
    [0x15] = 'q', [0x1D] = 'w', [0x24] = 'e', [0x2D] = 'r',
    [0x2C] = 't', [0x35] = 'y', [0x3C] = 'u', [0x43] = 'i',
    [0x44] = 'o', [0x4D] = 'p', [0x54] = '[', [0x5B] = ']',
    [0x5A] = '\r',
    [0x1C] = 'a', [0x1B] = 's', [0x23] = 'd', [0x2B] = 'f',
    [0x34] = 'g', [0x33] = 'h', [0x3B] = 'j', [0x42] = 'k',
    [0x4B] = 'l', [0x4C] = ';', [0x52] = '\'', [0x0E] = '`',
    [0x5D] = '\\',
    [0x1A] = 'z', [0x22] = 'x', [0x21] = 'c', [0x2A] = 'v',
    [0x32] = 'b', [0x31] = 'n', [0x3A] = 'm', [0x41] = ',',
    [0x49] = '.', [0x4A] = '/',
    [0x29] = ' '
};

static const char shifted_map_set2[256] = {
    [0x16] = '!', [0x1E] = '@', [0x26] = '#', [0x25] = '$',
    [0x2E] = '%', [0x36] = '^', [0x3D] = '&', [0x3E] = '*',
    [0x46] = '(', [0x45] = ')', [0x4E] = '_', [0x55] = '+',
    [0x66] = '\b',
    [0x0D] = '\t',
    [0x15] = 'Q', [0x1D] = 'W', [0x24] = 'E', [0x2D] = 'R',
    [0x2C] = 'T', [0x35] = 'Y', [0x3C] = 'U', [0x43] = 'I',
    [0x44] = 'O', [0x4D] = 'P', [0x54] = '{', [0x5B] = '}',
    [0x5A] = '\r',
    [0x1C] = 'A', [0x1B] = 'S', [0x23] = 'D', [0x2B] = 'F',
    [0x34] = 'G', [0x33] = 'H', [0x3B] = 'J', [0x42] = 'K',
    [0x4B] = 'L', [0x4C] = ':', [0x52] = '"', [0x0E] = '~',
    [0x5D] = '|',
    [0x1A] = 'Z', [0x22] = 'X', [0x21] = 'C', [0x2A] = 'V',
    [0x32] = 'B', [0x31] = 'N', [0x3A] = 'M', [0x41] = '<',
    [0x49] = '>', [0x4A] = '?',
    [0x29] = ' '
};

static int ps2_wait_can_write(void) {
    for (unsigned i = 0; i < PS2_WAIT_LOOPS; i++) {
        if ((inb(PS2_STATUS_PORT) & PS2_STATUS_INPUT_FULL) == 0) {
            return 1;
        }
    }
    return 0;
}

static int ps2_wait_can_read(void) {
    for (unsigned i = 0; i < PS2_WAIT_LOOPS; i++) {
        if (inb(PS2_STATUS_PORT) & PS2_STATUS_OUTPUT_FULL) {
            return 1;
        }
    }
    return 0;
}

static void ps2_discard_output(void) {
    for (unsigned i = 0; i < 64; i++) {
        if ((inb(PS2_STATUS_PORT) & PS2_STATUS_OUTPUT_FULL) == 0) {
            break;
        }
        (void)inb(PS2_DATA_PORT);
    }
}

static int ps2_read_config(uint8_t *out_config) {
    if (out_config == 0) {
        return 0;
    }
    if (!ps2_wait_can_write()) {
        return 0;
    }
    outb(PS2_COMMAND_PORT, PS2_CMD_READ_CONFIG);
    if (!ps2_wait_can_read()) {
        return 0;
    }
    *out_config = inb(PS2_DATA_PORT);
    return 1;
}

static int ps2_write_config(uint8_t config) {
    if (!ps2_wait_can_write()) {
        return 0;
    }
    outb(PS2_COMMAND_PORT, PS2_CMD_WRITE_CONFIG);
    if (!ps2_wait_can_write()) {
        return 0;
    }
    outb(PS2_DATA_PORT, config);
    return 1;
}

void keyboard_init(void) {
    shift_down = 0;
    set1_extended_prefix = 0;
    set2_extended_prefix = 0;
    set2_break_prefix = 0;
    keyboard_scan_set = KEYBOARD_SCAN_SET1;

    ps2_discard_output();

    uint8_t config = 0;
    if (!ps2_read_config(&config)) {
        return;
    }

    keyboard_scan_set = (config & 0x40u) ? KEYBOARD_SCAN_SET1 : KEYBOARD_SCAN_SET2;

    // Keep translation state, but ensure first PS/2 port and IRQ1 are enabled.
    config |= 0x01u;
    config &= (uint8_t)~0x10u;
    (void)ps2_write_config(config);

    if (ps2_wait_can_write()) {
        outb(PS2_COMMAND_PORT, PS2_CMD_ENABLE_FIRST_PORT);
    }
}

static int map_extended_set1(uint8_t sc) {
    switch (sc) {
        case 0x48:
            return KEY_EVENT_UP;
        case 0x50:
            return KEY_EVENT_DOWN;
        case 0x4B:
            return KEY_EVENT_LEFT;
        case 0x4D:
            return KEY_EVENT_RIGHT;
        case 0x47:
            return KEY_EVENT_HOME;
        case 0x4F:
            return KEY_EVENT_END;
        case 0x49:
            return KEY_EVENT_PAGE_UP;
        case 0x51:
            return KEY_EVENT_PAGE_DOWN;
        case 0x53:
            return KEY_EVENT_DELETE;
        case 0x1C:
            return KEY_EVENT_ENTER;
        default:
            return KEY_EVENT_NONE;
    }
}

static int map_extended_set2(uint8_t sc) {
    switch (sc) {
        case 0x75:
            return KEY_EVENT_UP;
        case 0x72:
            return KEY_EVENT_DOWN;
        case 0x6B:
            return KEY_EVENT_LEFT;
        case 0x74:
            return KEY_EVENT_RIGHT;
        case 0x6C:
            return KEY_EVENT_HOME;
        case 0x69:
            return KEY_EVENT_END;
        case 0x7D:
            return KEY_EVENT_PAGE_UP;
        case 0x7A:
            return KEY_EVENT_PAGE_DOWN;
        case 0x71:
            return KEY_EVENT_DELETE;
        case 0x5A:
            return KEY_EVENT_ENTER;
        default:
            return KEY_EVENT_NONE;
    }
}

static int translate_char_event(char c) {
    if (c == 0) {
        return KEY_EVENT_NONE;
    }
    if (c == '\r') {
        return KEY_EVENT_ENTER;
    }
    if (c == '\t') {
        return KEY_EVENT_TAB;
    }
    if (c == '\b') {
        return KEY_EVENT_BACKSPACE;
    }
    return (unsigned char)c;
}

static int parse_set1(uint8_t sc) {
    if (sc == 0xE0) {
        set1_extended_prefix = 1;
        return KEY_EVENT_NONE;
    }

    if (set1_extended_prefix) {
        set1_extended_prefix = 0;
        if (sc & 0x80) {
            return KEY_EVENT_NONE;
        }
        return map_extended_set1(sc);
    }

    if (sc == 0x2A || sc == 0x36) {
        shift_down = 1;
        return KEY_EVENT_NONE;
    }

    if (sc == 0xAA || sc == 0xB6) {
        shift_down = 0;
        return KEY_EVENT_NONE;
    }

    if (sc == 0x01) {
        return KEY_EVENT_ESCAPE;
    }

    if (sc & 0x80) {
        return KEY_EVENT_NONE;
    }

    return translate_char_event(shift_down ? shifted_map_set1[sc] : normal_map_set1[sc]);
}

static int parse_set2(uint8_t sc) {
    if (sc == 0xE0) {
        set2_extended_prefix = 1;
        return KEY_EVENT_NONE;
    }

    if (sc == 0xF0) {
        set2_break_prefix = 1;
        return KEY_EVENT_NONE;
    }

    if (set2_extended_prefix) {
        if (set2_break_prefix) {
            set2_break_prefix = 0;
            set2_extended_prefix = 0;
            return KEY_EVENT_NONE;
        }
        set2_extended_prefix = 0;
        return map_extended_set2(sc);
    }

    if (sc == 0x12 || sc == 0x59) {
        shift_down = set2_break_prefix ? 0 : 1;
        set2_break_prefix = 0;
        return KEY_EVENT_NONE;
    }

    if (set2_break_prefix) {
        set2_break_prefix = 0;
        return KEY_EVENT_NONE;
    }

    if (sc == 0x76) {
        return KEY_EVENT_ESCAPE;
    }

    return translate_char_event(shift_down ? shifted_map_set2[sc] : normal_map_set2[sc]);
}

int keyboard_poll_key_event(void) {
    uint8_t status = inb(PS2_STATUS_PORT);
    if (!(status & PS2_STATUS_OUTPUT_FULL)) {
        return KEY_EVENT_NONE;
    }

    if (status & PS2_STATUS_AUX_DATA) {
        // Keep the shared PS/2 data stream drained and forward AUX bytes.
        uint8_t aux_data = inb(PS2_DATA_PORT);
        mouse_ps2_push_aux_byte(aux_data);
        return KEY_EVENT_NONE;
    }

    uint8_t sc = inb(PS2_DATA_PORT);

    if (keyboard_scan_set == KEYBOARD_SCAN_SET1 && sc == 0xF0) {
        // Untranslated PS/2 set-2 stream detected at runtime.
        keyboard_scan_set = KEYBOARD_SCAN_SET2;
        set1_extended_prefix = 0;
        set2_extended_prefix = 0;
        set2_break_prefix = 0;
    }

    if (keyboard_scan_set == KEYBOARD_SCAN_SET2) {
        return parse_set2(sc);
    }
    return parse_set1(sc);
}

int keyboard_poll_char(void) {
    int event = keyboard_poll_key_event();
    if (event < 0) {
        return -1;
    }

    if (event == KEY_EVENT_ENTER) {
        return '\r';
    }
    if (event == KEY_EVENT_TAB) {
        return '\t';
    }
    if (event == KEY_EVENT_BACKSPACE) {
        return '\b';
    }

    if (event <= 0xFF) {
        return event;
    }

    return -1;
}
