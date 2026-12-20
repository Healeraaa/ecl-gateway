#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/poll.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/netdevice.h>
#include <linux/notifier.h>
#include <linux/if_arp.h>
#include <linux/skbuff.h>
#include <linux/can.h>
#include <linux/can/core.h>
#include <linux/atomic.h>
#include <linux/rcupdate.h>
#include <net/net_namespace.h>
#include <linux/moduleparam.h>

#include "ecl_can_uapi.h"

#define ECL_CAN_RX_QUEUE_SIZE 256
#define ECL_CAN_FILTER_CAN_ID 0x600
#define ECL_CAN_FILTER_CAN_MASK 0x700

struct ecl_can_channel
{
    u8 node;
    u8 session;
    unsigned int window;
    unsigned int timeout_ms;
    unsigned int max_retries;
    u64 queue_dropped_base;
    struct ecl_can_stats stats;
    struct list_head list;
};

struct ecl_can_rx_queue
{
    struct can_frame frames[ECL_CAN_RX_QUEUE_SIZE];
    unsigned int head;
    unsigned int tail;
    unsigned int count;
    spinlock_t lock;
};

static LIST_HEAD(ecl_can_channels);
static DEFINE_MUTEX(ecl_can_channels_lock);

static struct ecl_can_rx_queue ecl_can_rxq;
static struct work_struct ecl_can_rx_work;
static struct workqueue_struct *ecl_can_rx_wq;
static atomic64_t ecl_can_rx_dropped = ATOMIC64_INIT(0);

static struct net_device *ecl_can_netdev;
static bool ecl_can_rx_registered;
static DEFINE_MUTEX(ecl_can_netdev_lock);

static char *ifname = "can0";
module_param(ifname, charp, 0444);
MODULE_PARM_DESC(ifname, "CAN interface name");

static bool ecl_can_rxq_dequeue(struct can_frame *frame)
{
    unsigned long flags;
    bool found = false;

    spin_lock_irqsave(&ecl_can_rxq.lock, flags);
    if (ecl_can_rxq.count)
    {
        *frame = ecl_can_rxq.frames[ecl_can_rxq.head];
        ecl_can_rxq.head = (ecl_can_rxq.head + 1) % ECL_CAN_RX_QUEUE_SIZE;
        ecl_can_rxq.count--;
        found = true;
    }
    spin_unlock_irqrestore(&ecl_can_rxq.lock, flags);

    return found;
}

static void ecl_can_process_frame(const struct can_frame *frame)
{
    struct ecl_can_channel *channel;
    u8 node;
    u8 session;

    if (frame->can_id & (CAN_EFF_FLAG | CAN_RTR_FLAG | CAN_ERR_FLAG))
        return;

    if ((frame->can_id & ECL_CAN_FILTER_CAN_MASK) != ECL_CAN_FILTER_CAN_ID)
        return;

    if (!(frame->can_id & 0x01))
        return;

    node = (frame->can_id >> 4) & 0x0F;
    session = (frame->can_id >> 1) & 0x07;

    mutex_lock(&ecl_can_channels_lock);
    list_for_each_entry(channel, &ecl_can_channels, list)
    {
        if (channel->node != node || channel->session != session)
            continue;

        if (frame->can_dlc != 8)
        {
            channel->stats.length_errors++;
            continue;
        }

        channel->stats.rx_frames++;
    }
    mutex_unlock(&ecl_can_channels_lock);
}

static void ecl_can_rx_work_handler(struct work_struct *work)
{
    struct can_frame frame;

    while (ecl_can_rxq_dequeue(&frame))
        ecl_can_process_frame(&frame);
}

static void ecl_can_rx_handler(struct sk_buff *skb, void *data)
{
    struct can_frame frame;
    unsigned long flags;
    bool enqueued = false;

    if (!skb || skb->len != sizeof(frame))
        return;

    memcpy(&frame, skb->data, sizeof(frame));

    spin_lock_irqsave(&ecl_can_rxq.lock, flags);
    if (ecl_can_rxq.count < ECL_CAN_RX_QUEUE_SIZE)
    {
        ecl_can_rxq.frames[ecl_can_rxq.tail] = frame;
        ecl_can_rxq.tail = (ecl_can_rxq.tail + 1) % ECL_CAN_RX_QUEUE_SIZE;
        ecl_can_rxq.count++;
        enqueued = true;
    }
    spin_unlock_irqrestore(&ecl_can_rxq.lock, flags);

    if (!enqueued)
    {
        atomic64_inc(&ecl_can_rx_dropped);
        pr_warn_ratelimited("ecl_can: receive queue full, frame dropped\n");
    }

    queue_work(ecl_can_rx_wq, &ecl_can_rx_work);
}

