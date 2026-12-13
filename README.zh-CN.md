# Opus

**为在意声音的人打造：原生极速、优雅克制、几乎所有参数都能调的本地 Hi-Fi 音乐播放器，同时将音游曲库作为一等公民。**

[English](README.md) · 简体中文

> 当前面向 Windows 10/11 持续迭代（C++20 + Qt 6.11 Quick + MSVC 2022，冷启动首帧在普通台式机上约 0.6–0.8 s（目标 `< 500 ms`），**376 项自动化单元测试全绿**，`all_qmllint` 全仓 0 警告，英 / 简中 / 日三语 1,630+ 条 100% 翻译）。核心 64 位 Hi-Fi DSP 链路（含免费实时 5 阶 PCM→DSD64/128 DoP、20-bit HDCD 解码、64 位卷积、内置 AutoEQ + 按需同步 4,000+ 开源 OPRA 耳机库、PEQ 自动前级与自定义预设库、Mid/Side、超低频收敛、音箱时间对齐、ISO 226 动态等响度、静音跳过、电子管暖声、深夜压缩、离线 24-bit WAV 渲染等）、多变 BPM 节拍网格引擎（BeatGridEstimator v4.2 + SQLite v13 `beat_grid_cache` 持久化与一键批量 BPM 分析）、律动圆球与 3D 环绕歌词舞台、跨来源伴生谱面互相关精准偏移对齐（Timing / Kiai / 打击音 / 视频 / 故事版全同步）、双层权限门控插件系统（沙盒 JS + 纯 C ABI v1 原生只读音频容器插件）、支持未命中曲目手动关联的歌单导入弹窗，以及六大音游曲库（含 **osu! stable 与纯 C++ 只读 `osu! lazer` `client.realm`**）均已完整落地并验证。

## 核心亮点

- **原生极速，冷启动首帧不到一秒**：纯 C++20 领域层 + Qt 6 Quick（QML），零 Electron / WebView 负担。内置 SQLite 3 WAL + FTS5 曲库引擎，原生支持中文拼音全拼/首字母与日语假名罗马音秒搜、**多曲库配置文件切换**、**结构化智能查询语法**（`bpm:170-210`、`rating:>=4`、`tag:chill` / `#chill`、`mapper:`、`source:`、`ext:flac`、`has:video/sb`、`is:dup`）、纯 C++ 解封装 128-bit **`audioHash` 内容指纹**、增量极速重扫（30×+ 提速）、实时目录监听与视口优先异步缩略图缓存。
- **不打折扣的 64 位 Hi-Fi 音频与 DSP 管线**：
  - WASAPI 共享/独占模式、无锁 Seqlock **`PlaybackClock` 与 QPC 亚毫秒级高精度时钟外推**、运行时音频设备枚举与热插拔自动重连（`IMMNotificationClient`）、4 档缓冲延迟（20–160 ms）、**跨采样率无缝切歌**，以及 **Smart 智能节拍对齐交叉淡入淡出**（自动识别 1×/2×/0.5× 兼容 BPM 匹配 8 拍 / 4 拍过渡，同专辑连播保持 0 s 位完美无缝）。
  - **免费实时 64 位 5 阶 PCM → DSD64 / DSD128 DoP 调制器**（`soxr VHQ` + 3 级半带 FIR + 双陷波 Σ-Δ 调制，WASAPI 独占位精确输出）、**DSD（`.dsf` / `.dff`）识别与 64 位浮点 DXD PCM 解码**（`DSD64`–`DSD512`）、**20-bit HDCD 自动检测与实时扩展解码**（非 HDCD CD 保持逐位无损），以及无损整轨 **CUE 分轨**（外置 `.cue`、内嵌 `CUESHEET` 与 FLAC/MKA/M4B 章节）。
  - **全 64 位双精度浮点 DSP 链路**（所有效果关闭时自动绕过保持位完美；任一激活时自动串接 8× 超采样真峰值限幅器防削波）：
    - **图形 / 参数双模 10 段均衡器**：实时 20 Hz–20 kHz 解析频响曲线、**解析式防削波一键自动前级（Auto Preamp）**、锚点拖拽、逐段频率/Q 值/滤波器类型精调、**内置 37 款离线 AutoEQ 耳机与耳塞库**、**自定义用户 PEQ 预设库**（`user.db` 持久化 + JSON 备份），以及 AutoEq / Equalizer APO 导入与分享码导出。
    - **免费 64 位分区 FFT 实时卷积引擎（Convolver）**：支持 `.wav` / `.flac` 房间与耳机脉冲响应（IR），自动 `soxr VHQ` 重采样与干湿比调节。
    - **64 位线性相位 `soxr VHQ` 升频**、**64 位 TPDF 与二阶噪声整形抖动**、**bs2b 耳机交叉馈送**、**64 位 Mid/Side 立体声宽度（`0%–200%`）**、**超低频单声道收敛（`80 / 120 / 160 Hz`）**、**±2.00 ms 三次插值音箱声道时间对齐**、**ISO 226 音量联动人耳等响度补偿**、**深夜软拐点动态压缩器**、**甲类三极电子管暖声**、**母带级监听矩阵（立体声 / 180° 反相 / Mid / Side / L / R）** 与 **低频保护人声消除（卡拉 OK 模式）**。
    - **一键聆听场景预设**（位完美直通 / 深夜舒适 / 音游乐器练习 / 卡拉 OK）与 **离线 24-bit 无损 WAV DSP / 片段渲染导出器（`AudioClipExporter`）**。
    - **ReplayGain / RFC 7845 + 纯 C++ ITU-R BS.1770-4 / EBU R128** 单曲与真正跨曲目门限专辑响度分析（`library.db` schema v9 持久化缓存）及后台批量扫描。
  - **实时信号链路面板**：可视化每一级处理、位完美徽标、零锁双声道 RMS/峰值电平表、**双极 `-1 — 0 — +1` 立体声相位相关性表** 与 **动态波峰因数（Crest Factor dB）**。
