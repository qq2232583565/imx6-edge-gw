# `imx6-edge-gw` 实测性能与可靠性基准报告（`v0.5.0`）

> 本文档所有数据均采集自 **NXP i.MX6ULL（正点原子 Alpha 开发板）真机** 与 **Ubuntu 20.04 Valgrind Memcheck**，零虚构数据，均可通过仓库内脚本完整复现。

---

## 1. 测试环境基线

| 项目 | 配置详情 |
| :--- | :--- |
| 目标硬件 | NXP i.MX6ULL（单核 ARM Cortex-A7，528 MHz） |
| 板端内核与运行库 | Linux `4.1.15-ge48931b1 #1 SMP PREEMPT armv7l` / `glibc 2.23` |
| 交叉工具链 | `gcc-linaro-4.9.4-2017.01-x86_64_arm-linux-gnueabihf`（`-std=c++11`） |
| 板端加载驱动 | 4 个自研外部内核模块：`gpio_alarm.ko`、`key_input.ko`、`ap3216c_drv.ko`、`icm20608_drv.ko` |
| 全负载运行模式 | 7 线程并发（`main` / `collector` / `event(KEY0)` / `business` / `epoll_net` / `modbus` / `watchdog`）+ SQLite3 WAL + `libmodbus 3.1.10` |

---

## 2. 全负载资源占用实测（`scripts/benchmark_monitor.sh 60 5`）

在板端同时启用 I2C（AP3216C 5Hz）、SPI（ICM-20608 5Hz）、Modbus TCP（1Hz）、`epoll` 二进制协议上报（1Hz）与 SQLite3 WAL 统一发件箱下连续采样 60 秒（每 5 秒读取 `/proc/<pid>/stat`、`/proc/<pid>/status`、`/proc/<pid>/fd`）：

| 指标 | PRD 验收红线 | 实测结果 | 达标情况 |
| :--- | :--- | :--- | :--- |
| 平均 CPU 占用 | `< 15%` | **`1.08%`**（范围 `0.80% ~ 1.20%`） | 远超目标（13.9x 余量） |
| 物理内存 `VmRSS` | `< 32 MB` | **`3,588 KB`（约 3.50 MB）**，`delta = 0 KB` | 远超目标，零增长 |
| 打开文件句柄 `FD` | 恒定无泄漏 | **`13 → 13`（`delta = 0`）** | 零句柄泄漏 |
| 活跃线程数 | 稳定无派生失控 | 恒定 **`7`** 线程 | 稳定可控 |

<details>
<summary>展开查看原始 12 点采样记录（PID=909）</summary>

```text
Timestamp           | Elap(s) |  CPU(%) | VmRSS(KB) |  FDs | Threads
--------------------+--------+---------+-----------+------+--------
2024-12-04 17:14:34 |      5 |   1.00% |      3588 |   13 |       7
2024-12-04 17:14:39 |     10 |   1.20% |      3588 |   13 |       7
2024-12-04 17:14:44 |     15 |   1.00% |      3588 |   13 |       7
2024-12-04 17:14:49 |     20 |   1.20% |      3588 |   13 |       7
2024-12-04 17:14:55 |     25 |   1.00% |      3588 |   13 |       7
2024-12-04 17:15:00 |     30 |   1.20% |      3588 |   13 |       7
2024-12-04 17:15:05 |     35 |   1.20% |      3588 |   13 |       7
2024-12-04 17:15:11 |     40 |   1.00% |      3588 |   13 |       7
2024-12-04 17:15:16 |     45 |   1.20% |      3588 |   13 |       7
2024-12-04 17:15:21 |     50 |   1.20% |      3588 |   13 |       7
2024-12-04 17:15:26 |     55 |   0.80% |      3588 |   13 |       7
2024-12-04 17:15:32 |     60 |   1.20% |      3588 |   13 |       7
```

</details>

---

## 3. 通信延迟、断网续传与故障自愈实测

| 验证项 | 测试方法 | 实测结果 |
| :--- | :--- | :--- |
| 北向二进制协议 RTT | Ubuntu `tcpdump -i ens37 -XX port 9000` 抓包（137B 遥测帧 `0xAA55...` → 12B ACK 帧 `0x82`） | **`0.408 ms`**（PRD 目标 `< 50 ms`） |
| 本地越限声光告警 | 真机遮挡 AP3216C（`ALS=2<80, PS=1023>200`）+ KEY0 硬件中断消音 | **`205 ms`** 触发，按键即时静音 |
| 拔网线 + 跨重启断点续传 | 物理拔掉板端网线并跨进程重启，积压 68 帧后插回网线 | **10 ms 重连**，首批 16 帧 **9 ms** 事务批删，**~0.5 s 全部 68 帧清零** |
| 南向 Modbus 故障隔离 | 停止南向 PLC 从站模拟掉线 | `mask` 由 `0x7` 平滑降级至 `0x3`，本地 I2C/SPI 5Hz 采集 **0 ms 卡顿** |
| 进程暴毙自动自愈 | `scripts/start_gw.sh` 守护下执行 `kill -9`（退出码 `rc=137`） | **`2.0 s`** 自动拉起新进程（PRD 目标 `≤ 10 s`） |
| 崩溃黑匣子与信号安全 | 板端执行 `--test-crash` 触发 `SIGSEGV`（信号 11） | 完整捕获并落盘 **5 层 ARM 调用栈**（支持 `addr2line` 符号反解） |
| 优雅退出耗时 | `scripts/stop_gw.sh` 下发 `SIGTERM` | **`201 ms`** 内 6 工作线程 + SQLite WAL Checkpoint 全退干净 |

---

## 4. 宿主机 x86 单元测试与 Valgrind 内存审计

全部 6 套 CTest 单元测试在 Ubuntu 20.04 x86_64 下 100% 通过；核心基础组件均通过 `valgrind --leak-check=full --error-exitcode=1` 零泄漏零错误验证：

| 测试套件 | 核心验证覆盖 | Valgrind 结果 |
| :--- | :--- | :--- |
| `test_ring_buffer` | FIFO 环绕、DropOldest/RejectNew、4P2C 10 万帧并发校验和 `5000050000` | `0 bytes in 0 blocks`, `0 errors`（26/26） |
| `test_logger` | 日志分级过滤、文件轮转与备份上限、多线程 2,000 行无交错 | `0 bytes in 0 blocks`, `0 errors`（323/323） |
| `test_protocol` | CRC16-Modbus 标准向量 `0x4B37`、逐字节半包、3 帧粘包、脏字节/假帧头滑窗恢复、错 CRC 恢复、超长畸形包拦截 | `0 bytes in 0 blocks`, `0 errors`（47/47） |
| `test_offline_store` | SQLite3 WAL 模式确认、FIFO 顺序、容量上限滚动淘汰、跨重启持久化、事务批删、多线程并发读写 | `0 bytes in 0 blocks`, `0 errors`（1,349/1,349） |
| `test_rule_engine` | 配置文件解析、多维越限判定、KEY0 消音与恢复自动解锁 | CTest `PASS` |
| `test_reliability` | 看门狗健康门控防假活（冻结心跳拒绝喂狗）、`fork()` 子进程真 `SIGSEGV` 捕获与堆栈落盘 | CTest `PASS` |

> **如何跑 24 小时长期拷机**：在开发板串口执行 `/mnt/nfs/imx6-edge-gw/start_gw.sh &` 后运行 `/mnt/nfs/imx6-edge-gw/benchmark_monitor.sh 86400 60`，结果将持续写入 `/tmp/imx6-edge-gw-bench.csv`。