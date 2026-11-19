/** @file shm_ipc_cache.h
 * @brief LMEM ownership guards for the i.MX6SX shared-memory platform.
 * @details MPU attributes alone do not control the i.MX6SX LMEM system cache.
 * Keep these guards short and never block, wait, or notify while holding one.
 */
#ifndef SHM_IPC_CACHE_H
#define SHM_IPC_CACHE_H
#include <stddef.h>
#include "lmem.h"

typedef struct
{
    uint32_t irq;
    uint32_t enabled;
} shm_cache_guard;

static inline void shm_cache_clean(void* context, void* address, size_t size)
{
    uint32_t irq = __get_PRIMASK();
    (void)context;
    __disable_irq();
    if (size != 0)
    {
        LMEM_FlushSystemCacheLines(LMEM, address, (uint32_t)size);
    }
    __DSB();
    __set_PRIMASK(irq);
}

static inline void shm_cache_invalidate(void* context, void* address, size_t size)
{
    uint32_t irq = __get_PRIMASK();
    (void)context;
    __disable_irq();
    if (size != 0)
    {
        LMEM_InvalidateSystemCacheLines(LMEM, address, (uint32_t)size);
    }
    __DSB();
    __set_PRIMASK(irq);
}

static inline void shm_cache_barrier(void* context)
{
    (void)context;
    __DSB();
}

static inline shm_cache_guard shm_cache_suspend(void)
{
    shm_cache_guard guard;
    guard.irq = __get_PRIMASK();
    __disable_irq();
    guard.enabled = LMEM->PSCCR & LMEM_PSCCR_ENCACHE_MASK;
    if (guard.enabled)
    {
        LMEM_FlushSystemCache(LMEM);
        __DSB();
        LMEM_DisableSystemCache(LMEM);
        __DSB();
        __ISB();
    }
    return guard;
}

static inline void shm_cache_resume(shm_cache_guard guard)
{
    if (guard.enabled)
    {
        LMEM_EnableSystemCache(LMEM);
    }
    __set_PRIMASK(guard.irq);
}
#endif
