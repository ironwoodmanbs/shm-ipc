#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "shm_ipc_posix.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/ioctl.h>
#include "../linux/shm_ipc_linux_ioctl.h"
#endif

struct shm_ipc_posix
{
    shm_ipc_posix_config config;
    shm_ipc_endpoint endpoint;
    shm_ipc_runtime* runtime;
    pthread_mutex_t mutex;
    pthread_t thread, worker_id;
    int worker_known, stopping, fd;
    void* mapping;
};

static void* allocate(void* context, size_t size) { (void)context; return malloc(size); }
static void release(void* context, void* p) { (void)context; free(p); }
static void lock(void* context) { pthread_mutex_lock(&((shm_ipc_posix*)context)->mutex); }
static void unlock(void* context) { pthread_mutex_unlock(&((shm_ipc_posix*)context)->mutex); }
static uint64_t now_ms(void* context)
{
    struct timespec ts;
    (void)context;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
static void sleep_ms(void* context, uint32_t ms)
{
    struct timespec delay;
    (void)context;
    delay.tv_sec = ms / 1000u;
    delay.tv_nsec = (long)(ms % 1000u) * 1000000;
    while (nanosleep(&delay, &delay) && errno == EINTR) {}
}
static int is_worker(void* context)
{
    shm_ipc_posix* p = context;
    int result;
    lock(p);
    result = p->worker_known && pthread_equal(pthread_self(), p->worker_id);
    unlock(p);
    return result;
}
static int stopping(shm_ipc_posix* p)
{
    int result;
    lock(p); result = p->stopping; unlock(p);
    return result;
}
static void coherent(void* context, void* address, size_t bytes)
{
    (void)context; (void)address; (void)bytes;
}
static void barrier(void* context) { (void)context; __sync_synchronize(); }
static const shm_ipc_memory_ops memory = {coherent, coherent, barrier, NULL};

static void default_error(void* context, uint16_t function, shm_ipc_status status)
{
    (void)context;
    fprintf(stderr, "shm-ipc: function %u failed: %u\n", (unsigned)function, (unsigned)status);
}
static shm_ipc_status disconnected(void* context, uint16_t id, uint8_t type,
    const uint8_t* request, size_t size, uint8_t* response, size_t capacity, size_t* received)
{
    (void)context; (void)id; (void)type; (void)request; (void)size;
    (void)response; (void)capacity; (void)received;
    return SHM_IPC_DISCONNECTED;
}
static const shm_ipc_transport stopped_transport = {NULL, disconnected, NULL, NULL};

static shm_ipc_status prepare(shm_ipc_posix* p)
{
    if (p->config.region)
        return shm_ipc_runtime_attach(p->runtime, p->config.region, p->config.region_size,
            p->config.session, p->config.a9_side, &memory);
#ifdef __linux__
    {
        struct shm_ipc_device_config config;
        struct shm_ipc_device_status status;
        memset(&config, 0, sizeof(config));
        config.abi = SHM_IPC_DEVICE_ABI;
        memcpy(config.schema, p->endpoint.schema, sizeof(config.schema));
        while (!stopping(p))
        {
            p->fd = open(p->config.device, O_RDWR | O_CLOEXEC);
            if (p->fd >= 0) break;
            if (errno != ENOENT && errno != EAGAIN && errno != EBUSY) return SHM_IPC_DISCONNECTED;
            sleep_ms(p, 20);
        }
        if (stopping(p)) return SHM_IPC_DISCONNECTED;
        if (ioctl(p->fd, SHM_IPC_CONFIGURE, &config)) return SHM_IPC_INVALID_HEADER;
        p->mapping = mmap(NULL, SHM_IPC_REGION_BYTES, PROT_READ | PROT_WRITE,
            MAP_SHARED, p->fd, 0);
        if (p->mapping == MAP_FAILED)
        {
            p->mapping = NULL;
            return errno == ENOMEM ? SHM_IPC_NO_MEMORY : SHM_IPC_DISCONNECTED;
        }
        while (!stopping(p))
        {
            if (ioctl(p->fd, SHM_IPC_GET_STATUS, &status) ||
                status.abi != SHM_IPC_DEVICE_ABI || status.region_bytes != SHM_IPC_REGION_BYTES)
                return SHM_IPC_INVALID_HEADER;
            if (status.connection == 0)
                return shm_ipc_runtime_attach(p->runtime, p->mapping, status.region_bytes,
                    status.session, 1, &memory);
            if (status.connection != -EAGAIN) return SHM_IPC_DISCONNECTED;
            sleep_ms(p, 1);
        }
    }
#endif
    return SHM_IPC_DISCONNECTED;
}

static void diagnostic(shm_ipc_posix* p)
{
    shm_ipc_runtime_stats stats;
    FILE* file;
    char* temporary;
    if (!p->config.diagnostic_path) return;
    shm_ipc_runtime_get_stats(p->runtime, &stats);
    temporary = malloc(strlen(p->config.diagnostic_path) + 5);
    if (!temporary) return;
    sprintf(temporary, "%s.new", p->config.diagnostic_path);
    file = fopen(temporary, "w");
    if (!file) { free(temporary); return; }
    fprintf(file, "{\"connected\":%d,\"error\":%u,\"tx\":%llu,\"rx\":%llu,"
        "\"dispatched\":%llu,\"timeouts\":%llu,\"pending\":%u}\n", stats.connected,
        (unsigned)stats.last_error, (unsigned long long)stats.transmitted,
        (unsigned long long)stats.received, (unsigned long long)stats.dispatched,
        (unsigned long long)stats.timeouts, stats.pending_calls);
    if (fclose(file) == 0) (void)rename(temporary, p->config.diagnostic_path);
    free(temporary);
}

static void* worker(void* context)
{
    shm_ipc_posix* p = context;
    shm_ipc_status status;
    uint64_t next_diagnostic = 0;
    lock(p); p->worker_id = pthread_self(); p->worker_known = 1; unlock(p);
    status = prepare(p);
    while (status == SHM_IPC_OK && !stopping(p))
    {
        status = shm_ipc_runtime_poll(p->runtime, 8);
#ifdef __linux__
        if (status == SHM_IPC_OK && p->fd >= 0)
        {
            struct shm_ipc_device_status connection;
            if (ioctl(p->fd, SHM_IPC_GET_STATUS, &connection) || connection.connection != 0)
                status = SHM_IPC_DISCONNECTED;
        }
#endif
        if (now_ms(p) >= next_diagnostic)
        {
            diagnostic(p);
            next_diagnostic = now_ms(p) + 1000;
        }
        sleep_ms(p, 1);
    }
    shm_ipc_runtime_fail(p->runtime, status == SHM_IPC_OK ? SHM_IPC_DISCONNECTED : status);
    if (status != SHM_IPC_OK && !stopping(p)) p->config.on_error(p->config.error_context, 0, status);
    diagnostic(p);
    if (p->mapping) munmap(p->mapping, SHM_IPC_REGION_BYTES);
    if (p->fd >= 0) close(p->fd);
    return NULL;
}

shm_ipc_status shm_ipc_posix_start(const shm_ipc_endpoint* endpoint,
    const shm_ipc_posix_config* config, shm_ipc_posix** instance)
{
    shm_ipc_posix* p;
    shm_ipc_runtime_port port;
    shm_ipc_status status = SHM_IPC_NO_MEMORY;
    if (!endpoint || !config || !instance || *instance ||
        (!config->region && !config->device)) return SHM_IPC_INVALID_ARGUMENT;
    p = calloc(1, sizeof(*p));
    if (!p) return status;
    p->fd = -1;
    p->config = *config;
    p->config.device = config->device ? strdup(config->device) : NULL;
    p->config.diagnostic_path = config->diagnostic_path ? strdup(config->diagnostic_path) : NULL;
    if ((config->device && !p->config.device) || (config->diagnostic_path && !p->config.diagnostic_path))
    {
        free((void*)p->config.device); free((void*)p->config.diagnostic_path); free(p);
        return SHM_IPC_NO_MEMORY;
    }
    if (!p->config.timeout_ms) p->config.timeout_ms = 3000;
    if (!p->config.on_error) p->config.on_error = default_error;
    p->endpoint = *endpoint;
    if (pthread_mutex_init(&p->mutex, NULL))
    {
        free((void*)p->config.device); free((void*)p->config.diagnostic_path); free(p);
        return status;
    }
    port.allocate = allocate; port.release = release; port.lock = lock; port.unlock = unlock;
    port.now_ms = now_ms; port.sleep_ms = sleep_ms; port.is_worker = is_worker; port.context = p;
    p->runtime = shm_ipc_runtime_create(endpoint, &port, p->config.timeout_ms,
        p->config.on_error, p->config.error_context);
    if (!p->runtime) goto failed;
    status = endpoint->bind_clients ? endpoint->bind_clients(shm_ipc_runtime_transport(p->runtime),
        p->config.on_error, p->config.error_context) : SHM_IPC_OK;
    if (status != SHM_IPC_OK) goto failed;
    if (pthread_create(&p->thread, NULL, worker, p)) { status = SHM_IPC_NO_MEMORY; goto failed; }
    *instance = p;
    return SHM_IPC_OK;
failed:
    if (endpoint->bind_clients) (void)endpoint->bind_clients(&stopped_transport, p->config.on_error, p->config.error_context);
    shm_ipc_runtime_destroy(p->runtime);
    pthread_mutex_destroy(&p->mutex);
    free((void*)p->config.device);
    free((void*)p->config.diagnostic_path);
    free(p);
    return status;
}

shm_ipc_status shm_ipc_linux_start(const shm_ipc_endpoint* endpoint,
    const shm_ipc_posix_config* config, shm_ipc_posix** instance)
{
    shm_ipc_posix_config value;
    memset(&value, 0, sizeof(value));
    if (config) value = *config;
    if (!value.region && !value.device) value.device = "/dev/" SHM_IPC_CONTROL_CHANNEL;
    return shm_ipc_posix_start(endpoint, &value, instance);
}

void shm_ipc_posix_stop(shm_ipc_posix* p)
{
    if (!p) return;
    lock(p); p->stopping = 1; unlock(p);
    shm_ipc_runtime_fail(p->runtime, SHM_IPC_DISCONNECTED);
    pthread_join(p->thread, NULL);
    if (p->endpoint.bind_clients) (void)p->endpoint.bind_clients(&stopped_transport,
        p->config.on_error, p->config.error_context);
    shm_ipc_runtime_destroy(p->runtime);
    pthread_mutex_destroy(&p->mutex);
    free((void*)p->config.device);
    free((void*)p->config.diagnostic_path);
    free(p);
}

void shm_ipc_posix_get_stats(shm_ipc_posix* p, shm_ipc_runtime_stats* stats)
{
    if (p) shm_ipc_runtime_get_stats(p->runtime, stats);
    else if (stats) memset(stats, 0, sizeof(*stats));
}
