/**
 * @file shm_ipc_transport.h
 * @brief Transport boundary used by generated clients.
 */
#ifndef SHM_IPC_TRANSPORT_H
#define SHM_IPC_TRANSPORT_H

#include "shm_ipc_protocol.h"

/**
 * @brief Exchange payloads; implemented by the platform/runtime adapter.
 * @details For SHM_IPC_REQUEST, register a pending call, send a framed packet,
 * wait for its matching validated response or timeout, and copy its payload.
 * For SHM_IPC_EVENT, publish the packet and return without waiting for a reply.
 * Return transport errors separately from the application's return value.
 * All buffers are borrowed only until this function returns; do not retain
 * pointers. On success set response_size (zero for an event). On failure the
 * generated client leaves the caller's out/inout parameters unchanged.
 * The adapter owns call IDs, CRC framing, synchronization, timeout policy and
 * continued incoming-message processing during synchronous waits.
 */
typedef shm_ipc_status (*shm_ipc_exchange_fn)(
    void* context, uint16_t function_id, uint8_t message_type,
    const uint8_t* request, size_t request_size,
    uint8_t* response, size_t response_capacity, size_t* response_size);

/** @brief Local transport instance; no pointers from here cross cores. */
typedef struct
{
    void* context;
    shm_ipc_exchange_fn exchange;
    void* (*allocate)(void* context, size_t bytes);
    void (*release)(void* context, void* pointer);
} shm_ipc_transport;

#ifdef __cplusplus
extern "C" {
#endif
/* Codec workspaces belong to the transport, never the application's stack. */
void* shm_ipc_transport_allocate(const shm_ipc_transport* transport, size_t bytes);
void shm_ipc_transport_release(const shm_ipc_transport* transport, void* pointer);
#ifdef __cplusplus
}
#endif

#endif
