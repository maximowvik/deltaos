/* kernel/meteorit_abi.h — версионированный ABI-слой Meteorit (10.1.1). */
#ifndef KERNEL_METEORIT_ABI_H
#define KERNEL_METEORIT_ABI_H

#include "../system/meteorit/include/meteorit/abi.h"

void meteorit_abi_reset(void);
int meteorit_abi_info_get(meteorit_abi_info_t *out);
int meteorit_abi_handle_create(int owner_pid, uint32_t object_type,
                               uint32_t rights, uint32_t value,
                               meteorit_handle_t *out);
int meteorit_abi_handle_query(int pid, const meteorit_handle_t *h,
                              uint32_t need_rights, meteorit_abi_call_t *out);
int meteorit_abi_handle_destroy(int pid, const meteorit_handle_t *h,
                                uint32_t flags);
int meteorit_abi_dispatch(int pid, meteorit_abi_call_t *call);

#endif /* KERNEL_METEORIT_ABI_H */
