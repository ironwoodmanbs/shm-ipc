#ifndef SHM_IPC_POOL_H
#define SHM_IPC_POOL_H
#include <stddef.h>
typedef struct { void* first; } shm_ipc_pool;
/* Platform-private allocator. Callers serialize operations. */
int shm_ipc_pool_init(shm_ipc_pool* pool, void* memory, size_t bytes);
void* shm_ipc_pool_allocate(shm_ipc_pool* pool, size_t bytes);
void shm_ipc_pool_release(shm_ipc_pool* pool, void* pointer);
#endif
