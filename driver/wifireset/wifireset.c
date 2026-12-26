// insmod wifireset.ko on=0|1 : the Radxa Wi-Fi chip off or on (line wifi_chip_en, GPIO 385); the module leaves by itself
#include <linux/module.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio.h>
static int on = 1;
module_param(on, int, 0);
static int __init wr_init(void)
{
	struct gpio_desc *d = gpio_to_desc(385);

	if (!d)
		return -ENODEV;
	gpiod_set_raw_value_cansleep(d, on);
	return -EAGAIN;	/* nothing to keep loaded */
}
module_init(wr_init);
MODULE_LICENSE("GPL");
