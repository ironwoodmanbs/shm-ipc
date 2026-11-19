/**
 * @file shm_ipc_pending.h
 * @brief Local pending-call table shared by the A9 and M4 implementations.
 * @details No allocation, callbacks, locks or OS dependencies are used. Each
 * endpoint provides its own table and fixed storage. The caller serializes
 * all access, including registration, response handling and timeout polling.
 * Dispatch completions after releasing the platform lock. Output objects must
 * not overlap the table, its storage or input objects. Initialize before use;
 * table and entry fields are implementation state and must not be modified.
 */
#ifndef SHM_IPC_PENDING_H
#define SHM_IPC_PENDING_H

#include "shm_ipc_protocol.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /** @brief Local reason for completing a call, separate from remote result codes. */
    typedef enum
    {
        SHM_IPC_CALL_RESPONSE = 0,
        SHM_IPC_CALL_TIMEOUT,
        SHM_IPC_CALL_SEND_FAILED,
        SHM_IPC_CALL_CANCELLED,
        SHM_IPC_CALL_DISCONNECTED
    } shm_ipc_completion_reason;

    /** @brief One locally stored pending call; call_id zero marks a free slot. */
    typedef struct
    {
        uint32_t call_id;       /**< Outgoing ID, unique among this endpoint's pending calls. */
        uint16_t function_id;   /**< Expected function ID in the response. */
        uint64_t started_ms;    /**< Start time from a monotonic millisecond clock. */
        uint32_t timeout_ms;    /**< Nonzero timeout in milliseconds. */
        void* context;         /**< Borrowed caller context for result delivery. */
    } shm_ipc_pending_entry;

    /** @brief Endpoint-local table backed by caller-owned fixed storage. */
    typedef struct
    {
        shm_ipc_pending_entry* entries; /**< Storage valid for the table lifetime. */
        size_t capacity;                /**< Number of entries in storage. */
        uint32_t next_call_id;          /**< Next candidate ID; wraps from UINT32_MAX to one. */
    } shm_ipc_pending_table;

    /** @brief Detached completion, safe to deliver after the table lock is released. */
    typedef struct
    {
        uint32_t call_id;                  /**< Completed call ID. */
        uint16_t function_id;              /**< Operation originally requested. */
        void* context;                    /**< Original caller context. */
        shm_ipc_completion_reason reason; /**< Local completion reason. */
    } shm_ipc_completion;

    /**
     * @brief Initialize empty storage and start allocating IDs at one.
     * @param[out] table Table to initialize, separate from storage.
     * @param[out] entries Caller-owned array; contents are discarded on success.
     * @param[in] capacity Nonzero number of available entries.
     * @return SHM_IPC_OK, or SHM_IPC_INVALID_ARGUMENT for NULL or zero capacity.
     * @warning Initialization starts a new ID namespace. Do not reinitialize
     * a live session or after timeout while old packets can arrive.
     * A session-generation handshake and queue reset must precede safe reuse;
     * that transport lifecycle is not implemented by this table.
     */
    shm_ipc_status shm_ipc_pending_init(
        shm_ipc_pending_table* table, shm_ipc_pending_entry* entries, size_t capacity);

    /**
     * @brief Register a call before publishing its request to the outgoing queue.
     * @param[in,out] table Initialized local table.
     * @param[in] function_id Requested application operation.
     * @param[in] now_ms Current monotonic time, without wrap during the session.
     * @param[in] timeout_ms Nonzero timeout measured from registration.
     * @param[in] context Borrowed caller state; NULL is allowed.
     * @param[out] call_id Newly allocated ID; unchanged on error.
     * @return SHM_IPC_OK, SHM_IPC_INVALID_ARGUMENT or SHM_IPC_PENDING_FULL.
     * Failed registration does not consume an ID.
     * @note Expired calls occupy slots until explicitly completed or expired.
     * Cancel the registered call if request publication fails. IDs advance
     * circularly from one through UINT32_MAX, skipping all still-pending IDs.
     * The transport must prevent old requests/responses from surviving until
     * their ID is reused after a full counter cycle. A local timeout alone does
     * not bound remote execution or response lifetime.
     */
    shm_ipc_status shm_ipc_pending_begin(shm_ipc_pending_table* table, uint16_t function_id,
        uint64_t now_ms, uint32_t timeout_ms, void* context, uint32_t* call_id);

    /**
     * @brief Copy an active entry without modifying it or evaluating its timeout.
     * @param[in] table Initialized local table.
     * @param[in] call_id Outgoing call ID to look up.
     * @param[out] entry Snapshot; unchanged on error.
     * @return SHM_IPC_OK, SHM_IPC_INVALID_ARGUMENT or SHM_IPC_CALL_NOT_FOUND.
     */
    shm_ipc_status shm_ipc_pending_find(
        const shm_ipc_pending_table* table, uint32_t call_id, shm_ipc_pending_entry* entry);

    /**
     * @brief Match a validated response and release its pending slot.
     * @param[in,out] table Initialized local table.
     * @param[in] response Header of a packet already validated for length and CRC.
     * @param[in] now_ms Current monotonic time from the registration clock.
     * @param[out] completion Detached result; unchanged on error.
     * @return SHM_IPC_OK, SHM_IPC_INVALID_ARGUMENT, SHM_IPC_INVALID_HEADER,
     * SHM_IPC_CALL_NOT_FOUND or SHM_IPC_FUNCTION_MISMATCH.
     * @note A response at or after the deadline completes as TIMEOUT, not RESPONSE.
     * Only RESPONSE completions may deliver the packet payload to the caller;
     * its buffer must remain valid until delivery finishes. Unknown IDs and
     * mismatched function IDs do not remove any pending call. Duplicate replies
     * are rejected until that ID is reused; see shm_ipc_pending_begin for the
     * transport lifetime requirement.
     */
    shm_ipc_status shm_ipc_pending_complete(shm_ipc_pending_table* table,
        const shm_ipc_header* response, uint64_t now_ms, shm_ipc_completion* completion);

    /**
     * @brief Release one call after cancellation, send failure or disconnection.
     * @param[in,out] table Initialized local table.
     * @param[in] call_id Outgoing call to finish.
     * @param[in] reason SEND_FAILED, CANCELLED or DISCONNECTED.
     * @param[out] completion Detached result; unchanged on error.
     * @return SHM_IPC_OK, SHM_IPC_INVALID_ARGUMENT or SHM_IPC_CALL_NOT_FOUND.
     * @note Local cancellation does not cancel remote execution.
     */
    shm_ipc_status shm_ipc_pending_cancel(shm_ipc_pending_table* table,
        uint32_t call_id, shm_ipc_completion_reason reason, shm_ipc_completion* completion);

    /**
     * @brief Release one expired call; repeat until CALL_NOT_FOUND to drain timeouts.
     * @param[in,out] table Initialized local table.
     * @param[in] now_ms Current monotonic time from the registration clock.
     * @param[out] completion TIMEOUT result; unchanged when no call is expired.
     * @return SHM_IPC_OK, SHM_IPC_INVALID_ARGUMENT or SHM_IPC_CALL_NOT_FOUND.
     * @note Entries are scanned in storage order, not deadline order.
     */
    shm_ipc_status shm_ipc_pending_expire(
        shm_ipc_pending_table* table, uint64_t now_ms, shm_ipc_completion* completion);

#ifdef __cplusplus
}
#endif

#endif
