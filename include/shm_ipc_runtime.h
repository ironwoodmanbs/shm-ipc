/** @file shm_ipc_runtime.h @brief Platform-independent bidirectional RPC runtime. */
#ifndef SHM_IPC_RUNTIME_H
#define SHM_IPC_RUNTIME_H
#include "shm_ipc_client.h"
#include "shm_ipc_ring.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SHM_IPC_MAX_PENDING_CALLS 8u
#define SHM_IPC_MAX_DISPATCH_DEPTH 4u

typedef shm_ipc_status (*shm_ipc_dispatch_fn)(const shm_ipc_transport*, const shm_ipc_header*,
    const uint8_t*, uint8_t*, size_t, size_t*);

typedef struct
{
    void* (*allocate)(void* context, size_t size);
    void (*release)(void* context, void* pointer);
    void (*lock)(void* context);
    void (*unlock)(void* context);
    uint64_t (*now_ms)(void* context);
    void (*sleep_ms)(void* context, uint32_t milliseconds);
    int (*is_worker)(void* context);
    void* context;
} shm_ipc_runtime_port;

/** @brief Generated endpoint description; contains no application state. */
typedef struct
{
    const char* schema;
    size_t max_frame_bytes;
    size_t max_response_bytes;
    size_t server_stack_bytes;
    shm_ipc_dispatch_fn dispatch;
    shm_ipc_status (*bind_clients)(const shm_ipc_transport*, shm_ipc_client_error_fn, void*);
} shm_ipc_endpoint;

typedef struct
{
    uint64_t transmitted, received, dispatched, timeouts, stale_responses, dispatch_errors;
    unsigned pending_calls;
    int connected;
    shm_ipc_status last_error;
} shm_ipc_runtime_stats;

typedef struct shm_ipc_runtime shm_ipc_runtime;

shm_ipc_runtime* shm_ipc_runtime_create(const shm_ipc_endpoint* endpoint,
    const shm_ipc_runtime_port* port, uint32_t timeout_ms,
    shm_ipc_client_error_fn on_error, void* error_context);
/* Attach preserves live ring indices and persistent IDs, including reconnects. */
shm_ipc_status shm_ipc_runtime_attach(shm_ipc_runtime* runtime, void* region,
    size_t size, uint32_t session, int a9_side, const shm_ipc_memory_ops* memory);
const shm_ipc_transport* shm_ipc_runtime_transport(shm_ipc_runtime* runtime);
/* One platform worker owns polling. Nested calls by its handlers pump replies. */
shm_ipc_status shm_ipc_runtime_poll(shm_ipc_runtime* runtime, unsigned budget);
void shm_ipc_runtime_fail(shm_ipc_runtime* runtime, shm_ipc_status reason);
void shm_ipc_runtime_get_stats(shm_ipc_runtime* runtime, shm_ipc_runtime_stats* stats);
/* Stop the worker and quiesce application callers before destroying the runtime. */
void shm_ipc_runtime_destroy(shm_ipc_runtime* runtime);

#ifdef __cplusplus
}
#endif
#endif
