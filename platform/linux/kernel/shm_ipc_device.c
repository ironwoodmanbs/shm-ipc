// SPDX-License-Identifier: GPL-2.0-only
/* i.MX6SX DDR allocator and bootstrap channel. No SDMA ownership or /dev/mem.
 * After advertising the allocation, retain it and this module until reboot:
 * a local timeout/disconnect cannot prove that M4 stopped accessing DDR.
 */
#include <linux/module.h>
#include <linux/capability.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/random.h>
#include <linux/rpmsg.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/workqueue.h>
#include "shm_ipc_region_layout.h"
#include "shm_ipc_imx6sx.h"
#include "../shm_ipc_linux_ioctl.h"

static struct platform_device *allocator;
static void *region;
static dma_addr_t region_dma;
static u32 session;
static bool initialized, configured, pinned, ready, disconnected;
static u32 remote_status;
static DEFINE_MUTEX(control_lock);
static DEFINE_SPINLOCK(state_lock);
static atomic_t opened = ATOMIC_INIT(0);
static struct rpmsg_device *remote;

static void set_word(unsigned offset, u32 value)
{
    __le32 word = cpu_to_le32(value);
    memcpy((u8 *)region + offset, &word, sizeof(word));
}

static int receive_control(struct rpmsg_device *rpdev, void *data, int len, void *priv, u32 src)
{
    __le32 words[6];
    unsigned long flags;
    (void)priv;
    if (len != sizeof(words) || src != rpdev->dst)
    {
        return -EINVAL;
    }
    memcpy(words, data, sizeof(words));
    if (le32_to_cpu(words[0]) != SHM_IPC_CONTROL_MAGIC ||
        le32_to_cpu(words[1]) != SHM_IPC_REGION_VERSION ||
        le32_to_cpu(words[2]) != SHM_IPC_CONTROL_ACK ||
        le32_to_cpu(words[3]) != session || le32_to_cpu(words[5]) != 0)
    {
        return -EPROTO;
    }
    spin_lock_irqsave(&state_lock, flags);
    if (pinned && remote == rpdev && !disconnected)
    {
        remote_status = le32_to_cpu(words[4]);
        ready = remote_status == SHM_IPC_CONTROL_OK;
    }
    spin_unlock_irqrestore(&state_lock, flags);
    pr_info("shm_ipc: shared DDR attach status=%u, session=%08x\n",
        le32_to_cpu(words[4]), session);
    return 0;
}

static void advertise_region(struct work_struct *work)
{
    __le32 request[6];
    unsigned long flags;
    struct rpmsg_device *rpdev;
    int result;
    (void)work;
    mutex_lock(&control_lock);
    rpdev = remote;
    if (!initialized || !configured || rpdev == NULL || pinned || !try_module_get(THIS_MODULE))
    {
        mutex_unlock(&control_lock);
        return;
    }
    /* Never advertise during driver registration: registration may still fail
     * after a synchronous probe. Only a successful init enables this worker. */
    spin_lock_irqsave(&state_lock, flags);
    pinned = true;
    spin_unlock_irqrestore(&state_lock, flags);
    request[0] = cpu_to_le32(SHM_IPC_CONTROL_MAGIC);
    request[1] = cpu_to_le32(SHM_IPC_REGION_VERSION);
    request[2] = cpu_to_le32(SHM_IPC_CONTROL_ATTACH);
    request[3] = cpu_to_le32(session);
    request[4] = cpu_to_le32((u32)region_dma);
    request[5] = cpu_to_le32(SHM_IPC_REGION_BYTES);
    dma_wmb();
    result = rpmsg_send(rpdev->ept, request, sizeof(request));
    if (result)
    {
        pr_err("shm_ipc: attach send failed: %d; memory retained until reboot\n", result);
        spin_lock_irqsave(&state_lock, flags);
        disconnected = true;
        spin_unlock_irqrestore(&state_lock, flags);
    }
    mutex_unlock(&control_lock);
}
static DECLARE_WORK(advertise_work, advertise_region);

static int control_probe(struct rpmsg_device *rpdev)
{
    unsigned long flags;
    mutex_lock(&control_lock);
    if (pinned || remote != NULL)
    {
        mutex_unlock(&control_lock);
        return -EBUSY;
    }
    spin_lock_irqsave(&state_lock, flags);
    remote = rpdev;
    disconnected = false;
    spin_unlock_irqrestore(&state_lock, flags);
    if (initialized)
    {
        schedule_work(&advertise_work);
    }
    mutex_unlock(&control_lock);
    return 0;
}

