# ImmortalWrt for the BGW320-505 (BCM96858, Linux 4.1.45)

Self-built system image for the AT&T/Humax **BGW320-505** gateway (Broadcom
**BCM96858**, 4×Cortex-A53): a mainline-ish **Linux 4.1.45** kernel, the vendor
**4.1.51 module stack** (rdpa / dhd / pktflow / …) rebuilt or byte-adjusted so
it matches this kernel's ABI, and an **ImmortalWrt 25.12** rootfs on top.

Everything here is reproducible from this repository: the kernel compiles from
source, the module set is prebuilt-but-hashed, the rootfs is assembled from a
pinned upstream tarball plus the device overlay, and CI builds the same three
artefacts.

> **Scope.** This is a personal reverse-engineering project for one specific
> board. Flashing overwrites the bootloader slot contents; a mistake costs an
> evening with a serial cable. Read [刷机](#刷机) and [回滚](#回滚) before you
> touch anything, and keep the two rollback images (`p2`/`p3`) on your PC.

---

## 目录

| 路径 | 内容 |
|---|---|
| `kernel/` | Linux 4.1.45 source (Broadcom-flavoured), ABI-tuned for the vendor modules |
| `hnd/`, `bcmdrivers/`, `kernel-include/` | BCM driver sources linked into `vmlinux` |
| `dts/` | `96858` device tree sources |
| `hostTools/` | host tools needed to package images (`cmplzma`, …) |
| `prebuilt/modules/4.1.45-extra.tar.gz` | 181 modules for `/lib/modules/4.1.45/extra` |
| `prebuilt/vendor-modules/` | untouched vendor 4.1.51 modules that must stay binary |
| `prebuilt/p2slot-cfe34.img` | 10 MiB **bootfs** base (CFE 0034 + cferam + fallback DTB/kernel slot) |
| `prebuilt/p2slot-cfe33.img` | 旧 CFE 0033 bootfs 基线（历史备份；当前构建不使用） |
| `rootfs/` | device overlay, `scripts/build-image.sh`, `prebuilt/`, upstream anchor |
| `scripts/` | `fetch-toolchain.sh`, `build-kernel.sh`, `mk-vmlinux-lz.py`, `mk-bootfs.py` |
| `.github/workflows/build.yml` | CI: kernel / rootfs / bootfs / release jobs |

Three artefacts come out of a full build:

| 产物 | 大小 | 去处 |
|---|---|---|
| `Image` (+ `vmlinux`) | ~8.7 MB | 打包进 bootfs（回退）并内嵌进 rootfs 的 OS 容器 |
| `bootfs.img` | 10,485,760 B | eMMC `p2`（slot 1）或 `p6`（slot 2）：CFE 0034 + 回退内核/DTB |
| `rootfs.img` | 201,326,592 B | eMMC `p3`（slot 1）或 `p7`（slot 2）：squashfs + 0x08000000 处内嵌内核+DTB |

---

## 快速编译

### 0. 依赖

```bash
sudo apt install build-essential bc bison flex libssl-dev rsync unzip \
                 python3 squashfs-tools xz-utils cpio git
# 只有本地编 rootfs 才需要：
sudo apt install gawk gettext libncurses-dev swig zlib1g-dev libelf-dev \
                 subversion mercurial ecj fastjar java-propose-classpath
```

磁盘：内核约 15 GB，rootfs 约 40 GB（含 feeds 与 `world` 构建）。

### 1. 内核（约 3 分钟，与板上 `#172` 一致的构建身份）

```bash
git clone https://github.com/Enthlinn/ImmortalWrt-BGW320-505-kernel-4.1.45
cd ImmortalWrt-BGW320-505-kernel-4.1.45

scripts/fetch-toolchain.sh          # kernel.org gcc 5.5.0 nolibc aarch64 + 2 个 host 库
scripts/build-kernel.sh             # 产出 out/Image、out/vmlinux、out/*.dtb
```

想换构建标识（`uname -a` 里那个 `#172`）：

```bash
BUILD_VERSION=173 BUILD_TIMESTAMP="Mon Dec 15 12:00:00 CST 2026" \
BUILD_USER=you BUILD_HOST=yourhost scripts/build-kernel.sh Image
```

### 2. rootfs 镜像（约 1 小时，需要 40 GB）

需要一个 ImmortalWrt **25.12 armsr/armv8** 的 `rootfs.tar.gz` 作底（CI 的
`rootfs-image` job 会自己从源码 `make world` 编出来并上传为 artifact；也可以
用官方 25.12 的 armsr/armv8 rootfs 包，只要内核/包版本对得上）：

```bash
cd rootfs
BGW_BASE_SHA256=<那个 tarball 的 sha256> \
  scripts/build-image.sh --base /path/to/immortalwrt-25.12-...-rootfs.tar.gz --out-dir out \
    --kernel-lz ../out/vmlinux.lz --dtb factory
# 产物：out/install-rootfs-owrt2512-v22.6.img（正好 201,326,592 B）
```

`build-image.sh` 做的事：解开 base tarball → 覆盖 `files/`（设备 overlay）→
删 `deletions.txt` 里的路径 → 装入 `prebuilt/modules/4.1.45-extra.tar.gz` →
按 `modes.txt` 设权限 → `mksquashfs`（xz, 128K）→ 补齐到 201,326,592 B →
（给了 `--kernel-lz` 时）在偏移 `0x08000000` 处写入内核+DTB 容器
（`scripts/mk-os-container.py`，格式同 bootfs 条目链，条目 `vmlinux.lz` +
`96858.dtb`）。CFE 0034（0033 起同一布局）从 rootfs 分区这个偏移读内核/DTB，所以刷 rootfs 就
连内核一起换；旧 rootfs 镜像（该偏移为 0）时 CFE 回退到 bootfs 里的副本。
`BGW_PROFILE=exact` 时会额外比对 `EXPECTED_MD5`（本地逐字节复现用）；
`BGW_EXPECT_MD5=""` 可跳过那一项。

CI 里这一步是**从源码编 world**：`rootfs-image` job clone 上游 at
`upstream-anchor.txt` 的 commit，喂 `seed-armsr-armv8.config` +
`base-overrides.config` 后整树 `make world`，再走同一个 `build-image.sh`
组装。所以 CI 产物与本地产物内容一致、字节可能不同（mksquashfs 版本差异）。

### 3. bootfs 镜像（几秒）

```bash
scripts/mk-vmlinux-lz.py --kernel out/Image --out out/vmlinux.lz      # BRCM 20B 头 + LZMA_ALONE
scripts/mk-bootfs.py --kernel-lz out/vmlinux.lz --out out/bootfs.img # 替换 base 里的 vmlinux.lz
```

`mk-bootfs.py` 以 `prebuilt/p2slot-cfe34.img`（CFE 0034 基线）为底，**只替换
`vmlinux.lz`**（需要时可用 `--dtb` 换 DTB），其余条目（`cferam.000`、
`secmfg/secram`、`hashes.*` …）逐字节保留并重算校验，输出仍是 10 MiB 定长。
bootfs 里的 `vmlinux.lz`/`96858.dtb` 是旧 rootfs 镜像的回退副本。

参考值（本仓库当前 HEAD + 本机 liblzma 应能复现；runner 的 liblzma 不同会
重新编码 LZMA 流，md5 随之改变）：

```
bootfs.img   0e6da9f65100777c7a11d0438b28eb33   10,485,760 B
```

`prebuilt/p2slot-cfe34.img` 自身 md5 `484b74214c93350e3a8a87c4294aaa5b`
（= `work/cfe-0033/out/p2slot-0034.img` / `deliverables/CFE-0034/p2slot-0034.img`，14 条目，cferam.000 = CFE 0034，1,655,340 B）。旧 `prebuilt/p2slot-cfe33.img`（md5 `40b8cd5f46d840a84000dd50d56b28e9`）保留作历史备份。

CFE 0034 相对 0033 的改动：`/run.html` 保留命令输出、不再刷 `Waiting for connection`；`upload.cgi`/`parse_post_data` 支持直接上传 192 MiB 裸 rootfs 镜像（精确大小 201,326,592 B、`hsqs`、0x08000000+16 处 `vmlinux.lz`），自动写非活动槽、bump mdata、置 gate `BOOT-ALWAYS` 并重启；`/part.html` 显示当前运行槽并禁用该槽写入；首页新增「下次从槽 1/2 启动」按钮并显示当前槽与厂商 CFE 保护状态；`uploadinfo.html` 走响应头。内核/DTB 读取布局与 0033 相同。

> `bootfs` 里带厂商 CFE 与 cferam 的字节，仅 BGW320-505 机主可用于给本机刷机。

### 4. 云编译（推荐）

| 触发 | 做什么 |
|---|---|
| `git push` | `kernel` job：编内核 + 上传 `Image`/`vmlinux`（约 3 分钟） |
| Actions → Run workflow | `rootfs-image` job：整树编 ImmortalWrt rootfs（约 70–80 分钟） |
| 打 tag `v*` | 额外跑 `bootfs` + `release`，产出完整刷机包并发布到 Releases |

```bash
git tag v1.0.0 && git push origin v1.0.0     # 触发完整包 + Release
gh run watch                                  # 看着它跑
```

发布包结构：

```
bgw320-505-<ver>/
  README.md     安装 / 回滚
  VERSION       版本 + 构建时间 + 三个 md5
  bootfs.img    10 MiB
  rootfs.img    192 MiB
  SHA256SUMS
  flash/        install.sh / rollback.sh（宿主侧）
```

---

## 刷机

板子的 flash 布局（eMMC，A/B 双槽）：

```
p1  2 KB    nvram            p6  10 MB   bootfs2   ← slot2 的 CFE 0034 + 回退内核/DTB
p2  10 MB   bootfs1          p7  192 MB  rootfs2   ← slot2 的 squashfs + OS 容器
p3  192 MB  rootfs1          p8/p9       mdata2（槽序号/committed）
p4/p5       mdata1           p13 16 MB   gate（下次启动槽）
p14 3.2 GB  /data（ext4）    p10/p11/p12 wifi/mfg/nvram2
```

**CFE 在 bootfs 里**（`p2`/`p6` 各一份，CFE 0034）；**内核和 DTB 在 rootfs 里**
（`p3`/`p7` 偏移 `0x08000000` 的 OS 容器，rootfs.img 自带），bootfs 里的
`vmlinux.lz`/`96858.dtb` 只是旧 rootfs 的回退。所以刷 rootfs 就同时换了内核；
sysupgrade、LuCI 上传、dd 三条路都一致。

### 方式 A：sysupgrade（推荐，槽位感知）

```bash
# 在板上：把 rootfs.img 传上去，然后
md5sum rootfs.img                      # 记下来
sysupgrade -T rootfs.img               # 只检查，不写
sysupgrade -n rootfs.img               # -n：不保留配置；写非活动槽 + mdata bump + 自动重启
```

默认（不带 `-n`）**保留配置**：`/etc/config/` 等白名单在升级前打包停放到 `p14`
根目录，开机 preinit 解包进新槽；带 `-n` 时**不保留配置**。两种方式都会先清空
目标槽的持久 overlay（`/data/overlay/slotN`），所以保留升级不会夹带旧槽残留，
不保留升级也不会把旧配置带过来。`/data`（`p14`）是独立持久区，两种升级都不清
除其中的日志、校准、nvram 等数据。

`/lib/upgrade/platform.sh` 是本板定制的：先校验 `hsqs` 魔数 / 大小 /
4 KiB 对齐 / squashfs 超级块（可选再比一个参考 md5），然后

```
W1  dd rootfs → 非活动槽的 p3 或 p7，回读 md5（内核+DTB 随 rootfs 一起换）
W2  活动槽的 bootfs 克隆到目标槽（p2 ↔ p6；CFE 不变）
W3  mdata 目标槽 seq = max+1，committed=1
```

失败不重启、旧槽保持可用；新槽起不来时 CFE 会按 seq 回退到旧槽。

### 方式 B：直接 dd（不用 sysupgrade）

```bash
# 当前跑在 slot2 时，刷 slot1：
dd if=bootfs.img of=/dev/mmcblk0p2 bs=1M conv=fsync     # 10 MiB
dd if=rootfs.img of=/dev/mmcblk0p3 bs=1M conv=fsync     # 192 MiB
md5sum /dev/mmcblk0p2 /dev/mmcblk0p3                    # 回读校验
```

**三条铁律**：

1. **不要在正在运行的那个槽上刷它自己的 rootfs**（`/` 是这块 squashfs，
   写完 busybox 立刻 segfault）。要么在另一个槽运行，要么在 CFE 里做。
2. 刷完某槽、启动它之前，删掉该槽的 overlay，否则旧内容会盖住新镜像：
   `rm -rf /data/overlay/slot1`（或 `slot2`）。
3. 写完必须回读 md5；`sync` 后断电会丢数据。

### 回滚

```bash
# CFE 里切回另一个槽
emmcr 1        # 从 slot1 起
emmcr 2        # 从 slot2 起
```

两个槽都坏时：串口进 CFE（本 CFE 保护模式下按键停不住 autoboot，需要
`/data/gate.hold.bin` 写进 p13 或直接 `bgwgate`），再从 PC 用 TFTP
内存启动一个内核救援。刷机前请把 `/dev/mmcblk0p2`、`/dev/mmcblk0p3`
`dd` 到电脑上留底。

---

## 首次开机

- 管理地址 **192.168.1.254**（LAN 静态），root **无密码**（LuCI 直接进）
- 三条 WiFi：`BGW-5.4G`（36/160）、`BGW-5.8G`（149/80）、`BGW-2.4G`（6l/40）
- 端口：`eth0` 是面板上那个 1G 口，`eth1`–`eth3` 另外三个 1G，`eth4` 是
  2.5G/5G 口，`sfp0` 是 SFP 笼（10G）
- PPPoE：内核自带 `ppp/pppoe`，rootfs 带 `pppd` 与 `pppoe.so` 插件，可在 uci/LuCI
  建 `proto=pppoe` 接口（已用本地 PPPoE 服务端在 veth 上验证发现/PAP/IPCP 与 netifd 接入）

### 三种网络模式

LuCI → **网络 → 网络模式向导**，或命令行：

```bash
bgw-netmode status      # 当前模式与关键 uci 值
bgw-netmode 1           # 应用模式 1
```

| 模式 | WAN | LAN（br-lan） | LAN 地址 | DHCP |
|---|---|---|---|---|
| **1（默认）** | `eth0` DHCP | `eth1 eth2 eth3 eth4 sfp0` | 192.168.1.254/24 | 开 |
| **2** | `sfp0` DHCP | `eth0 eth1 eth2 eth3 eth4` | 192.168.1.254/24 | 开 |
| **3（AP）** | 无 | 全部 6 个口 | DHCP 客户端 | 关 |

切换是幂等的：只写有差异的 uci、改前把配置备份到
`/data/system/netmode-backup-<时间戳>/`、日志在 `/data/system/bgw-netmode.log`。
`bgw-netmode 1|2|3` 的退出码：0 成功 / 2 用法错 / 3 备份失败 / 4 uci 写失败 /
5 commit 失败 / 6 记录失败 / 7 服务重载失败。

> `sfp0` 由 `bcmepon` 在 AE 路径里创建；三种模式都会把
> `/data/bgw-wan-mode` 设成对应的 `lan-ae10`/`wan-ae10` 让驱动把口拉起来。

### WiFi 中继（无线 WAN）

- LuCI → **网络 → 无线 → 扫描 / 加入网络（Join Network）**：选上游 SSID、填密码、
  zone 选 `wan`（默认）即可。加入后自动创建 `<name>`（`proto=dhcp`）和配套的
  `<name>6`（`proto=dhcpv6`，`reqprefix=auto`）两个接口，并把该 wifi-iface 的
  `option network` 写成 `<name> <name>6`；上游的 IPv6 前缀委托会自动分配给 LAN。
- 5G radio 当前作为 AP 时，点「扫描」会先短暂停掉该 radio 的 AP（Broadcom 固件在
  DFS 或含 DFS 的 AP 信道下拒绝 escan），约 0.6 秒后开始扫描，空结果会自动快速重试；
  Dismiss / Join 或关闭弹窗后会自动 `wifi up` 恢复该 radio 的 AP（约 2–3 秒）。2.4G 与 STA 模式不收起。
  判断是否停 AP 使用无线运行态（network.wireless status），不受页面里未保存的 STA
  配置影响。
- LuCI 的 WPA2-PSK（`psk2`）选项依赖系统特性 `wpasupplicant`（/usr/sbin/wpa_supplicant）；
  rootfs 里的 `rootfs/files/usr/sbin/wpa_supplicant` / `wpa_cli` 是指向
  `/opt/wifi/bin/wpa_supplicant.bin`（glibc loader）的包装脚本，否则 Join 弹窗会提示
  “需要 wpa-supplicant”。浏览器若缓存了旧的 features（sessionStorage），请退出登录后
  重新登录或关闭标签页重开。
- 同一 radio 支持 **AP+STA 并发（APSTA）**：保留原 AP 配置再加入 STA 时，`wireless.uc`
  自动以主接口 `wlN` 作 STA 上联、虚拟接口 `wlN.1` 作 AP 下联（`wl -i wlN interface_create ap`）。
  虚拟 AP 的 MAC 必须是**本地管理地址**（第一字节 `|0x02`、末字节 +1），DHD 硬件的 RX
  地址过滤只接受这种虚拟 BSSID；否则客户端认证帧会被硬件当作 bad DA 丢弃（表现：手机
  `ASSOC_REJECT auth_no_ack_received`、hostapd 收不到事件、`rxbadda` 递增）。`wireless.uc`
  的 `apsta_mac_for()` 已自动从 `wlN` 的 MAC 派生（如 `20:78:52:c9:7d:3d` → `22:78:52:c9:7d:3e`）。
  反向拓扑（主接口 AP + 虚拟 STA）不可用，DHD 的主接口 AP 路径会强制 `apsta=0`。
- DFS 信道（如 ch100）做 AP：`dhd17.ko` 带模块参数 `bgw_dfs_ap_ignore`（默认 1），
  不把固件的 `RADAR`/`PASSIVE` 通道标志传给 cfg80211，因此 hostapd 可直接在
  ch100 等 DFS 信道起 AP（厂商 hostapd 2.7 自带 DFS CAC 路径在本 dhd 上不可用）。

### OpenClash

固件内置上游 luci feed 的 **OpenClash**（`luci-app-openclash`，Lua LuCI 兼容应用）及其依赖：
`luci-compat`、`bash`、`curl`、`ca-bundle`、`ip-full`、`ruby`、`ruby-yaml`、`unzip`、`tun` 所需内核模块
（`dnsmasq-full` 已是默认包）。LuCI 登录后左侧 **服务 → OpenClash** 即可进入。

- **核心已预置**：Meta 核心（mihomo `alpha-gbc76c13`，aarch64 静态链接）随镜像放在
  `/etc/openclash/core/clash_meta`（04755），`/etc/uci-defaults/zz-bgw-openclash` 首次启动写入
  `core_version=linux-arm64`、`core_type=Meta`；配置默认 `enable=0`，在 LuCI 里开启即可，无需联网下载核心。
  Smart/Oix 核心未预置，可在 LuCI 内按需下载。核心来源与校验见 `prebuilt/openclash/README.md`。
- **已补齐 4.1.45 内核模块**：
  - `tun.ko`（TUN/TAP，配合 `S23bgw-fw4-compat` 创建的 `/dev/net/tun` 节点）；
  - `inet_diag.ko` / `tcp_diag.ko` / `udp_diag.ko`（`nft_socket`/连接跟踪诊断）；
  - `nft_tproxy.ko`、`nft_fib.ko` / `nft_fib_ipv4.ko` / `nft_fib_ipv6.ko` / `nft_fib_inet.ko`；
  - inet 族 NAT 链类型与表达式：`nft_chain_nat_inet.ko`、`nft_chain_route_inet.ko`、
    `nft_masq_inet.ko`、`nft_redir_inet.ko`、`nft_nat_inet.ko`；
  - 修补后的 `nf_tables.ko` / `nf_tables_inet.ko` / `nft_lookup.ko`（修复 4.1 上 dump 过滤、
    `NFTA_LOOKUP_FLAGS`、route 链 inet、nat 链 inet 分发等问题）。
  模块在 `prebuilt/modules/4.1.45-extra.tar.gz` 中，`S12bgw-nftables` 按阶段 `insmod`（含
  `nft_fib`/`nft_tproxy`/inet NAT 链类型），`rootfs/prebuilt/modules/` 下的副本与校验和同步。
- **fw4 骨架（`S23bgw-fw4-compat`）**：本固件的防火墙由 `S21bgw-nat` 使用 `table ip/ip6 nat|filter` 实现，
  没有 fw4 服务。S23 在 `S21` 之后创建空的 `table inet fw4` 基链骨架（input/forward/output/srcnat/dstnat/
  mangle_prerouting/mangle_output）及 `/dev/net/tun`，供 OpenClash 写入规则。
  **注意**：4.1 内核对同一优先级的 nat 链只让第一条分配 null binding、后续 nat 链会跳过规则求值；
  S21 已有空 `ip nat prerouting (-100)` 与 `masquerade postrouting (100)`，因此骨架把 `dstnat` 设为
  **priority -110**、`srcnat` 设为 **priority 90**，必须先于 `table ip nat` 执行；否则 OpenClash 的
  LAN 透明代理规则会被空 nat 链吞掉。
- **LAN DHCP 不被代理**：4.1 内核下桥接/本地 DHCP 广播（UDP 67/68，目的 `255.255.255.255`）会经过
  `inet fw4 prerouting` 的 OpenClash `openclash_mangle` 链；若广播地址不在 `localnetwork` 集合中会被
  TPROXY 到 `127.0.0.1:7895` 导致客户端无法获取 IPv4 地址。固件附带
  `/etc/openclash/custom/openclash_custom_localnetwork_ipv4.list`（包含完整私网段以及 `255.255.255.255`）。
  注意 OpenClash 的逻辑是：**该文件存在时用它替代内置默认列表**，所以文件必须保留全部私网段，
  不能只写广播地址。
- **已验证**：Meta 核心启动、fake-ip 与 fake-ip-tun 模式均能工作（板内及 LAN 客户端经代理访问
  HTTP/HTTPS 均 200）；`nft_tproxy`/`nft_fib`/inet NAT 链与 route 链均加载正常；`table ip nat`
  masquerade 与 OpenClash 规则共存；LAN 客户端 DHCP 修复后开关 OpenClash 均能获取 `192.168.1.x` 租约。
- **未验证/限制**：IPv6 透明代理与 TProxy IPv6 链未测试；Smart/Oix 核心未预置（需自行下载）；
  OpenClash 启动时重启 `dnsmasq` 偶发与本机旧进程竞争（若 LAN 无 DHCP 可 `/etc/init.d/dnsmasq restart`）。
### 恢复出厂

**长按 RESET 10 秒**：`bgw-resetbtn` 检测到长按后落一个 intent 文件并立即重启，
下一次启动的 preinit 阶段会把整个 `/data`（`p14`）重新 `mkfs.ext4`，再重建
`/data/system` 与 `/data/overlay/slot{1,2}`。

短按只重启、不擦除。LuCI 里的「恢复出厂」走同一个入口（显式请求）。

**这会删掉 `/data` 上的一切**（模块备份、镜像备份、日志、配置）——回滚件请留在电脑上。

> 唯一被保留的是板级射频校准 `/data/nvram-unit{0,1,2}.txt`（每台板子
> 3×BCM43684 的 PA/天线开关/增益，丢了 WiFi 会掉速 15–25%）：擦除前它们被复制
> 到 tmpfs，重建 `/data` 后原样放回，md5 不变。其它任何文件都不保留。
>
> 这三个文件不用手工准备：首次开机（或 `/data` 里没有时）`bgw-wifi` 会从镜像自带的
> `/etc/wlan/dhd/43684b0/nvram.txt`（出厂 rootfs 里那份 1:/2:/3: 三槽表，同型号通用）
> 自动拆出来。

---

## 已知限制

- 只支持 BGW320-505（BCM96858）。同一 SoC 的其他板子不保证。
- `dhd`（WiFi 驱动）**只能开机时加载一次，禁止 `rmmod`/在线重载**——试过一次直接打回 CFE。
- WiFi 用厂商 `dhd`/`hostapd` 且依赖本内核的 ABI 定制（`sk_buff`/`net_device`
  字段布局），所以**不要混用别处编的内核或模块**。
- 缺少 6 个厂商模块（`opticaldet`、`bcm_spdsvc`、`tdts`、`dpicore`、`dpiqos`、`otp`），
  没有二进制来源；当前启动路径不需要它们。
- `eth4`（2.5G/5G）在单流 TCP 上大约 1 Gbps 封顶，多流可到 3.4 Gbps；SFP 口
  单流可到 3 Gbps。属于 rdpa/runner 数据面的既有行为。
- 2 号机的 1G 口在 Linux 里 `carrier=0` 是没插线，不是驱动问题。
- 无线中继的 `WWAN` 接口 IPv6 依赖配套的 `<name>6` dhcpv6 接口和上游 RA/PD；上游不委托
  前缀时只有链路本地地址。同一 radio 的 AP+STA 并发见上文，虚拟 AP 的 MAC 必须为本地管理地址
  （`wireless.uc` 已自动派生）。

---

## 校验与可复现性

```bash
md5sum bootfs.img rootfs.img
# 本地按本 README 构建（liblzma 5.4.x + mksquashfs 4.7.5）应得到：
# 0e6da9f65100777c7a11d0438b28eb33  bootfs.img   10,485,760 B  (CFE 0034 基线)
# 不带 --kernel-lz（squashfs-only，旧布局）：
#   26d69426c509c7868266e8dc8eb28895  rootfs.img  201,326,592 B  (exact 配置)
# 带 --kernel-lz（当前 CI 内核 ecd64247…，自编 base 43aa4c3a…，sanitized）：
#   e63780258c8d7af4d408a9b61522e38d  rootfs.img  201,326,592 B  (含 OS 容器)
# 自己构建时以 build-image.sh / mk-bootfs.py 打印的 md5 与 BUILD-INFO.txt 为准。
```

内核在板上应显示（CI 构建的默认身份是 `#168`）：

```
Linux BGW320-505 4.1.45 #168 SMP PREEMPT Sun Nov 29 07:17:53 CST 2026 aarch64
```

**CI 出来的镜像字节会与本地不同，但内容等价**：

- `bootfs`：内核里 `CONFIG_IKCONFIG=y` 内嵌 `.config`，不同 gcc/配置路径会改变
  那一小段；LZMA 流也由 runner 的 liblzma 版本决定，所以 md5 每次构建都可能变。
  校验要看结构：14 个条目齐全、CRC 通过、`vmlinux.lz` 解压后与 `Image` 逐字节相同
  （`mk-bootfs.py` 每次都会做这些检查）。
- `rootfs`：mksquashfs 版本不同会让 squashfs 字节不同；文件树内容一致。

所以**刷机前请以你手上那个包的 `VERSION` / `SHA256SUMS` 为准**，
不要拿本页的参考 md5 去核对别人的包。发布版的具体 md5 记录在
[Releases](https://github.com/Enthlinn/ImmortalWrt-BGW320-505-kernel-4.1.45/releases)
的 `bgw320-505-<ver>.tar.gz` 里。

---

## 许可

内核与 ImmortalWrt 部分遵循各自上游许可（GPL-2.0 等）。仓库里包含 Broadcom
的厂商二进制（CFE、部分 `.ko`），**仅限 BGW320-505 机主用于本机**，不要再分发。
