## 归档状态更新 · 2026-10-22

用户在 v0.16 安装操作后反馈仍有卡顿。未确认连续播放达到验收标准。v0.16 已上传至 SD 并通过下载回读 SHA-256 校验，网页安装入口已触发；没有单独保存设备启动版本照片。下方保留构建时的历史记录。

## v0.16 — 2026-10-22

Actual playback optimization: default verified low-bitrate same-station AAC routes for DLF/Groove Salad, shared 32KiB decoder arena, whole-frame AAC reads with output backpressure, deeper 48/56KiB prefill/recovery, and alternate-route selection after three recovery events within one minute. Q restores original routes. HE-AAC SBR disabled: lower high-frequency fidelity is an explicit tradeoff on this no-PSRAM device.

- Build: cardputer_adv_net; RAM 163836 bytes; application image 1295504 bytes, fits existing 1376256-byte app partition.
- SHA256: `84d89250fc3a044f0340245fe0036ba85fec4382211b9684bcd6f50d4fcffd8d`
- Source-built network config / image format checks passed. Never flash the generated partition table over Launcher.
- Reproducible host Helix tests: two source excerpts, zero decode errors, bounded arena canaries intact. PCM identical across 1/7/23/512-byte reads and output rejection; sink-start failure propagates.
- Buffer regression passed, including 48/64kbps real-time supply with a six-second interruption. These simulations do not measure hardware output continuity.
- Hardware listening acceptance pending; WUI unavailable at packaging time. No successful installation claimed.

## v0.15 — 2026-10-22

Diagnostic build following v0.14 report: REBUFFER at 8/64 KiB; T apparently unresponsive. Added case-insensitive letter controls and persistent tone test status; local LAN MP3 comparison on L. Diagnostics can refresh at low buffer levels. No network tuning or codec change in this build.

- Firmware build and esptool validation passed; CPU/TCP/TLS generated config verified.
- Static RAM 160,228 bytes; flash code/data 1,244,061 bytes.
- SHA256: 068641955241e7db4e4d721d1e66fba8d4a1ebe49da763f4b586475b941d2aeb
- Upper/lowercase control normalization tests passed with UBSan; HTTP fixture chunked/nonchunked + ICY + stall tests passed.
- LAN server host check: HTTP200 MP3, ~227.8kbps over 5.035s, max host read gap100.9ms. This is a computer-side check, not ESP32 throughput evidence.
- New synthetic fixture amplitude6000 rather than1000, to make the test audible through quarter-scale output. MP3 remains128kbps/44.1kHz/stereo.
- Waiting for device T/L comparison. Internet streams are not proven fixed.

## v0.14 — 2026-10-22

User confirms v0.13 still interrupts on multiple stations. After installing v0.14, user reports some improvement but continuing stutter (2026-10-22). Playback is not yet accepted on hardware.

- Direct I2S1 output, 16-bit stereo slots carrying duplicated mono, native decoder sample rate; ES8311 register setup from M5Unified.
- 256-frame pending PCM block preserves every byte across short/zero DMA writes. 12 × 256 DMA frames; auto-clear enabled. Fixed quarter-scale output and fade-in.
- HTTP read timeout 1200 → 100ms; existing TLS verification and 64 KiB network producer retained.
- A recovery lasting 12s exits even with trickle traffic; existing bounded reconnect/route rotation handles retry.
- T: five-second local 440Hz PCM tone, no Wi-Fi/MP3. D: v0.14 I2S CPU240; LATE counts >100ms queue gaps, not measured audible dropout.
- Static RAM 160,228 bytes (v0.13: 171,476); app image 1,243,808 bytes.
- SHA256: ba37176091caba3ea9fa68342ff20e814ba05fe7d6d51f580e41562b403f8ba7
- Passed: firmware build, esptool image validation, generated SDK config check, PCM short-write/recovery-deadline UBSan tests, existing SPSC/ICY/starvation tests.
- Host ASan runtime failed during initialization; ASan is not counted as passed. UBSan passed.
- WUI upload completed; user reports partial improvement after installation. Awaiting separate T-tone continuity and D-page state/buffer readings during an interruption. Direct I2S has not resolved the overall issue.

# v0.13 网络栈源码构建

v0.12 实机照片仍显示 REBUFFER；Wi-Fi 约 -53 dBm、RX 0、MIN 0，最大接收间隔约 6 秒。作为待验证的接收层改进，将 TCP 接收窗口从 5760 增至 17232、mailbox 6 增至 14，并从源码编译 lwIP。TLS RX 16384/TX 4096，证书 bundle 启用；ESP32-S3 配置及运行 CPU 240 MHz。初次生成的 160 MHz 构建未启动安装；已用最终 240 MHz 构建覆盖上传。

