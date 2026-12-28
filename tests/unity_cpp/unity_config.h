/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
/* Clean-room Unity v2.6.1 configuration for C++20 RAII-safe & noexcept profiles */
#ifndef NEXUS_UNITY_CONFIG_H
#define NEXUS_UNITY_CONFIG_H

#define UNITY_EXCLUDE_SETJMP_H
#define UNITY_INCLUDE_DOUBLE
#define UNITY_SUPPORT_64

#ifdef __cplusplus
extern "C" {
#endif
void nexus_unity_abort(void);
void nexus_unity_putchar(int c);
#ifdef __cplusplus
}
#endif

#define UNITY_OUTPUT_CHAR(a) nexus_unity_putchar(a)
#define UNITY_TEST_ABORT()   nexus_unity_abort()

#endif /* NEXUS_UNITY_CONFIG_H */
