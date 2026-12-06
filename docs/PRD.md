# 项目立项方案与 PRD：`imx6-edge-gw`（基于 i.MX6ULL 的嵌入式 Linux 工业边缘采集与监控网关）

> [!NOTE]
> 本文档既是项目的 **产品需求文档（PRD）与概要设计（HLD）**，也是你作为 **GitHub 长线开源工程** 持续推进、记录踩坑复盘和面试展示的顶层蓝图。你可以直接将本文档拆分为仓库中的 `README.md`、`docs/PRD.md` 与 `docs/ARCHITECTURE.md`。

---

## 1. 项目定位与目标（Project Charter）

### 1.1 项目背景与业务痛点
在真实工业现场、储能站、配电房或车载边缘环境中，底层存在大量异构传感器与工业总线设备（I2C/SPI/RS485/CAN），现场网络常常不稳定（断网、抖动），且设备需要 7×24 小时无人值守运行。本项目基于 **NXP i.MX6ULL（正点原子阿尔法开发板）**，构建一款低成本、高可靠、弱网不丢数的 **嵌入式 Linux 边缘采集与监控网关**。

### 1.2 项目核心目标
1. **工程闭环目标**：打通“Linux 设备树与内核驱动 → C/C++ 应用层多线程并发与状态机 → `epoll` 网络通信协议 → SQLite3 断网续传 → 硬件看门狗自愈 → 远程固件更新”的完整商用级链路。
2. **个人能力目标**：以项目驱动学习，系统补齐 **纯 C 底层、Linux 驱动子系统、TCP/IP 与 `epoll`、Modbus/MQTT、CMake 交叉编译、GDB/Valgrind/perf 调优**，达到西安嵌入式 Linux 实习录用标准。
3. **GitHub 展示目标**：通过 `v0.1` 到 `v1.0` 的规范化迭代、真实压力测试数据、架构图与踩坑日志，打造一个让面试官一眼看出“工业级工程素养”的代表作仓库。

### 1.3 明确的非目标（Non-Goals / 避坑边界）
> [!WARNING]
> 明确“不做什么”与“做什么”同样重要，以下内容超出 i.MX6ULL 硬件物理边界或偏离嵌入式核心竞争力，**严格禁止盲目加入**：
- **不做 1080P H.264/H.265 实时软硬编解码**：i.MX6ULL 为单核 Cortex-A7（800MHz），**无硬件 VPU/GPU**，强行跑高清软编会导致 CPU 100% 卡死。视觉扩展仅限低帧率 MJPEG 采集与按需抓拍。
- **不做高大上的 Web 前端大屏或复杂 Qt 美工界面**：上位机以 Python/C++ 命令行工具、轻量状态监控或开源工具（Wireshark/Modbus Slave/MQTTX）验证为主，把 90% 精力聚焦在板端底层与系统稳定性。
- **不一次性堆砌全部功能**：严格按版本里程碑推进，确保每一个版本都可编译、可上板运行、有真实测试数据。

---

## 2. 硬件平台与非功能指标（Baseline & NFR）

### 2.1 硬件资源映射（正点原子阿尔法 i.MX6ULL）

| 模块分类 | 板载硬件/外设 | 硬件接口 | 内核驱动框架 | 项目中的业务角色 |
| :--- | :--- | :--- | :--- | :--- |
| **主控核心** | NXP i.MX6ULL（Cortex-A7, 512MB DDR3, 8GB eMMC） | SoC | Linux Kernel + Device Tree | 网关主控与本地边缘计算 |
| **本地传感器 1** | AP3216C（光照/接近/红外） | I2C1 | Linux I2C 子系统 | 模拟现场环境光照与人员靠近检测 |
| **本地传感器 2** | ICM-20608（六轴加速度/陀螺仪） | ECSPI3 | Linux SPI 子系统 | 模拟工业设备震动/倾角异常监测 |
| **工业南向总线** | 板载 RS485 / UART（配 15 元 USB-RS485/TTL 连 PC） | UART | TTY / `libmodbus` | 对接 PC 端 Modbus Slave 模拟器（模拟电表/PLC） |
| **本地事件输入** | 板载按键 KEY0 | GPIO 中断 | Input 子系统 + 定时器消抖 | 模拟现场急停/告警消音/模式切换按键 |
| **声光告警执行** | 板载 LED / 蜂鸣器 | GPIO | Misc / GPIO 子系统 | 本地越限声光告警与心跳运行指示 |
| **网络通信** | 百兆以太网 ENET1/ENET2（或板载 WiFi） | RMII / SDIO | TCP/IP 协议栈 | 北向数据上报、远程指令控制与 OTA |
| **系统可靠性** | 片内硬件看门狗（WDOG） | 片内总线 | `/dev/watchdog` | 应用死锁或系统卡死时自动硬件复位 |
| **选配扩展 A** | 25 元免驱 USB UVC 摄像头 | USB Host | V4L2（`mmap` 零拷贝） | 告警瞬间抓拍 JPG / 低帧率 MJPEG 预览 |
| **选配扩展 B** | 板载 CAN 接口 / RGB 触摸屏 | FlexCAN / LCDIF | SocketCAN / Framebuffer + LVGL | 车载/储能总线收发 或 本地触摸监控面板 |

