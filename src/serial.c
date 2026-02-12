#include "serial.h"
#include "io.h"

#define COM1_PORT 0x3F8

static int serial_ready = 0;

static int tx_empty(void) {
    return inb(COM1_PORT + 5) & 0x20;
}

static int rx_ready(void) {
    return inb(COM1_PORT + 5) & 0x01;
}

void serial_init(void) {
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x80);
    outb(COM1_PORT + 0, 0x03);
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03);
    outb(COM1_PORT + 2, 0xC7);
    outb(COM1_PORT + 4, 0x0B);
    serial_ready = 1;
}

void serial_putc(char c) {
    if (!serial_ready) {
        return;
    }

    while (!tx_empty()) {
    }
    outb(COM1_PORT, (unsigned char)c);
}

void serial_write(const char *s) {
    while (*s) {
        if (*s == '\n') {
            serial_putc('\r');
        }
        serial_putc(*s++);
    }
}

int serial_read_char_nonblocking(void) {
    if (!serial_ready || !rx_ready()) {
        return -1;
    }
    return inb(COM1_PORT);
}
