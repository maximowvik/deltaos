#ifndef DELTA_DELTAFS_CRYPT_H
#define DELTA_DELTAFS_CRYPT_H

#include <stdint.h>

/* deltafs_crypt — AES-256-XTS для блоков данных DeltaFS (TODO 1.7.3).
 *
 * Собственное freestanding-ядро от Cypherix-edu блока AES-256 (public domain
 * фирменный вариант, см. deltafs_crypt.c) + XTS (IEEE P1619). Никаких внешних
 * библиотек. Ключ 64 байта = key1(данные, 32) || key2(твик, 32).
 *
 * data-unit-твик = (uint64)ino << 32 | block_index; весь 4KiB-сектор
 * шифруется как одна data unit (256 AES-блоков по 16 байт).
 */

/* Полный AES-256 блочный шифр, один 16-байтовый блок. ECB-примитив.
 * Используется для ядра и для шифрования начального твика. */
void dfs_aes256_block(const uint8_t key[32], const uint8_t in[16],
                      uint8_t out[16]);
void dfs_aes256_invblock(const uint8_t key[32], const uint8_t in[16],
                         uint8_t out[16]);

/* XTS-шифрование/дешифрование сектора len байт (len кратен 16).
 * key64 = key1||key2 (64 байта). tweak_hi/tweak_lo — 128-битный твик data
 * unit (например, (ino<<32)|(block_index), lo). data правится на месте. */
void dfs_xts_encrypt(const uint8_t key64[64], uint64_t tweak_hi,
                     uint64_t tweak_lo, uint8_t *data, uint32_t len);
void dfs_xts_decrypt(const uint8_t key64[64], uint64_t tweak_hi,
                     uint64_t tweak_lo, uint8_t *data, uint32_t len);

#endif /* DELTA_DELTAFS_CRYPT_H */