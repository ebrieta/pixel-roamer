# v0.26 电台健康巡检

```sh
# 全量巡检内置与扩展目录。--limit 50 可先验证少量条目。
python3 tools/audit_catalog.py --workers 32 --rate 16 --host-rate 1

# 合并另一份同格式的目录快照。可多次指定 --catalog。
python3 tools/audit_catalog.py --catalog /path/to/extra-catalog.json --output relay-data/audit
```

巡检按 URL 去重。每个 HTTP(S) 跳转同样计入全局和每主机速率，最终核验响应状态、Content-Type、ICY 头和值、连续 MP3 或 ADTS AAC 帧。报告记录实际采样码率、首包延迟、各次跳转和失败原因。探测通过当前主机直连公网，并校验目标地址和 TLS。全库运行耗时取决于速率上限、主机分布和连接超时。

`health.json` 适合批处理，`health.html` 可直接打开，也可通过 Relay 的 `/audit` 筛选。符合固件速率与格式限制的线路按 HTTPS、备用线路数、头部核验和首包速度排序。生成器按台名、国家、UUID 和最终线路去重，并排除已经存在于其他预设分组的 UUID。输出为 `firmware/catalog.json` 和 `firmware/stations_data.h`，可在打包工作树中分别用作 `assets/catalog.json` 与 `include/stations_data.h`。默认导出 12 台，可用 `--firmware-limit` 指定 1–24 台。没有合格电台时保留上一轮精选文件，当前健康报告仍会更新。

```sh
python3 tests/audit_catalog_test.py
```

## v0.16 更新

新增 ADTS AAC，目录请求限制最高 128kbps，过滤不支持的编码和 HLS。ECO 只为已验证 UUID 提供官方低码率同台线路；原 MP3 仍作备用。Q 关闭 ECO。下文旧版本的 MP3-only 描述仅适用于历史实现。

> v0.4 更新：本文的 12 台 / 13 条线路是经过短连接检查的**内置种子**。全球目录另存于 `assets/global-catalog.json`，来自目录健康状态与格式筛选，未逐一试听。浏览器搜索/区域分页与设备 B/V 国家分页见 README.md；设备已不再只限种子目录。

# 真实电台接入 · v0.3

首批内置 **12 个真实电台、13 条已通过连接和 MP3 帧检查的线路**。
候选池共检查 25 条线路，24 条通过；选入首批目录的电台和线路见 `assets/catalog.json`，
完整检查结果见 `verification/source-probes.json`。连通性只代表检查时的当前电脑网络。

## 电脑预览

在项目目录运行：

```sh
python3 tools/preview_server.py --port 8767
```

打开 `http://127.0.0.1:8767/index.html`，选择电台后按 Space/播放。
也可以用 N/P 换台、Enter 锁定视线中心的电台。播放时换台会真正切换音频源。
预览默认不自动播放，音量可调，收藏按电台 UUID 保存。

- 地球上的节点使用 Radio Browser 提供的坐标。坐标属于目录元数据，未经独立地理核验。
- 原始 AutoLife Radio Azerbaijan 没有目录坐标，显示 `NO MAP POS`，可在星空/选择器中选择。
- 星空节点是电台的三维布局，不代表真实天体或地理位置。
- 刷新目录会查询 Radio Browser 的镜像服务，筛选 MP3、非 HLS、目录检查正常、32–192kbps 的电台。
- 刷新失败保留缓存。刷新时不会重写源码内置目录；需要更新固件种子时运行生成工具。
- 新目录中的线路在实际播放时检查 MP3 数据；目录的 `lastcheckok` 不等于此刻本地连通。
- 同台首选线路失败后尝试备用线路。全部失败后再查询目录寻找新地址，仍失败则明确报告错误。
- v0.3 的电脑预览代理只在内存中转发音频；HTTP 分块由客户端处理，ICY 元数据会移除。
- 本地服务仅监听 127.0.0.1，不对局域网或公网开放。

直接双击 `simulator/index.html` 也可以看真实电台的缓存目录，并由浏览器直连缓存音频 URL。
文件模式没有本地代理、完整备用线路切换和在线目录刷新；建议使用上面的本地服务。
`template.html` 是生成源，打开时会转向 `index.html`。

电脑使用浏览器自己的解码和音频队列，不能用它代替 ESP32 缓冲/调度性能测试。

## Cardputer 固件

1. 复制 `include/secrets.example.h` 为 `include/secrets.h`，填 Wi-Fi SSID 和密码。
2. **保持 `ROAMER_STREAM_URL` 为空**，设备就会播放当前选中的真实目录电台。
3. N/P 或 Enter 改变选择后，正在播放的音频会跟随换台。Space 停止/开始，F 收藏。
4. 需要本地抖动测试时才设置 `ROAMER_STREAM_URL`；界面会明确切成单个 `TEST STREAM` 节点。

固件内置首批目录，每次选台先按 UUID 向 Radio Browser 查询最新地址，并合并最多三条线路。
地址查询结果缓存五分钟；查询不可用时保留内置种子源。v0.4 支持 B/V 国家分页；设备文字搜索和收藏列表尚未实现。
可用电脑的目录生成工具更新内置名单后重新构建固件。

音频、单台地址解析请求在同一个网络任务中先后执行，避免同时维持两条 TLS 会话。
先完成目录查询并释放客户端，再开始音频连接。64KiB 压缩缓冲、PCM 三缓冲、水位恢复策略继续使用。

- 音频连接和响应头阶段每次网络操作超时为 10 秒，建立后读取超时调为 1.2 秒。
- 连续 12 秒没有数据才结束当前传输；短暂停顿由音频缓冲承接。
- 数据进入解码器之前，滑动检查最多 64KiB 输入，要求检测到连续三个合法 MP3 帧头。
  这可以拒绝伪装成音频的 HTML/AAC/无效数据，不能证明整条流长期无损或可听。
- 同一电台线路按失败次数轮换，重试退避 1/2/4/8 秒。
- 连续失败达到线路数的两倍，或一次恢复周期超过约 60 秒时，停止自动重试并报告 Error。
  正在执行的网络调用要等各自超时返回，因此这不是精确的 60 秒硬截止。
- HTTPS 保持证书和主机名校验；HTTPS → HTTP 降级重定向被拒绝。
- 播放/切台命令异步提交；真正切流仍需等待旧的有界网络调用结束。B/V 目录分页在停止播放后同步查询，此时界面显示 LOADING，可能等待数秒。
- 收藏和上次所选电台按 UUID 持久化，名单重排不会把收藏指向另一电台。

实际声学输出、切流耗时、Wi-Fi/TLS 堆内存和任务栈余量仍需设备到手验证。

## 检查与复现

```sh
python3 tools/catalog.py --verify --limit 12
python3 tests/catalog_test.py
node tests/player_test.mjs
c++ -std=c++17 -O2 -Iinclude tests/source_routes_test.cpp -o build/source_routes_test
./build/source_routes_test assets/test-tone.mp3
```

生成工具仅在至少一个源通过检查时覆盖种子。API 的音频地址本来就可能变化，
因此不能把仓库里的检查日期当作持续可用保证。

测试覆盖目录过滤、未知坐标、重复源合并、镜像失败切换、刷新失败保留缓存、
HTTP 404/假音频/连接超时后换线路、真实 MP3 帧识别，以及前端选台/停止/收藏迁移。
`player_test.mjs` 使用真实 WASM 和模拟 DOM/Audio 对象，是控制逻辑测试，非浏览器解码或听测。
