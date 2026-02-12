#ifndef MICROPYTHON_PORT_H
#define MICROPYTHON_PORT_H

#include <stddef.h>
#include <stdint.h>

void micropython_start(void);
void micropython_set_embedded_rootfs(const uint8_t *data, size_t size);

#endif
