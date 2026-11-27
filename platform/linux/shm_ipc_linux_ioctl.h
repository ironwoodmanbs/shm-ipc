/* Stable kernel/userspace ABI, independent of any application IDL. */
#ifndef SHM_IPC_LINUX_IOCTL_H
#define SHM_IPC_LINUX_IOCTL_H
#include <linux/ioctl.h>
#include <linux/types.h>
#define SHM_IPC_DEVICE_ABI 1u
struct shm_ipc_device_config
{
    __u32 abi;
    __u32 reserved;
    char schema[64];
};
struct shm_ipc_device_status
{
    __u32 abi;
    __u32 session;
    __u32 region_bytes;
    __s32 connection;
};
#define SHM_IPC_CONFIGURE _IOW('S', 1, struct shm_ipc_device_config)
#define SHM_IPC_GET_STATUS _IOR('S', 2, struct shm_ipc_device_status)
#endif
