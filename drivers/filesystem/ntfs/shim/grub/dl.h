#ifndef DELTA_GRUB_DL_H
#define DELTA_GRUB_DL_H
#include <grub/types.h>
struct grub_dl { int dummy; };
typedef struct grub_dl *grub_dl_t;
void grub_dl_ref(grub_dl_t mod);
void grub_dl_unref(grub_dl_t mod);
/* GRUB_MOD_INIT(ntfs) { ... } becomes an unused static function. */
#define GRUB_MOD_INIT(name) static void __attribute__((unused)) grub_mod_init_##name(void)
#define GRUB_MOD_FINI(name) static void __attribute__((unused)) grub_mod_fini_##name(void)
#define GRUB_MOD_LICENSE(x)
#endif
