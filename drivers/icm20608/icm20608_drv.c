#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/spi/spi.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/delay.h>
#include <linux/uaccess.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/gpio.h>
#include <linux/string.h>

#define ICM20608_DRV_NAME      "gw_icm20608"
#define ICM20608_MAX_XFER      32

/* ICM-20608 芯片 ID */
#define ICM20608G_ID           0xAF
#define ICM20608D_ID           0xAE

/* ICM-20608 关键寄存器地址 */
#define ICM20_SMPLRT_DIV       0x19
#define ICM20_CONFIG           0x1A
#define ICM20_GYRO_CONFIG      0x1B
#define ICM20_ACCEL_CONFIG     0x1C
#define ICM20_ACCEL_CONFIG2    0x1D
#define ICM20_LP_MODE_CFG      0x1E
#define ICM20_FIFO_EN          0x23
#define ICM20_ACCEL_XOUT_H     0x3B
#define ICM20_PWR_MGMT_1       0x6B
#define ICM20_PWR_MGMT_2       0x6C
#define ICM20_WHO_AM_I         0x75

struct icm20608_data {
	s16 accel_x;
	s16 accel_y;
	s16 accel_z;
	s16 temp;
	s16 gyro_x;
	s16 gyro_y;
	s16 gyro_z;
};

struct icm20608_dev {
	struct spi_device *spi;
	struct miscdevice miscdev;
	struct mutex lock;
	int cs_gpio;
	/* 放在堆分配的结构体中，保证 SPI DMA 安全且避免每次读写反复 kzalloc */
	u8 tx_buf[ICM20608_MAX_XFER];
	u8 rx_buf[ICM20608_MAX_XFER];
};

static inline void icm20608_cs_set(struct icm20608_dev *dev, int active)
{
	if (gpio_is_valid(dev->cs_gpio))
		gpio_set_value(dev->cs_gpio, active ? 0 : 1);
}

static int icm20608_write_reg(struct icm20608_dev *dev, u8 reg, u8 val)
{
	struct spi_message m;
	struct spi_transfer t;
	int ret;

	memset(&t, 0, sizeof(t));
	dev->tx_buf[0] = (u8)(reg & 0x7F);
	dev->tx_buf[1] = val;
	t.tx_buf = dev->tx_buf;
	t.len    = 2;

	spi_message_init(&m);
	spi_message_add_tail(&t, &m);

	icm20608_cs_set(dev, 1);
	ret = spi_sync(dev->spi, &m);
	icm20608_cs_set(dev, 0);

	return ret;
}

static int icm20608_read_regs(struct icm20608_dev *dev, u8 reg, u8 *buf, size_t len)
{
	struct spi_message m;
	struct spi_transfer t;
	int ret;

	if (len + 1 > ICM20608_MAX_XFER)
		return -EINVAL;

	memset(&t, 0, sizeof(t));
	memset(dev->tx_buf, 0, len + 1);
	dev->tx_buf[0] = (u8)(reg | 0x80);

	t.tx_buf = dev->tx_buf;
	t.rx_buf = dev->rx_buf;
	t.len    = len + 1;

	spi_message_init(&m);
	spi_message_add_tail(&t, &m);

	icm20608_cs_set(dev, 1);
	ret = spi_sync(dev->spi, &m);
	icm20608_cs_set(dev, 0);

	if (ret)
		return ret;

	memcpy(buf, dev->rx_buf + 1, len);
	return 0;
}

static int icm20608_hw_init(struct icm20608_dev *dev)
{
	u8 who_am_i = 0;
	int ret;

	ret = icm20608_write_reg(dev, ICM20_PWR_MGMT_1, 0x80);
	if (ret)
		return ret;
	msleep(50);

	ret = icm20608_write_reg(dev, ICM20_PWR_MGMT_1, 0x01);
	if (ret)
		return ret;
	msleep(50);

	ret = icm20608_read_regs(dev, ICM20_WHO_AM_I, &who_am_i, 1);
	if (ret)
		return ret;

	if (who_am_i != ICM20608G_ID && who_am_i != ICM20608D_ID) {
		dev_err(&dev->spi->dev,
			"[%s] unexpected WHO_AM_I=0x%02x (expect 0xAF/0xAE)\n",
			ICM20608_DRV_NAME, who_am_i);
		return -ENODEV;
	}
	dev_info(&dev->spi->dev, "[%s] WHO_AM_I=0x%02x verified (cs=gpio-%d)\n",
		 ICM20608_DRV_NAME, who_am_i, dev->cs_gpio);

	ret |= icm20608_write_reg(dev, ICM20_SMPLRT_DIV,    0x00);
	ret |= icm20608_write_reg(dev, ICM20_GYRO_CONFIG,   0x18);
	ret |= icm20608_write_reg(dev, ICM20_ACCEL_CONFIG,  0x18);
	ret |= icm20608_write_reg(dev, ICM20_CONFIG,        0x04);
	ret |= icm20608_write_reg(dev, ICM20_ACCEL_CONFIG2, 0x04);
	ret |= icm20608_write_reg(dev, ICM20_PWR_MGMT_2,    0x00);
	ret |= icm20608_write_reg(dev, ICM20_LP_MODE_CFG,   0x00);
	ret |= icm20608_write_reg(dev, ICM20_FIFO_EN,       0x00);

	return ret ? -EIO : 0;
}