static void control_remove(struct rpmsg_device *rpdev)
{
    unsigned long flags;
    mutex_lock(&control_lock);
    spin_lock_irqsave(&state_lock, flags);
    if (remote == rpdev)
    {
        ready = false;
        disconnected = true;
        remote = NULL;
    }
    spin_unlock_irqrestore(&state_lock, flags);
    mutex_unlock(&control_lock);
    pr_warn("shm_ipc: peer disconnected; allocation retained until reboot\n");
}

static int connection_status(void)
{
    int status;
    unsigned long flags;
    spin_lock_irqsave(&state_lock, flags);
    status = disconnected ? -ENOTCONN : remote_status ? -EPROTO : ready ? 0 : -EAGAIN;
    spin_unlock_irqrestore(&state_lock, flags);
    return status;
}

static int device_open(struct inode *inode, struct file *file)
{
    (void)inode;
    (void)file;
    if (!capable(CAP_SYS_RAWIO))
    {
        return -EPERM;
    }
    if (atomic_cmpxchg(&opened, 0, 1) != 0)
    {
        return -EBUSY;
    }
    return 0;
}

static int device_release(struct inode *inode, struct file *file)
{
    (void)inode;
    (void)file;
    atomic_set(&opened, 0);
    return 0;
}

static ssize_t device_read(struct file *file, char __user *buffer, size_t size, loff_t *position)
{
    char status[160];
    int length;
    (void)file;
    length = scnprintf(status, sizeof(status), "version=%u session=%08x bytes=%u connection=%d pinned_until_reboot=1\n",
        SHM_IPC_REGION_VERSION, session, SHM_IPC_REGION_BYTES, connection_status());
    return simple_read_from_buffer(buffer, size, position, status, length);
}

static int device_mmap(struct file *file, struct vm_area_struct *vma)
{
    int status;
    (void)file;
    mutex_lock(&control_lock);
    status = !configured ? -EAGAIN : disconnected ? -ENOTCONN : 0;
    mutex_unlock(&control_lock);
    if (status) return status;
    if (vma->vm_pgoff != 0 || vma->vm_end - vma->vm_start != SHM_IPC_REGION_BYTES ||
        !(vma->vm_flags & VM_SHARED) || (vma->vm_flags & VM_EXEC))
    {
        return -EINVAL;
    }
    vma->vm_flags &= ~VM_MAYEXEC;
    vma->vm_flags |= VM_DONTEXPAND | VM_DONTDUMP;
    return dma_mmap_coherent(&allocator->dev, vma, region, region_dma, SHM_IPC_REGION_BYTES);
}

static long device_ioctl(struct file *file, unsigned int command, unsigned long arg)
{
    struct shm_ipc_device_config config;
    struct shm_ipc_device_status status;
    unsigned int i;
    int result = 0;
    (void)file;
    if (command == SHM_IPC_GET_STATUS)
    {
        status.abi = SHM_IPC_DEVICE_ABI;
        status.session = session;
        status.region_bytes = SHM_IPC_REGION_BYTES;
        status.connection = connection_status();
        return copy_to_user((void __user *)arg, &status, sizeof(status)) ? -EFAULT : 0;
    }
    if (command != SHM_IPC_CONFIGURE) return -ENOTTY;
    if (copy_from_user(&config, (void __user *)arg, sizeof(config))) return -EFAULT;
    if (config.abi != SHM_IPC_DEVICE_ABI || config.reserved) return -EINVAL;
    for (i = 0; i < sizeof(config.schema); ++i)
        if (!((config.schema[i] >= '0' && config.schema[i] <= '9') ||
              (config.schema[i] >= 'a' && config.schema[i] <= 'f'))) return -EINVAL;
    mutex_lock(&control_lock);
    if (configured)
    {
        if (memcmp((u8 *)region + SHM_IPC_REGION_SCHEMA_OFFSET, config.schema, sizeof(config.schema)))
            result = -EPROTO;
    }
    else
    {
        /* Configure once, before publishing. Never reset live indices or IDs. */
        memcpy((u8 *)region + SHM_IPC_REGION_SCHEMA_OFFSET, config.schema, sizeof(config.schema));
        dma_wmb();
        configured = true;
        if (initialized && remote != NULL) schedule_work(&advertise_work);
    }
    mutex_unlock(&control_lock);
    return result;
}

