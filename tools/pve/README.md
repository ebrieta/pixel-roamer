# Pixel Roamer 伴侣中继 — PVE (Proxmox VE) 一键部署指南

在 PVE 中任意 Debian / Ubuntu LXC 容器或 VM 上部署本服务后，Cardputer ADV 即可获得：
- **1 MiB+ 服务端大缓冲 + 断线静默重连**，彻底屏蔽海外链路抖动与 ESP32 TLS 内存压力；
- **全量 28,495 个全球电台 5ms 局域网搜索与按经纬度发现**（在 Cardputer 上按 `S` 搜索、`B/V` 探索区域，**播放不断流**）；
- 可选安装 `ffmpeg` 开启 `--transcode-kbps 64`，把任意 320 kbps 源统一转成 64 kbps MP3。

## 1. 部署文件

```bash
mkdir -p /opt/pixel-roamer
# 将仓库的 tools/、assets/、simulator/ 复制到 /opt/pixel-roamer/
cp -r tools assets simulator /opt/pixel-roamer/
```

仅依赖系统自带的 `python3`（标准库零第三方依赖）。如需统一低码率转码，可选安装 `apt install -y ffmpeg`。

## 2. 配置开机自启（systemd）

```bash
cp /opt/pixel-roamer/tools/pve/pixel-roamer-relay.service /etc/systemd/system/
# 如果需要通过代理访问海外源，在 ExecStart 末尾追加：
#   --proxy http://192.168.10.X:7890
# 如果已安装 ffmpeg 且想统一转码为 64kbps：
#   --transcode-kbps 64
systemctl daemon-reload
systemctl enable --now pixel-roamer-relay
journalctl -u pixel-roamer-relay -f
```

## 3. Cardputer 端指向 PVE（无需重新编译固件）

通过 M5Launcher WebUI 或读卡器，把 SD 卡根目录的 **`/relay.txt`** 改成一行：

```text
http://<你的PVE容器IP>:8767
```

重启 Cardputer 即自动生效；播放时按 `R` 键可在 `RLY`（PVE 中继）与 `DIR`（纯单机直连）间随时切换。