static int icm20608_read_sensor(struct icm20608_dev *dev, struct icm20608_data *out)
{
	u8 raw[14];
	int ret;

	ret = icm20608_read_regs(dev, ICM20_ACCEL_XOUT_H, raw, sizeof(raw));
	if (ret)
		return ret;

	out->accel_x = (s16)((raw[0]  << 8) | raw[1]);
	out->accel_y = (s16)((raw[2]  << 8) | raw[3]);
	out->accel_z = (s16)((raw[4]  << 8) | raw[5]);
	out->temp    = (s16)((raw[6]  << 8) | raw[7]);
	out->gyro_x  = (s16)((raw[8]  << 8) | raw[9]);
	out->gyro_y  = (s16)((raw[10] << 8) | raw[11]);
	out->gyro_z  = (s16)((raw[12] << 8) | raw[13]);

	return 0;
}

static ssize_t icm20608_read(struct file *filp, char __user *buf,
			     size_t count, loff_t *ppos)
{
	struct icm20608_dev *dev = container_of(filp->private_data,
						struct icm20608_dev, miscdev);
	struct icm20608_data data;
	int ret;

	if (count < sizeof(data))
		return -EINVAL;

	if (mutex_lock_interruptible(&dev->lock))
		return -ERESTARTSYS;

	ret = icm20608_read_sensor(dev, &data);
	mutex_unlock(&dev->lock);

	if (ret)
		return ret;

	if (copy_to_user(buf, &data, sizeof(data)))
		return -EFAULT;

	return sizeof(data);
}

static const struct file_operations icm20608_fops = {
	.owner = THIS_MODULE,
	.read  = icm20608_read,
};

static int icm20608_probe(struct spi_device *spi)
{
	struct icm20608_dev *dev;
	struct device_node *parent;
	int ret;

	spi->mode = SPI_MODE_0;
	ret = spi_setup(spi);
	if (ret) {
		dev_err(&spi->dev, "spi_setup failed: %d\n", ret);
		return ret;
	}

	dev = devm_kzalloc(&spi->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->spi = spi;
	dev->cs_gpio = -EINVAL;
	mutex_init(&dev->lock);
	spi_set_drvdata(spi, dev);

	/* 从父节点 &ecspi3 解析出厂 DTS 里单数命名的 cs-gpio 并接管片选 */
	parent = of_get_parent(spi->dev.of_node);
	if (parent) {
		int gpio = of_get_named_gpio(parent, "cs-gpio", 0);
		of_node_put(parent);
		if (gpio_is_valid(gpio)) {
			ret = devm_gpio_request_one(&spi->dev, gpio,
						    GPIOF_OUT_INIT_HIGH,
						    "gw_icm20608_cs");
			if (ret == 0) {
				dev->cs_gpio = gpio;
			} else {
				dev_warn(&spi->dev,
					 "[%s] cs-gpio %d busy (%d), fallback to controller CS\n",
					 ICM20608_DRV_NAME, gpio, ret);
			}
		}
	}

	ret = icm20608_hw_init(dev);
	if (ret)
		return ret;

	dev->miscdev.minor = MISC_DYNAMIC_MINOR;
	dev->miscdev.name  = ICM20608_DRV_NAME;
	dev->miscdev.fops  = &icm20608_fops;

	ret = misc_register(&dev->miscdev);
	if (ret) {
		dev_err(&spi->dev, "misc_register failed: %d\n", ret);
		return ret;
	}

	dev_info(&spi->dev, "[%s] probed on spi%d.%d (max_hz=%u) -> /dev/%s\n",
		 ICM20608_DRV_NAME, spi->master->bus_num, spi->chip_select,
		 spi->max_speed_hz, ICM20608_DRV_NAME);
	return 0;
}

static int icm20608_remove(struct spi_device *spi)
{
	struct icm20608_dev *dev = spi_get_drvdata(spi);

	misc_deregister(&dev->miscdev);
	icm20608_write_reg(dev, ICM20_PWR_MGMT_1, 0x40);

	dev_info(&spi->dev, "[%s] removed cleanly\n", ICM20608_DRV_NAME);
	return 0;
}

static const struct spi_device_id icm20608_id[] = {
	{ "icm20608", 0 },
	{ }
};
MODULE_DEVICE_TABLE(spi, icm20608_id);

static const struct of_device_id icm20608_of_match[] = {
	{ .compatible = "alientek,icm20608" },
	{ }
};
MODULE_DEVICE_TABLE(of, icm20608_of_match);

static struct spi_driver icm20608_driver = {
	.driver = {
		.name           = ICM20608_DRV_NAME,
		.of_match_table = icm20608_of_match,
	},
	.probe    = icm20608_probe,
	.remove   = icm20608_remove,
	.id_table = icm20608_id,
};

module_spi_driver(icm20608_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("qq2232583565");
MODULE_DESCRIPTION("i.MX6ULL ICM-20608 SPI 6-axis IMU driver for imx6-edge-gw");