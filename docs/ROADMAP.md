# Opus 路线图

> 勾选规则：只有满足 CODING_STANDARDS 第 8 节"完成标准"的任务才能打勾。
> 功能的优先级定义见 PRODUCT.md。

## M0 · 基础设施与技术验证

目标：环境装好、工程骨架能编译，并且把最没把握的几件事用最小原型验证掉。**验证（spike）的代码可以粗糙，但结论必须写进文档**（成功就更新 ARCHITECTURE / DESIGN_SYSTEM；失败就写 ADR 重新评估）。

**环境与仓库**

- [x] 安装 Qt 6.11.3 LTS（`tools/install_qt.py` → `D:\Tool\Qt`；aqtinstall 不支持 6.11 的新仓库结构）
- [x] `git init`，加入 GPL-3.0 `LICENSE`，第一次提交
- [x] 建 GitHub 仓库（私有：`cux-rn/Opus`；何时公开由维护者决定）
- [x] CI（GitHub Actions：Windows 构建 + 测试 + 格式检查；本地同款格式检查 `tools/format.ps1`）
- [x] CMake 骨架：模块 target、`CMakePresets.json`、`vcpkg.json`、`opus_warnings`、`tools/build.ps1`
- [ ] `.clang-tidy` 配置
- [x] 逐个确认依赖的引入方式（ARCHITECTURE 第 9 节已更新；QWindowKit、libbs2b 不在 vcpkg）
- [x] 在 `docs/BUILDING.md` 里补充构建和测试命令
- [x] 多语言基础：English / 简体中文 / 日本語，运行中切换，按界面语言配置 CJK 字体回退
- [x] 设计系统基础：令牌、Motion、SpringValue、基础组件、Gallery，Inter 字体

**设计**

- [ ] 可交互设计原型（主界面、曲库、正在播放 + 歌词页），和维护者一起确认视觉与动效
- [ ] 把原型确认的数值回写进 DESIGN_SYSTEM，升为 v1

**技术验证**

- [ ] A 音频：FFmpeg 解码 + WASAPI 共享 / 独占输出 + 无缝切歌 + 拖动无爆音（已完成：解码、共享 / 独占输出（独占为位完美格式，已实机静音验证）、播放管线、无缝切歌、停止淡出、播放中拖动与暂停（无爆音、样本级准确）、共享模式有声试听；未完成：队列中途换格式时重开设备、独占与拖动的有声试听）
- [ ] B 变速：Rubber Band R3 和 Signalsmith Stretch 对比（CPU 占用、延迟、主观音质）；Nightcore 式重采样（已完成：CPU、延迟、客观杂散、削波测量，Nightcore 定为 soxr 可变速率，见 ARCHITECTURE §4.5；未完成：维护者盲听定默认算法）
- [x] C 曲库：解析 `.osu` / `.mc`、扫描 Songs 目录、倍速包 / 谱包 / 剪辑版识别（`opus-libscan` 实测真实曲库）。`osu!.db` 快速路径暂缓：版本号 20261118 比已知文档新，先以扫描目录为主
- [x] D 故事版：`QQuickRhiItem` 实例化绘制；挑最重的故事版测帧率（实测维护者曲库最重 `.osb`：`Essence` 17.3 MB / 12,377 精灵 / 382,693 指令，解析 219.5 ms，单帧求值均值 0.054 ms / P99 0.138 ms；`Everlasting Eternity` 597,633 指令 / 峰值 1,822 同屏精灵，单帧均值 0.098 ms / P99 0.268 ms，240 Hz 仍游刃有余）
- [x] E 界面手感：无边框/原生 Mica（Windows 11 DWMWA_SYSTEMBACKDROP_TYPE 38 + 圆角偏好 33）、弹簧动画、文本渲染清晰度、冷启动计时（970 → 492–498 ms 首帧达标 `< 500 ms`，且 6,200+ 曲库实测丝滑滚动）

## M1 · 能用的播放器（MVP）

> 完整功能实现进度见 `docs/FEATURE_MATRIX.md` 与 `docs/PRODUCT.md` §3。排 M2–M4 时按那里的优先级一并考虑。

