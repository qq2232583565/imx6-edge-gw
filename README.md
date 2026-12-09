# imx6-edge-gw

基于 **NXP i.MX6ULL（正点原子阿尔法开发板）** 的嵌入式 Linux 多协议边缘监控网关，面向弱网工业/边缘场景，完整覆盖 **Linux 内核驱动 → C/C++ 多线程并发引擎 → `epoll` 二进制网络协议 → Modbus RTU & SQLite3 WAL 断网续传 → 硬件看门狗与长稳压测** 的全链路工程实践。

> 详细需求规格与架构设计见 [docs/PRD.md](docs/PRD.md)。

## 硬件与系统基线

- **主控平台**：NXP i.MX6ULL（ARM Cortex-A7, `armv7l`），正点原子阿尔法开发板
- **目标板内核**：`Linux 4.1.15-ge48931b1`（正点原子出厂 Linux 系统）
- **开发宿主机**：Ubuntu 20.04.6 LTS（VMware 双网卡：NAT 上网 + 桥接内网 `192.168.5.0/24`）
- **规划外设**：AP3216C (I2C)、ICM-20608 (SPI)、KEY0 (GPIO 中断 / Input)、LED & BEEP (GPIO / Misc)、RS485/UART (Modbus RTU)、`/dev/watchdog`

## 仓库目录结构

```text
imx6-edge-gw/
├── cmake/              # 交叉编译工具链配置（支持 ARM / x86 Mock 切换）
├── drivers/            # Linux 内核驱动源码与设备树节点片段
│   ├── dts/            # 设备树修改 diff / 节点片段
│   ├── ap3216c/        # I2C 光照/接近传感器驱动
│   ├── icm20608/       # SPI 六轴传感器驱动
│   ├── key_input/      # 按键中断 + 定时器消抖 Input 驱动
│   └── gpio_alarm/     # LED / 蜂鸣器 Misc 驱动
├── app/                # 网关应用层 C/C++ 源码
│   ├── include/        # 公共头文件、统一数据模型、协议定义
│   └── src/
│       ├── hal/        # 硬件抽象层（支持板端真机与 x86 Mock）
│       ├── collector/  # 本地传感器 + libmodbus RTU 采集模块
│       ├── core/       # 线程安全 RingBuffer、规则引擎、轮转日志
│       ├── storage/    # SQLite3 WAL 断网缓存与续传
│       ├── network/    # epoll 非阻塞 TCP 协议引擎 / MQTT 适配
│       └── watchdog/   # 硬件看门狗喂狗与健康监控
├── third_party/        # 第三方库交叉编译脚本（libmodbus / sqlite3 等）
├── tools/pc_server/    # PC 端配套监控服务端与压测脚本
├── tests/              # 单元测试（RingBuffer / 协议粘包拆包 / 断网模拟）
├── scripts/            # 构建、NFS 部署与开机自启脚本
└── docs/
    ├── PRD.md          # 产品需求文档与顶层架构
    └── devlog/         # 真实工程排错与踩坑复盘日志
```

## 里程碑进度

- [x] **v0.0 环境破冰**（已完成）：串口登录确认内核版本 → 三方互 Ping 与静态 IP → 交叉编译 Hello World → NFS 挂载 → 配套内核编译与极简 `.ko` 加载
- [ ] **v0.1 工程底座与驱动闭环**（下一步）：CMake 交叉编译框架 + AP3216C / ICM-20608 / KEY0 中断消抖 / LED&BEEP 四个核心驱动
- [ ] **v0.2 并发核心与日志系统**：手写线程安全 RingBuffer + 多线程解耦 + 本地规则告警 + 轮转日志 + x86 Mock 单元测试
- [ ] **v0.3 网络引擎与自定义协议**：`epoll` 非阻塞自定义二进制协议（粘包/拆包、CRC16、心跳重连）+ PC 端监控服务端
- [ ] **v0.4 工业总线与断网续传**：交叉编译 `libmodbus`（RS485 对接 Modbus Slave）+ SQLite3 WAL 模式断网落盘与自动续传
- [ ] **v0.5 商用加固与 24h 压测**：`/dev/watchdog` + `SIGSEGV` 现场捕获 + 24 小时拷机与性能指标实测

## 开发与提交规范

- Commit 规范：`<type>(<scope>): <subject>`（如 `chore(repo): init project skeleton and docs`、`drv(ap3216c): ...`、`feat(core): ...`、`fix(net): ...`、`docs(devlog): ...`）
- 严禁向仓库提交庞大的 Linux 内核源码树、`.ko`/`.o` 编译产物、运行日志及敏感凭据。
