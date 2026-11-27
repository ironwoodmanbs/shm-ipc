#ifndef SHM_IPC_POSIX_H
#define SHM_IPC_POSIX_H
#include "shm_ipc_runtime.h"

typedef struct
{
    const char* device;
    const char* diagnostic_path;
    uint32_t timeout_ms;
    shm_ipc_client_error_fn on_error;
    void* error_context;
    /* Optional existing mapping for POSIX shared-memory peers and host tests. */
    void* region;
    size_t region_size;
    uint32_t session;
    int a9_side;
} shm_ipc_posix_config;

typedef struct shm_ipc_posix shm_ipc_posix;
shm_ipc_status shm_ipc_posix_start(const shm_ipc_endpoint* endpoint,
    const shm_ipc_posix_config* config, shm_ipc_posix** instance);
shm_ipc_status shm_ipc_linux_start(const shm_ipc_endpoint* endpoint,
    const shm_ipc_posix_config* config, shm_ipc_posix** instance);
void shm_ipc_posix_stop(shm_ipc_posix* instance);
void shm_ipc_posix_get_stats(shm_ipc_posix* instance, shm_ipc_runtime_stats* stats);
#endif
