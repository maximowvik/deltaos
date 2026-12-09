#ifndef DELTA_RAID_H
#define DELTA_RAID_H

#include <stdint.h>

/* Software RAID over physical block drives, compatible with Linux md
 * metadata 1.x (superblocks 1.0/1.1/1.2). Levels 0, 1, 4 and 5 are
 * assembled at boot as virtual block devices (see block.h); RAID5
 * tolerates one missing member with on-the-fly parity reconstruction.
 * RAID6/10 and reshape operations are not supported. */

void raid_init(void);
int raid_read_sector(unsigned array, uint32_t lba, void *buffer);
int raid_write_sector(unsigned array, uint32_t lba, const void *buffer);

#endif
