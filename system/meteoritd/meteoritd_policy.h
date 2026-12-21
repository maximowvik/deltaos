#ifndef DELTA_METEORITD_POLICY_H
#define DELTA_METEORITD_POLICY_H

#include <stdint.h>

#include "system/meteoritd/meteoritd.h"
#include "system/meteoritd/meteoritd_ipc.h"

/* Generation, валидация и ACL для протокола meteoritd (host-тесты). */
int md_policy_generation_allowed(uint16_t op, uint32_t req_gen,
                                 uint32_t server_gen);
int md_policy_authorize(const md_compositor_t *c, int32_t sender_pid,
                        uint16_t op, uint32_t surface_id,
                        int32_t claimed_pid);
int md_policy_validate_request(const md_ipc_msg_t *req);
int md_policy_check_request(const md_compositor_t *c, int32_t sender_pid,
                            const md_ipc_msg_t *req);

#endif
