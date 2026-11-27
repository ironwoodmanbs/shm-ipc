/**
 * @file shm_ipc_protocol.c
 * @brief Common A9/M4 packet serialization and CRC-16/MODBUS implementation.
 */
#include "shm_ipc_protocol.h"

#include <string.h>

/** @brief Check the message type and reserved flags. */
static int valid_header(const shm_ipc_header* header)
{
    return (header->type == SHM_IPC_REQUEST || header->type == SHM_IPC_RESPONSE || header->type == SHM_IPC_EVENT)
        && (header->flags == 0 ||
            (header->type == SHM_IPC_RESPONSE && header->flags == SHM_IPC_RESPONSE_ERROR &&
                header->payload_size == 2));
}

/** @brief Store a 16-bit integer in little-endian order. */
static void put_u16(uint8_t* buffer, uint16_t value)
{
    buffer[0] = (uint8_t)value;
    buffer[1] = (uint8_t)(value >> 8);
}

/** @brief Store a 32-bit integer in little-endian order. */
static void put_u32(uint8_t* buffer, uint32_t value)
{
    buffer[0] = (uint8_t)value;
    buffer[1] = (uint8_t)(value >> 8);
    buffer[2] = (uint8_t)(value >> 16);
    buffer[3] = (uint8_t)(value >> 24);
}

/** @brief Read a 16-bit integer in little-endian order. */
static uint16_t get_u16(const uint8_t* buffer) { return (uint16_t)((uint16_t)buffer[0] | ((uint16_t)buffer[1] << 8)); }

/** @brief Read a 32-bit integer in little-endian order. */
static uint32_t get_u32(const uint8_t* buffer)
{
    return (uint32_t)buffer[0] | ((uint32_t)buffer[1] << 8) | ((uint32_t)buffer[2] << 16) | ((uint32_t)buffer[3] << 24);
}

shm_ipc_status shm_ipc_encode_header(uint8_t* buffer, size_t buffer_size, const shm_ipc_header* header)
{
    if (buffer == NULL || header == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    if (buffer_size < SHM_IPC_HEADER_SIZE)
    {
        return SHM_IPC_SHORT_BUFFER;
    }
    if (!valid_header(header))
    {
        return SHM_IPC_INVALID_HEADER;
    }

    buffer[0] = SHM_IPC_MARKER_FIRST;
    buffer[1] = SHM_IPC_MARKER_SECOND;
    buffer[2] = header->type;
    buffer[3] = header->flags;
    put_u16(buffer + 4, header->function_id);
    put_u32(buffer + 6, header->call_id);
    put_u32(buffer + 10, header->payload_size);
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_decode_header(shm_ipc_header* header, const uint8_t* buffer, size_t buffer_size)
{
    shm_ipc_header decoded;

    if (header == NULL || buffer == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    if (buffer_size < SHM_IPC_HEADER_SIZE)
    {
        return SHM_IPC_SHORT_BUFFER;
    }
    if (buffer[0] != SHM_IPC_MARKER_FIRST || buffer[1] != SHM_IPC_MARKER_SECOND)
    {
        return SHM_IPC_INVALID_HEADER;
    }

    decoded.type = buffer[2];
    decoded.flags = buffer[3];
    decoded.function_id = get_u16(buffer + 4);
    decoded.call_id = get_u32(buffer + 6);
    decoded.payload_size = get_u32(buffer + 10);
    if (!valid_header(&decoded))
    {
        return SHM_IPC_INVALID_HEADER;
    }

    *header = decoded;
    return SHM_IPC_OK;
}

uint16_t shm_ipc_crc16_modbus(const uint8_t* data, size_t data_size)
{
    uint16_t crc = 0xFFFFu;
    size_t index;
    unsigned int bit;

    for (index = 0; index < data_size; ++index)
    {
        crc ^= data[index];
        for (bit = 0; bit < 8; ++bit)
        {
            if (crc & 1u)
            {
                crc = (uint16_t)((crc >> 1) ^ 0xA001u);
            }
            else
            {
                crc = (uint16_t)(crc >> 1);
            }
        }
    }
    return crc;
}

shm_ipc_status shm_ipc_encode_packet(
    uint8_t* buffer, size_t buffer_size, const shm_ipc_header* header, const uint8_t* payload)
{
    size_t crc_offset;

    if (buffer == NULL || header == NULL || (header->payload_size != 0 && payload == NULL))
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    /** @note Subtract overhead before comparing to avoid size_t overflow on M4. */
    if (buffer_size < SHM_IPC_PACKET_OVERHEAD || header->payload_size > buffer_size - SHM_IPC_PACKET_OVERHEAD)
    {
        return SHM_IPC_SHORT_BUFFER;
    }
    if (!valid_header(header))
    {
        return SHM_IPC_INVALID_HEADER;
    }

    (void)shm_ipc_encode_header(buffer, buffer_size, header);
    if (header->payload_size != 0 && payload != buffer + SHM_IPC_HEADER_SIZE)
    {
        memcpy(buffer + SHM_IPC_HEADER_SIZE, payload, header->payload_size);
    }
    crc_offset = SHM_IPC_HEADER_SIZE + (size_t)header->payload_size;
    put_u16(buffer + crc_offset, shm_ipc_crc16_modbus(buffer, crc_offset));
    return SHM_IPC_OK;
}

shm_ipc_status shm_ipc_decode_packet(shm_ipc_packet* packet, const uint8_t* buffer, size_t buffer_size)
{
    shm_ipc_packet decoded;
    shm_ipc_status status;
    size_t crc_offset;

    if (packet == NULL || buffer == NULL)
    {
        return SHM_IPC_INVALID_ARGUMENT;
    }
    status = shm_ipc_decode_header(&decoded.header, buffer, buffer_size);
    if (status != SHM_IPC_OK)
    {
        return status;
    }
    if (buffer_size < SHM_IPC_PACKET_OVERHEAD || decoded.header.payload_size > buffer_size - SHM_IPC_PACKET_OVERHEAD)
    {
        return SHM_IPC_SHORT_BUFFER;
    }

    crc_offset = SHM_IPC_HEADER_SIZE + (size_t)decoded.header.payload_size;
    decoded.crc = get_u16(buffer + crc_offset);
    if (decoded.crc != shm_ipc_crc16_modbus(buffer, crc_offset))
    {
        return SHM_IPC_CRC_MISMATCH;
    }

    decoded.payload = buffer + SHM_IPC_HEADER_SIZE;
    *packet = decoded;
    return SHM_IPC_OK;
}
