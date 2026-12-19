#ifndef ACPI_H
#define ACPI_H

#include "drivers/video/vga.h"
#include "kernel/acpi_bridge.h"

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long long u64;

/* Power management states */
#define ACPI_SLEEP_S3 3   /* suspend to RAM (sleep) */
#define ACPI_SLEEP_S5 5   /* soft off (shutdown)   */

/* Packed structures (ACPI spec) */
#pragma pack(push, 1)
typedef struct {
    char signature[8];
    u8  checksum;
    char oem_id[6];
    u8  revision;
    u32 rsdt_addr;
} rsdp_t;

typedef struct {
    rsdp_t base;
    u32 length;
    u64 xsdt_addr;
    u8  extended_checksum;
    u8  reserved[3];
} rsdp20_t;

typedef struct {
    char signature[4];
    u32 length;
    u8  revision;
    u8  checksum;
    char oem_id[6];
    char oem_table_id[8];
    u32 oem_revision;
    u32 creator_id;
    u32 creator_revision;
} acpi_sdt_header_t;

typedef struct {
    acpi_sdt_header_t header;
    u32 entries[];
} rsdt_t;

typedef struct {
    acpi_sdt_header_t header;
    u64 entries[];
} xsdt_t;

typedef struct {
    u8  address_space_id;
    u8  register_bit_width;
    u8  register_bit_offset;
    u8  access_width;
    u64 address;
} acpi_gas_t;

typedef struct {
    acpi_sdt_header_t header;
    u32 firmware_ctrl;
    u32 dsdt;
    u8  reserved;
    u8  preferred_pm_profile;
    u16 sci_int;
    u32 smi_cmd;
    u8  acpi_enable;
    u8  acpi_disable;
    u8  s4bios_req;
    u8  pstate_cnt;
    u32 pm1a_evt_blk;
    u32 pm1b_evt_blk;
    u32 pm1a_cnt_blk;
    u32 pm1b_cnt_blk;
    u32 pm2_cnt_blk;
    u32 pm_tmr_blk;
    u32 gpe0_blk;
    u32 gpe1_blk;
    u8  pm1_evt_len;
    u8  pm1_cnt_len;
    u8  pm2_cnt_len;
    u8  pm_tmr_len;
    u8  gpe0_blk_len;
    u8  gpe1_blk_len;
    u8  gpe1_base;
    u8  cst_cnt;
    u16 p_lvl2_lat;
    u16 p_lvl3_lat;
    u16 flush_size;
    u16 flush_stride;
    u8  duty_offset;
    u8  duty_width;
    u8  day_alrm;
    u8  mon_alrm;
    u8  century;
    u16 iapc_boot_arch;
    u8  reserved2;
    u32 flags;
    acpi_gas_t reset_reg;
    u8  reset_value;
    u8  arm_boot_arch[2];
    u8  minor_revision;
} fadt_t;
#pragma pack(pop)

/* Инициализация: найти RSDP/RSDT/FADT, запомнить PM1a control port.
 * Возвращает 1 при успехе, 0 если ACPI не найдено. */
int  acpi_init(void);

/* Выключение питания (S5), сон (S3), перезагрузка (через ACPI reset reg). */
void acpi_poweroff(void);
void acpi_sleep(void);
void acpi_reboot(void);

/* Доступ к найденным данным (для отладки/шелла) */
unsigned short acpi_pm1a_cnt_port(void);
int acpi_available(void);

/* ACPI event/SCI: кнопка питания и запуск перезагрузки/выключения
 * из гипервизора (VirtualBox/QEMU ACPI shutdown). */
int  acpi_poll_power_button(void);
void acpi_install_irq(void);

/* Debug helpers */
u64 acpi_xsdt_addr(void);

/* Enable/disable ACPI mode via FADT SMI_CMD/ACPI_ENABLE/ACPI_DISABLE
 * (PM1a_CNT.SCI_EN handshake). */
void acpi_enable(void);
void acpi_disable(void);

/* Reset system to default state using ACPI reset register (RESET_REG/RESET_VALUE) */
int acpi_reset(void);

rsdp_t* acpi_find_rsdp(void);
u8 acpi_checksum(const void* data, u32 len);

/* Bridge from the external user-space ACPI/AML driver. */
int acpi_external_claim(const struct sys_acpi_state *state);
int acpi_external_notify(unsigned event, uint32_t value0, uint32_t value1);

#endif /* ACPI_H */