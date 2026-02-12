#include "fs.h"

#include "ata.h"
#include "libc.h"

#include <stdint.h>

#define FS_MAGIC 0x31534650u // "PFS1"
#define FS_VERSION 1u

#define FS_SECTOR_SIZE 512u

#define FS_MAX_FILES 8u
#define FS_MAX_NAME_LEN 63u
#define FS_MAX_FILE_SIZE (5u * 1024u * 1024u)
#define FS_FILE_SECTORS (FS_MAX_FILE_SIZE / FS_SECTOR_SIZE)

#define FS_DIR_ENTRY_SIZE 128u
#define FS_ENTRIES_PER_SECTOR (FS_SECTOR_SIZE / FS_DIR_ENTRY_SIZE)
#define FS_DIR_SECTORS (FS_MAX_FILES / FS_ENTRIES_PER_SECTOR)

// Reserve the first 1 MiB of the disk for future partition/boot layouts.
#define FS_ROOT_START_LBA 2048u
#define FS_SUPER_LBA FS_ROOT_START_LBA
#define FS_DIR_START_LBA (FS_SUPER_LBA + 1u)
#define FS_DATA_START_LBA (FS_DIR_START_LBA + FS_DIR_SECTORS)
#define FS_TOTAL_SECTORS (1u + FS_DIR_SECTORS + (FS_MAX_FILES * FS_FILE_SECTORS))

typedef struct {
    int used;
    char name[FS_MAX_NAME_LEN + 1];
    uint32_t size;
} fs_entry_t;

static fs_entry_t fs_entries[FS_MAX_FILES];
static uint8_t sector_buf[FS_SECTOR_SIZE];
static int fs_ready = 0;
static int fs_read_only = 0;
static const uint8_t *fs_embedded_image = 0;
static size_t fs_embedded_image_size = 0;

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

static void write_le32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value & 0xFFu);
    p[1] = (uint8_t)((value >> 8) & 0xFFu);
    p[2] = (uint8_t)((value >> 16) & 0xFFu);
    p[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static void clear_bytes(uint8_t *dst, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = 0;
    }
}

static void copy_bytes(uint8_t *dst, const uint8_t *src, size_t n) {
    for (size_t i = 0; i < n; i++) {
        dst[i] = src[i];
    }
}

static int fs_disk_capacity_ok(void) {
    if (!ata_present()) {
        return 0;
    }
    uint32_t sectors = ata_sector_count();
    return sectors >= (FS_ROOT_START_LBA + FS_TOTAL_SECTORS);
}

static int fs_embedded_capacity_ok(void) {
    if (fs_embedded_image == 0) {
        return 0;
    }
    size_t needed = (size_t)(FS_ROOT_START_LBA + FS_TOTAL_SECTORS) * FS_SECTOR_SIZE;
    return fs_embedded_image_size >= needed;
}

static int fs_embedded_read_sector(uint32_t lba, uint8_t *out_sector512) {
    if (fs_embedded_image == 0 || out_sector512 == 0) {
        return 0;
    }

    size_t byte_offset = (size_t)lba * FS_SECTOR_SIZE;
    if (byte_offset + FS_SECTOR_SIZE > fs_embedded_image_size) {
        return 0;
    }

    copy_bytes(out_sector512, fs_embedded_image + byte_offset, FS_SECTOR_SIZE);
    return 1;
}

static int fs_read_sector(uint32_t lba, uint8_t *out_sector512) {
    if (fs_read_only) {
        return fs_embedded_read_sector(lba, out_sector512);
    }
    return ata_read_sector(lba, out_sector512);
}

static int fs_write_sector(uint32_t lba, const uint8_t *sector512) {
    if (fs_read_only) {
        return 0;
    }
    return ata_write_sector(lba, sector512);
}

static void clear_entries(void) {
    for (size_t i = 0; i < FS_MAX_FILES; i++) {
        fs_entries[i].used = 0;
        fs_entries[i].name[0] = '\0';
        fs_entries[i].size = 0;
    }
}

static int normalize_path(const char *path, char *out_name) {
    if (path == 0 || out_name == 0) {
        return FS_ERR_INVALID;
    }

    while (*path == '/') {
        path++;
    }

    if (*path == '\0') {
        return FS_ERR_INVALID;
    }

    size_t out_len = 0;
    while (path[out_len] != '\0') {
        char c = path[out_len];
        if (c == '/') {
            return FS_ERR_INVALID;
        }
        if (out_len >= FS_MAX_NAME_LEN) {
            return FS_ERR_NAME_TOO_LONG;
        }
        out_name[out_len] = c;
        out_len++;
    }

    out_name[out_len] = '\0';
    return FS_OK;
}