### 2.2 量化非功能验收指标（NFR —— 写进简历的核心数字）
- **采样与转发性能**：本地传感器 + Modbus RTU 联合采集频率 ≥ 5–10 Hz，局域网端到端上报延迟 < 50 ms。
- **弱网可靠性**：物理拔掉网线 10 分钟后重新插上，本地 SQLite 缓存的离线数据 **100% 按时序补传，零丢包、零重复**。
- **资源占用红线**：常规采集上报模式下，整机 CPU 占用率 < 25%，网关主进程 RSS 内存占用 < 20 MB；开启选配 V4L2 低帧率 MJPEG 预览时，整机 CPU 占用率控制在 < 65%。
- **长稳拷机**：连续运行 ≥ 24 小时无段错误（Crash）、无内存泄漏（`Valgrind`/`ASAN` + 定时记录 RSS 曲线验证）、无文件句柄泄漏（`ls /proc/<pid>/fd` 数量恒定）。
- **自愈能力**：人为 `kill -9` 杀掉主进程或注入死循环后，守护机制/硬件看门狗在 ≤ 10 秒内自动拉起/复位并恢复采集与重连。

---

## 3. 产品需求文档（PRD：功能模块与优先级）

按 **P0（核心必做，构成实习面试核心竞争力）**、**P1（商用进阶，大幅拉高简历含金量）**、**P2（按求职赛道二选一的亮点扩展）** 划分：

### 3.1 内核驱动与系统底座（P0）
- **F1.1 设备树定制**：在正点原子标准内核基础上，规范整理独立 `.dts` 节点，排查并记录 `pinctrl` 引脚复用冲突。
- **F1.2 I2C / SPI 传感器驱动**：手写 `ap3216c_drv.ko` 与 `icm20608_drv.ko`，掌握驱动与设备树匹配（`of_match_table`）、字符设备注册、内核与用户空间数据拷贝（`copy_to_user`）及互斥锁保护。
- **F1.3 按键中断与异步事件驱动**：基于 `Input` 子系统编写按键驱动，实现**中断顶半部 + 内核定时器消抖 + 工作队列/事件上报**，用户层支持 `poll`/`epoll` 阻塞监听，杜绝盲轮询占满 CPU。
- **F1.4 声光告警控制驱动**：编写 Misc 设备驱动控制 LED 与蜂鸣器，使用原子变量或互斥体防止多线程并发控制产生竞态。

### 3.2 南向多源数据采集（P0）
- **F2.1 统一数据模型**：定义统一的传感器遥测结构体（时间戳 `ms`、设备 ID、数据类型、原始值/工程值、质量戳/有效位），屏蔽底层 I2C/SPI/Modbus 差异。
- **F2.2 本地与工业总线混合采集**：
  - 采集线程定时读取 `/dev/ap3216c`、`/dev/icm20608`；
  - 交叉编译集成 **`libmodbus`**，通过串口/RS485 以 **Modbus RTU** 协议轮询 PC 端 Modbus Slave 模拟器（模拟工业温湿度/电压电流寄存器），支持通信超时退避重试。

### 3.3 并发解耦与本地规则告警（P0）
- **F3.1 线程安全环形缓冲区（RingBuffer）**：**纯手写**固定容量 RingBuffer（`pthread_mutex_t` + `pthread_cond_t` 或 C++11 `std::mutex` + `std::condition_variable`），解耦“采集生产者”与“处理/转发消费者”，满队列时执行可配置的丢弃最旧帧策略（防止 OOM）。
- **F3.2 边缘规则引擎（轻量版）**：支持配置文件（JSON/INI）动态设定告警阈值（如光照突降、震动超限、Modbus 温度过高）；触发越限时，自动驱动蜂鸣器/LED 报警、写入高级别告警日志，并支持板载按键消音。