static const struct file_operations operations = {
    .owner = THIS_MODULE, .open = device_open, .release = device_release,
    .read = device_read, .mmap = device_mmap, .llseek = no_llseek,
    .unlocked_ioctl = device_ioctl,
};
static struct miscdevice device = {
    .minor = MISC_DYNAMIC_MINOR, .name = SHM_IPC_CONTROL_CHANNEL,
    .mode = 0600, .fops = &operations,
};
static const struct rpmsg_device_id channel_ids[] = {
    { .name = SHM_IPC_CONTROL_CHANNEL }, { },
};
MODULE_DEVICE_TABLE(rpmsg, channel_ids);
static struct rpmsg_driver channel_driver = {
    .drv = { .name = "shm_ipc_bootstrap" }, .id_table = channel_ids,
    .probe = control_probe, .callback = receive_control, .remove = control_remove,
};

static int __init device_init(void)
{
    u64 end;
    int status;
    if (!of_machine_is_compatible("fsl,imx6sx"))
    {
        return -ENODEV;
    }
    allocator = platform_device_register_simple("shm-ipc-memory", -1, NULL, 0);
    if (IS_ERR(allocator))
    {
        return PTR_ERR(allocator);
    }
    status = dma_coerce_mask_and_coherent(&allocator->dev, DMA_BIT_MASK(32));
    if (status)
    {
        goto unregister_allocator;
    }
    region = dma_alloc_coherent(&allocator->dev, SHM_IPC_REGION_BYTES, &region_dma, GFP_KERNEL);
    if (!region)
    {
        status = -ENOMEM;
        goto unregister_allocator;
    }
    end = (u64)region_dma + SHM_IPC_REGION_BYTES;
    if (region_dma < SHM_IPC_DDR_FIRST || end > SHM_IPC_DDR_END ||
        !(end <= SHM_IPC_RESERVED_FIRST || region_dma >= SHM_IPC_RESERVED_END))
    {
        status = -ERANGE;
        goto free_region;
    }
    do
    {
        get_random_bytes(&session, sizeof(session));
    } while (!session);
    memset(region, 0, SHM_IPC_REGION_BYTES);
    set_word(SHM_IPC_REGION_MAGIC_OFFSET, SHM_IPC_REGION_MAGIC);
    set_word(SHM_IPC_REGION_VERSION_OFFSET, SHM_IPC_REGION_VERSION);
    set_word(SHM_IPC_REGION_SESSION_OFFSET, session);
    set_word(SHM_IPC_REGION_SIZE_OFFSET, SHM_IPC_REGION_BYTES);
    dma_wmb();
    status = misc_register(&device);
    if (status)
    {
        goto free_region;
    }
    status = register_rpmsg_driver(&channel_driver);
    if (status)
    {
        misc_deregister(&device);
        goto free_region;
    }
    mutex_lock(&control_lock);
    initialized = true;
    if (remote != NULL)
    {
        schedule_work(&advertise_work);
    }
    mutex_unlock(&control_lock);
    pr_info("shm_ipc: %u coherent bytes at %pad; waiting for M4; SDMA unchanged\n",
        SHM_IPC_REGION_BYTES, &region_dma);
    return 0;
free_region:
    dma_free_coherent(&allocator->dev, SHM_IPC_REGION_BYTES, region, region_dma);
unregister_allocator:
    platform_device_unregister(allocator);
    return status;
}

static void __exit device_exit(void)
{
    /* Once advertised, the permanent module reference prevents normal unload.
     * Before that point cancel a queued worker before releasing the allocation. */
    cancel_work_sync(&advertise_work);
    unregister_rpmsg_driver(&channel_driver);
    misc_deregister(&device);
    dma_free_coherent(&allocator->dev, SHM_IPC_REGION_BYTES, region, region_dma);
    platform_device_unregister(allocator);
}
module_init(device_init);
module_exit(device_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("i.MX6SX A9/M4 shared DDR queues, coherent mmap and RPMsg bootstrap");
