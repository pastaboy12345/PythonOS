#ifndef ATA_H
#define ATA_H

#include <stdint.h>

void ata_init(void);
int ata_present(void);
uint32_t ata_sector_count(void);
int ata_read_sector(uint32_t lba, uint8_t *out_sector512);
int ata_write_sector(uint32_t lba, const uint8_t *sector512);

#endif