### 3.4 本地持久化与断网续传（P0）
- **F4.1 SQLite3 WAL 模式存储**：交叉编译 SQLite3，初始化开启 `PRAGMA journal_mode=WAL;` 与合适的 `synchronous` 级别，提高并发性能并降低工业现场意外断电导致数据库损坏的概率。
- **F4.2 断网缓存与断点续传**：
  - 网络正常：实时上报，收到服务端 ACK 后丢弃内存帧；
  - 网络断开或发送超时：自动转存至 SQLite 本地待发队列；
  - 网络恢复：后台续传协程/线程按时间戳分批读取（如每次 20 条）补发，收到服务端 ACK 后执行事务删除；
  - 容量保护：设置本地最大缓存条数（如 50,000 条），超限时自动清理最旧历史数据，防止写满 eMMC。

### 3.5 北向双模网络通信（P0 + P1）
- **F5.1 原生 TCP + `epoll` 自定义二进制协议（P0 必做）**：
  - 板端基于 **非阻塞 Socket + `epoll`（边缘/水平触发对比验证）** 构建通信引擎，对接你用 Python/C++ 在 PC 上编写的测试服务端；
  - 完整实现：**粘包/拆包解析状态机、CRC16 完整性校验、应用层心跳保活（Heartbeat）、断线指数退避重连（1s → 2s → 4s → 最大 30s）、服务端下发远程控制指令（开关 LED/蜂鸣器、动态修改告警阈值）**。
- **F5.2 商用 MQTT 上云通道（P1 进阶）**：
  - 交叉编译集成 **Paho MQTT C**（或 Mosquitto），支持通过 JSON 载荷对接本地 EMQX / Mosquitto Broker；
  - 开启 **QoS 1** 与 **LWT（Last Will and Testament，遗嘱机制）**，模拟设备掉电后服务端实时感知下线。

### 3.6 运维加固与固件更新（P0 + P1）
- **F6.1 分级轮转日志系统（P0）**：自研轻量线程安全日志模块（`DEBUG/INFO/WARN/ERROR`），支持输出到终端与本地文件，单文件满 5 MB 自动轮转、最多保留 3 份，避免占满存储。
- **F6.2 硬件看门狗与崩溃现场捕获（P0）**：打开 `/dev/watchdog` 定时喂狗；注册 `SIGSEGV`/`SIGABRT` 信号处理函数，异常崩溃时写入 backtrace 堆栈日志；配合守护脚本与开机自启实现无人值守恢复。
- **F6.3 应用层简易 OTA 升级（P1）**：服务端下发升级指令及新版本二进制下载地址/数据包 → 网关下载至临时目录 → 校验 **SHA256** → 备份旧版本程序 → 原子替换并重启服务；若新版本启动后 15 秒内未完成健康上报，启动脚本自动回滚旧版本。

### 3.7 赛道选配模块（P2，二选一即可）
- **分支 A（适合投西安诺瓦星云 / 海康 / 大华 / 安防显控）**：外接免驱 USB 摄像头，基于 **V4L2（`VIDIOC_QBUF/DQBUF` + `mmap` 零拷贝）** 采集 640×480@10–15fps MJPEG 流；支持告警触发瞬间抓拍 JPG 图片并上传，以及按需开启轻量 HTTP-MJPEG 实时画面查看。
- **分支 B（适合投比亚迪 / 中科创达 / 汇川 / 车载储能）**：基于板载 CAN 口实现 **SocketCAN** 帧收发与过滤解析（用 CAN 盒或回环模式测试），或移植轻量 **LVGL** 在板载 LCD 触摸屏实时显示传感器曲线、网络状态与本地阈值设置。

---

## 4. 系统架构与协议规范（HLD & Protocol Spec）

### 4.1 整体软件架构与线程数据流

