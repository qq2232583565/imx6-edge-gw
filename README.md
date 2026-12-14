# imx6-edge-gw

基于 **NXP i.MX6ULL（单核 ARM Cortex-A7 528MHz，正点原子阿尔法开发板）** 的嵌入式 Linux 多协议边缘监控网关。

面向弱网工业与边缘监测场景，从零完整打通 **Linux 4.1.15 设备树与 4 个外部内核驱动 → C++11 7 线程并发与 HAL 解耦 → `epoll` 非阻塞自定义二进制协议 → SQLite3 WAL 断网续传 & 交叉编译 `libmodbus` → 看门狗健康监控、异步信号安全崩溃栈落盘与守护自愈** 全链路工程闭环。

> 📘 顶层需求规格：[docs/PRD.md](docs/PRD.md) ｜ 📊 实测性能基准：[docs/BENCHMARK.md](docs/BENCHMARK.md) ｜ 🔧 驱动排错复盘：[docs/devlog/01-driver-conflicts-and-spi-cs.md](docs/devlog/01-driver-conflicts-and-spi-cs.md)

---

## 核心实测指标（i.MX6ULL 真机 + Valgrind）

| 维度 | 目标红线 | 真机 / Valgrind 实测结果 |
| :--- | :--- | :--- |
| **满载 CPU 占用**（7 线程 + 4 驱动 + 网络 + SQLite WAL） | `< 15%` | **均值 `1.08%`**，峰值 `1.20%` |
| **物理内存 `VmRSS`** | `< 32 MB` | **`3,588 KB`（3.50 MB）**，连续采样 `delta = 0 KB` |
| **文件句柄 `FD` 泄漏** | 恒定不增 | **`13 → 13`（`delta = 0`）** |
| **北向二进制协议 RTT**（`tcpdump` 抓包实测） | `< 50 ms` | **`0.408 ms`**（137B 遥测帧 `0xAA55` ↔ 12B ACK） |
| **本地声光越限告警响应** | `< 300 ms` | **`205 ms`**（5Hz 采样 + KEY0 硬件中断消音） |
| **拔网线 + 跨进程重启 WAL 续传** | 0 丢包 / 0 乱序 | **68 帧 ~0.5 s 全量清零**（首批 16 帧 9 ms 事务批删） |
| **进程暴毙（`kill -9`）自动拉起** | `≤ 10 s` | **`2.0 s`**（`rc=137` 守护自愈） |
| **核心组件内存安全（Valgrind Memcheck）** | 0 泄漏 / 0 错误 | RingBuffer / Logger / Protocol / OfflineStore 全 **`0 bytes, 0 errors`** |

---

## 系统架构

```mermaid
flowchart TB
    subgraph HW["板载硬件与南向工业总线 (i.MX6ULL / Linux 4.1.15)"]
        AP["AP3216C (I2C1 0x1E)"]
        ICM["ICM-20608 (ECSPI3 spi2.0)"]
        KEY["KEY0 (GPIO1_18 IRQ)"]
        ALM["LED & BEEP (GPIO1_3 / GPIO5_1)"]
        PLC["南向 Modbus 从站 (RTU / TCP)"]
    end

    subgraph DRV["自研外部内核模块 (.ko)"]
        D1["ap3216c_drv.ko"]
        D2["icm20608_drv.ko"]
        D3["key_input.ko (Input+Timer消抖)"]
        D4["gpio_alarm.ko (Misc+Mutex)"]
    end

    subgraph APP["网关应用层 (C++11, 7 线程解耦)"]
        HAL["HAL 硬件抽象层 (ARM 真机 / x86 Mock)"]
        COL["collector_thread (5Hz)"]
        MB["modbus_thread (libmodbus 故障隔离)"]
        RB["手写线程安全 RingBuffer"]
        BIZ["business_thread (规则引擎 + 统一发件箱)"]
        EVT["event_thread (poll 阻塞监听 KEY0)"]
        DB["SQLite3 WAL OfflineStore (ACK 事务批删)"]
        NET["net_thread (epoll + eventfd + CRC16 协议)"]
        WDT["WatchdogGuard + SIGSEGV 栈回溯 + 轮转日志"]
    end

    SRV["PC 监控与远程控制服务端 (tools/pc_server/gw_server.py)"]

    AP --> D1 --> HAL
    ICM --> D2 --> HAL
    KEY --> D3 --> HAL
    HAL --> D4 --> ALM
    PLC <--> MB --> COL
    HAL --> COL --> RB --> BIZ
    HAL --> EVT --> BIZ
    BIZ --> HAL
    BIZ <--> DB
    BIZ <--> NET <--> SRV
    COL -.心跳.-> WDT
    BIZ -.心跳.-> WDT
```

