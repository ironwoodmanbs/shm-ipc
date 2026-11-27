#ifndef SHM_IPC_FREERTOS_H
#define SHM_IPC_FREERTOS_H
#include "shm_ipc_runtime.h"
struct rpmsg_lite_instance;
typedef struct
{
    struct rpmsg_lite_instance* link;
    uint32_t timeout_ms;
    size_t worker_stack_bytes;
    shm_ipc_client_error_fn on_error;
    void* error_context;
} shm_ipc_freertos_config;
typedef struct shm_ipc_freertos shm_ipc_freertos;
#ifdef __cplusplus
extern "C" {
#endif
shm_ipc_status shm_ipc_freertos_start(const shm_ipc_endpoint* endpoint,
    const shm_ipc_freertos_config* config, shm_ipc_freertos** instance);
void shm_ipc_freertos_stop(shm_ipc_freertos* instance);
void shm_ipc_freertos_get_stats(shm_ipc_freertos* instance, shm_ipc_runtime_stats* stats);
/* Optional bridge when sharing an existing eRPC RPMsg-Lite transport. */
struct rpmsg_lite_instance* shm_ipc_erpc_link(void* erpc_transport);
#ifdef __cplusplus
}
#endif
#endif
