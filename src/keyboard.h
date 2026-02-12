#ifndef KEYBOARD_H
#define KEYBOARD_H

#define KEY_EVENT_NONE (-1)
#define KEY_EVENT_UP 0x100
#define KEY_EVENT_DOWN 0x101
#define KEY_EVENT_LEFT 0x102
#define KEY_EVENT_RIGHT 0x103
#define KEY_EVENT_HOME 0x104
#define KEY_EVENT_END 0x105
#define KEY_EVENT_PAGE_UP 0x106
#define KEY_EVENT_PAGE_DOWN 0x107
#define KEY_EVENT_DELETE 0x108
#define KEY_EVENT_ENTER 0x109
#define KEY_EVENT_ESCAPE 0x10A
#define KEY_EVENT_TAB 0x10B
#define KEY_EVENT_BACKSPACE 0x10C

void keyboard_init(void);
int keyboard_poll_key_event(void);
int keyboard_poll_char(void);

#endif
