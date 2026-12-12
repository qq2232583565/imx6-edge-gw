# DevLog 01：v0.1 四大外设驱动开发与真实排错复盘

- **日期**：2026-12-10 ~ 2026-12-11
- **平台**：正点原子 I.MX6ULL 阿尔法开发板（Linux `4.1.15-ge48931b1` 出厂系统）
- **交付模块**：`gpio_alarm`（Misc）、`key_input`（IRQ + Timer + Input）、`ap3216c`（I2C）、`icm20608`（SPI）
# DevLog 01：v0.1 四大外设驱动开发与真实排错复盘

- **日期**：2026-12-10 ~ 2026-12-11
- **平台**：正点原子 I.MX6ULL 阿尔法开发板（Linux `4.1.15-ge48931b1` 出厂系统）
- **交付模块**：`gpio_alarm`（Misc）、`key_input`（IRQ + Timer + Input）、`ap3216c`（I2C）、`icm20608`（SPI）

## 1. 坑 1：出厂内置驱动占用 GPIO / I2C 资源与驱动名冲突
- **现象**：直接 `insmod` 自研驱动会因引脚或设备被出厂内置驱动（`leds-gpio`、`gpio-keys`、内置 `ap3216c`）占用导致 `gpio_request` 返回 `-EBUSY`，或 I2C 驱动同名冲突返回 `-EEXIST`。
- **排查**：通过 `cat /sys/kernel/debug/gpio`、`ls -la /sys/bus/{platform,i2c,spi}/devices/...` 查清绑定关系，对照 `imx6ull-alientek-emmc.dts` 锁定真实节点路径与 `compatible` 字符串（如出厂 AP3216C 为 `"ap3216c"` 而非 `"alientek,ap3216c"`）。
- **解决**：
  - 统一使用 `gw_` 前缀命名自研驱动与设备节点，彻底避免与内核内置驱动同名冲突；
  - 在不重刷出厂 `.dtb` 的前提下，通过 sysfs `unbind` 动态解绑原厂驱动，固化进 `scripts/load_drivers.sh`。

## 2. 坑 2：Linux 4.1.15 按键定时器 API 差异与卸载竞态# DevLog 01：v0.1 四大外设驱动开发与真实排错复盘

- **日期**：2026-12-10 ~ 2026-12-11
- **平台**：正点原子 I.MX6ULL 阿尔法开发板（Linux `4.1.15-ge48931b1` 出厂系统）
- **交付模块**：`gpio_alarm`（Misc）、`key_input`（IRQ + Timer + Input）、`ap3216c`（I2C）、`icm20608`（SPI）

## 1. 坑 1：出厂内置驱动占用 GPIO / I2C 资源与驱动名冲突
- **现象**：直接 `insmod` 自研驱动会因引脚或设备被出厂内置驱动（`leds-gpio`、`gpio-keys`、内置 `ap3216c`）占用导致 `gpio_request` 返回 `-EBUSY`，或 I2C 驱动同名冲突返回 `-EEXIST`。
- **排查**：通过 `cat /sys/kernel/debug/gpio`、`ls -la /sys/bus/{platform,i2c,spi}/devices/...` 查清绑定关系，对照 `imx6ull-alientek-emmc.dts` 锁定真实节点路径与 `compatible` 字符串（如出厂 AP3216C 为 `"ap3216c"` 而非 `"alientek,ap3216c"`）。
- **解决**：
  - 统一使用 `gw_` 前缀命名自研驱动与设备节点，彻底避免与内核内置驱动同名冲突；
  - 在不重刷出厂 `.dtb` 的前提下，通过 sysfs `unbind` 动态解绑原厂驱动，固化进 `scripts/load_drivers.sh`。

## 2. 坑 2：Linux 4.1.15 按键定时器 API 差异与卸载竞态
- **要点**：Linux 4.1.15 尚未引入 `timer_setup()`，需使用 `init_timer()` + `unsigned long arg`；卸载阶段严格按 `free_irq()` → `del_timer_sync()` → `input_unregister_device()` → `gpio_free()` 顺序执行，防止删定时器后被新中断重挂导致野指针崩溃，同时避免 `input_unregister_device()` 后误调 `input_free_device()` 引发 double-free。

## 3. 坑 3（最核心）：ICM-20608 SPI 读 `WHO_AM_I` 返回 `0x00`
- **现象**：`icm20608_drv.ko` 成功匹配 `spi2.0` 进入 `probe()`，但读取 `WHO_AM_I (0x75)` 返回 `0x00`（期望 `0xAF`/`0xAE`）。
- **根因定位**：
  1. 查阅出厂设备树 `&ecspi3` 节点发现片选属性写为单数 `cs-gpio = <&gpio1 20 GPIO_ACTIVE_LOW>`；
  2. Linux 4.1.15 `spi-imx.c` 控制器驱动仅识别复数 `cs-gpios`，结合 `/sys/kernel/debug/gpio` 未见 `gpio-20`，证实 SPI 通信时片选脚从未被拉低。
- **修复与优化**：
  - 在 `probe()` 中通过 `of_get_parent(spi->dev.of_node)` + `of_get_named_gpio(parent, "cs-gpio", 0)` 动态解析并由 `devm_gpio_request_one()` 接管片选；
  - 将 SPI 收发缓冲区放入 `devm_kzalloc` 结构体中确保 DMA 安全，采用单次全双工 `spi_transfer`（精确长度 `len + 1`），规避部分教材中 `rxdata` 少分配 1 字节的堆溢出问题。