```mermaid
flowchart TD
    subgraph Hardware["硬件与内核层 (Kernel Space - i.MX6ULL)"]
        DRV_I2C["AP3216C I2C 驱动"]
        DRV_SPI["ICM-20608 SPI 驱动"]
        DRV_KEY["KEY Input 中断驱动"]
        DRV_GPIO["LED/BEEP Misc 驱动"]
        DRV_UART["RS485/UART TTY 驱动"]
        DRV_WDT["硬件看门狗 /dev/watchdog"]
    end

    subgraph UserApp["网关主进程 (User Space - C/C++ + CMake)"]
        T_COL["采集线程 (定时轮询 + libmodbus)"]
        T_EVT["事件线程 (poll 监听按键中断)"]
        RB["手写线程安全 RingBuffer"]
        T_BIZ["规则告警与调度线程"]
        DB["SQLite3 本地缓存 (WAL 模式)"]
        T_NET["网络引擎线程 (epoll 非阻塞 TCP / MQTT)"]
        LOG["分级轮转日志模块"]
        WDT_MON["心跳监控与喂狗线程"]
    end

    subgraph Remote["PC 端 / 云端"]
        PC_MOD["Modbus Slave 模拟器"]
        PC_SRV["自研监控服务端 / MQTT Broker"]
    end

    DRV_I2C --> T_COL
    DRV_SPI --> T_COL
    PC_MOD <-->|"RS485 Modbus RTU"| DRV_UART
    DRV_UART <--> T_COL
    DRV_KEY -->|"阻塞唤醒"| T_EVT

    T_COL -->|"写入遥测帧"| RB
    T_EVT -->|"消音/急停事件"| T_BIZ
    RB -->|"消费数据"| T_BIZ
    T_BIZ -->|"越限控制"| DRV_GPIO
    T_BIZ -->|"断网落盘 / 联网补传"| DB
    T_BIZ <-->|"实时上报 & 远程指令"| T_NET
    T_NET <-->|"TCP 二进制协议 / MQTT"| PC_SRV
    WDT_MON -->|"定时喂狗"| DRV_WDT
    T_BIZ -.-> LOG
    T_NET -.-> LOG
```

### 4.2 多线程并发安全约定（面试高频考点）
1. **数据单向流动原则**：采集线程只写 `RingBuffer`，业务线程消费 `RingBuffer`，避免复杂的双向互相回调引发死锁。
2. **明确锁粒度与锁序**：
   - `RingBuffer` 内部独立锁，拷贝完结构体立即释放，**严禁在持锁期间做磁盘 I/O（写 SQLite）或网络 `send()`**；
   - SQLite 连接配置为串行化或由单一存储管理模块访问，彻底规避多线程写库报 `SQLITE_BUSY`。
3. **优雅退出机制**：捕获 `SIGINT`/`SIGTERM`，通过 `std::atomic<bool> g_running` + `eventfd` 唤醒阻塞在 `epoll_wait`/`poll`/条件变量上的全部线程，安全刷盘关闭数据库与释放硬件资源。

### 4.3 自定义二进制通信协议规范（P0 核心：解决粘包/拆包与字节序）

所有多字节整数字段统一采用 **大端序（网络字节序，`htons`/`htonl`）**：

| 字节偏移 | 字段名 | 长度 | 说明 |
| :--- | :--- | :--- | :--- |
| `0..1` | `magic` | 2 Bytes | 固定帧头 `0xAA 0x55`，用于流同步与错位丢弃恢复 |
| `2` | `version` | 1 Byte | 协议版本，当前为 `0x01` |
| `3` | `cmd` | 1 Byte | 命令字：`0x01` 心跳、`0x02` 遥测上报、`0x03` 告警上报、`0x04` 远程控制下发、`0x80|cmd` 应答 ACK |
| `4..5` | `seq` | 2 Bytes | 递增序列号，用于服务端 ACK 精准确认与断网续传去重 |
| `6..7` | `length` | 2 Bytes | `payload` 载荷长度 `N`（范围 `0 ~ 4096`，防畸形大包攻击） |
| `8..(8+N-1)` | `payload` | `N` Bytes | 业务数据载荷（紧凑二进制结构体或 UTF-8 JSON） |
| `(8+N)..(9+N)` | `crc16` | 2 Bytes | 对 `magic` 到 `payload` 末尾计算的 **CRC16-Modbus** 校验码 |

> [!TIP]
> **面试加分点**：针对此协议编写单元测试，专门构造 **半包（一帧拆成两次 `send`）**、**粘包（三帧拼成一次 `send`）**、**夹杂脏字节错位包**、**CRC 篡改包** 喂给解析状态机，把测试用例提交到 GitHub 的 `tests/` 目录里！

---

## 5. GitHub 长线工程结构与运营方案

### 5.1 推荐仓库目录结构（标准工业嵌入式布局）

