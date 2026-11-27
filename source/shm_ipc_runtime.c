#include "shm_ipc_runtime.h"
#include <string.h>

typedef struct
{
    uint32_t id;
    uint16_t function;
    uint64_t deadline;
    uint8_t* response;
    size_t capacity, size;
    shm_ipc_status status;
    int done;
} pending_call;

struct shm_ipc_runtime
{
    shm_ipc_endpoint endpoint;
    shm_ipc_runtime_port port;
    shm_ipc_transport transport;
    shm_ipc_client_error_fn on_error;
    void* error_context;
    shm_ipc_ring tx, rx;
    pending_call* pending[SHM_IPC_MAX_PENDING_CALLS];
    shm_ipc_runtime_stats stats;
    uint32_t timeout_ms;
    int a9_side;
    unsigned depth;
};

static void lock(shm_ipc_runtime* r) { r->port.lock(r->port.context); }
static void unlock(shm_ipc_runtime* r) { r->port.unlock(r->port.context); }
static uint64_t now(shm_ipc_runtime* r) { return r->port.now_ms(r->port.context); }
static void* allocate(shm_ipc_runtime* r, size_t size) { return r->port.allocate(r->port.context, size); }
static void release(shm_ipc_runtime* r, void* p) { if (p) r->port.release(r->port.context, p); }
static void* transport_allocate(void* context, size_t size) { return allocate(context, size); }
static void transport_release(void* context, void* pointer) { release(context, pointer); }

static shm_ipc_status state(shm_ipc_runtime* r)
{
    shm_ipc_status status;
    lock(r);
    status = r->stats.last_error != SHM_IPC_OK ? r->stats.last_error :
        r->stats.connected ? SHM_IPC_OK : SHM_IPC_NOT_READY;
    unlock(r);
    return status;
}

static void progress(shm_ipc_runtime* r)
{
    if (r->port.is_worker(r->port.context)) (void)shm_ipc_runtime_poll(r, 1);
    r->port.sleep_ms(r->port.context, 1);
}

static shm_ipc_status publish(shm_ipc_runtime* r, const uint8_t* frame,
    size_t size, uint64_t deadline)
{
    for (;;)
    {
        shm_ipc_status status;
        lock(r);
        status = r->stats.last_error;
        if (status == SHM_IPC_OK && !r->stats.connected) status = SHM_IPC_NOT_READY;
        if (status == SHM_IPC_OK) status = shm_ipc_ring_push(&r->tx, frame, size);
        if (status == SHM_IPC_OK) ++r->stats.transmitted;
        unlock(r);
        if (status != SHM_IPC_PENDING_FULL) return status;
        if (now(r) >= deadline) return SHM_IPC_TIMEOUT;
        progress(r);
    }
}

static void remove_pending(shm_ipc_runtime* r, pending_call* call)
{
    unsigned i;
    for (i = 0; i < SHM_IPC_MAX_PENDING_CALLS; ++i)
        if (r->pending[i] == call) { r->pending[i] = NULL; --r->stats.pending_calls; break; }
}

