#ifndef EXT2_H
#define EXT2_H

/* Types */
typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long  u64;

struct block {
    u32  type;
    u64  inode;
    u64  flags;
};

struct inode {
    u16 major;
    u16 minor;
    u32 size;
    u32 used;
    u8  blocks[512 / 4];
};

struct superblock {
    u32 magic;
    u32 version;
    u32 root_directory;
    u8  reserved[12];
};

#endif