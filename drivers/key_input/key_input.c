#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/gpio.h>
#include <linux/interrupt.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/input.h>

#define KEY_DEV_NAME      "gw_key_input"
#define KEY_DT_PATH       "/gpio_keys@0/key1@1"
#define KEY_DEBOUNCE_MS   20

struct key_input_dev {
	int gpio;
	int active_low;
	int irq;
	u32 key_code;
	int last_state; /* 0 = RELEASED, 1 = PRESSED */
	struct timer_list timer;
	struct input_dev *idev;
};

static struct key_input_dev g_key;

static int key_read_pressed(struct key_input_dev *dev)
{
	int raw = gpio_get_value(dev->gpio);

	return dev->active_low ? !raw : !!raw;
}

/* 20ms 消抖定时器回调（软中断上下文）：读稳定电平并向 Input 子系统上报 */
static void key_debounce_timer_fn(unsigned long arg)
{
	struct key_input_dev *dev = (struct key_input_dev *)arg;
	int pressed = key_read_pressed(dev);

	if (pressed != dev->last_state) {
		dev->last_state = pressed;
		input_report_key(dev->idev, dev->key_code, pressed);
		input_sync(dev->idev);
		pr_info("[%s] key %s (code=%u)\n", KEY_DEV_NAME,
			pressed ? "PRESSED" : "RELEASED", dev->key_code);
	}
}

/* 中断顶半部：快进快出、严禁休眠，只重置 20ms 消抖定时器 */
static irqreturn_t key_irq_handler(int irq, void *dev_id)
{
	struct key_input_dev *dev = (struct key_input_dev *)dev_id;

	mod_timer(&dev->timer, jiffies + msecs_to_jiffies(KEY_DEBOUNCE_MS));
	return IRQ_HANDLED;
}

static int __init key_input_init(void)
{
	struct device_node *np;
	enum of_gpio_flags flags;
	int ret;

	/* 1. 从出厂设备树读取 KEY0 的 GPIO 编号、极性与键值 */
	np = of_find_node_by_path(KEY_DT_PATH);
	if (!np) {
		pr_err("[%s] DT node not found: %s\n", KEY_DEV_NAME, KEY_DT_PATH);
		return -ENODEV;
	}

	g_key.gpio = of_get_named_gpio_flags(np, "gpios", 0, &flags);
	if (of_property_read_u32(np, "linux,code", &g_key.key_code))
		g_key.key_code = KEY_VOLUMEDOWN;
	of_node_put(np);

	if (!gpio_is_valid(g_key.gpio)) {
		pr_err("[%s] invalid gpio (%d)\n", KEY_DEV_NAME, g_key.gpio);
		return -EINVAL;
	}
	g_key.active_low = (flags & OF_GPIO_ACTIVE_LOW) ? 1 : 0;

	/* 2. 申请 GPIO 并配置为输入 */
	ret = gpio_request(g_key.gpio, "gw_key0_gpio");
	if (ret) {
		pr_err("[%s] gpio_request(%d) failed: %d (hint: unbind gpio-keys?)\n",
		       KEY_DEV_NAME, g_key.gpio, ret);
		return ret;
	}

	ret = gpio_direction_input(g_key.gpio);
	if (ret)
		goto err_free_gpio;

	g_key.last_state = key_read_pressed(&g_key);

	/* 3. 申请并注册 Input 输入设备 */
	g_key.idev = input_allocate_device();
	if (!g_key.idev) {
		ret = -ENOMEM;
		goto err_free_gpio;
	}

	g_key.idev->name = KEY_DEV_NAME;
	input_set_capability(g_key.idev, EV_KEY, g_key.key_code);

	ret = input_register_device(g_key.idev);
	if (ret) {
		pr_err("[%s] input_register_device failed: %d\n", KEY_DEV_NAME, ret);
		input_free_device(g_key.idev);
		goto err_free_gpio;
	}

	/* 4. 初始化 Linux 4.1.15 内核消抖定时器 */
	init_timer(&g_key.timer);
	g_key.timer.function = key_debounce_timer_fn;
	g_key.timer.data = (unsigned long)&g_key;

	/* 5. 将 GPIO 映射为中断号并注册双边沿触发中断 */
	g_key.irq = gpio_to_irq(g_key.gpio);
	if (g_key.irq < 0) {
		ret = g_key.irq;
		pr_err("[%s] gpio_to_irq failed: %d\n", KEY_DEV_NAME, ret);
		goto err_unreg_input;
	}

	ret = request_irq(g_key.irq, key_irq_handler,
			  IRQF_TRIGGER_RISING | IRQF_TRIGGER_FALLING,
			  "gw_key0_irq", &g_key);
	if (ret) {
		pr_err("[%s] request_irq(%d) failed: %d\n", KEY_DEV_NAME, g_key.irq, ret);
		goto err_unreg_input;
	}

	pr_info("[%s] loaded: gpio-%d(low=%d) irq=%d code=%u debounce=%dms\n",
		KEY_DEV_NAME, g_key.gpio, g_key.active_low,
		g_key.irq, g_key.key_code, KEY_DEBOUNCE_MS);
	return 0;

err_unreg_input:
	del_timer_sync(&g_key.timer);
	input_unregister_device(g_key.idev);
err_free_gpio:
	gpio_free(g_key.gpio);
	return ret;
}

static void __exit key_input_exit(void)
{
	/* 严格顺序：先停中断 -> 再同步删定时器 -> 再注销 Input 设备 -> 最后释放 GPIO */
	free_irq(g_key.irq, &g_key);
	del_timer_sync(&g_key.timer);
	input_unregister_device(g_key.idev);
	gpio_free(g_key.gpio);

	pr_info("[%s] unloaded cleanly\n", KEY_DEV_NAME);
}

module_init(key_input_init);
module_exit(key_input_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("qq2232583565");
MODULE_DESCRIPTION("i.MX6ULL KEY0 IRQ debounce input driver for imx6-edge-gw");