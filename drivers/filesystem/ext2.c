#include "ext2.h"
#include "vga.h"

/* Standard ext2 superblock structure (from Linux kernel) */
struct ext2_super_block {
    uint32_t s_inodes_count;
    uint32_t s_blocks_count;
    uint32_t s_r_blocks_count;
    uint32_t s_free_blocks_count;
    uint32_t s_free_inodes_count;
    uint32_t s_first_data_block;
    uint32_t s_log_block_size;
    uint32_t s_log_frag_size;
    uint32_t s_blocks_per_group;
    uint32_t s_frags_per_group;
    uint32_t s_inodes_per_group;
    uint32_t s_mtime;
    uint32_t s_wtime;
    uint16_t s_mnt_count;
    uint16_t s_max_mnt_count;
    uint16_t s_magic;        /* 0xEF53 */
    uint16_t s_state;
    uint16_t s_errors;
    uint16_t s_minor_rev_level;
    uint32_t s_lastcheck;
    uint32_t s_checkinterval;
    uint32_t s_creator_os;
    uint32_t s_rev_level;
    uint16_t s_def_resuid;
    uint16_t s_def_resgid;
    uint32_t s_first_ino;
    uint16_t s_inode_size;
    uint16_t s_block_group_nr;
    uint32_t s_feature_compat;
    uint32_t s_feature_incompat;
    uint32_t s_feature_ro_compat;
    uint8_t  s_uuid[16];
    char     s_volume_name[16];
    char     s_last_mounted[64];
    uint32_t s_algorithm_usage_bitmap;
    uint16_t s_prealloc_blocks;
    uint16_t s_prealloc_dir_blocks;
    uint16_t s_padding1;
    uint32_t s_reserved[204];
} __attribute__((packed));

/* Block group descriptor */
struct ext2_group_desc {
    uint32_t bg_block_bitmap;
    uint32_t bg_inode_bitmap;
    uint32_t bg_inode_table;
    uint16_t bg_free_blocks_count;
    uint16_t bg_free_inodes_count;
    uint16_t bg_used_dirs_count;
    uint16_t bg_pad;
    uint32_t bg_reserved[3];
} __attribute__((packed));

/* Inode structure */
struct ext2_inode {
    uint16_t i_mode;
    uint16_t i_uid;
    uint32_t i_size;
    uint32_t i_atime;
    uint32_t i_ctime;
    uint32_t i_mtime;
    uint32_t i_dtime;
    uint16_t i_gid;
    uint16_t i_links_count;
    uint32_t i_blocks;
    uint32_t i_flags;
    uint32_t i_osd1;
    uint32_t i_block[15];
    uint32_t i_generation;
    uint32_t i_file_acl;
    uint32_t i_dir_acl;
    uint32_t i_faddr;
    uint8_t  i_osd2[12];
} __attribute__((packed));

/* Directory entry */
struct ext2_dir_entry {
    uint32_t inode;
    uint16_t rec_len;
    uint8_t  name_len;
    uint8_t  file_type;
    char     name[];
} __attribute__((packed));

/* Simple block device read function (stub - to be implemented) */
static int block_read(uint32_t block, void* buf) {
    /* In a real OS, this would read from disk via ATA/IDE/AHCI driver.
     * For now, return error to indicate not implemented. */
    return -1;
}

/* Read superblock from block 1 (offset 1024 from start of filesystem) */
int ext2_read_superblock(struct ext2_super_block* sb) {
    if (block_read(2, sb) != 0) return -1; /* block 2 = sector 2 for 1024-byte blocks */
    if (sb->s_magic != 0xEF53) return -1;
    return 0;
}

/* Print superblock info */
void ext2_print_superblock(const struct ext2_super_block* sb) {
    vga_print("ext2 superblock:\n");
    vga_print("  inodes: "); /* would print number */
    vga_print("  blocks: ");
    vga_print("  magic: 0xEF53\n");
}

/* Read inode from inode table */
int ext2_read_inode(const struct ext2_super_block* sb, uint32_t inode_num, struct ext2_inode* inode) {
    /* Calculate block group and offset, then read */
    return -1; /* not implemented */
}

/* Read directory entries from a directory inode */
int ext2_readdir(const struct ext2_super_block* sb, const struct ext2_inode* dir, void (*callback)(const char* name, uint32_t inode)) {
    return -1; /* not implemented */
}

/* Find file by path (e.g., "/boot/kernel.bin") */
int ext2_find(const struct ext2_super_block* sb, const char* path, struct ext2_inode* out_inode) {
    return -1; /* not implemented */
}

/* Read file data into buffer */
int ext2_read_file(const struct ext2_super_block* sb, const struct ext2_inode* inode, void* buf, uint32_t offset, uint32_t size) {
    return -1; /* not implemented */
}