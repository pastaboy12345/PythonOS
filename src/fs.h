#ifndef FS_H
#define FS_H

#include <stddef.h>
#include <stdint.h>

#define FS_OK 0
#define FS_ERR_INVALID -1
#define FS_ERR_NOT_FOUND -2
#define FS_ERR_EXISTS -3
#define FS_ERR_NO_SPACE -4
#define FS_ERR_TOO_LARGE -5
#define FS_ERR_NAME_TOO_LONG -6
#define FS_ERR_BUFFER_TOO_SMALL -7

void fs_init(void);
void fs_format(void);

size_t fs_entry_count(void);
int fs_list_entry(size_t index, char *out_name, size_t out_name_size, size_t *out_size);

int fs_exists(const char *path);
int fs_size(const char *path, size_t *out_size);
int fs_read(const char *path, uint8_t *out_data, size_t out_capacity, size_t *out_size);
int fs_write(const char *path, const uint8_t *data, size_t size);
int fs_append(const char *path, const uint8_t *data, size_t size);
int fs_delete(const char *path);
void fs_set_embedded_image(const uint8_t *image, size_t image_size);
int fs_is_writable(void);

#endif
