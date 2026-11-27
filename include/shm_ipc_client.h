/** @file shm_ipc_client.h @brief Local runtime for generated IDL-name clients. */
#ifndef SHM_IPC_CLIENT_H
#define SHM_IPC_CLIENT_H

#include "shm_ipc_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Runs in the calling task on a failed generated call. May not return.
 * If it returns, the IDL result is zero and out/inout parameters are unchanged.
 * The callback must support concurrent calls if the application makes them. */
typedef void (*shm_ipc_client_error_fn)(void* context, uint16_t function_id,
    shm_ipc_status status);

/** @brief One configuration per generated client interface; never shared on wire.
 * Generated code owns this object. Configure before starting calling tasks;
 * concurrent calls are supported when the exchange function supports them.
 * Reconfiguration must be externally synchronized with all callers. */
typedef struct
{
    shm_ipc_transport transport;
    shm_ipc_client_error_fn on_error;
    void* error_context;
} shm_ipc_client;

/** @brief Copy the transport and error policy; context pointers remain borrowed.
 * A NULL error handler selects abort() on failure, including use before init.
 * An invalid configuration returns an error without changing the client. */
shm_ipc_status shm_ipc_client_init(shm_ipc_client* client,
    const shm_ipc_transport* transport, shm_ipc_client_error_fn on_error,
    void* error_context);

/** @brief Generated clients report failures here instead of hiding them. */
void shm_ipc_client_report_error(const shm_ipc_client* client,
    uint16_t function_id, shm_ipc_status status);

#ifdef __cplusplus
}
#endif
#endif