static shm_ipc_status exchange(void* context, uint16_t function, uint8_t type,
    const uint8_t* request, size_t size, uint8_t* response, size_t capacity, size_t* response_size)
{
    shm_ipc_runtime* r = context;
    pending_call call;
    shm_ipc_header header;
    shm_ipc_status status;
    uint8_t* frame;
    uint64_t deadline;
    unsigned i;
    if (r == NULL || response_size == NULL || function == 0 ||
        (type != SHM_IPC_EVENT && type != SHM_IPC_REQUEST) ||
        (size && request == NULL) || (capacity && response == NULL) ||
        size > r->endpoint.max_frame_bytes - SHM_IPC_PACKET_OVERHEAD)
        return SHM_IPC_INVALID_ARGUMENT;
    deadline = now(r) + r->timeout_ms;
    while ((status = state(r)) == SHM_IPC_NOT_READY)
    {
        if (now(r) >= deadline)
        {
            lock(r); ++r->stats.timeouts; unlock(r);
            return SHM_IPC_TIMEOUT;
        }
        progress(r);
    }
    if (status != SHM_IPC_OK) return status;
    frame = allocate(r, size + SHM_IPC_PACKET_OVERHEAD);
    if (frame == NULL) return SHM_IPC_NO_MEMORY;
    memset(&call, 0, sizeof(call));
    call.function = function;
    call.deadline = deadline;
    call.response = response;
    call.capacity = capacity;
    call.status = SHM_IPC_NOT_READY;
    lock(r);
    if (r->stats.last_error != SHM_IPC_OK)
    {
        status = r->stats.last_error;
        unlock(r);
        release(r, frame);
        return status;
    }
    if (type == SHM_IPC_REQUEST)
    {
        for (i = 0; i < SHM_IPC_MAX_PENDING_CALLS && r->pending[i] != NULL; ++i) {}
        if (i == SHM_IPC_MAX_PENDING_CALLS)
        {
            unlock(r);
            release(r, frame);
            return SHM_IPC_PENDING_FULL;
        }
        r->pending[i] = &call;
        ++r->stats.pending_calls;
    }
    call.id = shm_ipc_region_next_call(r->tx.region, r->a9_side, &r->tx.memory);
    unlock(r);
    header.type = type;
    header.flags = 0;
    header.function_id = function;
    header.call_id = call.id;
    header.payload_size = (uint32_t)size;
    status = shm_ipc_encode_packet(frame, size + SHM_IPC_PACKET_OVERHEAD, &header, request);
    if (status == SHM_IPC_OK) status = publish(r, frame, size + SHM_IPC_PACKET_OVERHEAD, deadline);
    release(r, frame);
    if (status == SHM_IPC_TIMEOUT) { lock(r); ++r->stats.timeouts; unlock(r); }
    if (type == SHM_IPC_EVENT)
    {
        if (status == SHM_IPC_OK) *response_size = 0;
        return status;
    }
    if (status == SHM_IPC_OK)
    {
        for (;;)
        {
            int done;
            lock(r);
            done = call.done;
            if (!done && now(r) >= deadline)
            {
                call.status = SHM_IPC_TIMEOUT;
                call.done = 1;
                ++r->stats.timeouts;
                done = 1;
            }
            unlock(r);
            if (done) break;
            progress(r);
        }
        status = call.status;
        if (status == SHM_IPC_OK) *response_size = call.size;
    }
    lock(r);
    remove_pending(r, &call);
    unlock(r);
    return status;
}

shm_ipc_runtime* shm_ipc_runtime_create(const shm_ipc_endpoint* endpoint,
    const shm_ipc_runtime_port* port, uint32_t timeout_ms,
    shm_ipc_client_error_fn on_error, void* error_context)
{
    shm_ipc_runtime* r;
    if (!endpoint || !endpoint->schema || !endpoint->dispatch || !port ||
        !port->allocate || !port->release || !port->lock || !port->unlock ||
        !port->now_ms || !port->sleep_ms || !port->is_worker || !timeout_ms ||
        endpoint->max_frame_bytes < SHM_IPC_PACKET_OVERHEAD + 2 ||
        endpoint->max_frame_bytes > SHM_IPC_MAX_FRAME_BYTES ||
        endpoint->max_response_bytes > SHM_IPC_MAX_FRAME_BYTES - SHM_IPC_PACKET_OVERHEAD)
        return NULL;
    r = port->allocate(port->context, sizeof(*r));
    if (!r) return NULL;
    memset(r, 0, sizeof(*r));
    r->endpoint = *endpoint;
    r->port = *port;
    r->timeout_ms = timeout_ms;
    r->on_error = on_error;
    r->error_context = error_context;
    r->transport.context = r;
    r->transport.exchange = exchange;
    r->transport.allocate = transport_allocate;
    r->transport.release = transport_release;
    return r;
}