static int ecl_can_attach(struct net_device *dev)
{
    int err;

    if (ecl_can_netdev)
        return -EBUSY;

    if (dev->type != ARPHRD_CAN)
        return -ENODEV;

    if (!netif_running(dev))
        return -ENETDOWN;

    err = can_rx_register(dev_net(dev), dev, ECL_CAN_FILTER_CAN_ID,
                          ECL_CAN_FILTER_CAN_MASK, ecl_can_rx_handler, NULL,
                          "ecl_can", NULL);
    if (err)
    {
        pr_err("ecl_can: can_rx_register failed for %s: %d\n",
               dev->name, err);
        return err;
    }

    ecl_can_rx_registered = true;
    ecl_can_netdev = dev;
    pr_info("ecl_can: attached to %s\n", dev->name);
    return 0;
}

static void ecl_can_detach(void)
{
    struct net_device *dev = ecl_can_netdev;

    if (!dev)
        return;

    if (ecl_can_rx_registered)
    {
        can_rx_unregister(dev_net(dev), dev, ECL_CAN_FILTER_CAN_ID,
                          ECL_CAN_FILTER_CAN_MASK, ecl_can_rx_handler, NULL);
        ecl_can_rx_registered = false;
    }

    pr_info("ecl_can: detached from %s\n", dev->name);
    dev_put(dev);
    ecl_can_netdev = NULL;
}

static int ecl_can_attach_by_name(void)
{
    struct net_device *dev;
    int err;

    if (ecl_can_netdev)
        return 0;

    dev = dev_get_by_name(&init_net, ifname);
    if (!dev)
    {
        pr_info("ecl_can: CAN interface %s not found yet\n", ifname);
        return -ENODEV;
    }

    if (dev->type != ARPHRD_CAN)
    {
        pr_err("ecl_can: %s is not a CAN interface\n", ifname);
        dev_put(dev);
        return -EINVAL;
    }

    if (!netif_running(dev))
    {
        pr_info("ecl_can: %s is not up yet\n", ifname);
        dev_put(dev);
        return -ENETDOWN;
    }

    err = ecl_can_attach(dev);
    if (err)
        dev_put(dev);

    return err;
}

static void ecl_can_try_attach_event(struct net_device *dev)
{
    if (!ecl_can_netdev && !strcmp(dev->name, ifname) && netif_running(dev))
    {
        dev_hold(dev);
        if (ecl_can_attach(dev))
            dev_put(dev);
    }
}

static int ecl_can_netdev_event(struct notifier_block *nb,
                                unsigned long event, void *ptr)
{
    struct net_device *dev = netdev_notifier_info_to_dev(ptr);
    struct net_device *tracked;

    if (!dev || dev->type != ARPHRD_CAN)
        return NOTIFY_DONE;

    if (!net_eq(dev_net(dev), &init_net))
        return NOTIFY_DONE;

    if (event != NETDEV_UP && event != NETDEV_DOWN &&
        event != NETDEV_CHANGE && event != NETDEV_UNREGISTER)
        return NOTIFY_DONE;

    mutex_lock(&ecl_can_netdev_lock);
    tracked = ecl_can_netdev;

    switch (event)
    {
    case NETDEV_UP:
        if (tracked == dev)
            break;
        ecl_can_try_attach_event(dev);
        break;

    case NETDEV_CHANGE:
        if (tracked == dev)
        {
            if (!netif_running(dev))
                ecl_can_detach();
        }
        else
        {
            ecl_can_try_attach_event(dev);
        }
        break;

    case NETDEV_DOWN:
        if (tracked == dev)
            ecl_can_detach();
        break;

    case NETDEV_UNREGISTER:
        if (tracked == dev)
            ecl_can_detach();
        break;
    }

    mutex_unlock(&ecl_can_netdev_lock);
    return NOTIFY_DONE;
}

static struct notifier_block ecl_can_netdev_nb = {
    .notifier_call = ecl_can_netdev_event,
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
    channel->queue_dropped_base = (u64)atomic64_read(&ecl_can_rx_dropped);

    file->private_data = channel;

    ret = nonseekable_open(inode, file);
    if (ret)
    {
        file->private_data = NULL;
        kfree(channel);
        return ret;
    }

    INIT_LIST_HEAD(&channel->list);
    mutex_lock(&ecl_can_channels_lock);
    list_add_tail(&channel->list, &ecl_can_channels);
    mutex_unlock(&ecl_can_channels_lock);

    return 0;
}

static int ecl_can_release(struct inode *inode, struct file *file)
{
    struct ecl_can_channel *channel = file->private_data;

    if (channel)
    {
        mutex_lock(&ecl_can_channels_lock);
        list_del(&channel->list);
        mutex_unlock(&ecl_can_channels_lock);
        kfree(channel);
    }

    file->private_data = NULL;
    return 0;
}

static ssize_t ecl_can_read(struct file *file, char __user *buf,
                            size_t count, loff_t *ppos)
{
    return -EAGAIN;
}

static ssize_t ecl_can_write(struct file *file, const char __user *buf,
                             size_t count, loff_t *ppos)
{
    return -EAGAIN;
}

static __poll_t ecl_can_poll(struct file *file, poll_table *wait)
{
    return 0;
}