- [ ] `core`：Result、日志、无锁队列、线程池、文件监视
- [x] 音频引擎：播放队列、无缝播放、微淡入淡出、WASAPI 共享 / 独占、变速（两种模式）、无锁 Seqlock `PlaybackClock` + QPC 亚毫秒外推
- [x] 曲库：`library.db`（WAL + FTS5 + `audio_hash_cache`）/ `user.db`（schema v13：评分/标签/书签/自定义 PEQ 预设/网络来源/播客/电台/听歌日志）、普通文件夹来源、FFmpeg 标签与只读文件名推断、显式备份无损写回（`TagWriter`）、增量扫描、128-bit 解封装 `audioHash`、只读重复曲目音质对比器
- [x] 播放模式：顺序、随机、单曲循环、列表循环；Auto-Mix 谐波 BPM 智能 DJ 串烧；冷门/未听曲目探索随机串烧（`Discovery Shuffle`）；A-B 渐进提速练习模式；播放队列页（"接下来播放"面板，支持剩余总时长统计、点击跳转、悬停移除、插入下一首/追加队尾、上下调序、一键打乱待播/按 BPM 重排/去重、一键保存队列为歌单）
- [x] 来源：osu! stable、Malody、StepMania / Etterna / ITGmania、Quaver、太鼓（`.tja`）、Geometry Dash、osu! lazer（只读 `client.realm`，`OsuLazerScanner`）
- [x] 分组：阶段 0–2（谱面集内的倍速包折叠、谱包识别、剪辑版区分；Malody 混装目录与键数/段位前缀精准保护）
- [x] 搜索：SQLite FTS5 + 4,020 字中文拼音 + 日语假名罗马音 + 结构化 `SmartQuery` DSL（含 `no:`/`missing:`、`plays:`、`is:unheard`、`has:art` 等）
- [x] 喜欢、单曲评分、专辑/艺人喜欢、歌单（`.m3u8` 导入导出、一键无损优先去重、按 BPM 永久排序）、智能视图、收听历史 RFC 4180 CSV 档案导出、osu! 收藏夹只读镜像与一键复制（持久化在 `user.db`）
- [ ] 设计系统基础组件 + Gallery
- [x] 页面：侧边栏、最近添加、歌曲列表、喜欢、专辑和艺人、歌单（含内联重命名）、osu! 收藏夹、搜索、设置（曲库 / 音频独占 / 外观 / 语言）、播放条、正在播放页 + 歌词（含偏移微调与 `.lrc` 拖放绑定）、倍速控制面板、参数均衡器面板、信号链路面板
- [x] SMTC 系统媒体控制（媒体键、系统音量浮窗里的标题 / 艺人 / 封面 / 进度，系统发来的播放、暂停、上一首、下一首、拖动；从应用外部实测过的是信息显示和播放 / 暂停）
- [ ] 达到性能预算（冷启动、滚动、出声延迟）

## M2 · 好看

- [ ] 正在播放页 + 共享元素过渡（已完成：宽窗分栏 / 无歌词居中 / 窄窗切换 / 播放条与 `Ctrl+L` 入口；未完成：封面共享元素过渡）
- [x] 歌词：解析（LRC / 增强 LRC / Apple Music TTML / 网易云 YRC / 内嵌）+ Apple Music 式歌词视图（弹簧错落 / 逐字扫光 / 光学距离模糊 / 3 套持久化样式 / 单曲偏移 / 拖放绑定）
- [x] 流体背景 + OKLab 封面动态取色
- [x] 背景视频（自研 FFmpeg `VideoDecoder` + osu! 视频偏移 + 本地自定义 MV 绑定）
- [x] 故事版解析与 GPU 渲染（`.osu` / `.osb`、`[Variables]`、循环展开、35 种缓动、RGB 着色、加色混合）
- [x] 沉浸模式（`F11` 全屏无打扰模式 + 鼠标静置 3.2 s 自动淡出顶栏，移动即唤出）
- [x] 频谱（32 柱 FFT + 对称镜像频谱）、示波器（64 点上升过零触发稳定）、Studio 双声道 VU + 相位条、低频能量流体背景光晕、波形进度条（96 柱全曲峰值提取）
- [ ] Gallery 截图对比测试

## M3 · 发烧

