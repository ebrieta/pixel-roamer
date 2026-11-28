# Pixel Roamer

**M5Stack Cardputer ADV 掌上三维全球网络收音机** — 在一块 `240×135` 像素屏与无 PSRAM 的 ESP32-S3 上，实现流畅抗卡顿的全球直播流播放、三维夜景地球探索、108 精选内置电台与 28,495 台局域网秒搜。

> **当前主版本：`v0.25`** · 新增三维地球真实昼夜晨昏线与城市当地时间、ICY 实时滚动曲目名、睡眠定时淡出与桌面时钟屏保、`1`–`9` 一键记忆台、3 段软 EQ、MicroSD 原流录音与离线音频播放，以及 PVE Docker 手机端网页遥控器（`/remote`）。
> 最新固件下载：[GitHub Releases (`v0.25`)](https://github.com/ebrieta/pixel-roamer/releases/tag/v0.25) · 本地归档：`firmware/PixelRoamer-v0.25-Cardputer-Adv.bin`（校验见 `firmware/SHA256SUMS`）

---

## 核心特性

### 1. 3 级 1 MiB MicroSD 环形缓冲，彻底解决弱网/跨境卡顿
- **零拷贝底层网络层**：使用 `esp_transport_tcp` / `esp_transport_ssl` 搭配自研流式 HTTP/ICY/Chunked 解析器，保留完整 CA 证书链校验与 HTTPS→HTTP 降级拦截。
- **独立 SPI3 1 MiB 本地大缓冲（`SD1M`）**：利用 Cardputer ADV 独立的 MicroSD 总线（`HSPI/SPI3`），构建 `16 KiB RAM 入口 → 1024 KiB /sd/roamer.buf → 32 KiB RAM 出口` 3 级无锁环形缓冲，不仅将抗抖动余量从数秒扩展至 **1 分钟以上（48–128 kbps）**，还释放了约 28 KiB 内部 SRAM。
- **Q16 自适应平滑播放 & 双核分工**：lwIP 协议栈与网络/存储任务绑定 Core 0，音频解码与 ES8311 I2S 输出绑定 Core 1；音量、切台与主题偏好采用 NVS 延迟防抖落盘，消除写 Flash 引起的双核停顿。
- **可选局域网 / PVE 伴随中继（`RLY`）**：在电脑或 PVE LXC/VM 上运行零第三方依赖的 Python 中继，提供 1 MiB 服务端缓冲、MP3/ADTS 帧边界无感重连、死链自动降权与 28,495 台 5–15 ms 局域网检索。

### 2. 零闪烁 4-bit 离屏 UI 与 4 套一键切换主题
- **100% 零闪烁渲染**：全屏 `240×135` 使用 4-bit 16 色调色板离屏 `M5Canvas`（仅占 `16.2 KiB` RAM），右侧信息栏通过 `setClipRect` 原子局部刷屏，4 Hz 动态 EQ 与进度条丝滑无闪。
- **5 大交互视图**：
  - **地球主屏**：左侧三维雷达地球 + 右侧 `RLY/DIR`、`SD/RAM`、`ECO` 状态胶囊、实时 4 柱 EQ、`BUF`/`VOL` 进度条与当前播放条；
  - **分类频道浏览器（`C`）**：顶部 11 个可切换标签页（9 大内置主题库 + `FAVS` 收藏 + `AREA/SEARCH`），**边逛边听不中断播放**；
  - **全屏实时搜索（`S`）**：连中继搜全部 **28,495** 个全球电台，离线自动搜本地 **108** 台，**边搜边听不中断**；
  - **双栏快捷键帮助（`H`）** 与 **实时音频诊断页（`D`）**。
- **4 套主题（按 `Z` 一键切换并 NVS 记忆）**：
  1. **`CLASSIC`**（默认）：保留原版深海青绿 + 琥珀基调，叠加三维夜景灯光与星芒 `✦`；
  2. **`NIGHT ORBIT`**：午夜炭蓝地球 + 香槟暖金星光；
  3. **`TE MONO`**：哑光炭黑工业风地球 + 银白星点 + 唯一国际橙焦点；
  4. **`PHOSPHOR`**：暗黑绿磷示波器雷达。

### 3. 三维夜景地球探索 & 28K 全球电台库
- **1,600 点三维夜景城市灯光**：基于全球电台分布与主要城市带预烘焙至 Flash DROM（仅 `12.5 KiB`，**0 字节 RAM**），带地平线边缘柔化衰减。
- **通透微像素星芒与自动探索**：单台以 `2×2` 微光点显示、多台城市聚合以星芒 `✦` 显示、正在播放的台发射电光波纹；平移或缩放停顿 200 ms 自动无感加载当前视口 24 台（不拉偏视角、不中断播放），放大（`+`）自动向锁定城市收拢并裂变同城电台，`4.1X` 以上浮现防重叠城市地标。
- **108 精选内置电台（离线即用）**：涵盖 `FEATURED`、`CHINESE`、`CLASSICAL`、`JAZZ`、`CHILL`、`ELECTRO`、`ROCK/POP`、`NEWS`、`WORLD` 共 9 大主题库，全部存入 Flash DROM。
- **一键全球随机漫游（`X`）**：随机飞往地球另一端的电台，自动转向定位、开播并铺开周边信标。

---

## 快速上手

### 1. 刷入固件（推荐 M5Launcher）
1. 从 [Releases](https://github.com/ebrieta/pixel-roamer/releases/tag/v0.25) 或本仓库 `firmware/` 获取 `PixelRoamer-v0.25-Cardputer-Adv.bin`。
2. （可选）核对校验和：
   ```sh
   cd firmware && shasum -a 256 -c SHA256SUMS
   ```
3. 将 `.bin` 放入 MicroSD 卡，或通过 **M5Launcher WebUI OTA** 直接刷入。
   > **注意**：归档 `.bin` 为 **App-only 镜像**，不含 Bootloader 或分区表，不会覆盖 M5Launcher。

### 2. 配网与播放
- 首次启动后按 **`W`** 打开机内 Wi-Fi 配网，用键盘输入 2.4 GHz Wi-Fi SSID 与密码保存（存于 NVS，重启自动重连）。
- 也可在源码构建前复制 `include/secrets.example.h` 为 `include/secrets.h` 预填默认 Wi-Fi。
- 联网后在地球上移动准星瞄准任意星点，按 **`Enter`** 即可收听；或按 **`C`** 浏览 108 精选台、按 **`X`** 随机漫游全球。

### 3. 启用局域网 / PVE 伴随中继（强烈推荐，零重编）
开启伴随中继后，可获得 **1 MiB 服务端缓冲 + 帧对齐无感重连 + 28,495 台实时搜索与缩放探索**：

1. **在局域网电脑或 PVE 上启动中继**（仅需 `python3`，无第三方依赖）：
   ```sh
   python3 tools/preview_server.py --bind 0.0.0.0 --port 8767 --relay-buffer-kb 1024
   # 若需通过上游 HTTP/HTTPS 代理访问海外电台，追加：
   # --proxy http://127.0.0.1:7890
   ```
   > PVE LXC/VM 开机自启 `systemd` 部署说明见 **[tools/pve/README.md](tools/pve/README.md)**。

2. **在 Cardputer 的 MicroSD 卡根目录创建 `/relay.txt`**（注意：因 `CONFIG_FATFS_LFN_NONE`，文件名须严格遵守 8.3 规范），写入一行中继地址：
   ```text
   http://192.168.10.87:8767
   ```
3. 重启 Cardputer 即自动启用 `RLY SD1M` 模式；随时可按 **`R`** 在中继模式（`RLY`）与纯单机直连（`DIR`）间切换。

---

## 按键速查

### 地球探索与选台
| 按键 | 功能 |
| :--- | :--- |
| `,` `/` `;` `.` | 旋转地球 / 移动雷达准星（靠近信标自动锁定并在右侧实时预览，停顿 0.2s 自动刷新视口 24 台） |
| `+` (`=`) / `-` | 8 档缩放（`1.0X` – `27X`）；瞄准聚合城市按 `+` 自动居中放大并裂变同城电台 |
| `Enter` | 立即收听当前锁定的信标（准星在空白处时吸附到屏幕最近信标） |
| `Space` | 播放 / 停止 |
| `X` | **一键全球随机漫游**：随机飞往世界某处开播并加载周边信标 |
| `N` / `P` | 在地球上预览当前列表的下一台 / 上一台并跟随镜头（不中断正在播放的电台，按 `Enter` 确认切台） |
| `B` / `V` / `Shift+V` | 立即重扫当前区域 / 翻看同区域下一批 / 上一批 24 台 |
| `F` / `K` | 收藏/取消收藏当前台 / 切换收藏库与精选库 |
| `G` | 切换地球视角 / 3D 星空视角 |

### 音量、视图与系统控制（全局生效）
| 按键 | 功能 |
| :--- | :--- |
| `[` / `]` | 降低 / 提高音量（**息屏状态下首按直接生效**并亮屏显示，延迟防抖写入 NVS） |
| `M` | 静音切换（息屏下同样首按生效） |
| `C` | 打开 / 关闭全屏分类频道浏览器（`,` `/` 切 12 个标签含 `SD` 离线录音与音频，`;` `.` 选台，`Enter` 播放） |
| `S` | 打开全屏实时搜索（直接打字 + `Enter` 搜索 28K 全库 / 108 本地库，`,` `/` 翻页） |
| `1`–`9` / `Shift+1`–`9` | 一键直达 9 组记忆台 / 保存当前台到对应记忆槽（NVS 持久化） |
| `E` | 循环切换 3 段软件音频 EQ（`FLAT` 原声直通 → `VOICE` 人声清晰 → `WARM` 柔和暖声） |
| `O` | 循环设置睡眠定时器（`OFF` → `15m` → `30m` → `45m` → `60m`，最后 30 秒音量平滑淡出关播息屏） |
| `U` | 切换低眩光**桌面时钟屏保**视图（大字体时间 + 当前电台 + 滚动歌名 + 动态 EQ） |
| `J` | 开始 / 停止 MicroSD 零开销原流录音（自动保存为 8.3 规范 `/sd/REC001.MP3` 或 `.AAC`） |
| `Z` | 循环切换 4 套视觉主题（`CLASSIC` → `NIGHT ORBIT` → `TE MONO` → `PHOSPHOR`） |
| `R` / `Q` | 切换中继/直连（`RLY`/`DIR`） · 切换节能 AAC/标准流（`ECO`/`STD`） |
| `H` / `D` / `W` | 打开帮助页 / 音频实时诊断页 / Wi-Fi 配网 |
| `Tab` | 从任意二级页面返回地球主屏 |
| `T` / `L` | 440 Hz 本机测试音 / 局域网测试流（诊断用） |

---

## 硬件架构与资源占用

```text
[Internet / LAN Relay]
        │  esp_transport_tcp/ssl (zero-copy, Core 0, lwIP pinned Core 0)
        ▼
[16 KiB RAM Ingress] ──▶ [1024 KiB MicroSD /sd/roamer.buf (SPI3/HSPI)] ──▶ [32 KiB RAM Egress]
                                                                                   │
                                                          Core 1 (Prio 3) ◀────────┘
                                                          MP3 / ADTS AAC Decoder
                                                          + Q16 Adaptive Playout
                                                                   │
                                                                   ▼
                                                           [ES8311 I2S1 Audio]
```

- **外设总线零冲突**：ST7789 LCD（`SPI2/FSPI`）、MicroSD（`SPI3/HSPI`：`SCK=40, MISO=39, MOSI=14, CS=12`）、ES8311 I2S（`BCK=41, DOUT=42, WS=43`）、内部 I2C（`SDA=8, SCL=9`）完全独立。
- **v0.25 实测资源占用**（ESP32-S3，无 PSRAM）：
  - 静态 RAM：`197,204 / 327,680` B（`60.2%`，`16.2 KiB` 4-bit 离屏画布动态分配后仍有 `~114 KiB` 可用堆内存）
  - Flash：`1,443,737 / 3,342,336` B（`43.2%`，含 108 精选台 + 1,600 点三维夜景灯光 + 完整 CA 根证书包）

---

## 从源码构建与测试

### 1. 构建 ESP32-S3 固件
推荐使用 `cardputer_adv_net` 环境（基于 ESP-IDF 4.4.7 源码构建调优后的 lwIP/TLS/CPU240；建议使用 Python 3.9–3.12 虚拟环境安装 PlatformIO）：

```sh
python3 -m venv .venv
.venv/bin/pip install platformio==6.1.16
.venv/bin/pio run -e cardputer_adv_net
python3 tools/check_network_build.py --report v0.25-network-config.json
```

### 2. 运行全套主机回归测试（含 UBSan）
涵盖 19 项 C++17 单元测试（零拷贝传输、3 级缓冲并发压测、Q16 自适应播放、108 预设库、帧缓冲一致性等）、4 项 Python 套件（中继帧对齐、SSRF 防护、搜索/视口/随机接口）及 3 项 Node/WASM 套件：

```sh
python3 tools/run_tests.py --ubsan
```

### 3. 电脑浏览器预览与数据更新脚本
```sh
# 本地浏览器 3D 预览（打开 http://127.0.0.1:8767/index.html）
python3 tools/preview_server.py --port 8767

# 重新生成内置 108 精选台头文件 / 1,600 点三维夜景灯光头文件
python3 tools/preset_banks.py
python3 tools/night_lights.py

# 刷新 Radio Browser 全球快照与密度图
python3 tools/large_catalog.py
python3 tools/build_density.py
```

---

## 版本演进

- **v0.25**：全面升级体验与 PVE 协同能力——三维地球真实昼夜晨昏线与选中城市当地时间、直连 ICY + 中继双源实时曲目名滚动与 100 条听歌历史、`O` 键睡眠定时（30 秒平滑淡出息屏）与 `U` 键桌面时钟屏保、`1`–`9` 车载式一键记忆台与 `E` 键 3 段软件 EQ、`J` 键 MicroSD 零开销原流录音与 `SD` 离线音频播放、PVE Docker 一键部署套件与手机端 `/remote` 网页遥控器（支持中文搜台、HLS `.m3u8` 公网转码与每日定时刷新台库）。
- **v0.24**：修复代码审阅发现的 5 项稳定性与交互缺陷——SD 写失败 4 KiB 零丢失回退与读失败干净重连、三层缓冲排空释放-获取同步消除流尾截断窗口、地图自动探索迁移至后台 FreeRTOS 任务（不阻塞按键/音量，失败 15 s 退避并自动回退附近 24 台本地预设）、`N`/`P` 改为纯预览不打断播放（`Enter` 确认切台），以及伴随中继转码模式改由逐跳 SSRF 校验拉流再管道喂给 FFmpeg。
- **v0.23**：保留原版深海青绿 + 琥珀基调作为默认 `CLASSIC` 主题，新增 1,600 点三维夜景灯光、轻盈 `2×2`/星芒 `✦` 信标，以及 `Z` 键一键切换 4 套主题（`CLASSIC` / `NIGHT ORBIT` / `TE MONO` / `PHOSPHOR`）。
- **v0.22**：42 座全球城市暗字地标、中继端 108 精选加权与中文/日文台名轻量转写、失败流自动降权、`X` 键一键全球随机漫游、息屏盲操调音量/静音、200 ms 快速自动扫台。
- **v0.21**：全屏 4-bit 离屏 `M5Canvas` 双缓冲彻底消除闪烁；中继端补全 28,495 台中 ~22K 缺失地理坐标并实现缩放视口 24 台聚合接口；地球实时移动锁定预览与同城缩放裂变。
- **v0.20**：重构 5 视图交互 UI（新增全屏分类浏览器 `C`、全屏 28K 搜索 `S`）、扩充至 108 精选内置电台（9 主题库）、NVS 音量/切台防抖、中继 MP3/ADTS 帧对齐重连与 PVE `systemd` 部署套件。
- **v0.19**：新增 3 级 1 MiB MicroSD 环形缓冲（`/sd/roamer.buf`），释放 28.5 KiB SRAM，支持 `/sd/relay.txt`（严格 8.3 文件名）零重编配置中继。
- **v0.18**：重构零拷贝 `esp_transport` + 流式 HTTP/ICY/Chunked 解析器、Q16 自适应平滑播放、lwIP 绑定 Core 0 与局域网伴随中继 `/relay`。
- **v0.16 及早期原型**：详见技术专题文档 [AUDIO.md](AUDIO.md)、[STATIONS.md](STATIONS.md)、[BUILD-REPORT.md](BUILD-REPORT.md) 与 [THIRD_PARTY.md](THIRD_PARTY.md)。