shm_ipc_status shm_ipc_runtime_attach(shm_ipc_runtime* r, void* region,
    size_t size, uint32_t session, int a9_side, const shm_ipc_memory_ops* memory)
{
    shm_ipc_status status;
    if (!r) return SHM_IPC_INVALID_ARGUMENT;
    lock(r);
    if (r->stats.connected) { unlock(r); return SHM_IPC_INVALID_ARGUMENT; }
    status = shm_ipc_region_validate(region, size, session, r->endpoint.schema, memory);
    if (status == SHM_IPC_OK) status = shm_ipc_ring_attach(&r->tx, region, size, a9_side, memory);
    if (status == SHM_IPC_OK) status = shm_ipc_ring_attach(&r->rx, region, size, !a9_side, memory);
    if (status == SHM_IPC_OK)
    {
        r->a9_side = a9_side != 0;
        r->stats.connected = 1;
    }
    unlock(r);
    return status;
}

const shm_ipc_transport* shm_ipc_runtime_transport(shm_ipc_runtime* r)
{
    return r ? &r->transport : NULL;
}

static void receive_response(shm_ipc_runtime* r, const shm_ipc_packet* packet)
{
    unsigned i;
    lock(r);
    for (i = 0; i < SHM_IPC_MAX_PENDING_CALLS; ++i)
    {
        pending_call* call = r->pending[i];
        if (!call || call->id != packet->header.call_id) continue;
        if (call->done || call->function != packet->header.function_id) break;
        if (now(r) >= call->deadline)
        {
            call->status = SHM_IPC_TIMEOUT;
            ++r->stats.timeouts;
        }
        else if (packet->header.flags == SHM_IPC_RESPONSE_ERROR)
        {
            unsigned error = packet->header.payload_size == 2 ?
                packet->payload[0] | ((unsigned)packet->payload[1] << 8) : 0;
            call->status = error > SHM_IPC_OK && error <= SHM_IPC_REENTRANCY_LIMIT ?
                (shm_ipc_status)error : SHM_IPC_INVALID_HEADER;
        }
        else if (packet->header.payload_size > call->capacity) call->status = SHM_IPC_SHORT_BUFFER;
        else
        {
            if (packet->header.payload_size) memcpy(call->response, packet->payload, packet->header.payload_size);
            call->size = packet->header.payload_size;
            call->status = SHM_IPC_OK;
        }
        call->done = 1;
        unlock(r);
        return;
    }
    ++r->stats.stale_responses;
    unlock(r);
}

