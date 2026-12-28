// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once

#include <cstdio>
#include <exception>

#include "unity.h"

namespace nexus::test {

struct TestAbortException : std::exception {
    const char* what() const noexcept override { return "Unity test aborted"; }
};

void reset_noexcept_abort() noexcept;
bool was_noexcept_aborted() noexcept;

template <typename Fn>
void run_cpp_test(const char* name, int line, Fn&& fn) {
    Unity.CurrentTestName = name;
    Unity.CurrentTestLineNumber = static_cast<UNITY_LINE_TYPE>(line);
    Unity.NumberOfTests++;
    Unity.CurrentTestFailed = 0;
    Unity.CurrentTestIgnored = 0;
    reset_noexcept_abort();
    setUp();
#if defined(NEXUS_UNITY_NO_EXCEPTIONS)
    fn();
#else
    try {
        fn();
    } catch (const TestAbortException&) {
        // Expected on FAIL / IGNORE — RAII destructors ran cleanly
    } catch (const std::exception& ex) {
        UnityFail(ex.what(), static_cast<UNITY_LINE_TYPE>(line));
    } catch (...) {
        UnityFail("Unknown C++ exception", static_cast<UNITY_LINE_TYPE>(line));
    }
#endif
    tearDown();
    UnityConcludeTest();
}

} // namespace nexus::test

#define NEXUS_RUN_TEST(fn) ::nexus::test::run_cpp_test(#fn, __LINE__, fn)
