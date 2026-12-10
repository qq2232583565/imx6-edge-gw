#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/gpio.h>
#include <linux/mutex.h>
#include <linux/string.h>

#define ALARM_DEV_NAME "gpio_alarm"
#define ALARM_CMD_MAX  32

struct alarm_pin {
	int gpio;
	int active_low;
	int state; /* 0 = OFF, 1 = ON */
};

struct gpio_alarm_dev {
	struct alarm_pin led;
	struct alarm_pin beep;
	struct mutex lock;
};

static struct gpio_alarm_dev g_alarm;

/* 将逻辑状态 (1=开, 0=关) 结合设备树极性转换成物理高低电平 */
static void alarm_pin_apply(struct alarm_pin *pin, int on)
{
	int level;

	pin->state = on ? 1 : 0;
	level = pin->active_low ? !pin->state : pin->state;
	gpio_set_value(pin->gpio, level);
}

/* 从设备树路径解析 GPIO 编号、有效极性并申请为输出（默认关闭） */
static int alarm_pin_init_from_dt(const char *dt_path, const char *label,
				  struct alarm_pin *pin)
{
	struct device_node *np;
	enum of_gpio_flags flags;
	int init_level;
	int ret;

	np = of_find_node_by_path(dt_path);
	if (!np) {
		pr_err("[%s] DT node not found: %s\n", ALARM_DEV_NAME, dt_path);
		return -ENODEV;
	}

	pin->gpio = of_get_named_gpio_flags(np, "gpios", 0, &flags);
	of_node_put(np);

	if (!gpio_is_valid(pin->gpio)) {
		pr_err("[%s] invalid gpio in %s (%d)\n", ALARM_DEV_NAME, dt_path,
		       pin->gpio);
		return -EINVAL;
	}

	pin->active_low = (flags & OF_GPIO_ACTIVE_LOW) ? 1 : 0;
	pin->state = 0;
	init_level = pin->active_low ? 1 : 0; /* 默认物理电平保持关闭 */

	ret = gpio_request(pin->gpio, label);
	if (ret) {
		pr_err("[%s] gpio_request(%d, %s) failed: %d (hint: unbind leds-gpio?)\n",
		       ALARM_DEV_NAME, pin->gpio, label, ret);
		return ret;
	}

	ret = gpio_direction_output(pin->gpio, init_level);
	if (ret) {
		gpio_free(pin->gpio);
		return ret;
	}

	return 0;
}

static ssize_t gpio_alarm_read(struct file *filp, char __user *buf,
			       size_t count, loff_t *ppos)
{
	char kbuf[32];
	int len;

	if (mutex_lock_interruptible(&g_alarm.lock))
		return -ERESTARTSYS;

	len = snprintf(kbuf, sizeof(kbuf), "led=%d beep=%d\n",
		       g_alarm.led.state, g_alarm.beep.state);
	mutex_unlock(&g_alarm.lock);

	return simple_read_from_buffer(buf, count, ppos, kbuf, len);
}

static ssize_t gpio_alarm_write(struct file *filp, const char __user *buf,
				size_t count, loff_t *ppos)
{
	char kbuf[ALARM_CMD_MAX];
	char *cmd;
	int ret = 0;

	if (count == 0 || count >= sizeof(kbuf))
		return -EINVAL;

	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = '\0';

	cmd = strim(kbuf); /* 去除首尾空白和 echo 带来的换行符 */

	if (mutex_lock_interruptible(&g_alarm.lock))
		return -ERESTARTSYS;

	if (strcmp(cmd, "led 1") == 0) {
		alarm_pin_apply(&g_alarm.led, 1);
	} else if (strcmp(cmd, "led 0") == 0) {
		alarm_pin_apply(&g_alarm.led, 0);
	} else if (strcmp(cmd, "beep 1") == 0) {
		alarm_pin_apply(&g_alarm.beep, 1);
	} else if (strcmp(cmd, "beep 0") == 0) {
		alarm_pin_apply(&g_alarm.beep, 0);
	} else if (strcmp(cmd, "all 0") == 0) {
		alarm_pin_apply(&g_alarm.led, 0);
		alarm_pin_apply(&g_alarm.beep, 0);
	} else {
		ret = -EINVAL;
	}

	mutex_unlock(&g_alarm.lock);
	return ret < 0 ? ret : count;
}

static const struct file_operations gpio_alarm_fops = {
	.owner = THIS_MODULE,
	.read  = gpio_alarm_read,
	.write = gpio_alarm_write,
};

static struct miscdevice gpio_alarm_miscdev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name  = ALARM_DEV_NAME,
	.fops  = &gpio_alarm_fops,
};

static int __init gpio_alarm_init(void)
{
	int ret;

	mutex_init(&g_alarm.lock);

	ret = alarm_pin_init_from_dt("/leds/led1", "gw_alarm_led", &g_alarm.led);
	if (ret)
		return ret;

	ret = alarm_pin_init_from_dt("/leds/beep", "gw_alarm_beep", &g_alarm.beep);
	if (ret)
		goto err_free_led;

	ret = misc_register(&gpio_alarm_miscdev);
	if (ret) {
		pr_err("[%s] misc_register failed: %d\n", ALARM_DEV_NAME, ret);
		goto err_free_beep;
	}

	pr_info("[%s] loaded: led=gpio-%d(low=%d) beep=gpio-%d(low=%d)\n",
		ALARM_DEV_NAME, g_alarm.led.gpio, g_alarm.led.active_low,
		g_alarm.beep.gpio, g_alarm.beep.active_low);
	return 0;

err_free_beep:
	gpio_free(g_alarm.beep.gpio);
err_free_led:
	gpio_free(g_alarm.led.gpio);
	return ret;
}

static void __exit gpio_alarm_exit(void)
{
	misc_deregister(&gpio_alarm_miscdev);

	/* 卸载前强制熄灯静音，防止卸载后蜂鸣器一直响 */
	mutex_lock(&g_alarm.lock);
	alarm_pin_apply(&g_alarm.led, 0);
	alarm_pin_apply(&g_alarm.beep, 0);
	mutex_unlock(&g_alarm.lock);

	gpio_free(g_alarm.beep.gpio);
	gpio_free(g_alarm.led.gpio);

	pr_info("[%s] unloaded cleanly\n", ALARM_DEV_NAME);
}

module_init(gpio_alarm_init);
module_exit(gpio_alarm_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("qq2232583565");
MODULE_DESCRIPTION("i.MX6ULL onboard LED and BEEP misc driver for imx6-edge-gw");