shm_ipc_status shm_ipc_runtime_poll(shm_ipc_runtime* r, unsigned budget)
{
    unsigned count;
    shm_ipc_status status;
    if (!r || !budget) return SHM_IPC_INVALID_ARGUMENT;
    status = state(r);
    if (status != SHM_IPC_OK) return status;
    if (r->depth >= SHM_IPC_MAX_DISPATCH_DEPTH + 1u) return SHM_IPC_REENTRANCY_LIMIT;
    ++r->depth;
    for (count = 0; count < budget; ++count)
    {
        uint8_t* frame = allocate(r, r->endpoint.max_frame_bytes);
        shm_ipc_packet packet;
        size_t length;
        if (!frame) { status = SHM_IPC_NO_MEMORY; break; }
        status = shm_ipc_ring_pop(&r->rx, frame, r->endpoint.max_frame_bytes, &length);
        if (status != SHM_IPC_OK) { release(r, frame); break; }
        status = shm_ipc_decode_packet(&packet, frame, length);
        if (status != SHM_IPC_OK || packet.header.call_id == 0)
        {
            release(r, frame);
            status = SHM_IPC_INVALID_HEADER;
            break;
        }
        lock(r); ++r->stats.received; unlock(r);
        if (packet.header.type == SHM_IPC_RESPONSE) receive_response(r, &packet);
        else
        {
            size_t capacity = r->endpoint.max_response_bytes;
            uint8_t* reply;
            size_t response_size = 0;
            shm_ipc_status dispatch_status;
            if (capacity < 2) capacity = 2;
            reply = allocate(r, capacity + SHM_IPC_PACKET_OVERHEAD);
            dispatch_status = !reply ? SHM_IPC_NO_MEMORY :
                r->depth > SHM_IPC_MAX_DISPATCH_DEPTH ? SHM_IPC_REENTRANCY_LIMIT :
                r->endpoint.dispatch(&r->transport, &packet.header, packet.payload,
                    reply + SHM_IPC_HEADER_SIZE, capacity, &response_size);
            lock(r);
            if (dispatch_status == SHM_IPC_OK) ++r->stats.dispatched;
            else ++r->stats.dispatch_errors;
            unlock(r);
            if (packet.header.type == SHM_IPC_REQUEST && reply)
            {
                shm_ipc_header header = packet.header;
                header.type = SHM_IPC_RESPONSE;
                header.flags = dispatch_status == SHM_IPC_OK ? 0 : SHM_IPC_RESPONSE_ERROR;
                if (dispatch_status != SHM_IPC_OK)
                {
                    response_size = 2;
                    reply[SHM_IPC_HEADER_SIZE] = (uint8_t)dispatch_status;
                    reply[SHM_IPC_HEADER_SIZE + 1] = (uint8_t)((unsigned)dispatch_status >> 8);
                }
                if (response_size > capacity) status = SHM_IPC_SHORT_BUFFER;
                else
                {
                    header.payload_size = (uint32_t)response_size;
                    status = shm_ipc_encode_packet(reply, capacity + SHM_IPC_PACKET_OVERHEAD,
                        &header, reply + SHM_IPC_HEADER_SIZE);
                    if (status == SHM_IPC_OK) status = publish(r, reply,
                        response_size + SHM_IPC_PACKET_OVERHEAD, now(r) + r->timeout_ms);
                }
            }
            else if (packet.header.type == SHM_IPC_REQUEST)
            {
                uint8_t error[2] = {(uint8_t)dispatch_status, (uint8_t)((unsigned)dispatch_status >> 8)};
                shm_ipc_header header = packet.header;
                header.type = SHM_IPC_RESPONSE;
                header.flags = SHM_IPC_RESPONSE_ERROR;
                header.payload_size = 2;
                status = shm_ipc_encode_packet(frame, r->endpoint.max_frame_bytes, &header, error);
                if (status == SHM_IPC_OK) status = publish(r, frame,
                    SHM_IPC_PACKET_OVERHEAD + 2u, now(r) + r->timeout_ms);
            }
            else if (dispatch_status != SHM_IPC_OK && r->on_error)
                r->on_error(r->error_context, packet.header.function_id, dispatch_status);
            release(r, reply);
        }
        release(r, frame);
        if (status != SHM_IPC_OK) break;
    }
    --r->depth;
    if (status == SHM_IPC_CALL_NOT_FOUND) return SHM_IPC_OK;
    if (status != SHM_IPC_OK) shm_ipc_runtime_fail(r, status);
    return status;
}

void shm_ipc_runtime_fail(shm_ipc_runtime* r, shm_ipc_status reason)
{
    unsigned i;
    if (!r) return;
    if (reason == SHM_IPC_OK) reason = SHM_IPC_DISCONNECTED;
    lock(r);
    r->stats.connected = 0;
    r->stats.last_error = reason;
    for (i = 0; i < SHM_IPC_MAX_PENDING_CALLS; ++i)
        if (r->pending[i] && !r->pending[i]->done)
        {
            r->pending[i]->status = reason;
            r->pending[i]->done = 1;
        }
    unlock(r);
}

void shm_ipc_runtime_get_stats(shm_ipc_runtime* r, shm_ipc_runtime_stats* stats)
{
    if (!r || !stats) return;
    lock(r); *stats = r->stats; unlock(r);
}

void shm_ipc_runtime_destroy(shm_ipc_runtime* r)
{
    if (r) r->port.release(r->port.context, r);
}
