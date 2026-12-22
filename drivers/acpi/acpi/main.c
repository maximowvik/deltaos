#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/syscall.h"
#include "boot/bootinfo.h"
#include "acpi_aml.h"

#define ACPI_MAX_TABLES 64u
#define ACPI_MAX_TABLE_LEN (512u * 1024u)
#define ACPI_MAX_PAGE_CACHE 128u
#define ACPI_MAX_RSDP_SCAN (128u * 1024u)

typedef struct acpi_table_ref {
    char sig[5];
    uint64_t phys;
    uint32_t len;
    const uint8_t *data;
} acpi_table_ref_t;

typedef struct acpi_page {
    uint64_t page;
    uint8_t *virt;
} acpi_page_t;

static acpi_table_ref_t g_tables[ACPI_MAX_TABLES];
static unsigned g_table_count;
static acpi_page_t g_pages[ACPI_MAX_PAGE_CACHE];
static unsigned g_page_count;

static uint64_t g_xsdt_addr;
static uint64_t g_dsdt_addr;
static uint32_t g_pm1a_evt;
static uint32_t g_pm1b_evt;
static uint32_t g_pm1a_cnt;
static uint32_t g_pm1b_cnt;
static uint32_t g_gpe0_blk;
static uint32_t g_gpe1_blk;
static uint32_t g_smi_cmd;
static uint32_t g_acpi_enable;
static uint32_t g_acpi_disable;
static uint32_t g_gpe0_len;
static uint32_t g_gpe1_len;
static uint32_t g_gpe1_base;
static uint32_t g_pm1_evt_len;
static uint32_t g_pm1_cnt_len;
static uint32_t g_sci_int;
static uint32_t g_s5_typa;
static uint32_t g_s5_typb;
static uint32_t g_s3_typa;
static uint32_t g_s3_typb;
static int g_s5_valid;
static int g_s3_valid;
static uint32_t g_reset_space;
static uint32_t g_reset_width;
static uint64_t g_reset_addr;
static uint32_t g_reset_value;
static int g_reset_valid;
static int g_ready;
static uint32_t g_next_poll;
static int g_lid_last;
static int g_bat_present_last;
static int g_bat_state_last;
static int g_bat_pct_last;
static int g_thermal_last;
static int g_claimed;

static void a_zero(void *p, uint32_t n)
{
    uint8_t *b = (uint8_t *)p;
    while (n--)
        *b++ = 0;
}

static void a_copy(void *d, const void *s, uint32_t n)
{
    uint8_t *dd = (uint8_t *)d;
    const uint8_t *ss = (const uint8_t *)s;
    while (n--)
        *dd++ = *ss++;
}

static int a_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static uint32_t app_str(char *b, uint32_t pos, uint32_t cap, const char *s)
{
    while (s && *s && pos + 1 < cap)
        b[pos++] = *s++;
    if (cap)
        b[pos < cap ? pos : cap - 1] = 0;
    return pos;
}

static uint32_t app_uint(char *b, uint32_t pos, uint32_t cap, uint64_t v,
                         unsigned base)
{
    char tmp[32];
    unsigned n = 0;
    static const char hex[] = "0123456789abcdef";
    if (v == 0)
        tmp[n++] = '0';
    while (v && n < sizeof(tmp)) {
        tmp[n++] = base == 16 ? hex[v & 0xFu] : (char)('0' + (v % 10u));
        v = base == 16 ? v >> 4 : v / 10u;
    }
    while (n && pos + 1 < cap)
        b[pos++] = tmp[--n];
    if (cap)
        b[pos < cap ? pos : cap - 1] = 0;
    return pos;
}

