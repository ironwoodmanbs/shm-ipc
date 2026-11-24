/** @file shm_ipc_probe.c
 * @brief Hardware DDR integrity test, using /dev/shared-memory-ipc, not RPMsg data.
 * @details Request function 0 is reserved for diagnostics. The M4 replies with
 * each input byte XOR 0xa5, proving it read the request and wrote a response.
 */
#define _POSIX_C_SOURCE 200809L
#include "shm_ipc_ring.h"
#include "shm_ipc_schema.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

static void coherent_cache(void* context, void* address, size_t length)
{
    (void)context;
    (void)address;
    (void)length;
}

static void memory_barrier(void* context)
{
    (void)context;
#if defined(__arm__) || defined(__aarch64__)
    /* M4 is outside the A9 cluster: use a system-wide, not inner-shareable,
     * barrier when publishing/consuming coherent DDR queue entries. */
    __asm__ __volatile__("dmb sy" ::: "memory");
#else
    __sync_synchronize();
#endif
}

static const shm_ipc_memory_ops memory_ops = {
    coherent_cache, coherent_cache, memory_barrier, NULL
};

static uint64_t now_ms(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0)
    {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (uint64_t)time.tv_sec * 1000u + (uint64_t)time.tv_nsec / 1000000u;
}

static void pause_poll(void)
{
    struct timespec delay = {0, 1000000};
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR)
    {
    }
}

