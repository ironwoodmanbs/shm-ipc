#include "shm_ipc_pool.h"
#include <stdint.h>
typedef struct block { size_t size; struct block* next; int free; } block;
#define ALIGNMENT 16u
#define HEADER ((sizeof(block) + ALIGNMENT - 1u) / ALIGNMENT * ALIGNMENT)

int shm_ipc_pool_init(shm_ipc_pool* pool, void* memory, size_t bytes)
{
    uintptr_t start = (uintptr_t)memory;
    size_t skip = (ALIGNMENT - start % ALIGNMENT) % ALIGNMENT;
    block* first;
    if (!pool || !memory || bytes <= skip + HEADER) return 0;
    first = (block*)(start + skip);
    first->size = bytes - skip - HEADER;
    first->next = NULL;
    first->free = 1;
    pool->first = first;
    return 1;
}

void* shm_ipc_pool_allocate(shm_ipc_pool* pool, size_t bytes)
{
    block* item;
    if (!pool || bytes == 0 || bytes > SIZE_MAX - ALIGNMENT) return NULL;
    bytes = (bytes + ALIGNMENT - 1u) / ALIGNMENT * ALIGNMENT;
    for (item = pool->first; item; item = item->next)
    {
        if (!item->free || item->size < bytes) continue;
        if (item->size - bytes >= HEADER + ALIGNMENT)
        {
            block* next = (block*)((uint8_t*)item + HEADER + bytes);
            next->size = item->size - bytes - HEADER;
            next->next = item->next;
            next->free = 1;
            item->next = next;
            item->size = bytes;
        }
        item->free = 0;
        return (uint8_t*)item + HEADER;
    }
    return NULL;
}

void shm_ipc_pool_release(shm_ipc_pool* pool, void* pointer)
{
    block* item;
    if (!pool || !pointer) return;
    item = (block*)((uint8_t*)pointer - HEADER);
    item->free = 1;
    for (item = pool->first; item && item->next;)
    {
        if (item->free && item->next->free)
        {
            item->size += HEADER + item->next->size;
            item->next = item->next->next;
        }
        else item = item->next;
    }
}
