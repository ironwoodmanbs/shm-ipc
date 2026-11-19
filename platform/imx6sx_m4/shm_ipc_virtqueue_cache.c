/** @file shm_ipc_virtqueue_cache.c
 * @brief Project-local RPMsg cache guards; middleware is unchanged.
 */
#include <stddef.h>
#include "virtqueue.h"
#include "rpmsg_env.h"
#include "shm_ipc_cache.h"

#define WRAP_RESULT(type, name, declaration, arguments) \
    extern type __real_##name declaration; \
    type __wrap_##name declaration \
    { \
        shm_cache_guard guard = shm_cache_suspend(); \
        type result = __real_##name arguments; \
        shm_cache_resume(guard); \
        return result; \
    }
#define WRAP_VOID(name, declaration, arguments) \
    extern void __real_##name declaration; \
    void __wrap_##name declaration \
    { \
        shm_cache_guard guard = shm_cache_suspend(); \
        __real_##name arguments; \
        shm_cache_resume(guard); \
    }

WRAP_RESULT(void*, virtqueue_get_available_buffer, (struct virtqueue* vq, uint16_t* idx, uint32_t* len), (vq, idx, len))
WRAP_RESULT(void*, virtqueue_get_buffer, (struct virtqueue* vq, uint32_t* len, uint16_t* idx), (vq, len, idx))
WRAP_RESULT(uint32_t, virtqueue_get_buffer_length, (struct virtqueue* vq, uint16_t idx), (vq, idx))
WRAP_RESULT(uint32_t, virtqueue_get_desc_size, (struct virtqueue* vq), (vq))
WRAP_RESULT(int, virtqueue_add_consumed_buffer, (struct virtqueue* vq, uint16_t idx, uint32_t len), (vq, idx, len))
WRAP_RESULT(int, virtqueue_add_buffer, (struct virtqueue* vq, uint16_t idx), (vq, idx))
WRAP_RESULT(int, virtqueue_fill_avail_buffers, (struct virtqueue* vq, void* buf, uint32_t len), (vq, buf, len))
WRAP_RESULT(int, virtqueue_fill_used_buffers, (struct virtqueue* vq, void* buf, uint32_t len), (vq, buf, len))
WRAP_RESULT(int, virtqueue_enable_cb, (struct virtqueue* vq), (vq))
WRAP_VOID(virtqueue_disable_cb, (struct virtqueue* vq), (vq))
WRAP_VOID(vq_ring_init, (struct virtqueue* vq), (vq))

/* platform_notify takes a FreeRTOS mutex, so notify outside the cache guard. */
void __wrap_virtqueue_kick(struct virtqueue* vq)
{
    shm_cache_guard guard = shm_cache_suspend();
    env_mb();
    vq->vq_queued_cnt = 0;
    shm_cache_resume(guard);
    if (vq->notify != NULL)
    {
        vq->notify(vq);
    }
}