```text
imx6-edge-gw/
├── README.md                     # 项目门面：架构图、核心指标、快速编译运行、演示 GIF
├── CMakeLists.txt                # 顶层 CMake 工程
├── cmake/
│   └── arm-imx6ull-toolchain.cmake  # 交叉编译工具链配置（支持一键切换 x86 模拟编译与 ARM 编译）
├── drivers/                      # 内核驱动源码与设备树片段
│   ├── dts/                      # 设备树修改 diff / 节点片段
│   ├── ap3216c/                  # I2C 光照接近传感器驱动 + Makefile
│   ├── icm20608/                 # SPI 六轴传感器驱动 + Makefile
│   ├── key_input/                # 按键中断 + 定时器消抖 Input 驱动
│   └── gpio_alarm/               # LED / 蜂鸣器 Misc 驱动
├── app/                          # 网关应用层 C/C++ 源码
│   ├── include/                  # 公共头文件、统一数据模型、协议定义
│   ├── src/
│   │   ├── main.cpp              # 入口、参数解析、信号处理、线程装配
│   │   ├── hal/                  # 硬件抽象层（封装传感器读写 + 支持 x86 Mock 模拟模式）
│   │   ├── collector/            # 本地传感器 + libmodbus RTU 采集模块
│   │   ├── core/                 # 手写 RingBuffer、规则引擎、轮转日志
│   │   ├── storage/              # SQLite3 WAL 断网缓存与续传管理
│   │   ├── network/              # epoll TCP 客户端/协议状态机 + MQTT 适配
│   │   ├── media/                # [P2 选配] V4L2 MJPEG 采集与抓拍
│   │   └── watchdog/             # 硬件看门狗喂狗与健康检查
├── third_party/                  # 第三方库交叉编译脚本（libmodbus / sqlite3 / paho-mqtt）
├── tools/
│   └── pc_server/                # PC 端配套测试服务端（Python/C++，含协议解析、指令下发与压测脚本）
├── tests/                        # 单元测试（RingBuffer 并发测试、协议粘包拆包测试、SQLite 断网模拟）
├── scripts/                      # 交叉编译脚本、NFS 一键部署脚本、开机自启与看门狗脚本
└── docs/
    ├── PRD.md                    # 需求规格文档
    ├── ARCHITECTURE.md           # 架构、线程模型与协议规范
    ├── BENCHMARK.md              # 实测性能报告（CPU/内存/24h拷机/Valgrind截图）
    └── devlog/                   # 踩坑复盘日记（按周/按版本记录真实 Bug 排查过程）
        ├── 01-dts-pinctrl-conflict.md
        └── 02-tcp-sticky-packet-debug.md
```

> [!IMPORTANT]
> **强烈建议增加 `x86 Mock 编译模式`**：在 `app/src/hal/` 层做一层接口抽象，当你在图书馆/宿舍没带开发板时，也能在 Ubuntu 上用 x86 本地编译运行单元测试、协议压测和 Valgrind 内存检测，开发效率直接翻倍！

### 5.2 GitHub 长线记录与最小闭环规范
把开发过程当成一个真实的商业开源软件来运营，严格执行以下 4 条习惯：

1. **按 Milestone 建 Issue**：在 GitHub 上建立 `v0.1` 到 `v1.0` 的 **Milestones**，每个小功能先提一个 **Issue**（写清目标、输入输出、验收条件），做完再关闭，形成清晰的工程推进轨迹。
2. **规范 Commit Message**：使用工业界通用的前缀格式，避免 `update`、`fix bug` 这类无意义提交：
   - `drv(ap3216c): add i2c client driver and dts node`
   - `feat(core): implement thread-safe ringbuffer with condvar`
   - `fix(net): handle partial packet framing in epoll read loop`
   - `perf(storage): enable sqlite WAL mode to reduce write latency`
   - `docs(devlog): record pinctrl conflict troubleshooting on imx6ull`
3. **坚持写 `docs/devlog/` 踩坑复盘**：每解决一个耗时超过 1 小时的真问题（驱动加载报错、设备树冲突、交叉编译链接失败、死锁、内存泄漏、粘包错位），用统一模板记录：
   - **现象与完整报错日志** → **最初的错误猜测** → **排查工具与命令（`dmesg`/`gdb`/`tcpdump`）** → **根本原因** → **修复方案与验证结果**。
   - *价值*：这些日志在面试前翻一遍，就是你最真实、最有杀伤力的面试素材库。
4. **每个版本打 Git Tag 并发布 Release**：每完成一个里程碑，在 GitHub 打 Tag（如 `v0.3.0`），在 Release Notes 里附上该版本的架构变化和真实运行终端截图/测试数据。

