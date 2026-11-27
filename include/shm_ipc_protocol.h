/**
 * @file shm_ipc_protocol.h
 * @brief Common A9/M4 packet types and serialization API.
 */
#ifndef SHM_IPC_PROTOCOL_H
#define SHM_IPC_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define SHM_IPC_HEADER_SIZE     14u
#define SHM_IPC_CRC_SIZE        2u
#define SHM_IPC_PACKET_OVERHEAD (SHM_IPC_HEADER_SIZE + SHM_IPC_CRC_SIZE)
#define SHM_IPC_MARKER_FIRST    0xA5u
#define SHM_IPC_MARKER_SECOND   0x5Au
#define SHM_IPC_RESPONSE_ERROR  1u

    /** @brief Message types supported by both endpoints. */
    typedef enum
    {
        SHM_IPC_REQUEST = 1,
        SHM_IPC_RESPONSE = 2,
        SHM_IPC_EVENT = 3
    } shm_ipc_message_type;

    /** @brief Serialization, validation and pending-call operation results. */
    typedef enum
    {
        SHM_IPC_OK = 0,
        SHM_IPC_INVALID_ARGUMENT,
        SHM_IPC_SHORT_BUFFER,
        SHM_IPC_INVALID_HEADER,
        SHM_IPC_CRC_MISMATCH,
        SHM_IPC_PENDING_FULL,
        SHM_IPC_CALL_NOT_FOUND,
        SHM_IPC_FUNCTION_MISMATCH,
        SHM_IPC_TIMEOUT,
        SHM_IPC_NO_MEMORY,
        SHM_IPC_DISCONNECTED,
        SHM_IPC_NOT_READY,
        SHM_IPC_REENTRANCY_LIMIT
    } shm_ipc_status;

    /**
     * @brief Local representation of the 14-byte wire header.
     * @warning Never copy sizeof(this struct) directly to shared memory.
     */
    typedef struct
    {
        uint8_t type;          /**< Message type from shm_ipc_message_type. */
        uint8_t flags;         /**< Zero, or RESPONSE_ERROR with a two-byte transport status. */
        uint16_t function_id;  /**< Identifier of the application operation. */
        uint32_t call_id;      /**< Identifier linking a request to its response. */
        uint32_t payload_size; /**< Payload length in bytes, excluding header and CRC. */
    } shm_ipc_header;

    /**
     * @brief Local view of a validated packet.
     * @details CRC is a trailer after the payload on the wire, not a field of
     * the 14-byte header. The payload points into the decode buffer, which
     * must remain valid and unchanged while in use.
     */
    typedef struct
    {
        shm_ipc_header header;  /**< Decoded packet header. */
        const uint8_t* payload; /**< Borrowed pointer into the input buffer. */
        uint16_t crc;           /**< Validated CRC-16/MODBUS value. */
    } shm_ipc_packet;

    /**
     * @brief Encode a 14-byte header with little-endian integer fields.
     * @param[out] buffer Destination buffer, separate from the header object.
     * @param[in] buffer_size Available destination size in bytes.
     * @param[in] header Local header to encode.
     * @return SHM_IPC_OK on success, or an argument, capacity or header error.
     * @note On error, output is unchanged. The caller provides synchronization
     * when accessing shared memory; this function operates on local memory.
     */
    shm_ipc_status shm_ipc_encode_header(uint8_t* buffer, size_t buffer_size, const shm_ipc_header* header);

    /**
     * @brief Decode a 14-byte header without validating the payload or CRC.
     * @param[out] header Local result, separate from the input buffer.
     * @param[in] buffer Source bytes in ordinary local memory.
     * @param[in] buffer_size Available source size in bytes.
     * @return SHM_IPC_OK on success, or an argument, capacity or header error.
     * @note On error, output is unchanged. A valid header does not imply a valid
     * packet; use shm_ipc_decode_packet for length and CRC validation.
     */
    shm_ipc_status shm_ipc_decode_header(shm_ipc_header* header, const uint8_t* buffer, size_t buffer_size);

    /**
     * @brief Compute CRC-16/MODBUS.
     * @details Initial value 0xFFFF, reflected polynomial 0xA001, no final XOR.
     * @param[in] data Readable input bytes; NULL is allowed only for zero size.
     * @param[in] data_size Input size in bytes.
     * @return Computed CRC, or 0xFFFF for empty input.
     */
    uint16_t shm_ipc_crc16_modbus(const uint8_t* data, size_t data_size);

    /**
     * @brief Encode a complete packet and append CRC, low byte first.
     * @details CRC covers the entire header, including marker, and payload,
     * excluding padding. Total written size is payload_size + SHM_IPC_PACKET_OVERHEAD.
     * Payload may point to buffer + SHM_IPC_HEADER_SIZE for an in-place update.
     * @param[out] buffer Destination buffer, separate from all input objects.
     * @param[in] buffer_size Available destination size in bytes.
     * @param[in] header Header defining the payload length.
     * @param[in] payload Readable payload; NULL is allowed only for zero length.
     * @return SHM_IPC_OK on success, or an argument, capacity or header error.
     * @note On error, output is unchanged. Shared memory synchronization is
     * the caller's responsibility.
     */
    shm_ipc_status shm_ipc_encode_packet(
        uint8_t* buffer, size_t buffer_size, const shm_ipc_header* header, const uint8_t* payload);

    /**
     * @brief Validate the first complete packet and return a local view.
     * @param[out] packet Result, separate from the input buffer.
     * @param[in] buffer Source bytes; must remain valid while the view is used.
     * @param[in] buffer_size Available size, which may include trailing bytes.
     * @return SHM_IPC_OK on success, or an argument, capacity, header or CRC error.
     * @note On error, output is unchanged. Shared memory synchronization and
     * configured queue payload limits are the caller's responsibility.
     */
    shm_ipc_status shm_ipc_decode_packet(shm_ipc_packet* packet, const uint8_t* buffer, size_t buffer_size);

#ifdef __cplusplus
}
#endif

#endif
