# Pixel Roamer 伴侣中继 — PVE (Proxmox VE) 部署指南

在 PVE 中任意 Debian / Ubuntu LXC 容器或 VM 上部署本服务后，Cardputer ADV 即可获得：
- **1 MiB+ 服务端内存缓冲 + MP3/ADTS 帧边界对齐无感重连**：彻底屏蔽海外链路抖动与 ESP32 TLS 内存压力，并自动给播放失败的死链降权；
- **全量 28,495 个全球电台 5–15 ms 局域网检索与缩放探索**：
  - 自动补全缺失经纬度的 ~22K 电台城市/国家坐标，融合加权 108 精选台，并对纯中文/日文台名做轻量 ASCII 转写；
  - 支持 Cardputer 端地球平移/缩放自动扫台（`24` 台视口聚合）、`S` 键全库搜索、`X` 键全球随机飞台，**全程不中断当前播放**；
- 可选安装 `ffmpeg` 开启 `--transcode-kbps 64`，把任意高码率源统一转成 64 kbps MP3。

## 1. 部署文件

```bash
mkdir -p /opt/pixel-roamer
# 将仓库的 tools/、assets/、simulator/ 复制到 /opt/pixel-roamer/
cp -r tools assets simulator /opt/pixel-roamer/
```

仅依赖系统自带的 `python3`（纯标准库，零第三方依赖）。如需统一低码率转码，可选安装 `apt install -y ffmpeg`。

## 2. 配置开机自启（systemd）

```bash
cp /opt/pixel-roamer/tools/pve/pixel-roamer-relay.service /etc/systemd/system/
# 如果需要通过代理访问海外电台，在 ExecStart 末尾追加：
#   --proxy http://192.168.10.X:7890
# 如果已安装 ffmpeg 且想统一转码为 64kbps：
#   --transcode-kbps 64
systemctl daemon-reload
systemctl enable --now pixel-roamer-relay
journalctl -u pixel-roamer-relay -f
```

## 3. 验证服务接口

```bash
curl -s "http://127.0.0.1:8767/api/device/search?q=jazz&offset=0" | head -c 200
curl -s "http://127.0.0.1:8767/api/device/region?lon=121.5&lat=31.2&zoom=4&limit=24" | head -c 200
curl -s "http://127.0.0.1:8767/api/device/random"
```

## 4. Cardputer 端指向 PVE（无需重新编译固件）

通过 M5Launcher WebUI 或读卡器，把 MicroSD 卡根目录的 **`/relay.txt`**（须严格 8.3 文件名）改成一行：

```text
http://<你的PVE容器IP>:8767
```

重启 Cardputer 即自动生效；随时可按 `R` 键在 `RLY`（PVE 中继）与 `DIR`（纯单机直连）间切换。
