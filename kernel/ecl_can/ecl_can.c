#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>

static int __init ecl_can_init(void)
{
    pr_info("ecl_can: hello from RK3568\n");
    return 0;
}

static void __exit ecl_can_exit(void)
{
    pr_info("ecl_can: bye\n");
}

module_init(ecl_can_init);
module_exit(ecl_can_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Healer");
MODULE_DESCRIPTION("ECL-Gateway CAN multi-frame transport");