源构建环境 cardputer_adv_net 编译通过，日志包含 tcp.c、tcp_in.c、tcp_out.c 和 liblwip.a 的构建。tools/check_network_build.py 与 C++ static_assert 验证最终生成 SDK 配置，包括 CPU 240。静态 RAM 171,476 字节，应用 Flash 1,241,965 字节，app 镜像 1,242,336 字节。最终 SHA256 为 53640863c00ce85e655a937c0e10aba81400b2d5e481d233c44c94afe05ca6fe。esptool 镜像校验和及 validation hash 有效。

4 位帧缓冲为 16,200 字节，比 8 位版本节省 16,200 字节。两种存储模式的 UBSan 核心测试通过，320 帧跨场景/缩放/界面的哈希轨迹逐字节一致。使用实际 M5GFX 类型测试 RGB565/LCD 字节序、16 色量化及 signed-int/RGB565 与 unsigned/RGB888 重载差异；D/W 页面颜色常量已修正。WASM 回归通过。

已通过 WUI 上传最终 v0.13 并请求从 SD 安装。当前 v0.12 的分区标签是 pixel2，已告知用户选择 Use pixel2 partition，诊断首行确认 v0.13 TCP17232 CPU240 后播放同台约一分钟。目前尚待安装与播放反馈，不能将本次配置修改称作已解决实机卡顿。浏览器下载回读固件的尝试超时，未声称已回读比对 SD 文件的 SHA256；最终版本以设备 D 页核对。

# v0.12 播放卡顿迭代

用户已确认 v0.11 实机配色正常、联网播放有声；但 PLAYING 和 REBUFFER 交替。增加启动/恢复缓存、调整短包间隔门槛、延长单声道 PCM 块并用 Speaker 释放通知唤醒解码器，增加 D 诊断页。

原生 UBSan 渲染与网络状态、8 MiB SPSC 双线程数据完整性、ICY 分包及恢复门槛/时钟回绕测试通过。40 秒模型中 128 kbps、3 秒网络停顿没有重缓冲；192 kbps、3 秒停顿仍有 1 次重缓冲。这只是确定性模型，不是实机听测。WASM 渲染回归通过。

ESP32 编译成功：静态 RAM 199,688 字节，应用 Flash 1,340,293 字节。已上传 /downloads/PixelRoamer-v0.12-Cardputer-Adv.bin 并请求安装；告知用户选择 pixel1（v0.11）分区。实机安装与卡顿改善待确认。

电脑对 DLF 128 kbps 的 20 秒短检：连接耗时约 3.30 秒，音频阶段均速 161.3 kbps（包括服务器初始突发），最大音频读取间隔约 0.70 秒。不能据此推断 ESP32 的链路吞吐；数据见 verification/v0.12-dlf-computer-probe.json。SDK 配置的 TCP 默认接收窗口是 5,760 字节；若 D 诊断证实远端链路接收速率长期低于源码率，可能需要更低码率 MP3 或重新构建更大 TCP 窗口的网络栈，单纯增缓存无法弥补长期供给不足。

# v0.11 实机照片问题修复

用户照片确认旧版已安装并运行，但画面整屏偏色、右栏 READY 且无法播放。代码检查发现原生 RGB565 数据用 uint16_t 指针传给 M5GFX（默认将其作为 swap565）；同时空的编译期 Wi-Fi 配置使旧版完全跳过连接。更改为明确的 rgb565_t 扫描线，增加键盘配网、NVS 保存、驱动已有配置复用以及独立联网状态。

ESP32-S3 app 镜像编译通过；静态 RAM 193,504 字节，应用 Flash 1,338,337 字节。使用实际 M5GFX 头文件测试原色、LCD 高字节优先传输及全部 16 色调色板的量化误差；原生 UBSan 渲染和联网状态显示回归、SSID/密码边界验证通过。软件检查不等于联网或听测。

v0.11 已上传设备 SD 的 /downloads/PixelRoamer-v0.11-Cardputer-Adv.bin，并从 WUI 请求安装。安装后实机效果及联网播放尚待用户确认；不得将上传成功表述为安装或听测完成。上传凭证：verification/v0.11-wui-upload.png。

# v0.10 电台名与待机验证

浏览器独立标签检查了橙色名称与现有右栏布局。纯策略测试覆盖降亮、关背光、停止播放时 Wi-Fi 省电、播放时网络保护与计时器回绕；C++ UBSan、WASM 渲染、播放器回归和 ESP32 固件编译通过。没有设备，背光实际功率、按键唤醒和续航收益仍需实测。

# v0.9 电台信息验证

浏览器实际确认当地时间显示、类型和码率排列。新增时间测试覆盖纽约冬夏时、印度半小时时差、尼泊尔 45 分钟时差、东京午夜、无效时区与缺失坐标。原生 UBSan、WASM、播放控制、区域筛选回归通过；设备固件编译通过。当地时间目前限浏览器，固件未接入时区规则，未做实机验证。

# v0.8 紧凑界面验证

