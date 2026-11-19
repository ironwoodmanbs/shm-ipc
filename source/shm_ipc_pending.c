/**
 * @file shm_ipc_pending.c
 * @brief Fixed-capacity local pending-call management for both endpoints.
 */
#include "shm_ipc_pending.h"

/** @brief Check basic initialized-table invariants. */
static int valid_table(const shm_ipc_pending_table* table)
{
    return table != NULL && table->entries != NULL && table->capacity != 0 && table->next_call_id != 0;
}

/** @brief Advance the circular call ID counter, skipping reserved ID zero. */
static uint32_t next_id(uint32_t call_id)
{
    return call_id == UINT32_MAX ? 1 : call_id + 1;
}

/** @brief Find a live call, reserving ID zero for free slots. */
static const shm_ipc_pending_entry* find_entry(const shm_ipc_pending_table* table, uint32_t call_id)
{
    size_t index;

    if (call_id == 0)
    {
        return NULL;
    }
    for (index = 0; index < table->capacity; ++index)
    {
        if (table->entries[index].call_id == call_id)
        {
            return &table->entries[index];
        }
    }
    return NULL;
}

/** @brief Determine whether the finite timeout has elapsed. */
static int expired(const shm_ipc_pending_entry* entry, uint64_t now_ms)
{
    return now_ms >= entry->started_ms && now_ms - entry->started_ms >= entry->timeout_ms;
}

/** @brief Detach the caller context and release a slot exactly once. */
static void finish_entry(shm_ipc_pending_entry* entry,
    shm_ipc_completion_reason reason, shm_ipc_completion* completion)
{
    completion->call_id = entry->call_id;
    completion->function_id = entry->function_id;
    completion->context = entry->context;
    completion->reason = reason;
    entry->call_id = 0;
    entry->context = NULL;
}

shm_ipc_status shm_ipc_pending_init(
    shm_ipc_pending_table* table, shm_ipc_pending_entry* entries, size_t capacity)
{
    size_t index;

    if (table == NULL || entries == NULL || capacity == 0)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    for (index = 0; index < capacity; ++index)
    {
        entries[index].call_id = 0;
        entries[index].function_id = 0;
        entries[index].started_ms = 0;
        entries[index].timeout_ms = 0;
        entries[index].context = NULL;
    }
    table->entries = entries;
    table->capacity = capacity;
    table->next_call_id = 1;
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_pending_begin(shm_ipc_pending_table* table, uint16_t function_id,
    uint64_t now_ms, uint32_t timeout_ms, void* context, uint32_t* call_id)
{
    size_t index;

    if (!valid_table(table) || call_id == NULL || timeout_ms == 0)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    for (index = 0; index < table->capacity; ++index)
    {
        shm_ipc_pending_entry* entry = &table->entries[index];

        if (entry->call_id == 0)
        {
            uint32_t candidate = table->next_call_id;

            while (find_entry(table, candidate) != NULL)
            {
                candidate = next_id(candidate);
                if (candidate == table->next_call_id)
                {
                    return SHM_IPC_PENDING_FULL;
                }
            }
            entry->function_id = function_id;
            entry->started_ms = now_ms;
            entry->timeout_ms = timeout_ms;
            entry->context = context;
            entry->call_id = candidate;
            *call_id = entry->call_id;
            table->next_call_id = next_id(candidate);
            return SHM_IPC_OK;
        }
    }
    return SHM_IPC_PENDING_FULL;
}

shm_ipc_status shm_ipc_pending_find(
    const shm_ipc_pending_table* table, uint32_t call_id, shm_ipc_pending_entry* entry)
{
    const shm_ipc_pending_entry* found;

    if (!valid_table(table) || entry == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    found = find_entry(table, call_id);
    if (found == NULL)
    {
        return SHM_IPC_CALL_NOT_FOUND;
    }
    *entry = *found;
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_pending_complete(shm_ipc_pending_table* table,
    const shm_ipc_header* response, uint64_t now_ms, shm_ipc_completion* completion)
{
    const shm_ipc_pending_entry* found;
    shm_ipc_pending_entry* entry;

    if (!valid_table(table) || response == NULL || completion == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    if (response->type != SHM_IPC_RESPONSE || response->flags != 0)
    {
        return SHM_IPC_INVALID_HEADER;
    }
    found = find_entry(table, response->call_id);
    if (found == NULL)
    {
        return SHM_IPC_CALL_NOT_FOUND;
    }
    if (found->function_id != response->function_id)
    {
        return SHM_IPC_FUNCTION_MISMATCH;
    }
    entry = &table->entries[found - table->entries];
    finish_entry(entry, expired(entry, now_ms) ? SHM_IPC_CALL_TIMEOUT : SHM_IPC_CALL_RESPONSE, completion);
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_pending_cancel(shm_ipc_pending_table* table,
    uint32_t call_id, shm_ipc_completion_reason reason, shm_ipc_completion* completion)
{
    const shm_ipc_pending_entry* found;

    if (!valid_table(table) || completion == NULL ||
        (reason != SHM_IPC_CALL_SEND_FAILED && reason != SHM_IPC_CALL_CANCELLED &&
            reason != SHM_IPC_CALL_DISCONNECTED))
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    found = find_entry(table, call_id);
    if (found == NULL)
    {
        return SHM_IPC_CALL_NOT_FOUND;
    }
    finish_entry(&table->entries[found - table->entries], reason, completion);
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_pending_expire(
    shm_ipc_pending_table* table, uint64_t now_ms, shm_ipc_completion* completion)
{
    size_t index;

    if (!valid_table(table) || completion == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    for (index = 0; index < table->capacity; ++index)
    {
        shm_ipc_pending_entry* entry = &table->entries[index];

        if (entry->call_id != 0 && expired(entry, now_ms))
        {
            finish_entry(entry, SHM_IPC_CALL_TIMEOUT, completion);
            return SHM_IPC_OK;
        }
    }
    return SHM_IPC_CALL_NOT_FOUND;
}
