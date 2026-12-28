// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// Minimal freestanding C++20 ABI stubs (0 heap, 0 exceptions, 0 RTTI)
#include <stddef.h>

extern "C" { void* __dso_handle = nullptr; }
extern "C" int __cxa_atexit(void (*)(void*), void*, void*) { return 0; }
extern "C" void __cxa_pure_virtual(void) { for (;;) {} }
extern "C" void* memcpy(void* dst, const void* src, size_t n) {
    unsigned char* d = static_cast<unsigned char*>(dst);
    const unsigned char* s = static_cast<const unsigned char*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}
extern "C" void* memset(void* dst, int v, size_t n) {
    unsigned char* d = static_cast<unsigned char*>(dst);
    for (size_t i = 0; i < n; ++i) d[i] = static_cast<unsigned char>(v);
    return dst;
}