---

## 6. 10 周里程碑计划与验收清单（`v0.1` → `v1.0`）

按当前时间（2026 年 12 月初）规划，正好覆盖 **期末收尾 + 寒假 + 明年 3 月西安春招日常实习投递黄金期**：

| 版本里程碑 | 建议周期 | 核心交付内容 | 必须通过的“真机 + 异常”验收测试 |
| :--- | :--- | :--- | :--- |
| **`v0.1` 工程底座与驱动闭环** | 第 1–2 周 | 搭建 GitHub 仓库与 CMake 交叉编译环境；完成 4 个核心驱动（AP3216C/ICM-20608/按键中断/声光告警）编译、上板加载及基础读写测试。 | `insmod` 加载零报错；`dmesg` 日志清晰；快速连按按键 20 次无抖动误触发；能用脚本一键把 `.ko` 和程序同步到板端 NFS。 |
| **`v0.2` 并发核心与日志系统** | 第 3–4 周 | 完成手写线程安全 RingBuffer、采集/业务多线程解耦、本地规则阈值告警、分级轮转日志及 x86 Mock 单元测试。 | 在 x86 下跑通 RingBuffer 高并发读写测试且 **Valgrind 0 内存泄漏**；上板遮挡 AP3216C 光照传感器，1 秒内触发蜂鸣器报警，按下 KEY0 立即消音。 |
| **`v0.3` `epoll` 网络与自定义协议** | 第 5–6 周 | 完成板端 `epoll` 非阻塞 TCP 引擎、二进制协议解析状态机（CRC16+心跳+重连）及 PC 端监控服务端。 | 单元测试通过**粘包/半包/错位包/错 CRC 包**全部用例；`tcpdump` 抓包核对大端字节序；PC 端下发指令可实时远程开关板端 LED 和动态修改告警阈值。 |
| **`v0.4` 工业总线与断网续传** | 第 7–8 周 | 交叉编译集成 `libmodbus`（对接 PC 端 Modbus Slave）和 `SQLite3`（开启 WAL 模式），实现完整的断网缓存与自动续传；可选接入 Paho-MQTT。 | **核心验收**：稳定采集时**物理拔掉网线 3 分钟**，观察数据转存 SQLite；插回网线后，服务端按时间戳完整补齐离线数据，**0 丢包、0 乱序**，随后本地缓存自动清理释放。 |
| **`v0.5` 商用加固与 24h 压测** | 第 9 周 | 接入硬件看门狗 `/dev/watchdog`、异常信号堆栈捕获、开机自启脚本；完成 24 小时连续拷机，产出 `docs/BENCHMARK.md`。 | **异常注入验收**：`kill -9` 杀主进程或注入死循环后 ≤ 10s 自动恢复；24h 拷机后检查 `top` 内存曲线和 `/proc/<pid>/fd` 文件句柄数，证明无泄漏。 |
| **`v1.0` 赛道选配与投递收口** | 第 10 周 | **二选一**：加 **V4L2 低帧率 MJPEG 抓拍/预览** 或 **SocketCAN / LVGL 界面**（及简易 OTA 演示）；打磨 `README.md`、录制 1 分钟板端演示视频/GIF、同步产出简历项目描述。 | 完整展示演示视频，对照简历逐条自测面试高频追问，**立刻投递西安第一批嵌入式 Linux 实习**。 |

---

## 7. 启动前的 3 个准备动作（今晚就能做）

1. **建好 GitHub 仓库**：创建一个名为 `imx6-edge-gw` 的仓库，把本文档放进 `docs/PRD.md`，按 5.1 节建好空目录框架与 `.gitignore`（忽略 `.o`、`.ko`、`build/`、编译产物，**绝不把庞大的内核源码树提交到仓库里**，内核只保留你修改的驱动源码和设备树片段）。
2. **配齐低成本配件（总共不到 40 元）**：
   - 1 根 **USB 转 RS485（或 USB 转 TTL）线**（用来把板子和电脑连起来跑真实的 Modbus RTU 通信）；
   - 如果未来打算选做 V4L2 视觉分支，顺手买 1 个 **25 元左右的免驱 USB UVC 摄像头（支持 MJPEG 输出）**。
3. **建立第一个 Milestone (`v0.1`)**：先别急着写复杂业务，第一个闭环只盯死 **“CMake 交叉编译跑通 + 4 个驱动上板跑通”**。
