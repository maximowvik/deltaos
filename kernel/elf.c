#include "elf.h"
#include "syscall.h"
#include "vga.h"
#include "shell.h"
#include "input/keyboard/keyboard.h"
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/block.h"

#define ELF_MAGIC 0x7F454C46
#define ELF_CLASS_32 0x01
#define ELF_TYPE_EXEC 0x01
#define ELF_MACHINE_I386 0x26

struct elf_header {
    unsigned char magic[4];
    unsigned char class;     // 0x01 for 32-bit
    unsigned char encoding;  // 0x01 for little endian
    unsigned char version;
    unsigned char entry_point;
    unsigned char program_header_offset;
    unsigned char section_header_offset;
    unsigned char flags;
    unsigned char elf_version;
};

struct elf_program_header {
    unsigned char type;        // 1 = PT_LOAD
    unsigned char flags;       // PF_R | PF_W | PF_E
    unsigned short entry_offset;
    unsigned short program_header_offset;
    unsigned int entry_size;
    unsigned int entry_table_offset;
    unsigned int entry_table_size;
    unsigned int entry_extra_size;
    unsigned int entry_extra_size2;
};

struct elf_section_header {
    unsigned char name[8];
    unsigned char flags;
    unsigned short section_header_index;
    unsigned short name_index;
    unsigned short flags;
    unsigned short section_header_shouldbe;
    unsigned int section_header_offset;
    unsigned int section_header_size;
    unsigned int section_header_offset2;
    unsigned int section_header_size2;
};

struct elf_phdr_table {
    unsigned int phdr_offset;
    unsigned int phdr_count;
    unsigned int phdr_entry_size;
};

struct elf_shdr_table {
    unsigned int shdr_offset;
    unsigned int shdr_count;
    unsigned int shdr_entry_size;
    unsigned int shdr_entry_size2;
};

struct elf_file_header {
    unsigned char magic[4];
    unsigned char class;     // 0x01 for 32-bit
    unsigned char encoding;  // 0x01 for little endian
    unsigned char version;
    unsigned short type;       // 2 = EXEC_FILE
    unsigned short machine;    // 0x26 = i386
    unsigned int version;
    unsigned int entry_point;
    unsigned int program_header_offset;
    unsigned int section_header_offset;
    unsigned short flags;
    unsigned short header_size;
    unsigned short entry_point2;
    unsigned int flags2;
    unsigned int entry_point3;
    unsigned int program_header_table_offset;
    unsigned int program_header_table_size;
    unsigned int section_header_offset;
    unsigned int section_header_size;
    unsigned short section_header_entry_size;
    unsigned short section_header_entry_size2;
};

int load_elf(const char *path, void (*entry_point)) {
    fs_file_t *file = fs_open(path, fs_readonly);
    if (!file) {
        vga_print("ELF load: cannot open file\n", VGA_RED, VGA_WHITE);
        return -1;
    }

    // Read ELF header
    unsigned char buffer[52];
    if (fs_read(file, buffer, 52) != 52) {
        vga_print("ELF load: cannot read ELF header\n", VGA_RED, VGA_WHITE);
        fs_close(file);
        return -1;
    }

    if (buffer[0] != ELF_MAGIC || 
        (buffer[3] & 0x01) != 1 ||  // ELF_CLASS_32
        (buffer[4] & 0x01) != 1) {   // little endian
        vga_print("ELF load: invalid ELF format\n", VGA_RED, VGA_WHITE);
        fs_close(file);
        return -1;
    }

    struct elf_file_header *file_hdr = (struct elf_file_header*)buffer;
    if (file_hdr->section_header_size != 64) {
        vga_print("ELF load: unsupported section header size\n", VGA_RED, VGA_WHITE);
        fs_close(file);
        return -1;
    }

    // Read program headers
    unsigned char phdr_buf[56];
    if (fs_lseek(file, file_hdr->program_header_offset, fs_seek_set) != 0 ||
        fs_read(file, buffer, 56) != 56) {
        vga_print("ELF load: cannot read program headers\n", VGA_RED, VGA_WHITE);
        fs_close(file);
        return -1;
    }

    struct elf_phdr_table *phdr_tbl = (struct elf_phdr_table*)buffer;
    struct elf_program_header *phdr_table = (struct elf_program_header*)(buffer + phdr_tbl->phdr_entry_size * phdr_tbl->phdr_count);

    // Find loadable code/data segments
    unsigned int load_addr = 0x10000;  // Start at kernel load address
    for (int i = 0; i < phdr_tbl->phdr_count; i++) {
        unsigned int type = phdr_table[i].type;
        if (type == 1) {  // PT_LOAD
            unsigned int vaddr = (unsigned int)phdr_table[i].entry_offset;
            unsigned int paddr = (unsigned int)phdr_table[i].entry_size;
            unsigned int size = (unsigned int)phdr_table[i].entry_size;
            unsigned int flags = phdr_table[i].flags;

            // Align to page boundary
            unsigned int aligned_vaddr = (vaddr & ~0xFFF) + (vaddr & 0xFFF);
            unsigned int aligned_paddr = (paddr & ~0xFFF) + (vaddr & 0xFFF);
            unsigned int aligned_size = ((size + 0xFFF) & ~0xFFF);

            // Load segment
            if (fs_read_at(file, (void*)aligned_paddr, (void*)aligned_vaddr, aligned_size) != 0) {
                vga_print("ELF load: cannot load segment\n", VGA_RED, VGA_WHITE);
                fs_close(file);
                return -1;
            }
        }
    }

    // Call entry point
    if (entry_point) {
        entry_point();
    }

    fs_close(file);
    return 0;
}