/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/*
 * NEXUS-RT — ARM64 O_SYNC Safe MMIO Helpers & Memory Barriers
 * Prevents SIGBUS from glibc memset/memcpy emitting DC ZVA on Device memory.
 */
#ifndef NEXUS_DEV_MMIO_H
#define NEXUS_DEV_MMIO_H

#include <stddef.h>
#include <stdint.h>

static inline void nexus_dmb(void) {
#if defined(__aarch64__)
    __asm__ volatile("dmb sy" ::: "memory");
#elif defined(__arm__)
    __asm__ volatile("dmb" ::: "memory");
#elif defined(__cplusplus)
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#else
    __sync_synchronize();
#endif
}

static inline void nexus_dsb(void) {
#if defined(__aarch64__)
    __asm__ volatile("dsb sy" ::: "memory");
#elif defined(__arm__)
    __asm__ volatile("dsb" ::: "memory");
#else
    nexus_dmb();
#endif
}

static inline void nexus_mmio_w32(volatile uint32_t* base, uint32_t byte_off, uint32_t val) {
    base[byte_off >> 2] = val;
}

static inline uint32_t nexus_mmio_r32(volatile const uint32_t* base, uint32_t byte_off) {
    return base[byte_off >> 2];
}

static inline void nexus_dev_zero32(volatile void* dst, size_t bytes) {
    volatile uint32_t* d = (volatile uint32_t*)dst;
    const size_t words = bytes >> 2;
    for (size_t i = 0; i < words; ++i) {
        d[i] = 0U;
    }
    nexus_dmb();
}

static inline void nexus_dev_copy_to32(volatile void* dst, const void* src, size_t bytes) {
    volatile uint32_t* d = (volatile uint32_t*)dst;
    const uint32_t* s = (const uint32_t*)src;
    const size_t words = bytes >> 2;
    for (size_t i = 0; i < words; ++i) {
        d[i] = s[i];
    }
    nexus_dmb();
}

static inline void nexus_dev_copy_from32(void* dst, volatile const void* src, size_t bytes) {
    uint32_t* d = (uint32_t*)dst;
    volatile const uint32_t* s = (volatile const uint32_t*)src;
    const size_t words = bytes >> 2;
    for (size_t i = 0; i < words; ++i) {
        d[i] = s[i];
    }
}

#endif /* NEXUS_DEV_MMIO_H */
