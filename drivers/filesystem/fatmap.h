#ifndef DELTA_FATMAP_H
#define DELTA_FATMAP_H

#include <stdint.h>
#include "fatfs/ff.h"

/* FatFs logical-drive -> physical translation used by the diskio layer.
 * drivers/filesystem/fs.c assigns each FAT volume a logical FatFs drive
 * number and sets:
 *   delta_fatmap_physical[logical] = physical IDE drive (0-3), or -1
 *   delta_fatmap_offset[logical]   = first sector of the volume on that
 *                                    drive (0 for whole-disk volumes)
 *   delta_fatmap_size[logical]     = volume size in sectors (0 = to the
 *                                    end of the physical drive). diskio
 *                                    bounds every transfer and the
 *                                    reported sector count by it, so a
 *                                    volume (including f_mkfs) can never
 *                                    spill into the next partition.
 * FatFs then sees the volume as a superfloppy at sector 0 and all of its
 * sector numbers are translated by (physical, offset) in diskio. This
 * lets one physical disk expose several FAT partitions at once and also
 * works for GPT partitions, which FatFs' own partition search cannot
 * address by slot. The arrays are defined in fs/fs.c. */
extern int delta_fatmap_physical[FF_VOLUMES];
extern uint32_t delta_fatmap_offset[FF_VOLUMES];
extern uint32_t delta_fatmap_size[FF_VOLUMES];

#endif
