# Pixel Roamer

[English](README.md) | **简体中文**

专为 **M5Stack Cardputer ADV**（ESP32-S3，无 PSRAM，`240×135`）打造的掌上三维全球网络收音机。

> **最新已打包固件：[`v0.26`](https://github.com/ebrieta/pixel-roamer/releases/tag/v0.26)** · App-only 固件：`firmware/PixelRoamer-v0.26-Cardputer-Adv.bin`（校验见 `firmware/SHA256SUMS`）

## 核心特性

- **3D 昼夜地球与 4 套主题**：实时太阳晨昏线、Flash DROM 1,600 点城市夜景灯光、选中城市当地时间、零闪烁 4-bit 离屏渲染，按 `Z` 一键切换 `CLASSIC` / `NIGHT ORBIT` / `TE MONO` / `PHOSPHOR`。
- **抗卡顿音频引擎**：Core 0 零拷贝 `esp_transport` + 1 MiB MicroSD 三级环形缓冲（`/sd/roamer.buf`），Core 1 Helix MP3/AAC 解码 + Q16 自适应平滑播放 + 3 段软 EQ（`FLAT` / `VOICE` / `WARM`）+ 零开销原流录音（`/sd/REC001.MP3`）。
- **108 内置 + 28,495 全球电台**：离线 9 主题精选库 + 局域网毫秒级搜索、缩放视口自动扫台、实时 ICY 滚动歌名与 `SD` 离线音频播放。
- **桌面与日常收音机体验**：`1`–`9` 车载式一键记忆台、`O` 睡眠定时（最后 30 秒平滑淡出息屏）、`U` 桌面大时钟屏保，息屏盲按 `[ ]` / `M` 调音量与静音。
- **可选局域网 / PVE Docker 中继**：1 MiB 服务端缓冲、帧对齐无感重连、100 条听歌历史、公网 HLS `.m3u8` 转码，以及手机端遥控页 `http://<中继IP>:8767/remote`。

## 快速上手

1. **刷入固件**：从 [Releases](https://github.com/ebrieta/pixel-roamer/releases/tag/v0.26) 下载 `PixelRoamer-v0.26-Cardputer-Adv.bin`，通过 **M5Launcher**（SD 卡或 WebUI OTA）刷入。镜像为 **App-only**，不会覆盖 M5Launcher。
2. **连接 Wi-Fi**：开机按 `W` 输入 2.4 GHz Wi-Fi SSID 与密码（NVS 自动记忆）。
3. **启用伴随中继**（可选但强烈推荐，详见 [tools/pve/README.md](tools/pve/README.md)）：
   ```sh
   # Docker Compose（内置 ffmpeg 支持 HLS/转码及 /remote 手机遥控）
   cp tools/pve/.env.example tools/pve/.env
   docker compose --env-file tools/pve/.env -f tools/pve/compose.yaml up -d --build

   # 或运行 Python 3 服务（安装 FFmpeg 以生成波形、播放 HLS 和转码）
   python3 tools/preview_server.py --bind 0.0.0.0 --port 8767 --relay-buffer-kb 1024
   ```
   在 Cardputer MicroSD 根目录新建 `/relay.txt`（严格 8.3 文件名），写入一行 `http://<中继IP>:8767` 并重启即可。

## v0.26 伴侣套件

打开局域网中继的 `/remote`，用鼠标或触屏旋转、缩放实时昼夜地球。点击电台热点或按城市、流派、关键词搜索，可推送到 Cardputer 或在浏览器试听。页面支持收藏、ICY 曲目历史、缓冲指标和一次性或每周录播。编译 v0.26 源码后，设备可同步主题并接受网页管理 NVS 1–9。

运行 `python3 tools/audit_catalog.py` 巡检内置和全球目录，在 `/audit` 查看报告。录播存储和部署配置见 [PVE 指南](tools/pve/README.md)。

## 按键速查

| 按键 | 功能 | 按键 | 功能 |
| :--- | :--- | :--- | :--- |
| `,` `/` `;` `.` | 旋转地球 / 列表移动 | `+` / `-` | 缩放（`1X`–`27X`）与同城裂变 |
| `Enter` | 收听锁定信标 / 选中台 | `Space` | 播放 / 停止 |
| `N` / `P` | 预览下一台 / 上一台（不中断播放） | `X` | 一键全球随机漫游 |
| `C` / `S` | 频道与 SD 浏览器 / 全库搜索 | `B` / `V` | 重扫区域 / 翻页（`Shift+V` 上页） |
| `[` / `]` / `M` | 音量 / 静音（息屏首按生效） | `F` / `K` | 收藏 / 切换收藏库 |
| `1`–`9` | 一键切记忆台（`Shift+1`–`9` 保存） | `E` / `J` | 切换软 EQ / MicroSD 录音 |
| `O` / `U` | 睡眠定时 / 桌面时钟屏保 | `Z` / `G` | 切换主题 / 地球与星空视角 |
| `R` / `Q` | 中继 / 直连 · 节能 / 标准 | `H` / `D` / `W` | 帮助 / 诊断 / 配网（`Tab` 返回） |

## 构建与测试

已打包 ESP32-S3 固件（`v0.26`）：**RAM** `202,400 / 327,680 B`（`61.8%`）· **Flash** `1,450,273 / 3,342,336 B`（`43.4%`）。

```sh
# 主机全量回归测试
python3 tools/run_tests.py --ubsan

# 构建 ESP32-S3 固件（建议使用 Python 3.9–3.12 虚拟环境）
pio run -e cardputer_adv_net
python3 tools/check_network_build.py --report v0.26/network-config.json

# 离线浏览器验收，需要 Chrome、Node 22+ 和 FFmpeg
node tools/check_remote_chrome.mjs
```

## 更多文档

[PVE 与 Docker 中继部署指南](tools/pve/README.md) · [AUDIO.md](AUDIO.md) · [STATIONS.md](STATIONS.md) · [THIRD_PARTY.md](THIRD_PARTY.md)