地图视口 135×135 靠左，准星 (67,67)，右侧保留电台详情。原生 UBSan、WASM 渲染、真实 WASM 播放控制、区域筛选测试通过；ESP32 固件编译成功。浏览器确认折叠说明、H 展开与 Esc 关闭。实机测试尚未进行。

# v0.7 补充验证

实际打开 RoamDial，对照页面引导、固定电台控件、主界面和 Step in 视图。没有完成原站拖拽手势与滚轮的完整自动化复现，不能声称所有交互已一比一核验。

新增控制测试：播放中更新区域仍保留旧媒体；候选停留 900ms 才切换；固定取消计时，取消固定重新计时；当前收听信息与候选分别显示。真实 WASM + 模拟 DOM/媒体测试通过。原生 UBSan 同地三台展开与逐台定位测试、WASM 渲染测试通过；完整固件编译通过。

浏览器实际打开检查了主界面与折叠目录布局，截图见 verification/roam-preview.jpg。未做实机听测；本次自动漫游逻辑仍在浏览器包装层。

# v0.5 补充验证 · 2026-10-21

- 局部视野筛选、屏幕分区分散、失效记录排除与已通过候选优先排序测试通过。
- 8 档缩放 WASM 色板与边界测试、播放器控制回归、6 项源/目录回归通过。
- 实际欧洲视野首批 8 台短检：12 秒观察时，5 台通过、2 台失败并从候选隐藏、1 台仍在检查。记录见 `verification/local-view-checks.json`。未逐台试听。
- 完整固件编译通过：静态 RAM 172,072 字节，应用 Flash 1,037,341 字节。设备端目前共享局部放大渲染，目录仍为国家分页，预览服务的空间选台与后台验证尚未移植到设备。
- 尚无实机；没有把软件短检或缓冲模型称作无卡顿听测。浏览器交互仍以控制测试为主。

以下为上一版基线记录。

# v0.4 验证记录 · 2026-10-21

## 目录规模

本次 Radio Browser 分页读取 38,153 条记录，按格式、码率、健康状态过滤并按名称/国家合并后，缓存 **28,495 个电台**；其中 **6,576 个有坐标**，153 个国家代码具有可用区域代表点。快照标记 `complete: true`，表示本次分页读到末尾，不意味着每个源都能从当前网络播放，也不代表与 RoamDial 的名单完全相同。

浏览器每次获取最多 24 个电台和 648 格密度数据。实际本机请求前两页耗时约 72ms / 44ms，响应约 13.8KB / 13.6KB；这是单次电脑测量，不是设备耗时或性能保证。数据见 `verification/explore-live.json`。

## 构建与测试

- 完整 ESP32-S3 音频固件交叉编译成功。
- 静态 RAM：172,072 / 327,680 字节（52.5%）。
- 应用 Flash：1,037,129 / 3,342,336 字节（31.0%）。
- 原生 C++（UndefinedBehaviorSanitizer）与 WASM 初始画面哈希相同：`d3b03276`。
- 渲染测试覆盖球面投影、背面剔除、旋转、缩放、色板、648 格密度极值与越界调用。
- 20,003 条合成目录测试覆盖跨 ±180° 经度排序、分页无重复、搜索、未知坐标及极点。
- 实际 28,495 台目录的 HTTP API 前两页、搜索及空结果验证通过。
- 6 项源/目录测试通过：格式筛选、镜像故障、404、假音频、读超时、备用线路和缓存保留。
- 前端控制测试使用真实 WASM、模拟 DOM/Audio：无自动播放、切台、停止、UUID 收藏、刷新限制和有限重试。不是浏览器听测。
- 实际目录选出的 AutoLife 与 SomaFM 各通过本地代理接收 16,384 字节音频；此前种子检查还各接收过 64KiB。仅为短连接验证。
- MP3 帧验证、8MiB 双线程环形缓冲逐字节测试、ICY 分包和恢复水位测试通过。

## 仍需设备验证

没有 Cardputer 实物；未刷机、听测、验证键盘、测量 I2S、Wi-Fi/TLS 峰值内存或目录分页时延。

静态 RAM 不含运行时任务栈、Wi-Fi/TLS、解码辅助分配。设备当前目录文档最多申请 18KB；更换页时会暂时同时保留旧页和新页，成功后释放旧页，失败保留缓存。需要实测最大连续堆块和最小空闲量。目录查询仅在停止播放且音频生产者退出后运行，避免与音频 TLS 同时争用资源。

本次未完成实际浏览器 UI 自动化或听测；文件页自动化访问被运行环境阻止。UI 控制测试、原生像素输出检查与 HTTP/API 检查不代替浏览器交互验证。

设备 B/V 使用最近国家代表点近似选区；没有精确国界查询、设备文字搜索、上一页键或跨页收藏列表。地球密度图是构建快照；动态电台源和目录可能变化。
