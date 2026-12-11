#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/delay.h>
#include <linux/uaccess.h>
#include <linux/of.h>

#define AP3216C_DRV_NAME     "gw_ap3216c"

/* AP3216C 寄存器地址定义 */
#define AP3216C_SYSTEMCONG   0x00 /* 系统配置寄存器 */
#define AP3216C_IRDATALOW    0x0A /* IR 低字节 */
#define AP3216C_IRDATAHIGH   0x0B /* IR 高字节 */
#define AP3216C_ALSDATALOW   0x0C /* ALS 光照低字节 */
#define AP3216C_ALSDATAHIGH  0x0D /* ALS 光照高字节 */
#define AP3216C_PSDATALOW    0x0E /* PS 接近低字节 */
#define AP3216C_PSDATAHIGH   0x0F /* PS 接近高字节 */

/* 用户态与内核态约定的 6 字节紧凑数据结构 */
struct ap3216c_data {
	u16 ir;
	u16 als;
	u16 ps;
};

struct ap3216c_dev {
	struct i2c_client *client;
	struct miscdevice miscdev;
	struct mutex lock;
};

static int ap3216c_write_reg(struct i2c_client *client, u8 reg, u8 val)
{
	u8 buf[2] = { reg, val };
	struct i2c_msg msg = {
		.addr  = client->addr,
		.flags = 0,
		.len   = sizeof(buf),
		.buf   = buf,
	};
	int ret;

	ret = i2c_transfer(client->adapter, &msg, 1);
	if (ret != 1)
		return ret < 0 ? ret : -EIO;
	return 0;
}

static int ap3216c_read_reg(struct i2c_client *client, u8 reg, u8 *val)
{
	struct i2c_msg msgs[2] = {
		{
			.addr  = client->addr,
			.flags = 0,
			.len   = 1,
			.buf   = &reg,
		},
		{
			.addr  = client->addr,
			.flags = I2C_M_RD,
			.len   = 1,
			.buf   = val,
		},
	};
	int ret;

	ret = i2c_transfer(client->adapter, msgs, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;
	return 0;
}

static int ap3216c_read_sensor(struct i2c_client *client, struct ap3216c_data *out)
{
	u8 raw[6];
	int i, ret;

	/* 逐字节读取 0x0A~0x0F，避免部分批次 AP3216C 连续读地址不自增的硬件坑 */
	for (i = 0; i < 6; i++) {
		ret = ap3216c_read_reg(client, AP3216C_IRDATALOW + i, &raw[i]);
		if (ret)
			return ret;
	}

	/* 1. IR (10-bit)：raw[0] bit7=1 表示 IR/PS 数据溢出无效 */
	if (raw[0] & 0x80)
		out->ir = 0;
	else
		out->ir = ((u16)raw[1] << 2) | (raw[0] & 0x03);

	/* 2. ALS 环境光照 (16-bit) */
	out->als = ((u16)raw[3] << 8) | raw[2];

	/* 3. PS 接近距离 (10-bit)：raw[4] bit6=1 表示红外溢出无效 */
	if (raw[4] & 0x40)
		out->ps = 0;
	else
		out->ps = (((u16)(raw[5] & 0x3F)) << 4) | (raw[4] & 0x0F);

	return 0;
}

static ssize_t ap3216c_read(struct file *filp, char __user *buf,
			    size_t count, loff_t *ppos)
{
	/* misc_open 会自动把 filp->private_data 指向 struct miscdevice */
	struct ap3216c_dev *dev = container_of(filp->private_data,
					       struct ap3216c_dev, miscdev);
	struct ap3216c_data data;
	int ret;

	if (count < sizeof(data))
		return -EINVAL;

	if (mutex_lock_interruptible(&dev->lock))
		return -ERESTARTSYS;

	ret = ap3216c_read_sensor(dev->client, &data);
	mutex_unlock(&dev->lock);

	if (ret)
		return ret;

	if (copy_to_user(buf, &data, sizeof(data)))
		return -EFAULT;

	return sizeof(data);
}

static const struct file_operations ap3216c_fops = {
	.owner = THIS_MODULE,
	.read  = ap3216c_read,
};

static int ap3216c_probe(struct i2c_client *client,
			 const struct i2c_device_id *id)
{
	struct ap3216c_dev *dev;
	int ret;

	dev = devm_kzalloc(&client->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->client = client;
	mutex_init(&dev->lock);
	i2c_set_clientdata(client, dev);

	/* 1. 软复位芯片（至少等待 10ms，这里留足 50ms 余量） */
	ret = ap3216c_write_reg(client, AP3216C_SYSTEMCONG, 0x04);
	if (ret) {
		dev_err(&client->dev, "AP3216C soft reset failed: %d\n", ret);
		return ret;
	}
	msleep(50);

	/* 2. 开启 ALS + PS + IR 全功能采集模式 */
	ret = ap3216c_write_reg(client, AP3216C_SYSTEMCONG, 0x03);
	if (ret) {
		dev_err(&client->dev, "AP3216C enable mode failed: %d\n", ret);
		return ret;
	}

	/* 3. 注册 Misc 字符设备 /dev/gw_ap3216c */
	dev->miscdev.minor = MISC_DYNAMIC_MINOR;
	dev->miscdev.name  = AP3216C_DRV_NAME;
	dev->miscdev.fops  = &ap3216c_fops;

	ret = misc_register(&dev->miscdev);
	if (ret) {
		dev_err(&client->dev, "misc_register failed: %d\n", ret);
		return ret;
	}

	dev_info(&client->dev, "[%s] probed on i2c-%d addr=0x%02x -> /dev/%s\n",
		 AP3216C_DRV_NAME, client->adapter->nr, client->addr,
		 AP3216C_DRV_NAME);
	return 0;
}

static int ap3216c_remove(struct i2c_client *client)
{
	struct ap3216c_dev *dev = i2c_get_clientdata(client);

	misc_deregister(&dev->miscdev);
	/* 卸载前令传感器进入低功耗掉电模式 */
	ap3216c_write_reg(client, AP3216C_SYSTEMCONG, 0x00);

	dev_info(&client->dev, "[%s] removed cleanly\n", AP3216C_DRV_NAME);
	return 0;
}

static const struct i2c_device_id ap3216c_id[] = {
	{ "ap3216c", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, ap3216c_id);

static const struct of_device_id ap3216c_of_match[] = {
	{ .compatible = "ap3216c" },
	{ }
};
MODULE_DEVICE_TABLE(of, ap3216c_of_match);

static struct i2c_driver ap3216c_driver = {
	.driver = {
		.name           = AP3216C_DRV_NAME,
		.of_match_table = ap3216c_of_match,
	},
	.probe    = ap3216c_probe,
	.remove   = ap3216c_remove,
	.id_table = ap3216c_id,
};

module_i2c_driver(ap3216c_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("qq2232583565");
MODULE_DESCRIPTION("i.MX6ULL AP3216C I2C ALS/PS/IR sensor driver for imx6-edge-gw");