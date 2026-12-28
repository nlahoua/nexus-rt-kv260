/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef NEXUS_R5_GIC_PL390_H
#define NEXUS_R5_GIC_PL390_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void nexus_r5_gic_init_spi(uint32_t int_id, uint8_t cpu_target, uint8_t prio);
uint32_t nexus_r5_gic_ack(void);
void nexus_r5_gic_eoi(uint32_t iar);

#ifdef __cplusplus
}
#endif

#endif /* NEXUS_R5_GIC_PL390_H */
