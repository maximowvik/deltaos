#ifndef DELTA_CFDISK_H
#define DELTA_CFDISK_H

/* cfdisk-style MBR partition editor (see kernel/cfdisk.c). Drive is a
 * physical IDE drive number (0-3). Called from the shell; returns when
 * the user quits. GPT disks are displayed read-only. */
void cfdisk_main(unsigned drive);

#endif
