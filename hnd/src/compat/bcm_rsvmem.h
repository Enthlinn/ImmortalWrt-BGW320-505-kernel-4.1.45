/*
 * bcm_rsvmem.h - compatibility stub for the 4.19 BSP "reserved memory" API.
 *
 * src/glue/dhd_runner.c does `#include <bcm_rsvmem.h>` unconditionally but
 * never calls any symbol from it (verified: no rsvmem_/RSVMEM identifier is
 * referenced in that file, or in any other Stage B source).  The header simply
 * does not exist in the 4.1.45 SDK, so an empty shim is enough to compile.
 *
 * RISK: if a later component starts using the reserved-memory mapping for
 * Runner/PCIe windows, this stub must be replaced by a real implementation
 * (memreserve/OF based) before that feature can work.
 */
#ifndef _DHD17_PORT_BCM_RSVMEM_H_
#define _DHD17_PORT_BCM_RSVMEM_H_
#endif /* _DHD17_PORT_BCM_RSVMEM_H_ */
