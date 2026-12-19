#ifndef DELTA_ACPI_BRIDGE_H
#define DELTA_ACPI_BRIDGE_H

#include <stdint.h>

/* Shared ACPI state bridge between the external user-space ACPI driver
 * (drivers/acpi/acpi/) and the kernel's early-boot ACPI fallback. */
#define SYS_ACPI_STATE_MAGIC 0x41435049u /* "ACPI" */

#define SYS_ACPI_EVENT_LID      1u
#define SYS_ACPI_EVENT_BATTERY  2u
#define SYS_ACPI_EVENT_THERMAL  3u
#define SYS_ACPI_EVENT_POWER    4u
#define SYS_ACPI_EVENT_TABLE    5u

struct sys_acpi_state {
    uint32_t magic;
    uint32_t available;
    uint32_t table_count;
    uint32_t xsdt_addr_lo;
    uint32_t xsdt_addr_hi;
    uint32_t pm1a_evt_blk;
    uint32_t pm1b_evt_blk;
    uint32_t pm1a_cnt_blk;
    uint32_t pm1b_cnt_blk;
    uint32_t pm1_evt_len;
    uint32_t pm1_cnt_len;
    uint32_t sci_int;
    uint32_t smi_cmd;
    uint32_t acpi_enable;
    uint32_t acpi_disable;
    uint32_t s5_slp_typa;
    uint32_t s5_slp_typb;
    uint32_t s5_valid;
    uint32_t s3_slp_typa;
    uint32_t s3_slp_typb;
    uint32_t s3_valid;
    uint32_t reset_space;
    uint32_t reset_width;
    uint32_t reset_addr_lo;
    uint32_t reset_addr_hi;
    uint32_t reset_value;
    uint32_t reset_valid;
    uint32_t gpe0_blk;
    uint32_t gpe0_len;
    uint32_t gpe1_blk;
    uint32_t gpe1_len;
    uint32_t gpe1_base;
    uint32_t aml_valid;
    uint32_t aml_objects;
    uint32_t aml_methods;
    uint32_t flags;
};

#endif /* DELTA_ACPI_BRIDGE_H */