- **真机验证**：成功校验 `WHO_AM_I`，实测静态三轴加速度 `X=+0.02g, Y=+0.42g, Z=+0.90g`（合加速度 `0.993g ≈ 1.0g`），片内温度 `26.7°C`。
- **要点**：Linux 4.1.15 尚未引入 `timer_setup()`，需使用 `init_timer()` + `unsigned long arg`；卸载阶段严格按 `free_irq()` → `del_timer_sync()` → `input_unregister_device()` → `gpio_free()` 顺序执行，防止删定时器后被新中断重挂导致野指针崩溃，同时避免 `input_unregister_device()` 后误调 `input_free_device()` 引发 double-free。

## 3. 坑 3（最核心）：ICM-20608 SPI 读 `WHO_AM_I` 返回 `0x00`
- **现象**：`icm20608_drv.ko` 成功匹配 `spi2.0` 进入 `probe()`，但读取 `WHO_AM_I (0x75)` 返回 `0x00`（期望 `0xAF`/`0xAE`）。
- **根因定位**：
  1. 查阅出厂设备树 `&ecspi3` 节点发现片选属性写为单数 `cs-gpio = <&gpio1 20 GPIO_ACTIVE_LOW>`；
  2. Linux 4.1.15 `spi-imx.c` 控制器驱动仅识别复数 `cs-gpios`，结合 `/sys/kernel/debug/gpio` 未见 `gpio-20`，证实 SPI 通信时片选脚从未被拉低。
- **修复与优化**：
  - 在 `probe()` 中通过 `of_get_parent(spi->dev.of_node)` + `of_get_named_gpio(parent, "cs-gpio", 0)` 动态解析并由 `devm_gpio_request_one()` 接管片选；
  - 将 SPI 收发缓冲区放入 `devm_kzalloc` 结构体中确保 DMA 安全，采用单次全双工 `spi_transfer`（精确长度 `len + 1`），规避部分教材中 `rxdata` 少分配 1 字节的堆溢出问题。
- **真机验证**：成功校验 `WHO_AM_I`，实测静态三轴加速度 `X=+0.02g, Y=+0.42g, Z=+0.90g`（合加速度 `0.993g ≈ 1.0g`），片内温度 `26.7°C`。
## 1. 坑 1：出厂内置驱动占用 GPIO / I2C 资源与驱动名冲突
- **现象**：直接 `insmod` 自研驱动会因引脚或设备被出厂内置驱动（`leds-gpio`、`gpio-keys`、内置 `ap3216c`）占用导致 `gpio_request` 返回 `-EBUSY`，或 I2C 驱动同名冲突返回 `-EEXIST`。
- **排查**：通过 `cat /sys/kernel/debug/gpio`、`ls -la /sys/bus/{platform,i2c,spi}/devices/...` 查清绑定关系，对照 `imx6ull-alientek-emmc.dts` 锁定真实节点路径与 `compatible` 字符串（如出厂 AP3216C 为 `"ap3216c"` 而非 `"alientek,ap3216c"`）。
- **解决**：
  - 统一使用 `gw_` 前缀命名自研驱动与设备节点，彻底避免与内核内置驱动同名冲突；
  - 在不重刷出厂 `.dtb` 的前提下，通过 sysfs `unbind` 动态解绑原厂驱动，固化进 `scripts/load_drivers.sh`。

## 2. 坑 2：Linux 4.1.15 按键定时器 API 差异与卸载竞态
- **要点**：Linux 4.1.15 尚未引入 `timer_setup()`，需使用 `init_timer()` + `unsigned long arg`；卸载阶段严格按 `free_irq()` → `del_timer_sync()` → `input_unregister_device()` → `gpio_free()` 顺序执行，防止删定时器后被新中断重挂导致野指针崩溃，同时避免 `input_unregister_device()` 后误调 `input_free_device()` 引发 double-free。

## 3. 坑 3（最核心）：ICM-20608 SPI 读 `WHO_AM_I` 返回 `0x00`
- **现象**：`icm20608_drv.ko` 成功匹配 `spi2.0` 进入 `probe()`，但读取 `WHO_AM_I (0x75)` 返回 `0x00`（期望 `0xAF`/`0xAE`）。
- **根因定位**：
  1. 查阅出厂设备树 `&ecspi3` 节点发现片选属性写为单数 `cs-gpio = <&gpio1 20 GPIO_ACTIVE_LOW>`；
  2. Linux 4.1.15 `spi-imx.c` 控制器驱动仅识别复数 `cs-gpios`，结合 `/sys/kernel/debug/gpio` 未见 `gpio-20`，证实 SPI 通信时片选脚从未被拉低。
- **修复与优化**：
  - 在 `probe()` 中通过 `of_get_parent(spi->dev.of_node)` + `of_get_named_gpio(parent, "cs-gpio", 0)` 动态解析并由 `devm_gpio_request_one()` 接管片选；
  - 将 SPI 收发缓冲区放入 `devm_kzalloc` 结构体中确保 DMA 安全，采用单次全双工 `spi_transfer`（精确长度 `len + 1`），规避部分教材中 `rxdata` 少分配 1 字节的堆溢出问题。
- **真机验证**：成功校验 `WHO_AM_I`，实测静态三轴加速度 `X=+0.02g, Y=+0.42g, Z=+0.90g`（合加速度 `0.993g ≈ 1.0g`），片内温度 `26.7°C`。