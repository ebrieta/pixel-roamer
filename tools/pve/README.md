# Pixel Roamer 伴侣中继 — PVE (Proxmox VE) 部署指南

在 PVE 中任意 Debian / Ubuntu LXC 容器或 VM 上部署本服务后，Cardputer ADV 即可获得：
- **1 MiB+ 服务端内存缓冲 + MP3/ADTS 帧边界对齐无感重连**：彻底屏蔽海外链路抖动与 ESP32 TLS 内存压力，并自动给播放失败的死链降权；
- **全量 28,495 个全球电台 5–15 ms 局域网检索与缩放探索**：
  - 自动补全缺失经纬度的 ~22K 电台城市/国家坐标，融合加权 108 精选台，并对纯中文/日文台名做轻量 ASCII 转写；
  - 支持 Cardputer 端地球平移/缩放自动扫台（`24` 台视口聚合）、`S` 键全库搜索、`X` 键全球随机飞台，**全程不中断当前播放**；
- 可选安装 `ffmpeg` 开启 `--transcode-kbps 64`，把任意高码率源统一转成 64 kbps MP3。

## Docker Compose（PVE Linux VM 或已启用 Docker 的 LXC）

在仓库根目录运行：

```bash
cp tools/pve/.env.example tools/pve/.env
docker compose --env-file tools/pve/.env -f tools/pve/compose.yaml up -d --build
docker compose --env-file tools/pve/.env -f tools/pve/compose.yaml logs -f
```

容器使用 host 网络，默认监听 `0.0.0.0:8767`。请将该端口限制在可信局域网内（切勿直接暴露到公网或不可信网段）：默认无登录，手机遥控、预约录音、录音下载与预设接口均可直接访问。如需跨网段或受限访问，可先通过 PVE 防火墙 / 反向代理限制来源，并可选设置环境变量 `ROAMER_API_TOKEN`（启用后遥控写操作、预设更新与录音列表/下载须携带 `Authorization: Bearer <token>` 或 `X-Roamer-Token: <token>`）。

- `BIND`、`PORT` 设置监听地址和端口。
- `RELAY_BUFFER_KB` 设置每条中继的内存缓冲，默认 `512` KiB。
- `TRANSCODE_KBPS` 默认 `0`，保留源 MP3/AAC。设为 `64` 可统一转码为 64 kbps MP3。
- `UPSTREAM_PROXY` 可设为 `http://192.168.10.2:7890`，用于 Radio Browser 和实时音频中继。录播和巡检通过公网直连。代理地址应指向可信代理。
- `REFRESH_HOURS` 默认 `0`。设为 `24` 可每 24 小时更新目录，成功快照保存在 Compose 的 `catalog` 卷中。

## v0.26 Web Remote 与节目单

手机和 Cardputer 接入同一局域网后，打开 `http://<PVE地址>:8767/remote`。拖动或双指缩放地球，点热点查看聚合电台。可按城市、流派或关键词搜索，选择 **Listen here** 试听，或用 **Play on Cardputer** 发送选台指令。收藏保存在当前浏览器。中继分别接收浏览器和设备的 ICY 曲名，页面合并展示最近 100 条。

v0.25 固件仍可收取基本遥控指令。使用 v0.26 源码编译的固件可以同步四套主题、上报设备缓冲健康，并管理 NVS 1–9。**Save** 保存当前播放台，设备闲置时保存当前所选台。**Recall** 调出预设，**Clear** 清除预设。

录播支持公网直连 MP3 或 ADTS AAC。填写节目名称、开始时间和时长，可选择一次性或按浏览器时区每周重复。中继停机时错过的节目会标为 **Missed**。录制文件按 UTC 开始时间和节目名自动命名。FFmpeg 生成波形，播放器支持拖动进度，剪辑按音频帧切分并下载。Compose 将节目单、音频文件和巡检报告存入 `companion` 卷，目录刷新仍使用原有的 `catalog` 卷。裸机默认写入仓库下的 `relay-data/`，可用 `--data-dir` 指定其他目录。

HLS 使用容器内置的 ffmpeg，默认转成 64 kbps MP3。HLS 的清单、初始化数据和分片直接从经过地址校验的公网目标获取。支持未加密的独立分片，使用字节范围或加密的播放列表不受支持。路径无 `.m3u8` 后缀时可在直接调用中继时使用 `/relay?url=<编码后的URL>&hls=1`。

## 1. 手动部署文件

```bash
mkdir -p /opt/pixel-roamer
# 将仓库的 tools/、assets/、simulator/ 复制到 /opt/pixel-roamer/
cp -r tools assets simulator /opt/pixel-roamer/
```

录播、切片和巡检使用 Python 标准库。FFmpeg 提供波形、统一低码率转码和 HLS 播放。系统需要有 IANA 时区数据，可用 `apt install -y ffmpeg tzdata` 安装。

## 2. 配置开机自启（systemd）

```bash
cp /opt/pixel-roamer/tools/pve/pixel-roamer-relay.service /etc/systemd/system/
# 如果需要通过代理访问海外电台，在 ExecStart 末尾追加：
#   --proxy http://192.168.10.X:7890
# 如果已安装 ffmpeg 且想统一转码为 64kbps：
#   --transcode-kbps 64
# 如需每日刷新目录，追加 --refresh-hours 24。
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

## 4. 巡检目录并查看报告

```bash
docker compose --env-file tools/pve/.env -f tools/pve/compose.yaml exec roamer \
  python3 tools/audit_catalog.py --output /var/lib/pixel-roamer/audit
```

打开 `/audit` 浏览报告，或下载 `/audit/health.json`。裸机默认由 `python3 tools/audit_catalog.py` 写入 `relay-data/audit/`。详见 [STATIONS.md](../../STATIONS.md)。

## 5. Cardputer 端指向 PVE

通过 M5Launcher WebUI 或读卡器，把 MicroSD 卡根目录的 **`/relay.txt`**（须严格 8.3 文件名）改成一行：

```text
http://<你的PVE容器IP>:8767
```

重启 Cardputer 即自动生效；随时可按 `R` 键在 `RLY`（PVE 中继）与 `DIR`（纯单机直连）间切换。

## 固件遥控接口

固件首次连接通过 `GET /api/device/poll?since=0&init=1` 同步当前队列尾序号（不重放重启前的历史指令），随后按 `GET /api/device/poll?since=<seq>` 严格按 FIFO 顺序逐条领取指令，队列未空时自动快速连续排空。响应为 `{"seq":N,"cmd":{"cmd":"tune",...},"title":"..."}`，已读时 `cmd` 为 `null`，曲名仍会随响应返回。每次服务重启后序号从 0 开始，固件接受序号回退并重新同步。

`volume` 的 `value: -1` 和 `value: 1` 表示减或加一档。`mute` 和 `rec` 未带值时切换状态。`eq` 的值为 `FLAT`、`VOICE` 或 `WARM`，`sleep` 的值为 `0`、`15`、`30`、`45` 或 `60`（分钟）。设备通过 `POST /api/device/state` 发布实际状态。


v0.26 设备接受 `theme`（`0–3`）、`presetSave`、`presetRecall`、`presetClear`（`value: 1–9`）。状态上报包含按序排列的 9 个 `presets`，空槽为 `null`，以及 `buffered`、`capacity`（字节）、`underruns` 和 `reconnects`。
