#ifndef _ECL_CAN_UAPI_H
#define _ECL_CAN_UAPI_H

#include <linux/types.h>
#include <linux/ioctl.h>

#define ECL_CAN_MAX_NODES       16
#define ECL_CAN_MAX_SESSIONS    8
#define ECL_CAN_DEFAULT_WINDOW  4
#define ECL_CAN_DEFAULT_TIMEOUT_MS 100
#define ECL_CAN_DEFAULT_MAX_RETRIES 3

struct ecl_can_addr {
    __u8 node;
    __u8 session;
    __u8 reserved[2];
};

struct ecl_can_stats {
    __u64 tx_messages;
    __u64 rx_messages;
    __u64 tx_frames;
    __u64 rx_frames;
    __u64 retries;
    __u64 cts_timeouts;
    __u64 ack_timeouts;
    __u64 nacks;
    __u64 seq_errors;
    __u64 length_errors;
    __u64 dropped;
    __u64 can_tx_errors;
    __u64 bus_off_events;
};

#define ECL_CAN_IOC_MAGIC 'E'
#define ECL_CAN_IOC_SET_CHANNEL _IOW(ECL_CAN_IOC_MAGIC, 0, struct ecl_can_addr)
#define ECL_CAN_IOC_GET_CHANNEL _IOR(ECL_CAN_IOC_MAGIC, 1, struct ecl_can_addr)
#define ECL_CAN_IOC_GET_STATS   _IOR(ECL_CAN_IOC_MAGIC, 2, struct ecl_can_stats)
#define ECL_CAN_IOC_RESET_STATS _IO(ECL_CAN_IOC_MAGIC, 3)
#define ECL_CAN_IOC_SET_TIMEOUT _IOW(ECL_CAN_IOC_MAGIC, 4, unsigned int)
#define ECL_CAN_IOC_SET_WINDOW  _IOW(ECL_CAN_IOC_MAGIC, 5, unsigned int)
#define ECL_CAN_IOC_SET_RETRIES _IOW(ECL_CAN_IOC_MAGIC, 6, unsigned int)

#endif /* _ECL_CAN_UAPI_H */
