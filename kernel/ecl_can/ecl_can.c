#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>

#include "ecl_can_uapi.h"

static char *ifname = "can0";
module_param(ifname, charp, 0444);
MODULE_PARM_DESC(ifname, "CAN interface name");

struct ecl_can_channel {
    u8 node;
    u8 session;
    unsigned int window;
    unsigned int timeout_ms;
    unsigned int max_retries;
    struct ecl_can_stats stats;
};

static int ecl_can_open(struct inode *inode, struct file *file)
{
    struct ecl_can_channel *channel;
    int ret;

    channel = kzalloc(sizeof(*channel), GFP_KERNEL);
    if (!channel)
        return -ENOMEM;

    channel->node = 0;
    channel->session = 0;
    channel->window = ECL_CAN_DEFAULT_WINDOW;
    channel->timeout_ms = ECL_CAN_DEFAULT_TIMEOUT_MS;
    channel->max_retries = ECL_CAN_DEFAULT_MAX_RETRIES;

    file->private_data = channel;

    ret = nonseekable_open(inode, file);
    if (ret) {
        file->private_data = NULL;
        kfree(channel);
        return ret;
    }

    return 0;
}

static int ecl_can_release(struct inode *inode, struct file *file)
{
    kfree(file->private_data);
    file->private_data = NULL;
    return 0;
}

static ssize_t ecl_can_read(struct file *file, char __user *buf,
                            size_t count, loff_t *ppos)
{
    /* The CAN receive/reassembly path will be added in step 4.2/5.3. */
    return -EAGAIN;
}

static ssize_t ecl_can_write(struct file *file, const char __user *buf,
                             size_t count, loff_t *ppos)
{
    /* The CAN transmit state machine will be added in step 4.2/5.2. */
    return -EAGAIN;
}

static __poll_t ecl_can_poll(struct file *file, poll_table *wait)
{
    /* The read/write queues are connected in the CAN transport steps. */
    return 0;
}

static long ecl_can_ioctl(struct file *file, unsigned int cmd,
                          unsigned long arg)
{
    struct ecl_can_channel *channel = file->private_data;
    struct ecl_can_addr addr;
    unsigned int value;

    if (!channel)
        return -EINVAL;

    switch (cmd) {
    case ECL_CAN_IOC_SET_CHANNEL:
        if (copy_from_user(&addr, (void __user *)arg, sizeof(addr)))
            return -EFAULT;
        if (addr.node >= ECL_CAN_MAX_NODES ||
            addr.session >= ECL_CAN_MAX_SESSIONS)
            return -EINVAL;
        channel->node = addr.node;
        channel->session = addr.session;
        return 0;

    case ECL_CAN_IOC_GET_CHANNEL:
        memset(&addr, 0, sizeof(addr));
        addr.node = channel->node;
        addr.session = channel->session;
        if (copy_to_user((void __user *)arg, &addr, sizeof(addr)))
            return -EFAULT;
        return 0;

    case ECL_CAN_IOC_GET_STATS:
        if (copy_to_user((void __user *)arg, &channel->stats,
                         sizeof(channel->stats)))
            return -EFAULT;
        return 0;

    case ECL_CAN_IOC_RESET_STATS:
        memset(&channel->stats, 0, sizeof(channel->stats));
        return 0;

    case ECL_CAN_IOC_SET_TIMEOUT:
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))
            return -EFAULT;
        if (!value)
            return -EINVAL;
        channel->timeout_ms = value;
        return 0;

    case ECL_CAN_IOC_SET_WINDOW:
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))
            return -EFAULT;
        if (value < 1 || value > 8)
            return -EINVAL;
        channel->window = value;
        return 0;

    case ECL_CAN_IOC_SET_RETRIES:
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))
            return -EFAULT;
        if (value > 255)
            return -EINVAL;
        channel->max_retries = value;
        return 0;

    default:
        return -ENOTTY;
    }
}

static const struct file_operations ecl_can_fops = {
    .owner = THIS_MODULE,
    .open = ecl_can_open,
    .release = ecl_can_release,
    .read = ecl_can_read,
    .write = ecl_can_write,
    .poll = ecl_can_poll,
    .unlocked_ioctl = ecl_can_ioctl,
    .llseek = no_llseek,
};

static struct miscdevice ecl_can_misc = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "ecl_can",
    .fops = &ecl_can_fops,
    .mode = 0660,
};

static int __init ecl_can_init(void)
{
    int ret;

    if (!ifname || !ifname[0])
        return -EINVAL;

    ret = misc_register(&ecl_can_misc);
    if (ret) {
        pr_err("ecl_can: failed to register misc device: %d\n", ret);
        return ret;
    }

    pr_info("ecl_can: loaded, /dev/ecl_can ready (ifname=%s)\n", ifname);
    return 0;
}

static void __exit ecl_can_exit(void)
{
    misc_deregister(&ecl_can_misc);
    pr_info("ecl_can: unloaded\n");
}

module_init(ecl_can_init);
module_exit(ecl_can_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Healer");
MODULE_DESCRIPTION("ECL-Gateway CAN multi-frame transport");
