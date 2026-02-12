#include "ata.h"

#include "io.h"

#include <stdint.h>

#define ATA_IO_BASE 0x1F0
#define ATA_CTRL_BASE 0x3F6

#define ATA_REG_DATA        (ATA_IO_BASE + 0)
#define ATA_REG_SECCOUNT0   (ATA_IO_BASE + 2)
#define ATA_REG_LBA0        (ATA_IO_BASE + 3)
#define ATA_REG_LBA1        (ATA_IO_BASE + 4)
#define ATA_REG_LBA2        (ATA_IO_BASE + 5)
#define ATA_REG_HDDEVSEL    (ATA_IO_BASE + 6)
#define ATA_REG_COMMAND     (ATA_IO_BASE + 7)
#define ATA_REG_STATUS      (ATA_IO_BASE + 7)

#define ATA_CMD_IDENTIFY      0xEC
#define ATA_CMD_READ_SECTORS  0x20
#define ATA_CMD_WRITE_SECTORS 0x30
#define ATA_CMD_CACHE_FLUSH   0xE7

#define ATA_SR_ERR  0x01
#define ATA_SR_DRQ  0x08
#define ATA_SR_DF   0x20
#define ATA_SR_BSY  0x80

#define ATA_WAIT_LOOPS 1000000u

static int ata_ready = 0;
static uint32_t ata_total_sectors = 0;

static void ata_io_wait(void) {
    (void)inb(ATA_CTRL_BASE);
    (void)inb(ATA_CTRL_BASE);
    (void)inb(ATA_CTRL_BASE);
    (void)inb(ATA_CTRL_BASE);
}

static int ata_wait_not_bsy(void) {
    for (unsigned i = 0; i < ATA_WAIT_LOOPS; i++) {
        uint8_t status = inb(ATA_REG_STATUS);
        if ((status & ATA_SR_BSY) == 0) {
            return 1;
        }
    }
    return 0;
}

static int ata_wait_drq(void) {
    for (unsigned i = 0; i < ATA_WAIT_LOOPS; i++) {
        uint8_t status = inb(ATA_REG_STATUS);
        if (status & ATA_SR_BSY) {
            continue;
        }
        if (status & (ATA_SR_ERR | ATA_SR_DF)) {
            return 0;
        }
        if (status & ATA_SR_DRQ) {
            return 1;
        }
    }
    return 0;
}

static int ata_select_lba28(uint32_t lba, uint8_t sector_count) {
    if (lba > 0x0FFFFFFFu) {
        return 0;
    }

    if (!ata_wait_not_bsy()) {
        return 0;
    }

    outb(ATA_REG_HDDEVSEL, (uint8_t)(0xE0u | ((lba >> 24) & 0x0Fu)));
    outb(ATA_REG_SECCOUNT0, sector_count);
    outb(ATA_REG_LBA0, (uint8_t)(lba & 0xFFu));
    outb(ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFFu));
    outb(ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFFu));
    return 1;
}

void ata_init(void) {
    ata_ready = 0;
    ata_total_sectors = 0;

    outb(ATA_REG_HDDEVSEL, 0xA0);
    ata_io_wait();

    outb(ATA_REG_SECCOUNT0, 0);
    outb(ATA_REG_LBA0, 0);
    outb(ATA_REG_LBA1, 0);
    outb(ATA_REG_LBA2, 0);
    outb(ATA_REG_COMMAND, ATA_CMD_IDENTIFY);

    uint8_t status = inb(ATA_REG_STATUS);
    if (status == 0) {
        return;
    }

    if (!ata_wait_drq()) {
        return;
    }

    uint16_t identify_words[256];
    for (unsigned i = 0; i < 256; i++) {
        identify_words[i] = inw(ATA_REG_DATA);
    }

    ata_total_sectors = ((uint32_t)identify_words[61] << 16) | identify_words[60];
    if (ata_total_sectors == 0) {
        return;
    }

    ata_ready = 1;
}

int ata_present(void) {
    return ata_ready;
}

uint32_t ata_sector_count(void) {
    return ata_total_sectors;
}

int ata_read_sector(uint32_t lba, uint8_t *out_sector512) {
    if (!ata_ready || out_sector512 == 0 || lba >= ata_total_sectors) {
        return 0;
    }
    if (!ata_select_lba28(lba, 1)) {
        return 0;
    }

    outb(ATA_REG_COMMAND, ATA_CMD_READ_SECTORS);
    if (!ata_wait_drq()) {
        return 0;
    }

    for (unsigned i = 0; i < 256; i++) {
        uint16_t word = inw(ATA_REG_DATA);
        out_sector512[i * 2] = (uint8_t)(word & 0xFFu);
        out_sector512[i * 2 + 1] = (uint8_t)((word >> 8) & 0xFFu);
    }

    ata_io_wait();
    return 1;
}

int ata_write_sector(uint32_t lba, const uint8_t *sector512) {
    if (!ata_ready || sector512 == 0 || lba >= ata_total_sectors) {
        return 0;
    }
    if (!ata_select_lba28(lba, 1)) {
        return 0;
    }

    outb(ATA_REG_COMMAND, ATA_CMD_WRITE_SECTORS);
    if (!ata_wait_drq()) {
        return 0;
    }

    for (unsigned i = 0; i < 256; i++) {
        uint16_t word = (uint16_t)sector512[i * 2]
            | ((uint16_t)sector512[i * 2 + 1] << 8);
        outw(ATA_REG_DATA, word);
    }

    outb(ATA_REG_COMMAND, ATA_CMD_CACHE_FLUSH);
    if (!ata_wait_not_bsy()) {
        return 0;
    }
    return 1;
}
