# DevLog 00：i.MX6ULL 开发环境破冰与网络排错记录

- **日期**：2026-12-06
- **硬件平台**：正点原子 I.MX6ULL 阿尔法开发板
- **目标阶段**：v0.0 环境搭建（Check 1 ~ Check 5）

## 1. 环境基线（已确认）

- **目标板内核**：`Linux ATK-IMX6U 4.1.15-ge48931b1 #1 SMP PREEMPT Mon Jun 30 20:27:06 PDT 2025 armv7l`
- **Ubuntu 宿主机**：Ubuntu 20.04.6 LTS (`focal`)，VMware 双网卡模式
- **内网 IP 规划（`192.168.5.0/24`）**：
  - Windows 有线网卡（`Realtek Gaming 2.5GbE`）：`192.168.5.10/24`
  - i.MX6ULL 开发板（`eth1`）：`192.168.5.11/24`
  - Ubuntu 虚拟机桥接网卡（`ens37`）：`192.168.5.12/24`（网关留空，保留 `ens33` NAT 网卡上网）

## 2. Check 进度清单

- [x] **Check 1**：串口登录开发板，确认 `uname -a`
- [ ] **Check 2**：Windows / Ubuntu / 开发板三方互 Ping + 开发板静态 IP 持久化（待补充最终实测输出）
- [ ] **Check 3**：Ubuntu 交叉编译 Hello World 并上板运行
- [ ] **Check 4**：开发板 NFS 挂载 Ubuntu 共享目录
- [ ] **Check 5**：编译配套 Linux 4.1.15 内核源码并成功 `insmod hello_drv.ko`

## 3. 真实踩坑与排错复盘

### 坑 1：网线换口 + APIPA (`169.254.x.x`) 导致 `ping` 不通
- **现象**：Windows `ping 169.254.48.241` 返回“无法访问目标主机”。
- **排查**：通过串口 `dmesg` / 终端日志看到 `eth0: Link is Down`、`eth1: Link is Up - 100Mbps/Full`，发现 `169.254.48.241` 是已拔线的 `eth0` 的自动兜底地址，而当前插线的 `eth1` 尚未配置 IP；同时检查 Windows 网卡发现静态 IP `192.168.5.10` 尚未保存生效。
- **解决**：两端统一改为 `192.168.5.x/24` 静态 IP，并将未插线的 `eth0` 执行 `ifconfig eth0 down` 避免双网卡路由干扰。

### 坑 2：VMware 新增桥接网卡 `ens37` 显示 `Cable unplugged`
- **现象**：Ubuntu 中新添加的桥接网卡 `ens37` 开关灰掉，提示 `Cable unplugged`。
- **排查**：查看 Windows 物理有线网卡状态为 `Disconnected`（开发板断电/物理链路断开），桥接网卡直接映射物理网卡链路状态。
- **解决**：确认 VMware `VMnet0` 明确绑定到有线网卡（而非自动），给开发板通电并保持网线连接后恢复正常。

### 坑 3：开发板静态 IP 重启失效（ConnMan 管理）
- **排查**：通过 `cat /proc/1/comm` 和 `which connmanctl` 确认出厂系统采用 SysVinit + `connman` 管理网络，直接修改 `/etc/network/interfaces` 会与 `connman` 冲突。
- **解决**：使用 `connmanctl config <service> --ipv4 manual 192.168.5.11 255.255.255.0` 持久化（待重启实测后补录完整终端证据）。

## 4. 待补充验证证据（由本人实测后填写）

- [ ] 开发板 `reboot` 后 `ifconfig eth1` 输出
- [ ] Ubuntu 侧 `ping 192.168.5.11` 与 `ping www.baidu.com` 输出
- [ ] `arm-linux-gnueabihf-gcc -v` 版本信息