static uint32_t word(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int test_roundtrip(void* region, shm_ipc_ring* outgoing, shm_ipc_ring* incoming,
    unsigned iteration, size_t payload_size)
{
    uint8_t payload[SHM_IPC_MAX_FRAME_BYTES - SHM_IPC_PACKET_OVERHEAD];
    uint8_t request[SHM_IPC_MAX_FRAME_BYTES], response[SHM_IPC_MAX_FRAME_BYTES];
    shm_ipc_header header = {SHM_IPC_REQUEST, 0, 0, 0, 0};
    shm_ipc_status status;
    uint64_t deadline = now_ms() + 3000;
    size_t i;
    header.call_id = shm_ipc_region_next_call(region, 1, &memory_ops);
    header.payload_size = (uint32_t)payload_size;
    for (i = 0; i < payload_size; ++i)
    {
        payload[i] = (uint8_t)((iteration * 37u + i * 131u) ^ (i >> 3));
    }
    status = shm_ipc_encode_packet(request, sizeof(request), &header, payload);
    if (status != SHM_IPC_OK)
    {
        fprintf(stderr, "encode failed: %d\n", status);
        return -1;
    }
    do
    {
        status = shm_ipc_ring_push(outgoing, request, payload_size + SHM_IPC_PACKET_OVERHEAD);
        if (status != SHM_IPC_PENDING_FULL)
        {
            break;
        }
        pause_poll();
    } while (now_ms() < deadline);
    if (status != SHM_IPC_OK)
    {
        fprintf(stderr, "send failed/full queue: %d; shared state was not reset\n", status);
        return -1;
    }
    while (now_ms() < deadline)
    {
        size_t length;
        shm_ipc_packet packet;
        status = shm_ipc_ring_pop(incoming, response, sizeof(response), &length);
        if (status == SHM_IPC_CALL_NOT_FOUND)
        {
            pause_poll();
            continue;
        }
        if (status != SHM_IPC_OK || shm_ipc_decode_packet(&packet, response, length) != SHM_IPC_OK)
        {
            fprintf(stderr, "receive/CRC validation failed: %d\n", status);
            return -1;
        }
        if (packet.header.type != SHM_IPC_RESPONSE || packet.header.function_id != 0)
        {
            fprintf(stderr, "unexpected packet type/function\n");
            return -1;
        }
        if (packet.header.call_id != header.call_id)
        {
            /* A previous process may have timed out after publishing a request.
             * Persistent IDs distinguish its late reply from this invocation. */
            continue;
        }
        if (packet.header.payload_size != payload_size)
        {
            fprintf(stderr, "response length mismatch\n");
            return -1;
        }
        for (i = 0; i < payload_size; ++i)
        {
            if (packet.payload[i] != (uint8_t)(payload[i] ^ 0xa5u))
            {
                fprintf(stderr, "data mismatch: iteration=%u byte=%zu\n", iteration, i);
                return -1;
            }
        }
        return 0;
    }
    fprintf(stderr, "response timeout (call=%" PRIu32 "); no automatic retry/reset\n", header.call_id);
    return -1;
}

int main(int argc, char** argv)
{
    static const size_t sizes[] = {0, 1, 7, 16, 31, 32, 33, 255, 256, 512, 1008,
        4096, 12288, (SHM_IPC_MAX_FRAME_BYTES - SHM_IPC_PACKET_OVERHEAD) / 4,
        (SHM_IPC_MAX_FRAME_BYTES - SHM_IPC_PACKET_OVERHEAD) / 2,
        SHM_IPC_MAX_FRAME_BYTES - SHM_IPC_PACKET_OVERHEAD};
    const char* path = "/dev/" SHM_IPC_CONTROL_CHANNEL;
    unsigned runs = 1000, i;
    uint8_t* region;
    shm_ipc_ring outgoing, incoming;
    int fd, result = EXIT_FAILURE;
    uint64_t started;
    uint64_t record_bytes = 0;
    uint32_t initial_a9_write, initial_m4_write;
    if (argc > 3)
    {
        fprintf(stderr, "Usage: %s [/dev/shared-memory-ipc [roundtrips]]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (argc >= 2)
    {
        path = argv[1];
    }
    if (argc == 3)
    {
        char* end;
        unsigned long count;
        errno = 0;
        count = strtoul(argv[2], &end, 10);
        if (errno || *end || count == 0 || count > 10000000u)
        {
            fprintf(stderr, "Invalid roundtrip count (1..10000000)\n");
            return EXIT_FAILURE;
        }
        runs = (unsigned)count;
    }
    fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
    {
        perror(path);
        return EXIT_FAILURE;
    }
    region = mmap(NULL, SHM_IPC_REGION_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (region == MAP_FAILED)
    {
        perror("mmap coherent DDR");
        close(fd);
        return EXIT_FAILURE;
    }
    if (shm_ipc_region_validate(region, SHM_IPC_REGION_BYTES,
        word(region + SHM_IPC_REGION_SESSION_OFFSET), SHM_IPC_SCHEMA_SHA256, &memory_ops) != SHM_IPC_OK ||
        shm_ipc_ring_attach(&outgoing, region, SHM_IPC_REGION_BYTES, 1, &memory_ops) != SHM_IPC_OK ||
        shm_ipc_ring_attach(&incoming, region, SHM_IPC_REGION_BYTES, 0, &memory_ops) != SHM_IPC_OK)
    {
        fprintf(stderr, "Shared region/schema mismatch\n");
        goto cleanup;
    }
    started = now_ms();
    initial_a9_write = word(region + SHM_IPC_A9_WRITE_OFFSET);
    initial_m4_write = word(region + SHM_IPC_M4_WRITE_OFFSET);
    for (i = 0; i < runs; ++i)
    {
        size_t payload_size = sizes[i % (sizeof(sizes) / sizeof(sizes[0]))];
        if (payload_size > SHM_IPC_MAX_FRAME_BYTES - SHM_IPC_PACKET_OVERHEAD)
        {
            payload_size = SHM_IPC_MAX_FRAME_BYTES - SHM_IPC_PACKET_OVERHEAD;
        }
        if (test_roundtrip(region, &outgoing, &incoming, i, payload_size) != 0)
        {
            fprintf(stderr, "Completed %u of %u roundtrips\n", i, runs);
            goto cleanup;
        }
        record_bytes += (payload_size + SHM_IPC_PACKET_OVERHEAD + 4u + SHM_IPC_CACHE_LINE - 1u)
            / SHM_IPC_CACHE_LINE * SHM_IPC_CACHE_LINE;
    }
    printf("PASS: %u shared-DDR roundtrips, full byte verification + CRC, elapsed=%" PRIu64 " ms\n",
        runs, now_ms() - started);
    printf("Queue records: %" PRIu64 " bytes per direction; ring capacity=%u bytes\n",
        record_bytes, SHM_IPC_RING_BYTES);
    printf("A9->M4 write offset: %" PRIu32 " -> %" PRIu32 "; M4->A9: %" PRIu32 " -> %" PRIu32 "\n",
        initial_a9_write, word(region + SHM_IPC_A9_WRITE_OFFSET),
        initial_m4_write, word(region + SHM_IPC_M4_WRITE_OFFSET));
    result = EXIT_SUCCESS;
cleanup:
    munmap(region, SHM_IPC_REGION_BYTES);
    close(fd);
    return result;
}
