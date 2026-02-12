#include "mouse.h"

#include "io.h"

#include <stdint.h>

#define PS2_DATA_PORT 0x60
#define PS2_STATUS_PORT 0x64
#define PS2_COMMAND_PORT 0x64

#define PS2_STATUS_OUTPUT_FULL 0x01
#define PS2_STATUS_INPUT_FULL 0x02
#define PS2_STATUS_AUX_DATA 0x20

#define PS2_CMD_ENABLE_AUX_DEVICE 0xA8
#define PS2_CMD_READ_CONFIG 0x20
#define PS2_CMD_WRITE_CONFIG 0x60
#define PS2_CMD_WRITE_AUX 0xD4

#define PS2_MOUSE_SET_DEFAULTS 0xF6
#define PS2_MOUSE_ENABLE_STREAMING 0xF4

#define PS2_ACK 0xFA

#define PS2_WAIT_LOOPS 100000u

static int mouse_ready = 0;
static uint8_t packet[3];
static uint8_t packet_index = 0;
static int pending_dx = 0;
static int pending_dy = 0;
static uint8_t mouse_button_state = 0;
static uint8_t reported_button_state = 0;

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

static int ps2_write_command(uint8_t value) {
    if (!ps2_wait_can_write()) {
        return 0;
    }
    outb(PS2_COMMAND_PORT, value);
    return 1;
}

static int ps2_write_data(uint8_t value) {
    if (!ps2_wait_can_write()) {
        return 0;
    }
    outb(PS2_DATA_PORT, value);
    return 1;
}

static int ps2_read_data(uint8_t *out_value) {
    if (!ps2_wait_can_read()) {
        return 0;
    }
    *out_value = inb(PS2_DATA_PORT);
    return 1;
}

static void ps2_discard_output(void) {
    for (unsigned i = 0; i < 64; i++) {
        if ((inb(PS2_STATUS_PORT) & PS2_STATUS_OUTPUT_FULL) == 0) {
            break;
        }
        (void)inb(PS2_DATA_PORT);
    }
}

static int ps2_mouse_command(uint8_t command) {
    uint8_t response = 0;
    if (!ps2_write_command(PS2_CMD_WRITE_AUX)) {
        return 0;
    }
    if (!ps2_write_data(command)) {
        return 0;
    }
    if (!ps2_read_data(&response)) {
        return 0;
    }
    return response == PS2_ACK;
}

static void mouse_process_packet_byte(uint8_t data) {
    if (packet_index == 0 && (data & 0x08) == 0) {
        // Resync on packet boundary bit.
        return;
    }

    packet[packet_index++] = data;
    if (packet_index < 3) {
        return;
    }
    packet_index = 0;

    if ((packet[0] & 0xC0) != 0) {
        // Ignore overflow packets.
        return;
    }

    int dx = (int8_t)packet[1];
    int dy = (int8_t)packet[2];
    pending_dx += dx;
    pending_dy -= dy;
    mouse_button_state = packet[0] & (MOUSE_BUTTON_LEFT | MOUSE_BUTTON_RIGHT | MOUSE_BUTTON_MIDDLE);
}

static void mouse_drain_packets(void) {
    for (;;) {
        uint8_t status = inb(PS2_STATUS_PORT);
        if ((status & PS2_STATUS_OUTPUT_FULL) == 0) {
            return;
        }

        if ((status & PS2_STATUS_AUX_DATA) == 0) {
            return;
        }

        uint8_t data = inb(PS2_DATA_PORT);
        mouse_process_packet_byte(data);
    }
}

void mouse_init(void) {
    mouse_ready = 0;
    packet_index = 0;
    pending_dx = 0;
    pending_dy = 0;
    mouse_button_state = 0;
    reported_button_state = 0;

    ps2_discard_output();

    if (!ps2_write_command(PS2_CMD_ENABLE_AUX_DEVICE)) {
        return;
    }

    if (!ps2_write_command(PS2_CMD_READ_CONFIG)) {
        return;
    }

    uint8_t config = 0;
    if (!ps2_read_data(&config)) {
        return;
    }

    config |= 0x02;   // Enable IRQ12.
    config &= (uint8_t)~0x20; // Enable mouse clock.

    if (!ps2_write_command(PS2_CMD_WRITE_CONFIG)) {
        return;
    }
    if (!ps2_write_data(config)) {
        return;
    }

    if (!ps2_mouse_command(PS2_MOUSE_SET_DEFAULTS)) {
        return;
    }
    if (!ps2_mouse_command(PS2_MOUSE_ENABLE_STREAMING)) {
        return;
    }

    mouse_ready = 1;
}

int mouse_is_available(void) {
    return mouse_ready;
}

int mouse_poll_event(mouse_event_t *out_event) {
    if (!mouse_ready) {
        return 0;
    }

    mouse_drain_packets();

    uint8_t changed = mouse_button_state ^ reported_button_state;
    if (pending_dx == 0 && pending_dy == 0 && changed == 0) {
        return 0;
    }

    if (out_event != 0) {
        out_event->dx = pending_dx;
        out_event->dy = pending_dy;
        out_event->buttons = mouse_button_state;
        out_event->buttons_changed = changed;
    }

    pending_dx = 0;
    pending_dy = 0;
    reported_button_state = mouse_button_state;
    return 1;
}

uint8_t mouse_buttons(void) {
    return mouse_button_state;
}

void mouse_ps2_push_aux_byte(uint8_t data) {
    if (!mouse_ready) {
        return;
    }
    mouse_process_packet_byte(data);
}