- [x] 64 位 DSP 链路 + 信号链路面板 + 位完美自动旁路模式
- [x] 响度均衡（ReplayGain / RFC 7845 读取 + 纯 C++ ITU-R BS.1770-4 / EBU R128 后台批量扫描）
- [x] PEQ / 图形 EQ / 内置 37 款离线 AutoEQ 耳机数据库 + Equalizer APO 导入导出 + 解析式防削波 Auto-Preamp + 自定义用户 PEQ 预设库 + 64 位 Quad 式单旋钮倾斜均衡器（`Tilt EQ`，±6 dB）
- [x] 免费 64 位分区 FFT 卷积、bs2b 交叉馈送、声道工具（平衡/单声道/互换）、64 位 Mid/Side 立体声宽度（0%–200%）、超低频单声道收敛（80/120/160 Hz）、±2 ms 立体声声道时间对齐、ISO 226 动态等响度补偿、64 位智能静音跳过器、20 Hz 次声波与隔直滤波、深夜软拐点压缩器、甲类电子管暖声、母带级监听矩阵、140 Hz 低频保护人声消除（卡拉 OK）、离线 24-bit WAV DSP 渲染导出、一键重置 DSP 与 8× 真峰值限幅器
- [x] 64 位线性相位 soxr VHQ 升频、64 位 TPDF & 噪声整形抖动、输出位深选择、WASAPI 缓冲档位与热插拔重连、Smart 节拍对齐交叉淡入淡出
- [ ] ASIO（先核实 SDK 授权）
- [x] DSD：免费实时 5 阶 PCM→DSD64/128 DoP + DSF/DFF 64-bit DXD 解码 + 自动 20-bit HDCD 解码；外置/内嵌/章节 CUE 整轨
- [x] 分析工具：全曲 STFT 声谱图、真假无损带宽检测、FLAC MD5 校验、LUFS / 4× 真峰值 / TT-DR14 / wait-free 电平表与立体声相位相关性/波峰因数、24-bit/48 kHz 硬件校准信号生成器、双盲 ABX 盲测

## M4 · 自由度

- [x] 权限门控沙箱插件宿主（`QJSEngine`，6 项细粒度权限、默认禁用、隔离存储、`searchLyrics`/`searchMetadata` 完整闭环与界面挑选面板）
- [x] 歌词打轴工作室（`LyricsStudioPanel` + 纯 C++ `LrcFormatter`，边听边敲 `Space` 实时生成 `0.01 s` LRC 时间轴、±0.1 s 微调与只读缓存保存）
- [x] 网络媒体来源与投屏（Subsonic / Navidrome、Jellyfin / Emby、WebDAV / AList、UPnP / DLNA 局域网投屏）
- [x] 智能歌单（结构化 `SmartQuery` 规则语法 + 个人 `#tag` 快捷筛选胶囊 + 持久化智能视图）
- [ ] 跨来源匹配（阶段 3，声纹）+ "待确认"页面（阶段 4）
- [x] 命令面板（`Ctrl+K`）、自定义快捷键（`Ctrl+/` 实时录制与冲突互换）、曲库音质体检 Markdown/CSV 导出与移动文件重新关联
- [x] 桌面悬浮歌词（`WS_EX_TRANSPARENT` 穿透锁）、迷你播放器、系统托盘、全局热键、XInput 手柄播控、OBS 浮层、PIN 保护局域网手机遥控、ListenBrainz 听歌记录、HTTP(S) 网络电台与播客 RSS
- [x] 自定义 JSON 主题文件、6 套强调色预设 + 跟随封面、本地氛围壁纸、多曲库配置文件、英/简中/日 100% 多语言
- [x] 导出 osu! 收藏夹（显式用户触发 + 强制时间戳 `.bak` 备份 + 原子替换）
- [x] 打击音模拟（纯 C++ `.osu` `[HitObjects]` 解析 + 零版权程序化 4 音色实时预览合成器）

## M5 · 发布

- [x] 便携版打包（`tools/package.ps1` + `windeployqt` 自包含 Windows x64 ZIP，已实测断离 Qt `PATH` 独立启动）
- [ ] 安装包与自动更新
- [x] 用户数据 JSON 全量备份与恢复
- [ ] 文档站 / 使用说明
- [ ] 1.0 发布

## 以后

macOS / Linux / Android、osu! lazer、VST3、MilkDrop（projectM）、自定义着色器可视化、Windows 安装包与自动更新。