- **0.01× 精调变速、独立变调与音游/乐器练习工具**：
  - `0.25×`–`4.00×` 双模式变速：**Nightcore 式**（`soxr` 变速变调）与 **保持音调**（`Rubber Band R3` / `Signalsmith Stretch`），支持独立 `±12.0` 半音变调与按歌曲记忆。
  - **A-B 渐进提速练习模式（Auto-Step Practice Ramp）**：设定 A-B 循环区间后，每完成一遍自动按 `+.02` / `+.05` / `+.10×` 平滑递增倍速直至目标速度（`1.0×` / `1.25×` / `1.5×`）。
- **发烧友音频实验室、硬件校准与曲库体检**：
  - **24-bit/48 kHz 硬件校准测试信号生成器**（`1 kHz -12 dBFS`、`L/R 声道校验`、`正反相位校验`、`Paul Kellet 粉红噪声`、`20 Hz–20 kHz 对数扫频`），直通完整 64 位播放管线。
  - **单遍文件质量检测**：实测 **EBU R128 响度**、**4× 真峰值（dBTP）**、**TT-DR14 动态范围**、削波计数、频谱截止带宽与假无损检测、**20-bit HDCD 检测**、**FLAC `STREAMINFO` MD5 校验** 与全曲 **STFT 声谱图热力图**。
  - 内置 **双盲 ABX 试听测试**（精确单尾二项检验 `p` 值与一键复制报告）。
  - **曲库音质体检报告**：支持一键复制与 **导出完整 Markdown（`.md`）及 RFC 4180 Excel CSV（`.csv`）体检报告**，并支持 `audioHash` 跨目录查重。
- **优雅沉浸视觉、四模可视化、歌词打轴、Auto-Mix、插件与联网生态**：
  - Apple Music 式界面与 **Windows 11 原生 DWM Mica 云母材质与圆角窗口**、6 套强调色 + OKLab 封面动态取色 + 自定义 JSON 主题导入导出、**低频能量驱动流体背景呼吸光晕**、96 柱全曲波形进度条、**四模式硬件加速可视化器**（点击循环：`32 柱 FFT 频谱` → `对称镜像频谱` → `64 点示波器` → `Studio 双声道 VU + 相位条`）、`F11` 全屏沉浸模式、**桌面悬浮歌词**（`Ctrl+Shift+L` 鼠标穿透锁）、**迷你播放器**（`Ctrl+Shift+M`）、**Spotlight 命令面板**（`Ctrl+K` 35+ 命令）、**实时快捷键录制编辑器**（`Ctrl+/`）、系统全局热键、**Windows XInput 游戏手柄播控**与系统托盘 / SMTC。
  - **Auto-Mix 谐波 BPM 智能 DJ 串烧**（匀速律动 / 渐强燃脂 / 深夜放松三条能量曲线，原生支持 1×/2×/0.5× 倍速谐波衔接与艺人冷却，并可在「接下来播放」面板一键保存当前队列为永久歌单）。
  - 完整支持 **LRC / 增强 LRC / Apple Music `.ttml` / 网易云 `.yrc`** 逐字双语歌词（3 套样式），内置 **Opus 专属敲键歌词打轴工作室（LyricsStudioPanel）**（边听边按 `Space` 打 `0.01 s` 时间轴、±0.1 s 微调、原始 LRC 编辑、只读缓存保存）以及插件在线歌词候选面板。
  - **双层权限门控插件系统**：沙盒 JavaScript 插件宿主（`QJSEngine`，细粒度权限、默认禁用、`searchLyrics` / `searchMetadata` / `importPlaylist` 与生命周期钩子）+ **纯 C ABI v1 原生只读音频容器插件**（`ContainerPluginApi.h` / ADR-0004，支持外部扩展自定义音频格式而保持主仓零 DRM 洁净）。
  - 除每天一次的更新检查（可在「设置 → 关于」关闭）外，全部联网能力默认关闭、按需触发且支持代理：**Subsonic / Navidrome**、**Jellyfin / Emby**、**WebDAV / AList** 远程曲库直连、**UPnP / DLNA 投屏**、**ListenBrainz / Maloja**、**HTTP(S) 网络电台**、**RSS 2.0 / iTunes 播客**、**MusicBrainz WS/2**、**OBS 直播浮层**与 **PIN 保护局域网手机遥控器**。
