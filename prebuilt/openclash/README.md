# OpenClash 预置核心（mihomo Meta，ARM64）

`clash-linux-arm64.tar.gz` 是 OpenClash 上游 `core` 分支 `master/meta/` 的官方 Meta 核心打包，
随镜像预置到 `/etc/openclash/core/clash_meta`，无需设备联网下载即可启动 OpenClash（默认核心类型 `Meta`）。

- 上游仓库: <https://github.com/vernesong/OpenClash>，`core` 分支 `master/meta/clash-linux-arm64.tar.gz`
- 上游 `core_version`（2026-12-17 获取）: `alpha-gbc76c13`（Meta）/ `alpha-smart-gdaf3ad0`（Smart）
- 压缩包 SHA-256: `aae510c46001b8784b1480be94c3c740db9b387e5419604abaafa4189cd99c6d`
- 解包内容: 单个 `clash`（ELF 64-bit ARM aarch64, statically linked, 13,376,996 B），
  构建时改名为 `clash_meta` 并置 04755，与 OpenClash 的 `TARGET_CORE_PATH=/etc/openclash/core/clash_meta` 对齐。
- `upstream-checksums.txt` 为下载时上游 `master/meta/checksums.txt` 原文，`core_version.txt` 为上游
  `core/master/core_version` 原文；`sha256sum.txt` 供 `rootfs/scripts/build-image.sh` 校验。
- 许可: 上游 OpenClash 仓库 MIT（见 `LICENSE.OpenClash`）；mihomo 核心本身遵循其上游许可，分发时请保留上游声明。
- 说明: 未预置 Smart / Oix 核心（默认不启用，用户可在 LuCI 内按需下载）；`core_version` 由
  `rootfs/files/etc/uci-defaults/zz-bgw-openclash` 在首次启动时设为 `linux-arm64`。
