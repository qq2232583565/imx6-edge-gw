# DevLog 00：i.MX6ULL 开发环境破冰与排错复盘（v0.0 通关）

- **日期**：2026-12-06 ~ 2026-12-09
- **硬件平台**：正点原子 I.MX6ULL 阿尔法开发板（Cortex-A7, `armv7l`）
- **阶段结论**：**`v0.0` Check 1 ~ Check 5 全部真机验收通过**

## 1. 环境基线（真机实测确认）

- **目标板内核**：`Linux version 4.1.15-ge48931b1 (alientek@ubuntu) (gcc version 5.3.0 (GCC) ) #1 SMP PREEMPT Mon Jun 30 20:27:06 PDT 2025`
- **目标板 C 库**：`GNU C Library (glibc) 2.23`
- **交叉编译工具链**：`gcc-linaro-4.9.4-2017.01-x86_64_arm-linux-gnueabihf`（`glibc 2.19`，向下兼容板端 `glibc 2.23` 与 `4.1.15` 内核）
- **配套内核源码**：`linux-imx-4.1.15-2.1.0-e48931b1-v2.8`（commit 号 `e48931b1` 与板端内核严格对齐，配置 `imx_alientek_emmc_defconfig`）
- **Ubuntu 宿主机**：Ubuntu 20.04.6 LTS (`focal`)，VMware 双网卡（`ens33` NAT 上网 + `ens37` 桥接 `192.168.5.12/24` 连板子与 NFS）
- **内网 IP 规划（`192.168.5.0/24`）**：Windows `192.168.5.10` / 开发板 `eth1` `192.168.5.11` / Ubuntu `ens37` `192.168.5.12`

## 2. Check 验收清单（5/5 全通）

- [x] **Check 1**：串口登录开发板，确认 `uname -a`、`/proc/version` 与 `glibc 2.23`
- [x] **Check 2**：Windows / Ubuntu / 开发板三方互 Ping（0% 丢包，avg 1.2ms）+ Ubuntu 外网正常 + ConnMan 静态 IP 方案确认
- [x] **Check 3**：安装 `gcc-linaro-4.9.4`，交叉编译 `hello_imx6` 上板运行通过
- [x] **Check 4**：Ubuntu `nfs-kernel-server` 导出 `/home/cxl/nfs_root`，开发板通过 `-o nolock,nfsvers=3` 挂载 `/mnt/nfs` 并直接执行 ARM 程序
- [x] **Check 5**：编通配套 `4.1.15-ge48931b1` 内核源码，编出极简 `hello_drv.ko` 在板端完成 `insmod` / `lsmod` / `dmesg` / `rmmod` 全流程

## 3. 核心踩坑与排错复盘

### 坑 1：双网口路由干扰 + APIPA (`169.254.x.x`) 导致无法互通
- **现象**：直连初期板端报 `Destination Host Unreachable`，Windows 报超时；重启后仅执行 `ifconfig eth1 ...` 未关 `eth0` 仍无法互通。
- **根因**：未插线的 `eth0` 保持 `UP` 干扰路由，且系统采用 `connman` 管理网络。
- **修复**：`ifconfig eth0 down` 关闭闲置网口并统一配置 `192.168.5.x/24` 静态 IP；利用 `connmanctl` 持久化配置避免与 `/etc/network/interfaces` 冲突。

### 坑 2：交叉编译器版本与目标板 `glibc 2.23` / `4.1.15` 内核不匹配
- **现象**：Ubuntu `apt` 默认安装的 `arm-linux-gnueabihf-gcc 9.4.0` 对应 `glibc 2.31`，不适合 `4.1.15` 内核及 `glibc 2.23` 根文件系统。
- **排查**：在板端通过 `cat /proc/version` 与 `/lib/libc.so.6` 锁定目标环境基线。
- **修复**：安装 `gcc-linaro-4.9.4` 至 `/usr/local/arm/`，并在 `~/.bashrc` 中将其置于 `$PATH` 首位覆盖系统默认 9.4.0，通过 `which` 和 `-v` 复核。

### 坑 3：Ubuntu 20.04 NFS 与老内核挂载协商失败风险
- **要点**：在板端挂载时显式指定 `mount -t nfs -o nolock,nfsvers=3 192.168.5.12:/home/cxl/nfs_root /mnt/nfs`，规避 `rpc.statd` 锁服务缺失与 NFSv4 协商问题。

### 坑 4：交互式终端粘贴 Makefile 导致 Tab 触发 Bash 自动补全
- **现象**：执行 `make` 报 `Makefile:9: *** missing separator. Stop.`。
- **排查**：用 `cat -A Makefile` 检视不可见字符，发现行首没有 `^I`（Tab），反而被 Bash 自动补全塞进了当前目录唯一的 `hello_drv.c`。
- **修复**：通过编辑器或 `printf '\t'` 生成标准 Tab 缩进，`cat -A` 复核出现 `^I` 后编译一次通过。

## 4. 真机验收日志证据

```text
root@ATK-IMX6U:~# /mnt/nfs/imx6-edge-gw/hello_imx6
Hello i.MX6ULL! Check 3 OK.
root@ATK-IMX6U:~# insmod /mnt/nfs/imx6-edge-gw/hello_drv.ko
[ 3141.089798] [hello_drv] module loaded on i.MX6ULL!
root@ATK-IMX6U:~# lsmod
Module                  Size  Used by
hello_drv                730  0
root@ATK-IMX6U:~# rmmod hello_drv
[ 3160.531699] [hello_drv] module unloaded!
```
