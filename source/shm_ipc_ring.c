/** @file shm_ipc_ring.c @brief Shared DDR queue with explicit publication. */
#include "shm_ipc_ring.h"
#include <string.h>

/* Ring indices are wrapped byte offsets, not unbounded counters: this also
 * works when ring capacity is not a power of two and across counter rollover. */
static uint32_t read_word(const uint8_t* address)
{
    const volatile uint8_t* p = address;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_word(uint8_t* address, uint32_t value)
{
    volatile uint8_t* p = address;
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static uint32_t little_word(uint32_t value)
{
    const uint32_t one = 1;
    if (*(const uint8_t*)&one == 1)
    {
        return value;
    }
    return (value >> 24) | ((value >> 8) & 0xff00u) |
        ((value << 8) & 0xff0000u) | (value << 24);
}

/* Publication indices require ONE aligned 32-bit load/store. Byte accesses
 * could tear when a peer wraps from the end of the ring back to zero. */
static uint32_t load_shared_word(const uint8_t* address)
{
    return little_word(*(const volatile uint32_t*)address);
}

static void store_shared_word(uint8_t* address, uint32_t value)
{
    *(volatile uint32_t*)address = little_word(value);
}

static int valid_ops(const shm_ipc_memory_ops* memory)
{
    return memory != NULL && memory->clean != NULL &&
        memory->invalidate != NULL && memory->barrier != NULL;
}

static uint32_t load_index(shm_ipc_ring* ring, uint32_t offset)
{
    uint32_t value;
    ring->memory.invalidate(ring->memory.context, ring->region + offset, SHM_IPC_CACHE_LINE);
    ring->memory.barrier(ring->memory.context);
    value = load_shared_word(ring->region + offset);
    ring->memory.barrier(ring->memory.context);
    return value;
}

static void publish_index(shm_ipc_ring* ring, uint32_t offset, uint32_t value)
{
    ring->memory.barrier(ring->memory.context);
    store_shared_word(ring->region + offset, value);
    ring->memory.clean(ring->memory.context, ring->region + offset, SHM_IPC_CACHE_LINE);
    ring->memory.barrier(ring->memory.context);
}

static int indices(shm_ipc_ring* ring, uint32_t* head, uint32_t* tail)
{
    *head = load_index(ring, ring->write_offset);
    *tail = load_index(ring, ring->read_offset);
    return *head < SHM_IPC_RING_BYTES && *tail < SHM_IPC_RING_BYTES &&
        *head % SHM_IPC_CACHE_LINE == 0 && *tail % SHM_IPC_CACHE_LINE == 0;
}

static uint32_t advance(uint32_t position, size_t bytes)
{
    return (uint32_t)((position + bytes) % SHM_IPC_RING_BYTES);
}

static void copy_ring(shm_ipc_ring* ring, uint32_t position, uint8_t* local, size_t size, int write)
{
    size_t first = SHM_IPC_RING_BYTES - position;
    uint8_t* shared = ring->region + ring->data_offset;
    size_t i;
    if (first > size)
    {
        first = size;
    }
    for (i = 0; i < 2; ++i)
    {
        size_t count = i == 0 ? first : size - first;
        uint8_t* address = shared + (i == 0 ? position : 0);
        uint8_t* buffer = local + (i == 0 ? 0 : first);
        if (count == 0)
        {
            continue;
        }
        if (write)
        {
            memcpy(address, buffer, count);
            ring->memory.clean(ring->memory.context, address, count);
        }
        else
        {
            ring->memory.invalidate(ring->memory.context, address, count);
            ring->memory.barrier(ring->memory.context);
            memcpy(buffer, address, count);
        }
    }
}

shm_ipc_status shm_ipc_ring_attach(shm_ipc_ring* ring, void* region,
    size_t region_size, int a9_to_m4, const shm_ipc_memory_ops* memory)
{
    if (ring == NULL || region == NULL || region_size < SHM_IPC_REGION_BYTES ||
        (uintptr_t)region % SHM_IPC_CACHE_LINE != 0 || !valid_ops(memory))
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    ring->region = region;
    ring->write_offset = a9_to_m4 ? SHM_IPC_A9_WRITE_OFFSET : SHM_IPC_M4_WRITE_OFFSET;
    ring->read_offset = a9_to_m4 ? SHM_IPC_M4_READ_OFFSET : SHM_IPC_A9_READ_OFFSET;
    ring->data_offset = a9_to_m4 ? SHM_IPC_A9_DATA_OFFSET : SHM_IPC_M4_DATA_OFFSET;
    ring->memory = *memory;
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_ring_push(shm_ipc_ring* ring, const uint8_t* frame, size_t length)
{
    uint32_t head, tail;
    uint32_t free_bytes;
    size_t record_size;
    uint8_t prefix[4];
    if (ring == NULL || ring->region == NULL || frame == NULL ||
        length < SHM_IPC_PACKET_OVERHEAD || length > SHM_IPC_MAX_FRAME_BYTES)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    if (!indices(ring, &head, &tail))
    {
        return SHM_IPC_INVALID_HEADER;
    }
    record_size = (length + 4 + SHM_IPC_CACHE_LINE - 1) / SHM_IPC_CACHE_LINE * SHM_IPC_CACHE_LINE;
    free_bytes = (tail + SHM_IPC_RING_BYTES - head - SHM_IPC_CACHE_LINE) % SHM_IPC_RING_BYTES;
    if (record_size > free_bytes)
    {
        return SHM_IPC_PENDING_FULL;
    }
    write_word(prefix, (uint32_t)length);
    copy_ring(ring, head, prefix, sizeof(prefix), 1);
    copy_ring(ring, advance(head, sizeof(prefix)), (uint8_t*)frame, length, 1);
    publish_index(ring, ring->write_offset, advance(head, record_size));
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_ring_pop(shm_ipc_ring* ring, uint8_t* frame, size_t capacity, size_t* length)
{
    uint32_t head, tail, size, occupied;
    uint8_t prefix[4];
    size_t record_size;
    shm_ipc_packet packet;
    shm_ipc_status status;
    if (ring == NULL || ring->region == NULL || frame == NULL || length == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    if (!indices(ring, &head, &tail))
    {
        return SHM_IPC_INVALID_HEADER;
    }
    occupied = (head + SHM_IPC_RING_BYTES - tail) % SHM_IPC_RING_BYTES;
    if (occupied == 0)
    {
        return SHM_IPC_CALL_NOT_FOUND;
    }
    copy_ring(ring, tail, prefix, sizeof(prefix), 0);
    size = read_word(prefix);
    record_size = ((size_t)size + 4 + SHM_IPC_CACHE_LINE - 1) / SHM_IPC_CACHE_LINE * SHM_IPC_CACHE_LINE;
    if (size < SHM_IPC_PACKET_OVERHEAD || size > SHM_IPC_MAX_FRAME_BYTES || record_size > occupied)
    {
        return SHM_IPC_INVALID_HEADER;
    }
    if (size > capacity)
    {
        return SHM_IPC_SHORT_BUFFER;
    }
    copy_ring(ring, advance(tail, sizeof(prefix)), frame, size, 0);
    publish_index(ring, ring->read_offset, advance(tail, record_size));
    status = shm_ipc_decode_packet(&packet, frame, size);
    if (status != SHM_IPC_OK)
    {
        return status;
    }
    if (packet.header.payload_size + SHM_IPC_PACKET_OVERHEAD != size)
    {
        return SHM_IPC_INVALID_HEADER;
    }
    *length = size;
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_region_validate(void* region, size_t size, uint32_t session,
    const char* schema, const shm_ipc_memory_ops* memory)
{
    uint8_t* bytes = region;
    if (region == NULL || size < SHM_IPC_REGION_BYTES || session == 0 || schema == NULL ||
        strlen(schema) != SHM_IPC_REGION_SCHEMA_BYTES || !valid_ops(memory))
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    memory->invalidate(memory->context, region, SHM_IPC_CACHE_LINE * 2);
    memory->barrier(memory->context);
    if (read_word(bytes + SHM_IPC_REGION_MAGIC_OFFSET) != SHM_IPC_REGION_MAGIC ||
        read_word(bytes + SHM_IPC_REGION_VERSION_OFFSET) != SHM_IPC_REGION_VERSION ||
        read_word(bytes + SHM_IPC_REGION_SESSION_OFFSET) != session ||
        read_word(bytes + SHM_IPC_REGION_SIZE_OFFSET) != SHM_IPC_REGION_BYTES ||
        memcmp(bytes + SHM_IPC_REGION_SCHEMA_OFFSET, schema, SHM_IPC_REGION_SCHEMA_BYTES) != 0)
    {
        return SHM_IPC_INVALID_HEADER;
    }
    return SHM_IPC_OK;
}

uint32_t shm_ipc_region_next_call(void* region, int a9, const shm_ipc_memory_ops* memory)
{
    uint8_t* address;
    uint32_t value;
    if (region == NULL || !valid_ops(memory))
    {
        return 0;
    }
    address = (uint8_t*)region + (a9 ? SHM_IPC_A9_CALL_OFFSET : SHM_IPC_M4_CALL_OFFSET);
    memory->invalidate(memory->context, address, SHM_IPC_CACHE_LINE);
    memory->barrier(memory->context);
    value = load_shared_word(address) + 1;
    if (value == 0)
    {
        value = 1;
    }
    store_shared_word(address, value);
    memory->clean(memory->context, address, SHM_IPC_CACHE_LINE);
    memory->barrier(memory->context);
    return value;
}