static void drv_log2(const char *a, uint64_t v, int hex)
{
    char buf[128];
    uint32_t n = 0;
    n = app_str(buf, n, sizeof(buf), a);
    n = app_uint(buf, n, sizeof(buf), v, hex ? 16 : 10);
    n = app_str(buf, n, sizeof(buf), "\n");
    (void)n;
    delta_serial_print(buf);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

/* ------------------------------------------------------------------ */
/* Physical memory mapping (read-only ACPI tables/regions)            */
/* ------------------------------------------------------------------ */
static uint8_t *map_phys_range(uint64_t phys, uint32_t len)
{
    uint64_t base = phys & ~0xFFFULL;
    uint32_t off = (uint32_t)(phys & 0xFFFu);
    uint64_t span = (uint64_t)off + len;
    uint32_t pages;
    uint8_t *v;

    if (len == 0)
        return 0;
    pages = (uint32_t)((span + 4095u) / 4096u);
    if (pages == 0)
        pages = 1;
    if (pages > 512u)
        return 0;
    v = (uint8_t *)delta_drv_mmio_map(base, pages * 4096u);
    if (!v)
        return 0;
    return v + off;
}

static uint8_t *cache_page(uint64_t page)
{
    unsigned i;
    uint8_t *v;
    page &= ~0xFFFULL;
    for (i = 0; i < g_page_count; i++) {
        if (g_pages[i].page == page && g_pages[i].virt)
            return g_pages[i].virt;
    }
    v = (uint8_t *)delta_drv_mmio_map(page, 4096u);
    if (!v)
        return 0;
    if (g_page_count < ACPI_MAX_PAGE_CACHE) {
        g_pages[g_page_count].page = page;
        g_pages[g_page_count].virt = v;
        g_page_count++;
    }
    return v;
}

static int read_phys(uint64_t addr, void *dst, uint32_t len)
{
    uint8_t *out = (uint8_t *)dst;
    while (len) {
        uint64_t page = addr & ~0xFFFULL;
        uint32_t off = (uint32_t)(addr & 0xFFFu);
        uint32_t chunk = 4096u - off;
        uint8_t *v;
        if (chunk > len)
            chunk = len;
        v = cache_page(page);
        if (!v)
            return -1;
        a_copy(out, v + off, chunk);
        addr += chunk;
        out += chunk;
        len -= chunk;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* RSDP / tables                                                      */
/* ------------------------------------------------------------------ */
static int validate_rsdp(uint64_t phys)
{
    uint8_t buf[36];
    uint8_t sum = 0;
    unsigned i;
    if (read_phys(phys, buf, 20) != 0)
        return 0;
    if (buf[0] != 'R' || buf[1] != 'S' || buf[2] != 'D' || buf[3] != ' ' ||
        buf[4] != 'P' || buf[5] != 'T' || buf[6] != 'R' || buf[7] != ' ')
        return 0;
    for (i = 0; i < 20; i++)
        sum = (uint8_t)(sum + buf[i]);
    if (sum != 0)
        return 0;
    if (buf[15] >= 2) {
        if (read_phys(phys, buf, 36) != 0)
            return 0;
        if (rd32(buf + 20) < 36)
            return 0;
        sum = 0;
        for (i = 0; i < 36; i++)
            sum = (uint8_t)(sum + buf[i]);
        if (sum != 0)
            return 0;
    }
    return 1;
}

static uint64_t scan_rsdp_range(uint64_t start, uint32_t len)
{
    uint64_t a = start;
    uint64_t end = start + len;
    for (; a + 20 <= end; a += 16) {
        uint8_t sig[8];
        if (read_phys(a, sig, 8) != 0)
            continue;
        if (sig[0] == 'R' && sig[1] == 'S' && sig[2] == 'D' &&
            sig[3] == ' ' && sig[4] == 'P' && sig[5] == 'T' &&
            sig[6] == 'R' && sig[7] == ' ')
            if (validate_rsdp(a))
                return a;
    }
    return 0;
}

static uint64_t find_rsdp(void)
{
    boot_info_t bi;
    uint64_t rsdp = 0;

    if (read_phys(BOOT_INFO_ADDR, &bi, sizeof(bi)) == 0 &&
        bi.magic == BOOTINFO_MAGIC && bi.rsdp_addr != 0) {
        if (validate_rsdp(bi.rsdp_addr))
            return bi.rsdp_addr;
    }
    if (read_phys(0x40Eu, (uint8_t *)&bi, 2) == 0) {
        uint16_t seg = (uint16_t)((uint8_t *)&bi)[0] |
                       ((uint16_t)((uint8_t *)&bi)[1] << 8);
        if (seg >= 0x8000u && seg < 0xA000u) {
            uint64_t base = (uint64_t)seg << 4;
            uint32_t len = 1024u;
            uint16_t mem;
            if (read_phys(base, &mem, 2) == 0 &&
                mem >= 1024u && mem <= 0x4000u)
                len = mem;
            rsdp = scan_rsdp_range(base, len);
            if (rsdp)
                return rsdp;
        }
    }
    (void)rsdp;
    return scan_rsdp_range(0xE0000ull, ACPI_MAX_RSDP_SCAN);
}

static int table_already(uint64_t phys)
{
    unsigned i;
    for (i = 0; i < g_table_count; i++) {
        if (g_tables[i].phys == phys)
            return 1;
    }
    return 0;
}

static void parse_fadt(const uint8_t *t, uint32_t len)
{
    if (len < 116u)
        return;
    g_sci_int = rd16(t + 46);
    g_smi_cmd = rd32(t + 48);
    g_acpi_enable = t[52];
    g_acpi_disable = t[53];
    g_pm1a_evt = rd32(t + 56);
    g_pm1b_evt = rd32(t + 60);
    g_pm1a_cnt = rd32(t + 64);
    g_pm1b_cnt = rd32(t + 68);
    g_gpe0_blk = rd32(t + 80);
    g_gpe1_blk = rd32(t + 84);
    g_pm1_evt_len = t[88];
    g_pm1_cnt_len = t[89];
    g_gpe0_len = t[92];
    g_gpe1_len = t[93];
    g_gpe1_base = t[94];
    g_dsdt_addr = rd32(t + 40);
    if (len >= 129u) {
        uint8_t space = t[116];
        uint8_t width = t[117];
        uint64_t addr = rd64(t + 120);
        uint8_t val = t[128];
        if (addr != 0 && space <= 1u &&
            (width == 8 || width == 16 || width == 32)) {
            g_reset_space = space;
            g_reset_width = width;
            g_reset_addr = addr;
            g_reset_value = val;
            g_reset_valid = 1;
        }
    }
}

static int add_table(uint64_t phys)
{
    uint8_t hdr[36];
    uint32_t len;
    uint8_t sum = 0;
    uint32_t i;
    uint8_t *data;
    uint64_t mapped_phys;
    uint32_t mapped_len;
    unsigned n;

    if (phys == 0 || table_already(phys) || g_table_count >= ACPI_MAX_TABLES)
        return 0;
    if (read_phys(phys, hdr, sizeof(hdr)) != 0)
        return 0;
    for (i = 0; i < 4; i++) {
        if (hdr[i] < 0x20 || hdr[i] > 0x7E)
            return 0;
    }
    len = rd32(hdr + 4);
    if (len < 36u || len > ACPI_MAX_TABLE_LEN)
        return 0;
    mapped_phys = phys & ~0xFFFULL;
    mapped_len = (uint32_t)((phys & 0xFFFu) + len);
    data = map_phys_range(phys, len);
    if (!data)
        return 0;
    for (i = 0; i < len; i++)
        sum = (uint8_t)(sum + data[i]);
    if (sum != 0) {
        drv_log2("ACPI-DRV: bad checksum table=", phys, 1);
        return 0;
    }
    n = g_table_count++;
    a_zero(&g_tables[n], sizeof(g_tables[n]));
    for (i = 0; i < 4; i++)
        g_tables[n].sig[i] = (char)hdr[i];
    g_tables[n].sig[4] = 0;
    g_tables[n].phys = phys;
    g_tables[n].len = len;
    g_tables[n].data = data;
    (void)mapped_phys;
    (void)mapped_len;
    if (hdr[0] == 'F' && hdr[1] == 'A' && hdr[2] == 'C' && hdr[3] == 'P')
        parse_fadt(data, len);
    return 1;
}

static void collect_tables(uint64_t root_phys)
{
    uint8_t hdr[36];
    uint8_t *root;
    uint32_t len;
    int is_xsdt;
    uint32_t entry_size, count, i;

    if (root_phys == 0 || read_phys(root_phys, hdr, sizeof(hdr)) != 0)
        return;
    if (hdr[0] == 'X' && hdr[1] == 'S' && hdr[2] == 'D' && hdr[3] == 'T')
        is_xsdt = 1;
    else if (hdr[0] == 'R' && hdr[1] == 'S' && hdr[2] == 'D' &&
             hdr[3] == 'T')
        is_xsdt = 0;
    else
        return;
    len = rd32(hdr + 4);
    if (len < 36u || len > 1024u * 1024u)
        return;
    g_xsdt_addr = root_phys;
    root = map_phys_range(root_phys, len);
    if (!root)
        return;
    entry_size = is_xsdt ? 8u : 4u;
    count = (len - 36u) / entry_size;
    for (i = 0; i < count && g_table_count < ACPI_MAX_TABLES; i++) {
        const uint8_t *e = root + 36u + i * entry_size;
        uint64_t addr = is_xsdt ? rd64(e) : (uint64_t)rd32(e);
        if (addr)
            (void)add_table(addr);
    }
}

/* ------------------------------------------------------------------ */
/* ACPI mode / I/O                                                    */
/* ------------------------------------------------------------------ */
static int acpi_mode_enabled(void)
{
    int v;
    if (!g_pm1a_cnt)
        return 0;
    v = delta_drv_io_read(g_pm1a_cnt, 2u);
    return v >= 0 && (((uint32_t)v & 0x0001u) != 0);
}

static int enable_acpi_mode(void)
{
    unsigned i;
    if (acpi_mode_enabled())
        return 1;
    if (!g_smi_cmd || !g_acpi_enable)
        return 0;
    if (delta_drv_io_write(g_smi_cmd, 1u, g_acpi_enable) != 0)
        return 0;
    for (i = 0; i < 2000u; i++) {
        if (acpi_mode_enabled())
            return 1;
        delta_sleep(1);
    }
    return 0;
}

static void enable_power_button(void)
{
    int v;
    if (!g_pm1a_evt || g_pm1_evt_len < 4u)
        return;
    v = delta_drv_io_read(g_pm1a_evt + 2u, 2u);
    if (v >= 0 && (((uint32_t)v & 0x0100u) == 0))
        (void)delta_drv_io_write(g_pm1a_evt + 2u, 2u,
                                 (uint32_t)v | 0x0100u);
    if (g_pm1b_evt) {
        v = delta_drv_io_read(g_pm1b_evt + 2u, 2u);
        if (v >= 0 && (((uint32_t)v & 0x0100u) == 0))
            (void)delta_drv_io_write(g_pm1b_evt + 2u, 2u,
                                     (uint32_t)v | 0x0100u);
    }
}

/* ------------------------------------------------------------------ */
/* Driver init / service                                              */
/* ------------------------------------------------------------------ */
static int acpi_driver_init(unsigned arg)
{
    uint64_t rsdp_phys;
    uint8_t rsdp[36];
    uint64_t root_phys;
    unsigned i;
    int aml_err = 0;

    (void)arg;
    a_zero(g_tables, sizeof(g_tables));
    a_zero(g_pages, sizeof(g_pages));
    g_table_count = 0;
    g_page_count = 0;
    g_reset_valid = 0;
    g_s5_valid = 0;
    g_s3_valid = 0;
    g_claimed = 0;

    acpi_aml_reset();
    rsdp_phys = find_rsdp();
    if (!rsdp_phys) {
        delta_serial_print("ACPI-DRV: RSDP not found\n");
        return 0;
    }
    if (read_phys(rsdp_phys, rsdp, sizeof(rsdp)) != 0) {
        delta_serial_print("ACPI-DRV: RSDP read failed\n");
        return 0;
    }
    root_phys = (uint64_t)rd32(rsdp + 16);
    if (rsdp[15] >= 2 && rd32(rsdp + 20) >= 36 && rd64(rsdp + 24) != 0)
        root_phys = rd64(rsdp + 24);
    collect_tables(root_phys);
    if (g_dsdt_addr)
        (void)add_table(g_dsdt_addr);

    drv_log2("ACPI-DRV: tables=", g_table_count, 0);
    if (g_pm1a_cnt) {
        drv_log2("ACPI-DRV: PM1a_CNT=", g_pm1a_cnt, 1);
        drv_log2("ACPI-DRV: PM1a_EVT=", g_pm1a_evt, 1);
        drv_log2("ACPI-DRV: SCI IRQ=", g_sci_int, 0);
    }

    for (i = 0; i < g_table_count; i++) {
        if (a_streq(g_tables[i].sig, "DSDT") ||
            a_streq(g_tables[i].sig, "SSDT")) {
            if (acpi_aml_load(g_tables[i].data, g_tables[i].len) != 0)
                aml_err = 1;
        }
    }
    if (aml_err)
        delta_serial_print("ACPI-DRV: AML load error\n");
    drv_log2("ACPI-DRV: objects=", acpi_aml_object_count(), 0);
    drv_log2("ACPI-DRV: methods=", acpi_aml_method_count(), 0);

    if (acpi_aml_eval_sleep(5, &g_s5_typa, &g_s5_typb)) {
        g_s5_valid = 1;
        drv_log2("ACPI-DRV: _S5 a=", g_s5_typa, 0);
        drv_log2("ACPI-DRV: _S5 b=", g_s5_typb, 0);
    } else {
        delta_serial_print("ACPI-DRV: _S5 not evaluated\n");
    }
    if (acpi_aml_eval_sleep(3, &g_s3_typa, &g_s3_typb)) {
        g_s3_valid = 1;
        drv_log2("ACPI-DRV: _S3 a=", g_s3_typa, 0);
        drv_log2("ACPI-DRV: _S3 b=", g_s3_typb, 0);
    }

    if (g_pm1a_cnt) {
        if (!acpi_mode_enabled()) {
            drv_log2("ACPI-DRV: mode=", enable_acpi_mode() ? 1 : 0, 0);
        } else {
            drv_log2("ACPI-DRV: mode=", 1, 0);
        }
        enable_power_button();
    }

    {
        struct sys_acpi_state st;
        int crc;
        a_zero(&st, sizeof(st));
        st.magic = SYS_ACPI_STATE_MAGIC;
        st.available = 1;
        st.table_count = g_table_count;
        st.xsdt_addr_lo = (uint32_t)(g_xsdt_addr & 0xFFFFFFFFu);
        st.xsdt_addr_hi = (uint32_t)(g_xsdt_addr >> 32);
        st.pm1a_evt_blk = g_pm1a_evt;
        st.pm1b_evt_blk = g_pm1b_evt;
        st.pm1a_cnt_blk = g_pm1a_cnt;
        st.pm1b_cnt_blk = g_pm1b_cnt;
        st.pm1_evt_len = g_pm1_evt_len;
        st.pm1_cnt_len = g_pm1_cnt_len;
        st.sci_int = g_sci_int;
        st.smi_cmd = g_smi_cmd;
        st.acpi_enable = g_acpi_enable;
        st.acpi_disable = g_acpi_disable;
        st.s5_slp_typa = g_s5_typa;
        st.s5_slp_typb = g_s5_typb;
        st.s5_valid = (uint32_t)g_s5_valid;
        st.s3_slp_typa = g_s3_typa;
        st.s3_slp_typb = g_s3_typb;
        st.s3_valid = (uint32_t)g_s3_valid;
        st.reset_space = g_reset_space;
        st.reset_width = g_reset_width;
        st.reset_addr_lo = (uint32_t)(g_reset_addr & 0xFFFFFFFFu);
        st.reset_addr_hi = (uint32_t)(g_reset_addr >> 32);
        st.reset_value = g_reset_value;
        st.reset_valid = (uint32_t)g_reset_valid;
        st.gpe0_blk = g_gpe0_blk;
        st.gpe0_len = g_gpe0_len;
        st.gpe1_blk = g_gpe1_blk;
        st.gpe1_len = g_gpe1_len;
        st.gpe1_base = g_gpe1_base;
        st.aml_valid = acpi_aml_load_error() ? 0u : 1u;
        st.aml_objects = acpi_aml_object_count();
        st.aml_methods = acpi_aml_method_count();
        crc = delta_drv_acpi_claim(&st);
        if (crc == 0) {
            g_claimed = 1;
            delta_serial_print("ACPI-DRV: claimed\n");
        } else {
            delta_serial_print("ACPI-DRV: claim failed\n");
        }
    }

    g_lid_last = -1;
    g_bat_present_last = -1;
    g_bat_state_last = -1;
    g_bat_pct_last = -1;
    g_thermal_last = 1000000;
    g_next_poll = delta_uptime_ms() + 1000u;
    g_ready = 1;

    {
        int lid = 0, present = 0, state = 0, pct = 0, rem = 0, temp = 0;
        if (acpi_aml_eval_lid(&lid)) {
            g_lid_last = lid;
            drv_log2("ACPI-DRV: lid=", (uint64_t)lid, 0);
        }
        if (acpi_aml_eval_battery(&present, &state, &pct, &rem)) {
            g_bat_present_last = present;
            g_bat_state_last = state;
            g_bat_pct_last = pct;
            drv_log2("ACPI-DRV: battery present=", (uint64_t)present, 0);
            drv_log2("ACPI-DRV: battery percent=", (uint64_t)pct, 0);
        }
        if (acpi_aml_eval_thermal(&temp)) {
            g_thermal_last = temp;
            drv_log2("ACPI-DRV: thermal=", (uint64_t)(unsigned)temp, 0);
        }
    }
    delta_serial_print("ACPI-DRV: ready\n");
    return 0;
}

int delta_driver_service(void)
{
    uint32_t now;
    int lid = 0, present = 0, state = 0, pct = 0, rem = 0, temp = 0;

    if (!g_ready)
        return 0;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_next_poll) < 0)
        return 0;
    g_next_poll = now + 1000u;

    if (acpi_aml_eval_lid(&lid) && lid != g_lid_last) {
        g_lid_last = lid;
        drv_log2("ACPI-DRV: lid event=", (uint64_t)lid, 0);
        (void)delta_drv_acpi_notify(SYS_ACPI_EVENT_LID, (uint32_t)lid, 0);
    }
    if (acpi_aml_eval_battery(&present, &state, &pct, &rem)) {
        if (present != g_bat_present_last || state != g_bat_state_last ||
            pct != g_bat_pct_last) {
            g_bat_present_last = present;
            g_bat_state_last = state;
            g_bat_pct_last = pct;
            drv_log2("ACPI-DRV: battery percent=", (uint64_t)pct, 0);
            (void)delta_drv_acpi_notify(SYS_ACPI_EVENT_BATTERY,
                                        (uint32_t)pct,
                                        (uint32_t)((present ? 1u : 0u) |
                                                   ((uint32_t)state << 8)));
        }
    }
    if (acpi_aml_eval_thermal(&temp) && temp != g_thermal_last) {
        g_thermal_last = temp;
        drv_log2("ACPI-DRV: thermal C=", (uint64_t)(unsigned)temp, 0);
        (void)delta_drv_acpi_notify(SYS_ACPI_EVENT_THERMAL,
                                    (uint32_t)(unsigned)temp, 0);
    }
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return g_ready ? 1000u : 0u;
}

DELTA_DRIVER_REGISTER("acpi", "1.0.0", "generic", acpi_driver_init, 0);
