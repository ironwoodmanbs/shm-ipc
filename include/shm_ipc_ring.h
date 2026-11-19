/** @file shm_ipc_ring.h
 * @brief Single-producer/single-consumer packet queue in shared DDR.
 */
#ifndef SHM_IPC_RING_H
#define SHM_IPC_RING_H

#include "shm_ipc_protocol.h"
#include "shm_ipc_region_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Platform cache and memory ordering operations; all are required.
 * @details Coherent Linux mappings use no-op clean/invalidate and CPU barriers.
 * M4 uses LMEM line maintenance, protected against RPMsg ISR cache commands.
 * Operations must complete before returning and must not retain pointers.
 */
typedef struct
{
    void (*clean)(void* context, void* address, size_t length);
    void (*invalidate)(void* context, void* address, size_t length);
    void (*barrier)(void* context);
    void* context;
} shm_ipc_memory_ops;

/** @brief Local view; the structure itself never crosses the core boundary. */
typedef struct
{
    uint8_t* region;
    uint32_t write_offset;
    uint32_t read_offset;
    uint32_t data_offset;
    shm_ipc_memory_ops memory;
} shm_ipc_ring;

/** @brief Attach without changing shared state; direction is A9->M4 if nonzero.
 * @details The caller owns a mapping of exactly SHM_IPC_REGION_BYTES or larger,
 * with a 64-byte-aligned base, for the entire lifetime of the view.
 */
shm_ipc_status shm_ipc_ring_attach(shm_ipc_ring* ring, void* region,
    size_t region_size, int a9_to_m4, const shm_ipc_memory_ops* memory);

/** @brief Publish a complete encoded packet; never overwrite unread records.
 * @return SHM_IPC_PENDING_FULL when there is insufficient space.
 * @note Serialize all producers of this direction externally, including replies.
 */
shm_ipc_status shm_ipc_ring_push(shm_ipc_ring* ring, const uint8_t* frame, size_t length);

/** @brief Copy and release the oldest packet, then validate its length and CRC.
 * @return SHM_IPC_CALL_NOT_FOUND when empty, SHORT_BUFFER without consuming when
 * the destination is too small. CRC/header errors consume that record. An
 * invalid ring index or record prefix is fatal to the session; never reset live
 * queues to recover. On error, length is not set (buffer contents may change).
 * @note Serialize consumers externally. The result points into caller memory.
 */
shm_ipc_status shm_ipc_ring_pop(shm_ipc_ring* ring, uint8_t* frame, size_t capacity, size_t* length);

/** @brief Validate an initialized region against the generated schema/session.
 * @note Call only after RPMsg ATTACH. This does not initialize or reset memory.
 */
shm_ipc_status shm_ipc_region_validate(void* region, size_t size, uint32_t session,
    const char* schema, const shm_ipc_memory_ops* memory);

/** @brief Allocate a nonzero persistent ID across local process reconnects.
 * @details Selects a separate owner cache line for each core. Serialize locally.
 * IDs are never reset on timeout or reconnect; full counter wrap retains the
 * protocol's requirement that old traffic cannot survive a complete ID cycle.
 */
uint32_t shm_ipc_region_next_call(void* region, int a9,
    const shm_ipc_memory_ops* memory);

#ifdef __cplusplus
}
#endif
#endif
