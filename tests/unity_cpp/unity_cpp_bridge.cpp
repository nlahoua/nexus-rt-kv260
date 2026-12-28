// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#include <cstdio>

#include "unity_cpp.hpp"

namespace {
thread_local bool g_noexcept_aborted = false;
}

namespace nexus::test {
void reset_noexcept_abort() noexcept { g_noexcept_aborted = false; }
bool was_noexcept_aborted() noexcept { return g_noexcept_aborted; }
}

extern "C" void nexus_unity_abort(void) {
#if defined(NEXUS_UNITY_NO_EXCEPTIONS)
    g_noexcept_aborted = true;
#else
    throw nexus::test::TestAbortException{};
#endif
}

extern "C" void nexus_unity_putchar(int c) {
    std::putchar(c);
}