---

## 自研 4 个 Linux 内核驱动一览（Linux 4.1.15）

| 模块 | 总线 / 子系统 | 设备节点 | 核心工程特性 |
| :--- | :--- | :--- | :--- |
| `drivers/gpio_alarm` | Device Tree + Misc | `/dev/gpio_alarm` | 解析 `/leds` 节点，`mutex` 并发保护，ASCII 控制 LED/蜂鸣器 |
| `drivers/key_input` | GPIO 双边沿中断 + Input | `/dev/input/eventX` (`gw_key_input`) | `init_timer` 20ms 消抖，严格 `free_irq → del_timer_sync` 卸载顺序，支持 `poll()` 0% 空闲 CPU |
| `drivers/ap3216c` | I2C Client + Misc | `/dev/gw_ap3216c` | 单字节 `i2c_transfer` 读 IR/ALS/PS 三通道，`mutex` 互斥 |
| `drivers/icm20608` | ECSPI + Misc | `/dev/gw_icm20608` | 接管父节点单数 `cs-gpio`，DMA 安全单次全双工 `spi_transfer`，`WHO_AM_I=0xAE` 校验 |

---

## 快速构建与验证

### 1. 拉取并编译第三方静态库（SQLite3 Amalgamation + `libmodbus 3.1.10`）
```bash
bash third_party/fetch_sqlite3.sh
bash third_party/build_libmodbus.sh
```

### 2. 宿主机 x86 编译、6 套 CTest 单元测试与 Valgrind 审计
```bash
cmake -S . -B build-x86
cmake --build build-x86 -j$(nproc)
(cd build-x86 && ctest --output-on-failure)
valgrind --leak-check=full --error-exitcode=1 ./build-x86/test_ring_buffer
valgrind --leak-check=full --error-exitcode=1 ./build-x86/test_protocol
valgrind --leak-check=full --error-exitcode=1 ./build-x86/test_offline_store
```

### 3. i.MX6ULL ARM 交叉编译（Linaro 4.9.4）与 NFS 部署
```bash
cmake -S . -B build-arm -DCMAKE_TOOLCHAIN_FILE=cmake/arm-imx6ull-toolchain.cmake
cmake --build build-arm -j$(nproc)
scripts/deploy_nfs.sh
```

### 4. 板端启动驱动与守护运行
```sh
/mnt/nfs/imx6-edge-gw/load_drivers.sh
/mnt/nfs/imx6-edge-gw/start_gw.sh &
/mnt/nfs/imx6-edge-gw/benchmark_monitor.sh 60 5
```

---

## 里程碑进度

- [x] **v0.0 环境破冰**（`v0.0.0`）：串口内核摸底、双网口静态 IP、Linaro 4.9.4 交叉编译、NFS 挂载与配套 4.1.15 内核编译
- [x] **v0.1 工程底座与驱动闭环**（`v0.1.0`）：CMake 双模式骨架 + `gpio_alarm` / `key_input` / `ap3216c` / `icm20608` 四大驱动联载闭环
- [x] **v0.2 并发核心与日志系统**（`v0.2.0`）：HAL 抽象层 + 手写线程安全 RingBuffer + 轮转日志 + 规则告警与按键消音（Valgrind 0 泄漏）
- [x] **v0.3 网络引擎与自定义协议**（`v0.3.0`）：大端二进制协议（粘包/半包/脏字节/CRC16）+ `epoll` 非阻塞引擎 + PC 远程监控（`tcpdump` RTT 0.41ms）
- [x] **v0.4 工业总线与断网续传**（`v0.4.0`）：SQLite3 WAL 统一发件箱拔网线跨重启 68 帧续传 + 交叉编译 `libmodbus` RTU/TCP 双模采集与故障隔离
- [x] **v0.5 商用加固与性能基准**（`v0.5.0`）：健康门控看门狗 + 异步信号安全 `SIGSEGV` ARM 5 层栈回溯 + `kill -9` 2s 自愈 + [docs/BENCHMARK.md](docs/BENCHMARK.md)
- [x] **v1.0 工业触摸屏 HMI 看板**（`v1.0.0`）：Unix Domain Socket IPC 前后端解耦（Valgrind 0 泄漏）+ LVGL 8.3.11 800×480 RGB565 `/dev/fb0` 显存映射/无痕还原 + `goodix-ts` 触控启停采集与原厂首页原生集成

## 开发与提交规范

- Commit 规范：`<type>(<scope>): <subject>`（如 `drv(icm20608): ...`、`feat(net): ...`、`feat(storage): ...`、`feat(reliability): ...`）
- 严禁提交内核源码树、`.ko`/`.o`、第三方源码包、`*.db`、`*.log` 与敏感凭据。