#ifndef MOUSE_H
#define MOUSE_H

#include <stdint.h>

#define MOUSE_BUTTON_LEFT   0x01
#define MOUSE_BUTTON_RIGHT  0x02
#define MOUSE_BUTTON_MIDDLE 0x04

typedef struct {
    int dx;
    int dy;
    uint8_t buttons;
    uint8_t buttons_changed;
} mouse_event_t;

void mouse_init(void);
int mouse_is_available(void);
int mouse_poll_event(mouse_event_t *out_event);
uint8_t mouse_buttons(void);
void mouse_ps2_push_aux_byte(uint8_t data);

#endif