- **六大音游曲库一等公民与只读安全原则**：
  - 只读扫描 **osu!**（`Songs/`、`collection.db` 镜像 + 安全备份导出 + **零版权程序化 osu! 打击音实时合成预览**）、**Malody**、**StepMania / Etterna / ITGmania**、**Quaver**、**太鼓（`.tja`）**与 **Geometry Dash**；倍速包折叠与谱包识别；同步 **谱面背景视频** 与本地 MV 绑定；**osu! 故事版** GPU 渲染；**Kiai Time** 高潮律动。
  - 应用内只读标签覆盖编辑 + 显式触发的 FFmpeg 无损 stream-copy **标签写回器**（写前强制生成逐字节校验 `.opus.bak.<时间戳>` 备份，默认绝不改动音乐目录）、个人 `#tag` 标签与歌曲页一键筛选胶囊、1–5 星评分、7 天周报 / 30 天月报 / 全部听歌回顾、第三方播放器数据迁移导入（foobar2000 / MusicBee / iTunes / `.xspf` / `.pls` / `.m3u8`）、移动文件重新关联与 JSON 全量备份恢复。
- **完全免费开源**：GPL-3.0-or-later，全部高阶 DSP、校准、测量与可视化能力 100% 免费，无付费 DLC、无账号、无遥测。

## 多语言

内置 100% 完整的 **English**、**简体中文** 与 **日本語** 界面翻译（1,630+ 条目，0 未完成，位于 [`i18n/`](i18n/)），默认跟随系统语言。

## 工程文档

- [插件开发指南（JS & 原生 C ABI v1）](docs/PLUGIN_DEVELOPMENT.md)
- [完整功能矩阵](docs/FEATURE_MATRIX.md)
- [产品定义与功能清单](docs/PRODUCT.md)
- [架构设计](docs/ARCHITECTURE.md)
- [曲库数据模型](docs/LIBRARY_MODEL.md)
- [设计系统](docs/DESIGN_SYSTEM.md)
- [编码规范](docs/CODING_STANDARDS.md)
- [路线图](docs/ROADMAP.md)

## 下载

从 [Releases](https://github.com/cux-rn/Opus/releases) 下载安装包或便携版 zip。支持 Windows 10/11 x64。

- 目前安装包没有代码签名，第一次运行时 Windows SmartScreen 可能会拦一下：点「更多信息 → 仍要运行」。每个版本都会列出文件的 SHA-256。
- Opus 每天检查一次有没有新版本，有的话显示在侧边栏；它不会自己下载或安装任何东西。可以在「设置 → 关于」关掉。
- 遇到 bug 请[提交 Issue](https://github.com/cux-rn/Opus/issues/new/choose)，并附上 `opus.log`（「设置 → 关于 → 打开日志文件夹」）。各版本的变化见 [CHANGELOG](CHANGELOG.md)。

## 构建与便携版打包

支持在 Windows 10/11 上使用 MSVC 2022、CMake 4+、Ninja、vcpkg 与 Qt 6.11 构建，详细步骤见 [docs/BUILDING.md](docs/BUILDING.md)。

```powershell
pwsh tools/build.ps1 -Preset windows-release -Test
pwsh tools/build.ps1 -Preset windows-release -Run
pwsh tools/package.ps1                             # 生成自包含 Windows x64 便携版 ZIP
```

## 许可证

Opus 是自由软件，以 [GNU 通用公共许可证 v3.0 或更新版本](LICENSE)发布。它附带的库和字体沿用各自的许可证，见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

Opus 是独立项目，与 ppy Pty Ltd（osu!）及 Malody 的开发者没有任何关联，也没有得到他们的认可。Opus 不包含任何 osu! 或 Malody 的素材。
