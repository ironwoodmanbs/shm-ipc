/** @file shm_ipc_region_layout.h
 * @brief Shared byte offsets, also usable by the Linux kernel without libc.
 * @details All integers are little-endian. Each writer owns separate 64-byte
 * lines. A9 initializes the entire region once before advertising it to M4.
 * Live regions must never be reset or freed while the peer can access them.
 */
#ifndef SHM_IPC_REGION_LAYOUT_H
#define SHM_IPC_REGION_LAYOUT_H

#define SHM_IPC_REGION_BYTES (16u * 1024u * 1024u)
#define SHM_IPC_REGION_VERSION 3u
#define SHM_IPC_REGION_MAGIC 0x43504953u
#define SHM_IPC_CACHE_LINE 64u
#define SHM_IPC_REGION_MAGIC_OFFSET 0u
#define SHM_IPC_REGION_VERSION_OFFSET 4u
#define SHM_IPC_REGION_SESSION_OFFSET 8u
#define SHM_IPC_REGION_SIZE_OFFSET 12u
#define SHM_IPC_REGION_SCHEMA_OFFSET 16u
#define SHM_IPC_REGION_SCHEMA_BYTES 64u
#define SHM_IPC_A9_WRITE_OFFSET 128u
#define SHM_IPC_M4_READ_OFFSET 192u
#define SHM_IPC_M4_WRITE_OFFSET 256u
#define SHM_IPC_A9_READ_OFFSET 320u
#define SHM_IPC_A9_CALL_OFFSET 384u
#define SHM_IPC_M4_CALL_OFFSET 448u
#define SHM_IPC_DATA_OFFSET 4096u
#define SHM_IPC_RING_BYTES ((SHM_IPC_REGION_BYTES - SHM_IPC_DATA_OFFSET) / 2u)
#define SHM_IPC_A9_DATA_OFFSET SHM_IPC_DATA_OFFSET
#define SHM_IPC_M4_DATA_OFFSET (SHM_IPC_DATA_OFFSET + SHM_IPC_RING_BYTES)
/* Common limit for every function, message type and direction. Includes the
 * protocol header and CRC; it does not depend on an application's payload. */
#define SHM_IPC_MAX_FRAME_BYTES 65536u

/* Control traffic uses RPMsg; application/diagnostic packet bytes use DDR. */
#define SHM_IPC_CONTROL_CHANNEL "shared-memory-ipc"
#define SHM_IPC_CONTROL_ENDPOINT 31u
#define SHM_IPC_CONTROL_MAGIC 0x434d4853u
#define SHM_IPC_CONTROL_BYTES 24u
#define SHM_IPC_CONTROL_ATTACH 1u
#define SHM_IPC_CONTROL_ACK 2u
#define SHM_IPC_CONTROL_OK 0u
#define SHM_IPC_CONTROL_BAD_REGION 1u
#define SHM_IPC_CONTROL_INCOMPATIBLE 2u
#define SHM_IPC_CONTROL_BUSY 3u

#endif
