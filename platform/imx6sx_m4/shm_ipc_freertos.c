#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "rpmsg_lite.h"
#include "rpmsg_ns.h"
#include "shm_ipc_freertos.h"
#include "shm_ipc_pool.h"
#include "shm_ipc_cache.h"
#include "shm_ipc_imx6sx.h"
#include "debug_console_imx.h"
#include <string.h>

typedef struct { uint8_t bytes[SHM_IPC_CONTROL_BYTES]; unsigned long source; } control_message;
struct shm_ipc_freertos
{
    shm_ipc_endpoint endpoint;
    shm_ipc_freertos_config config;
    shm_ipc_runtime* runtime;
    shm_ipc_pool pool;
    SemaphoreHandle_t mutex;
    QueueHandle_t control;
    TaskHandle_t worker;
    struct rpmsg_lite_endpoint* rpmsg;
    uint32_t session, address;
    unsigned long peer;
    TickType_t last_tick;
    uint64_t elapsed_ticks;
    int started;
};

static shm_ipc_freertos singleton;
static uint8_t arena[384u * 1024u] __attribute__((section(".shm_ipc_buffers"), aligned(64)));
static const shm_ipc_memory_ops memory = {shm_cache_clean, shm_cache_invalidate, shm_cache_barrier, NULL};