static int find_entry_index(const char *name) {
    for (size_t i = 0; i < FS_MAX_FILES; i++) {
        if (fs_entries[i].used && kstrcmp(fs_entries[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int find_free_entry_index(void) {
    for (size_t i = 0; i < FS_MAX_FILES; i++) {
        if (!fs_entries[i].used) {
            return (int)i;
        }
    }
    return -1;
}

static void encode_entry(const fs_entry_t *entry, uint8_t *out) {
    clear_bytes(out, FS_DIR_ENTRY_SIZE);
    out[0] = entry->used ? 1u : 0u;
    write_le32(out + 4, entry->size);

    size_t len = kstrlen(entry->name);
    if (len > FS_MAX_NAME_LEN) {
        len = FS_MAX_NAME_LEN;
    }
    for (size_t i = 0; i < len; i++) {
        out[8 + i] = (uint8_t)entry->name[i];
    }
    out[8 + len] = '\0';
}

static void decode_entry(const uint8_t *in, fs_entry_t *entry) {
    entry->used = (in[0] & 1u) != 0u;
    entry->size = read_le32(in + 4);

    for (size_t i = 0; i < FS_MAX_NAME_LEN; i++) {
        entry->name[i] = (char)in[8 + i];
        if (entry->name[i] == '\0') {
            break;
        }
    }
    entry->name[FS_MAX_NAME_LEN] = '\0';

    if (!entry->used) {
        entry->name[0] = '\0';
        entry->size = 0;
    } else if (entry->size > FS_MAX_FILE_SIZE) {
        entry->used = 0;
        entry->name[0] = '\0';
        entry->size = 0;
    }
}

static int write_superblock(void) {
    clear_bytes(sector_buf, sizeof(sector_buf));
    write_le32(sector_buf + 0, FS_MAGIC);
    write_le32(sector_buf + 4, FS_VERSION);
    write_le32(sector_buf + 8, FS_MAX_FILES);
    write_le32(sector_buf + 12, FS_MAX_FILE_SIZE);
    write_le32(sector_buf + 16, FS_FILE_SECTORS);
    write_le32(sector_buf + 20, FS_DIR_START_LBA);
    write_le32(sector_buf + 24, FS_DIR_SECTORS);
    write_le32(sector_buf + 28, FS_DATA_START_LBA);
    write_le32(sector_buf + 32, FS_TOTAL_SECTORS);
    return fs_write_sector(FS_SUPER_LBA, sector_buf) ? FS_OK : FS_ERR_INVALID;
}

static int superblock_valid(void) {
    if (!fs_read_sector(FS_SUPER_LBA, sector_buf)) {
        return 0;
    }

    if (read_le32(sector_buf + 0) != FS_MAGIC) {
        return 0;
    }
    if (read_le32(sector_buf + 4) != FS_VERSION) {
        return 0;
    }
    if (read_le32(sector_buf + 8) != FS_MAX_FILES) {
        return 0;
    }
    if (read_le32(sector_buf + 12) != FS_MAX_FILE_SIZE) {
        return 0;
    }
    if (read_le32(sector_buf + 16) != FS_FILE_SECTORS) {
        return 0;
    }
    if (read_le32(sector_buf + 20) != FS_DIR_START_LBA) {
        return 0;
    }
    if (read_le32(sector_buf + 24) != FS_DIR_SECTORS) {
        return 0;
    }
    if (read_le32(sector_buf + 28) != FS_DATA_START_LBA) {
        return 0;
    }
    if (read_le32(sector_buf + 32) != FS_TOTAL_SECTORS) {
        return 0;
    }

    return 1;
}

static int flush_directory(void) {
    for (uint32_t sector = 0; sector < FS_DIR_SECTORS; sector++) {
        clear_bytes(sector_buf, sizeof(sector_buf));
        for (uint32_t slot = 0; slot < FS_ENTRIES_PER_SECTOR; slot++) {
            uint32_t index = sector * FS_ENTRIES_PER_SECTOR + slot;
            encode_entry(&fs_entries[index], sector_buf + slot * FS_DIR_ENTRY_SIZE);
        }
        if (!fs_write_sector(FS_DIR_START_LBA + sector, sector_buf)) {
            return FS_ERR_INVALID;
        }
    }
    return FS_OK;
}

static int load_directory(void) {
    for (uint32_t sector = 0; sector < FS_DIR_SECTORS; sector++) {
        if (!fs_read_sector(FS_DIR_START_LBA + sector, sector_buf)) {
            return FS_ERR_INVALID;
        }
        for (uint32_t slot = 0; slot < FS_ENTRIES_PER_SECTOR; slot++) {
            uint32_t index = sector * FS_ENTRIES_PER_SECTOR + slot;
            decode_entry(sector_buf + slot * FS_DIR_ENTRY_SIZE, &fs_entries[index]);
        }
    }
    return FS_OK;
}

static uint32_t file_base_lba(uint32_t index) {
    return FS_DATA_START_LBA + index * FS_FILE_SECTORS;
}

static int write_file_bytes(uint32_t index, size_t offset, const uint8_t *data, size_t size) {
    size_t remaining = size;
    size_t data_pos = 0;
    while (remaining > 0) {
        uint32_t lba = file_base_lba(index) + (uint32_t)(offset / FS_SECTOR_SIZE);
        size_t sector_offset = offset % FS_SECTOR_SIZE;
        size_t chunk = FS_SECTOR_SIZE - sector_offset;
        if (chunk > remaining) {
            chunk = remaining;
        }

        if (sector_offset != 0 || chunk != FS_SECTOR_SIZE) {
            if (!fs_read_sector(lba, sector_buf)) {
                return FS_ERR_INVALID;
            }
        } else {
            clear_bytes(sector_buf, sizeof(sector_buf));
        }

        copy_bytes(sector_buf + sector_offset, data + data_pos, chunk);
        if (!fs_write_sector(lba, sector_buf)) {
            return FS_ERR_INVALID;
        }

        offset += chunk;
        data_pos += chunk;
        remaining -= chunk;
    }

    return FS_OK;
}

static int format_internal(void) {
    clear_entries();
    int status = write_superblock();
    if (status != FS_OK) {
        return status;
    }
    return flush_directory();
}

void fs_format(void) {
    ata_init();
    clear_entries();
    fs_read_only = 0;

    if (!fs_disk_capacity_ok()) {
        fs_ready = 0;
        return;
    }

    if (format_internal() == FS_OK) {
        fs_ready = 1;
    } else {
        fs_ready = 0;
    }
}

void fs_init(void) {
    ata_init();
    clear_entries();
    fs_read_only = 0;

    if (fs_disk_capacity_ok()) {
        int disk_ok = 0;
        if (!superblock_valid()) {
            if (format_internal() != FS_OK) {
                disk_ok = 0;
            } else {
                disk_ok = 1;
            }
        } else if (load_directory() == FS_OK) {
            disk_ok = 1;
        }

        if (disk_ok) {
            fs_ready = 1;
            return;
        }

        clear_entries();
    }

    if (fs_embedded_capacity_ok()) {
        fs_read_only = 1;
        if (!superblock_valid()) {
            fs_ready = 0;
            return;
        }
        if (load_directory() != FS_OK) {
            fs_ready = 0;
            return;
        }
        fs_ready = 1;
        return;
    }

    fs_ready = 0;
}

size_t fs_entry_count(void) {
    if (!fs_ready) {
        return 0;
    }

    size_t count = 0;
    for (size_t i = 0; i < FS_MAX_FILES; i++) {
        if (fs_entries[i].used) {
            count++;
        }
    }
    return count;
}

int fs_list_entry(size_t index, char *out_name, size_t out_name_size, size_t *out_size) {
    if (!fs_ready) {
        return FS_ERR_INVALID;
    }
    if (out_name == 0 || out_name_size == 0) {
        return FS_ERR_INVALID;
    }

    size_t seen = 0;
    for (size_t i = 0; i < FS_MAX_FILES; i++) {
        if (!fs_entries[i].used) {
            continue;
        }

        if (seen == index) {
            size_t len = kstrlen(fs_entries[i].name);
            if (len + 1 > out_name_size) {
                return FS_ERR_BUFFER_TOO_SMALL;
            }
            for (size_t j = 0; j <= len; j++) {
                out_name[j] = fs_entries[i].name[j];
            }
            if (out_size != 0) {
                *out_size = fs_entries[i].size;
            }
            return FS_OK;
        }
        seen++;
    }

    return FS_ERR_NOT_FOUND;
}

int fs_exists(const char *path) {
    if (!fs_ready) {
        return 0;
    }

    char name[FS_MAX_NAME_LEN + 1];
    int status = normalize_path(path, name);
    if (status != FS_OK) {
        return 0;
    }
    return find_entry_index(name) >= 0;
}

int fs_size(const char *path, size_t *out_size) {
    if (!fs_ready) {
        return FS_ERR_INVALID;
    }
    if (out_size == 0) {
        return FS_ERR_INVALID;
    }

    char name[FS_MAX_NAME_LEN + 1];
    int status = normalize_path(path, name);
    if (status != FS_OK) {
        return status;
    }

    int index = find_entry_index(name);
    if (index < 0) {
        return FS_ERR_NOT_FOUND;
    }

    *out_size = fs_entries[index].size;
    return FS_OK;
}

int fs_read(const char *path, uint8_t *out_data, size_t out_capacity, size_t *out_size) {
    if (!fs_ready) {
        return FS_ERR_INVALID;
    }
    if (out_size == 0) {
        return FS_ERR_INVALID;
    }

    char name[FS_MAX_NAME_LEN + 1];
    int status = normalize_path(path, name);
    if (status != FS_OK) {
        return status;
    }

    int index = find_entry_index(name);
    if (index < 0) {
        return FS_ERR_NOT_FOUND;
    }

    size_t size = fs_entries[index].size;
    if (out_capacity < size) {
        return FS_ERR_BUFFER_TOO_SMALL;
    }
    if (size > 0 && out_data == 0) {
        return FS_ERR_INVALID;
    }

    size_t remaining = size;
    size_t out_pos = 0;
    size_t file_pos = 0;
    while (remaining > 0) {
        uint32_t lba = file_base_lba((uint32_t)index) + (uint32_t)(file_pos / FS_SECTOR_SIZE);
        if (!fs_read_sector(lba, sector_buf)) {
            return FS_ERR_INVALID;
        }

        size_t chunk = FS_SECTOR_SIZE;
        if (chunk > remaining) {
            chunk = remaining;
        }
        copy_bytes(out_data + out_pos, sector_buf, chunk);

        file_pos += chunk;
        out_pos += chunk;
        remaining -= chunk;
    }

    *out_size = size;
    return FS_OK;
}

static int write_internal(const char *path, const uint8_t *data, size_t size, int append) {
    if (!fs_ready) {
        return FS_ERR_INVALID;
    }
    if (fs_read_only) {
        return FS_ERR_INVALID;
    }
    if (data == 0 && size != 0) {
        return FS_ERR_INVALID;
    }
    if (size > FS_MAX_FILE_SIZE) {
        return FS_ERR_TOO_LARGE;
    }

    char name[FS_MAX_NAME_LEN + 1];
    int status = normalize_path(path, name);
    if (status != FS_OK) {
        return status;
    }

    int index = find_entry_index(name);
    int created = 0;
    uint32_t old_size = 0;
    if (index < 0) {
        index = find_free_entry_index();
        if (index < 0) {
            return FS_ERR_NO_SPACE;
        }

        created = 1;
        fs_entries[index].used = 1;
        for (size_t i = 0; i <= FS_MAX_NAME_LEN; i++) {
            fs_entries[index].name[i] = name[i];
            if (name[i] == '\0') {
                break;
            }
        }
        fs_entries[index].size = 0;
    } else {
        old_size = fs_entries[index].size;
    }

    size_t offset = append ? old_size : 0;
    size_t new_size = offset + size;
    if (new_size > FS_MAX_FILE_SIZE) {
        if (created) {
            fs_entries[index].used = 0;
            fs_entries[index].name[0] = '\0';
        }
        return FS_ERR_TOO_LARGE;
    }

    if (size > 0) {
        status = write_file_bytes((uint32_t)index, offset, data, size);
        if (status != FS_OK) {
            if (created) {
                fs_entries[index].used = 0;
                fs_entries[index].name[0] = '\0';
            } else {
                fs_entries[index].size = old_size;
            }
            return status;
        }
    }

    fs_entries[index].size = (uint32_t)new_size;
    status = flush_directory();
    if (status != FS_OK) {
        if (created) {
            fs_entries[index].used = 0;
            fs_entries[index].name[0] = '\0';
            fs_entries[index].size = 0;
        } else {
            fs_entries[index].size = old_size;
        }
        return status;
    }

    return FS_OK;
}

int fs_write(const char *path, const uint8_t *data, size_t size) {
    return write_internal(path, data, size, 0);
}

int fs_append(const char *path, const uint8_t *data, size_t size) {
    return write_internal(path, data, size, 1);
}

int fs_delete(const char *path) {
    if (!fs_ready) {
        return FS_ERR_INVALID;
    }
    if (fs_read_only) {
        return FS_ERR_INVALID;
    }

    char name[FS_MAX_NAME_LEN + 1];
    int status = normalize_path(path, name);
    if (status != FS_OK) {
        return status;
    }

    int index = find_entry_index(name);
    if (index < 0) {
        return FS_ERR_NOT_FOUND;
    }

    fs_entries[index].used = 0;
    fs_entries[index].name[0] = '\0';
    fs_entries[index].size = 0;
    return flush_directory();
}

void fs_set_embedded_image(const uint8_t *image, size_t image_size) {
    fs_embedded_image = image;
    fs_embedded_image_size = image_size;
}

int fs_is_writable(void) {
    return fs_ready && !fs_read_only;
}
