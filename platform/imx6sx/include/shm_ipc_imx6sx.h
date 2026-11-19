/** @file shm_ipc_imx6sx.h
 * @brief i.MX6SX identity-mapped DDR window for the reference platform adapter.
 * @details These defaults belong to this platform, not the portable queue core.
 * Other memory maps require a platform port and agreement between both peers.
 */
#ifndef SHM_IPC_IMX6SX_H
#define SHM_IPC_IMX6SX_H

#define SHM_IPC_DDR_FIRST 0x80000000u
#define SHM_IPC_DDR_END 0xbfff0000u
#define SHM_IPC_RESERVED_FIRST 0x9ff00000u
#define SHM_IPC_RESERVED_END 0xa0300000u

#endif
