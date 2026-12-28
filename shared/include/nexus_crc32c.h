/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — Castagnoli CRC-32C (0x82F63B78 reflected)
 * Zero-table constexpr-friendly implementation suitable for 64 KiB ATCM and A53.
 */
#ifndef NEXUS_CRC32C_H
#define NEXUS_CRC32C_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline uint32_t nexus_crc32c_update(uint32_t crc, const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)p[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0x82F63B78U & mask);
        }
    }
    return ~crc;
}

static inline uint32_t nexus_crc32c(const void* data, size_t len) {
    return nexus_crc32c_update(0U, data, len);
}

#ifdef __cplusplus
}
#endif

#endif /* NEXUS_CRC32C_H */