static void* allocate(void* context, size_t size)
{
    shm_ipc_freertos* p = context;
    void* result;
    taskENTER_CRITICAL();
    result = shm_ipc_pool_allocate(&p->pool, size);
    taskEXIT_CRITICAL();
    return result;
}
static void release(void* context, void* pointer)
{
    shm_ipc_freertos* p = context;
    taskENTER_CRITICAL();
    shm_ipc_pool_release(&p->pool, pointer);
    taskEXIT_CRITICAL();
}
static void lock(void* context) { (void)xSemaphoreTake(((shm_ipc_freertos*)context)->mutex, portMAX_DELAY); }
static void unlock(void* context) { (void)xSemaphoreGive(((shm_ipc_freertos*)context)->mutex); }
static uint64_t now_ms(void* context)
{
    shm_ipc_freertos* p = context;
    TickType_t tick;
    uint64_t elapsed;
    taskENTER_CRITICAL();
    tick = xTaskGetTickCount();
    p->elapsed_ticks += (TickType_t)(tick - p->last_tick);
    p->last_tick = tick;
    elapsed = p->elapsed_ticks;
    taskEXIT_CRITICAL();
    return elapsed * 1000u / configTICK_RATE_HZ;
}
static void sleep_ms(void* context, uint32_t ms)
{
    TickType_t ticks = pdMS_TO_TICKS(ms);
    (void)context;
    vTaskDelay(ticks ? ticks : 1);
}
static int is_worker(void* context) { return xTaskGetCurrentTaskHandle() == ((shm_ipc_freertos*)context)->worker; }
static void default_error(void* context, uint16_t function, shm_ipc_status status)
{
    (void)context;
    PRINTF("\r\nshm-ipc: function %u failed: %u\r\n", (unsigned)function, (unsigned)status);
}
static shm_ipc_status disconnected(void* context, uint16_t id, uint8_t type,
    const uint8_t* request, size_t size, uint8_t* response, size_t capacity, size_t* received)
{
    (void)context; (void)id; (void)type; (void)request; (void)size;
    (void)response; (void)capacity; (void)received;
    return SHM_IPC_DISCONNECTED;
}
static const shm_ipc_transport stopped_transport = {NULL, disconnected, NULL, NULL};
static uint32_t word(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void configure_mpu(void)
{
    uint32_t irq = __get_PRIMASK(), base, attributes;
    __disable_irq();
    LMEM_FlushSystemCache(LMEM);
    __DSB();
    MPU->RNR = 2;
    base = MPU->RBAR & 0xffffffe0u;
    attributes = MPU->RASR;
    MPU->CTRL = 0;
    MPU->RNR = 4;
    MPU->RBAR = SHM_IPC_DDR_FIRST;
    MPU->RASR = (3u << 24) | (1u << 19) | (1u << 18) | (29u << 1) | 1u;
    MPU->RNR = 5;
    MPU->RBAR = base;
    MPU->RASR = attributes;
    MPU->CTRL = MPU_CTRL_ENABLE_Msk | MPU_CTRL_PRIVDEFENA_Msk;
    __DSB(); __ISB();
    __set_PRIMASK(irq);
}

static int receive_control(void* data, int length, unsigned long source, void* context)
{
    shm_ipc_freertos* p = context;
    control_message message;
    BaseType_t woken = pdFALSE;
    if (length == SHM_IPC_CONTROL_BYTES)
    {
        memcpy(message.bytes, data, sizeof(message.bytes));
        message.source = source;
        (void)xQueueSendFromISR(p->control, &message, &woken);
        portYIELD_FROM_ISR(woken);
    }
    return RL_RELEASE;
}

static uint32_t attach(shm_ipc_freertos* p, const control_message* message)
{
    uint32_t session = word(message->bytes + 12), address = word(message->bytes + 16);
    uint32_t size = word(message->bytes + 20);
    uint64_t end = (uint64_t)address + size;
    if (p->session)
        return session == p->session && address == p->address && size == SHM_IPC_REGION_BYTES &&
            message->source == p->peer ? SHM_IPC_CONTROL_OK : SHM_IPC_CONTROL_BUSY;
    if (!session || size != SHM_IPC_REGION_BYTES || address % 4096u ||
        address < SHM_IPC_DDR_FIRST || end > SHM_IPC_DDR_END ||
        !(end <= SHM_IPC_RESERVED_FIRST || address >= SHM_IPC_RESERVED_END))
        return SHM_IPC_CONTROL_BAD_REGION;
    if (shm_ipc_runtime_attach(p->runtime, (void*)(uintptr_t)address,
        size, session, 0, &memory) != SHM_IPC_OK) return SHM_IPC_CONTROL_INCOMPATIBLE;
    p->session = session; p->address = address; p->peer = message->source;
    return SHM_IPC_CONTROL_OK;
}

static void worker(void* context)
{
    shm_ipc_freertos* p = context;
    uint32_t ack[6] = {SHM_IPC_CONTROL_MAGIC, SHM_IPC_REGION_VERSION, SHM_IPC_CONTROL_ACK, 0, 0, 0};
    unsigned long ack_peer = 0;
    int ack_pending = 0;
    shm_ipc_status status = SHM_IPC_OK;
    p->worker = xTaskGetCurrentTaskHandle();
    p->rpmsg = rpmsg_lite_create_ept(p->config.link, SHM_IPC_CONTROL_ENDPOINT, receive_control, p);
    if (!p->rpmsg) status = SHM_IPC_DISCONNECTED;
    while (status == SHM_IPC_OK && rpmsg_ns_announce(p->config.link, p->rpmsg,
        SHM_IPC_CONTROL_CHANNEL, RL_NS_CREATE) != RL_SUCCESS) vTaskDelay(pdMS_TO_TICKS(100));
    while (status == SHM_IPC_OK)
    {
        control_message message;
        if (!ack_pending && xQueueReceive(p->control, &message, 0) == pdTRUE &&
            word(message.bytes) == SHM_IPC_CONTROL_MAGIC &&
            word(message.bytes + 4) == SHM_IPC_REGION_VERSION &&
            word(message.bytes + 8) == SHM_IPC_CONTROL_ATTACH)
        {
            ack[3] = word(message.bytes + 12);
            ack[4] = attach(p, &message);
            ack_peer = message.source;
            ack_pending = 1;
        }
        if (ack_pending && rpmsg_lite_send(p->config.link, p->rpmsg, ack_peer,
            (char*)ack, sizeof(ack), 0) == RL_SUCCESS) ack_pending = 0;
        if (p->session) status = shm_ipc_runtime_poll(p->runtime, 8);
        vTaskDelay(1);
    }
    shm_ipc_runtime_fail(p->runtime, status);
    p->config.on_error(p->config.error_context, 0, status);
    p->worker = NULL;
    vTaskDelete(NULL);
}

shm_ipc_status shm_ipc_freertos_start(const shm_ipc_endpoint* endpoint,
    const shm_ipc_freertos_config* config, shm_ipc_freertos** instance)
{
    shm_ipc_freertos* p = &singleton;
    shm_ipc_runtime_port port;
    shm_ipc_status status = SHM_IPC_NO_MEMORY;
    size_t stack;
    if (!endpoint || !config || !config->link || !instance || *instance || p->started)
        return SHM_IPC_INVALID_ARGUMENT;
    memset(p, 0, sizeof(*p));
    p->config = *config;
    p->endpoint = *endpoint;
    if (!p->config.timeout_ms) p->config.timeout_ms = 3000;
    if (!p->config.on_error) p->config.on_error = default_error;
    configure_mpu();
    if (!shm_ipc_pool_init(&p->pool, arena, sizeof(arena))) return status;
    p->mutex = xSemaphoreCreateMutex();
    p->control = xQueueCreate(4, sizeof(control_message));
    if (!p->mutex || !p->control) goto failed;
    port.allocate = allocate; port.release = release; port.lock = lock; port.unlock = unlock;
    port.now_ms = now_ms; port.sleep_ms = sleep_ms; port.is_worker = is_worker; port.context = p;
    p->runtime = shm_ipc_runtime_create(endpoint, &port, p->config.timeout_ms,
        p->config.on_error, p->config.error_context);
    if (!p->runtime) goto failed;
    status = endpoint->bind_clients ? endpoint->bind_clients(shm_ipc_runtime_transport(p->runtime),
        p->config.on_error, p->config.error_context) : SHM_IPC_OK;
    if (status != SHM_IPC_OK) goto failed;
    stack = config->worker_stack_bytes ? config->worker_stack_bytes : endpoint->server_stack_bytes;
    if (stack < 2048) stack = 2048;
    if (xTaskCreate(worker, "SHM_IPC", (stack + sizeof(StackType_t) - 1) / sizeof(StackType_t),
        p, tskIDLE_PRIORITY + 2, &p->worker) != pdPASS) { status = SHM_IPC_NO_MEMORY; goto failed; }
    p->started = 1;
    *instance = p;
    return SHM_IPC_OK;
failed:
    if (endpoint->bind_clients) (void)endpoint->bind_clients(&stopped_transport,
        p->config.on_error, p->config.error_context);
    shm_ipc_runtime_destroy(p->runtime);
    if (p->mutex) vSemaphoreDelete(p->mutex);
    if (p->control) vQueueDelete(p->control);
    return status;
}

void shm_ipc_freertos_stop(shm_ipc_freertos* p)
{
    if (!p) return;
    shm_ipc_runtime_fail(p->runtime, SHM_IPC_DISCONNECTED);
    if (p->worker) vTaskDelete(p->worker);
    p->worker = NULL;
    if (p->rpmsg)
    {
        (void)rpmsg_ns_announce(p->config.link, p->rpmsg, SHM_IPC_CONTROL_CHANNEL, RL_NS_DESTROY);
        rpmsg_lite_destroy_ept(p->config.link, p->rpmsg);
    }
    /* Keep runtime state valid for late application calls until full restart. */
}
void shm_ipc_freertos_get_stats(shm_ipc_freertos* p, shm_ipc_runtime_stats* stats)
{
    if (p) shm_ipc_runtime_get_stats(p->runtime, stats);
    else if (stats) memset(stats, 0, sizeof(*stats));
}