static long ecl_can_ioctl(struct file *file, unsigned int cmd,
                          unsigned long arg)
{
    struct ecl_can_channel *channel = file->private_data;
    struct ecl_can_addr addr;
    struct ecl_can_stats stats;
    unsigned int value;

    if (!channel)
        return -EINVAL;

    switch (cmd)
    {
    case ECL_CAN_IOC_SET_CHANNEL:
        if (copy_from_user(&addr, (void __user *)arg, sizeof(addr)))
            return -EFAULT;
        if (addr.node >= ECL_CAN_MAX_NODES || addr.session >= ECL_CAN_MAX_SESSIONS)
            return -EINVAL;
        mutex_lock(&ecl_can_channels_lock);
        channel->node = addr.node;
        channel->session = addr.session;
        mutex_unlock(&ecl_can_channels_lock);
        return 0;

    case ECL_CAN_IOC_GET_CHANNEL:
        memset(&addr, 0, sizeof(addr));
        mutex_lock(&ecl_can_channels_lock);
        addr.node = channel->node;
        addr.session = channel->session;
        mutex_unlock(&ecl_can_channels_lock);
        if (copy_to_user((void __user *)arg, &addr, sizeof(addr)))
            return -EFAULT;
        return 0;

    case ECL_CAN_IOC_GET_STATS:
        mutex_lock(&ecl_can_channels_lock);
        stats = channel->stats;
        stats.dropped += (u64)atomic64_read(&ecl_can_rx_dropped) -
                         channel->queue_dropped_base;
        mutex_unlock(&ecl_can_channels_lock);
        if (copy_to_user((void __user *)arg, &stats, sizeof(stats)))
            return -EFAULT;
        return 0;

    case ECL_CAN_IOC_RESET_STATS:
        mutex_lock(&ecl_can_channels_lock);
        memset(&channel->stats, 0, sizeof(channel->stats));
        channel->queue_dropped_base = (u64)atomic64_read(&ecl_can_rx_dropped);
        mutex_unlock(&ecl_can_channels_lock);
        return 0;

    case ECL_CAN_IOC_SET_TIMEOUT:
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))
            return -EFAULT;
        if (!value)
            return -EINVAL;
        mutex_lock(&ecl_can_channels_lock);
        channel->timeout_ms = value;
        mutex_unlock(&ecl_can_channels_lock);
        return 0;

    case ECL_CAN_IOC_SET_WINDOW:
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))
            return -EFAULT;
        if (value < 1 || value > 8)
            return -EINVAL;
        mutex_lock(&ecl_can_channels_lock);
        channel->window = value;
        mutex_unlock(&ecl_can_channels_lock);
        return 0;

    case ECL_CAN_IOC_SET_RETRIES:
        if (copy_from_user(&value, (void __user *)arg, sizeof(value)))
            return -EFAULT;
        if (value > 255)
            return -EINVAL;
        mutex_lock(&ecl_can_channels_lock);
        channel->max_retries = value;
        mutex_unlock(&ecl_can_channels_lock);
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

    spin_lock_init(&ecl_can_rxq.lock);
    INIT_WORK(&ecl_can_rx_work, ecl_can_rx_work_handler);

    ecl_can_rx_wq = create_singlethread_workqueue("ecl_can");
    if (!ecl_can_rx_wq)
        return -ENOMEM;

    ret = misc_register(&ecl_can_misc);
    if (ret)
    {
        pr_err("ecl_can: failed to register misc device: %d\n", ret);
        goto err_destroy_wq;
    }

    ret = register_netdevice_notifier(&ecl_can_netdev_nb);
    if (ret)
    {
        pr_err("ecl_can: failed to register netdevice notifier: %d\n", ret);
        goto err_misc;
    }

    mutex_lock(&ecl_can_netdev_lock);
    ret = ecl_can_attach_by_name();
    mutex_unlock(&ecl_can_netdev_lock);
    if (ret == -ENODEV || ret == -ENETDOWN)
        pr_info("ecl_can: loaded, /dev/ecl_can ready, waiting for %s up\n",
                ifname);
    else if (ret)
        pr_err("ecl_can: loaded, /dev/ecl_can ready, attach failed: %d\n", ret);
    else
        pr_info("ecl_can: loaded, /dev/ecl_can ready\n");

    return 0;

err_misc:
    misc_deregister(&ecl_can_misc);
err_destroy_wq:
    destroy_workqueue(ecl_can_rx_wq);
    return ret;
}

static void __exit ecl_can_exit(void)
{
    misc_deregister(&ecl_can_misc);
    unregister_netdevice_notifier(&ecl_can_netdev_nb);

    mutex_lock(&ecl_can_netdev_lock);
    ecl_can_detach();
    mutex_unlock(&ecl_can_netdev_lock);

    rcu_barrier();
    flush_workqueue(ecl_can_rx_wq);
    destroy_workqueue(ecl_can_rx_wq);

    pr_info("ecl_can: unloaded\n");
}

module_init(ecl_can_init);
module_exit(ecl_can_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Healer");
MODULE_DESCRIPTION("ECL-Gateway CAN multi-frame transport");
