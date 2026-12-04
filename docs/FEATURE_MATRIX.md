# Opus 完整功能矩阵

> 本文汇总 Opus 各模块的实现状态与能力边界，配合 `docs/PRODUCT.md`（功能定义与优先级）和 `docs/ROADMAP.md`（里程碑）使用。

## 图例

| 标记 | 含义 |
|---|---|
| ✅ | 已实现并验证 |
| P0 / P1 / P2 / Later | 规划中，按 `PRODUCT.md` 优先级排期 |
| — | 明确不做（原因见最后一节） |

## 1. 播放与输出

| 功能 | 状态与实现说明 |
|---|---|
| WASAPI 共享 / 独占 | ✅（含运行时设备枚举切换 + `IMMNotificationClient` 热插拔自动重连） |
| ASIO | P1 |
| 无缝播放 | ✅ |
| 随机、单曲循环、列表循环 | ✅ |
| 交叉淡入淡出 | ✅ 等功率交叉淡入淡出（关 / 2 / 4 / 6 s / **Smart 智能节拍对齐**：按相邻曲目 BPM 兼容度含 2×/0.5× 自动匹配 8 拍 / 4 拍平滑混音，同专辑连播与短过场自动保持 0 s 无缝位完美） |
| 信号链路面板 | ✅（`SignalPathPanel`，DESIGN_SYSTEM §9.7） |
| 位完美指示 | ✅（所有 DSP 关闭且音量为 100% 时整条处理链自动绕过并点亮位完美徽标） |
| 升频到指定采样率 | ✅（soxr 64 位线性相位 VHQ：原采样率直通 / 2× 整数倍 / 48 / 96 / 192 kHz） |
| DSD 直通（DoP / 原生） | ✅ DoP v1.1（`0x05`/`0xFA` 24-bit WASAPI 独占输出，176.4/352.8 kHz），P1 ASIO 原生 |
| PCM 实时转 DSD | ✅（完全免费！纯 C++ 64 位 5 阶双陷波 ΣΔ 调制器 + 3 级半带 FIR，DSD64 2.82 MHz ~119 dB / DSD128 5.64 MHz 实时 DoP 输出） |
| HQPlayer 输出 | P2 |
| GPU 加速 FIR | Later |
| 缓冲档位 | ✅（20 / 40 / 80 / 160 ms 四档 WASAPI 缓冲可选） |
| 睡眠定时 | ✅（定时倒数 + 当前曲目播完暂停） |
| A-B 循环与渐进练习 | ✅（含进度条区间高亮 + **A-B 渐进提速练习模式（Auto-Step Practice Ramp）**：每次循环播完自动按 `+.02 / +.05 / +.10×` 平滑递增倍速直至目标速度 + **曲目时间轴书签（`user.db` schema v12）**：正在播放页一键 `+ 标记点` 并在波形进度条叠加琥珀书签针，点击胶囊瞬跳与 JSON 备份恢复） |
| 输出位深 + 抖动 / 噪声整形 | ✅（64 位 TPDF 与二阶心理声学噪声整形抖动，自动 / 16-bit / 24-bit 目标位深） |

## 2. 变速与变调

| 功能 | 状态与实现说明 |
|---|---|
| Nightcore 式变速（变调） | ✅（soxr 可变速率，0.25×–4.00× 两位小数精调，滑杆平滑无爆音） |
| 变速不变调 | ✅（Rubber Band R3 / Signalsmith Stretch 双引擎可选，0.25×–4.00× 两位小数精调） |
| 变调不变速 | ✅（±12.0 半音独立移调，Rubber Band R3 / Signalsmith 双引擎） |
| 算法可选、按歌曲记忆 | ✅（Rubber Band R3 / Signalsmith 可选，支持 `user.db` 按歌曲记忆变速与变调） |
| 变速后自动限幅防削波 | ✅（8× 过采样真峰值限幅器） |
| 离线 24-bit DSP / 片段渲染导出 | ✅ **离线 24-bit WAV 渲染导出器（`AudioClipExporter`）**：将整曲或当前 A-B 区间连同变速（Nightcore / R3 / Signalsmith）、独立变调、10 段 PEQ、Mid/Side、卡拉 OK 人声消除、深夜压缩与 8× 真峰值限幅离线渲染为 24-bit 无损 WAV，原子落盘绝不修改源文件 |

## 3. DSP

| 功能 | 状态与实现说明 |
|---|---|
| 参数 EQ | ✅（64 位浮点 PEQ + 实时 20 Hz–20 kHz 频响曲线 + 逐段中心频率/Q 值/滤波器类型精调与曲线锚点 + **解析式防削波一键自动前级 `Auto Preamp`（`recommendedPreampDb` 256 点对数频扫 + 高 Q 精确峰值采样，一键精确补偿至 ≤ 0 dBFS）**） |
| 图形 EQ | ✅（均衡器面板一键切换 10 段图形 EQ 简洁推子模式与全参数 PEQ 模式） |
| 耳机校正（AutoEQ & OPRA） | ✅ AutoEQ / Equalizer APO 导入 + 内置 37 款离线 10 段 PEQ 耳机库 + **官方开源 OPRA 数据库（`CC BY-SA 4.0`，4,000+ Oratory1990 / AutoEQ / 社区耳机与耳塞参数，支持按需一键同步缓存、零启动开销延迟加载与品牌/型号/作者即时搜索）** |
| Equalizer APO 导入 | ✅ |
| EQ 预设分享码 | ✅（Equalizer APO / AutoEq 文本一键复制与粘贴导入 + 自定义用户 PEQ 预设库 `user.db` schema v13 `eq_presets` 表 + JSON 备份恢复，`EqualizerPanel` 一键保存/加载/删除多耳机与音箱专属曲线） |
| ReplayGain（单曲 / 专辑） | ✅（内嵌 RG / R128 标签 + 纯 C++ ITU-R BS.1770-4 / EBU R128 后台扫描、单曲实测与跨曲目 400 ms 双级门限真正专辑整体响度分析 `LoudnessAnalyzer::analyzeAlbum`，已持久化至 `library.db` `album_loudness_cache` 并在专辑回放模式优先直通读取） |
| 卷积 / 房间校正 | ✅（纯 C++ 64 位分区 FFT 实时卷积引擎，支持 `.wav`/`.flac` 脉冲响应自动重采样与干湿比调节，完全免费） |
| 耳机交叉馈送 | ✅（64 位 bs2b：Default / Chu Moy / Jan Meier） |
| 声道工具 | ✅ 左右声道平衡（中心吸附）+ 单声道混音 + 左右声道互换 + 64 位 Mid/Side 立体声宽度调节（`0%–200%`，100% 源码直通）+ 超低频单声道收敛（Sub-Bass Mono Maker：Off / 80 / 120 / 160 Hz 2 阶巴特沃斯 Side 高通）+ 音箱声道亚毫秒时间对齐（`±2.00 ms` 64 位三次插值分数延迟 + 实时声学距离 cm 换算）+ 母带级监听矩阵（`MonitorMode`：立体声 / 180° 绝对相位翻转 / Mid / Side / 左 / 右，重启自动复原立体声） |
| 人声消除 / 卡拉 OK 模式 | ✅ 低频保护人声消除（64 位 Mid/Side + 140 Hz 2 阶巴特沃斯低通保护，>20 dB 抑制居中人声的同时完整保留贝斯与底鼓，并集成 `Ctrl+K` 命令面板一键切换） |
| 深夜动态范围压缩器 | ✅ 64 位立体声联动软拐点动态压缩器（`DynamicCompressor`，10 dB 软拐点 / 15 ms 启动 / 180 ms 释放：关闭位完美直通 / 轻柔 2.5:1 / 深夜 4.0:1，配合 8× 真峰值限幅器永不削波并联动「深夜舒适聆听」场景） |
| 电子管暖声谐波增强 | ✅ 64 位甲类三极电子管偶次谐波增强器（`TubeWarmth`，单位增益归一化非对称软饱和 + 10 Hz 隔直滤波，0% 位完美直通、最高 100% 温暖胆机质感） |
| ISO 226 音量联动等响度补偿 | ✅ 64 位 Fletcher-Munson / ISO 226 音量联动等响度补偿（低音量按当前输出衰减量平滑补偿 85 Hz 低架 + 10 kHz 高架与防限幅中频余量修剪，100% 音量自动位完美直通，联动「深夜舒适聆听」场景） |
| 智能静音跳过器 | ✅ 64 位实时智能静音跳过器（`SilenceTrimmer`：−55 dBFS 门限 + 5 ms 无爆音余弦微淡入；支持关闭位完美直通 / 仅裁剪片头片尾 / 跳过全曲超过 0.5 s 静音，同步重发时钟标记确保歌词与视频毫秒锁定） |
| 20 Hz 次声波与隔直滤波 | ✅ 64 位 2 阶巴特沃斯 20 Hz 次声波与直流偏置高通滤波器（关闭位完美直通；滤除黑胶转录/现场录音直流偏移与不可听超低频震动） |
| 限幅器 | ✅ 8× 真峰值母带限幅器（支持 `−1.0 / −0.3 / −0.1 dBTP` 三档零分配实时上限调节，信号链路面板同步展示） |
| 64 位浮点内部处理 | ✅（解码、PEQ、bs2b、限幅器全程 64 位浮点） |
| VST3 | Later |

## 4. 格式

| 功能 | 状态与实现说明 |
|---|---|
| 常见有损 / 无损格式 | ✅（FFmpeg 全格式 + 异步文件信息面板） |
| DSF / DFF | ✅（DSD64 / DSD128 / DSD256 / DSD512 识别、无损归类与 64-bit 浮点 DXD PCM 解码；播放器与信息面板标准 MHz 标注） |
| CUE（外置和内嵌） | ✅（外置 `.cue`、内嵌 `CUESHEET` 标签与 FLAC/MKA/M4B 章节分轨扫描与区间播放） |
| HDCD、FLAC MD5 校验 | ✅ FLAC STREAMINFO MD5 逐字节完整性校验 + 纯 C++ 20-bit HDCD 自动检测与实时 Peak/Low-Level 扩展解码（`HdcdProcessor` + `AudioMetricsAnalyzer` + `SignalPathPanel`），非 HDCD 曲目保持逐位无损 |
| 自定义音频容器插件扩展 | ✅ 纯 C ABI v1（`ContainerPluginApi.h` + `ContainerPluginRegistry`，ADR-0005）：通过只读原生流式插件扩展任意自定义音频容器，主仓库零商业平台 DRM 代码 |

## 5. 曲库

| 功能 | 状态与实现说明 |
|---|---|
| 文件夹导入、监视变化 | ✅（SQLite WAL 增量扫描 + 2 s 防抖实时目录监控 + 窗口拖放即播） |
| 歌曲 / 专辑 / 艺人 / 文件夹视图 | ✅（歌曲 / 专辑 / 艺人 / 文件夹全四视图，支持协同艺人拆分与网格悬停即播） |
| 最近添加 | ✅（最近添加视图） |
| 全局搜索 + 当前页搜索 | ✅（侧边栏实时筛选 + `Ctrl+K` 全局命令面板搜歌 + 快捷智能筛选胶囊） |
| 拼音 / 假名 / 罗马音搜索 | ✅（纯 C++ 4,020 汉字拼音 + 平/片假名 Hepburn 罗马音 + SQLite FTS5） |
| 保存的视图（搜索 + 排序 + 筛选） | ✅ 快捷智能筛选 + 多字段排序 + 自定义保存视图（`user.db` + 侧边栏直达） |
| 标签编辑（只读覆盖与安全写回） | ✅ 应用内只读标签覆盖编辑（`user.db` schema v6，默认绝不修改磁盘原文件）+ 纯 C++ FFmpeg 无损 stream-copy 重封装显式写回（`TagWriter`，仅用户手动点击「写入原文件（自动备份）」时执行，写前强制创建逐字节校验的 `.opus.bak.<时间戳>` 备份，写后二次校验再原子替换，支持 FLAC/MP3/OGG/OPUS/M4A/WAV/WV/AIFF/MKA） |
| 从文件名填标签 | ✅（只读智能推断 `D-TT.` / `01.` / `01 -` / `Artist – Title`，跳过倍速/年份/纯数字曲名，绝不改写原文件） |
| 文件移动后重新关联 | ✅ 设置页「重新关联移动后的文件」（`UserLibrary::relinkMissingTracks` 按 `父目录/文件名` 优先、唯一文件名兜底自动迁移喜欢/评分/歌单/播放统计/变速/歌词/标签覆盖，绝不误匹配） |
| 在线元数据补全 | ✅ 内置按需触发 MusicBrainz WS/2 + Cover Art Archive 开放数据检索（`MusicBrainzClient`）+ 权限门控插件 `searchMetadata(q)` 检索面板（`TrackInfoPanel`「插件检索」按钮，支持社区第三方平台插件，点击一键填表） |
| 去重与版本合并 | ✅ 倍速包折叠、谱包识别、`is:dup` / `dup:false` 重复曲目智能筛选、歌曲页「去重视图（Hide Dups）」一键只读隐藏低音质重复副本（按无损 > 体积 > 封面自动保留最佳版本）、纯 C++ 解封装音频数据包 128-bit `audioHash` 内容指纹（`ADR-0003` + `library.db` 持久化缓存）与设置页「只读重复曲目并排音质对比器（`Compare Quality`）」（绝不删除文件） |
| 多个曲库切换 | ✅ 设置页曲库配置文件（Library Profiles）一键新建、切换与删除，各配置独立隔离目录列表与 `library_<id>.db` SQLite 缓存并共享 `user.db` |
| 曲库健康报告 | ✅ 设置页曲库健康卡片（无损比例、缺失封面、R128 覆盖率、视频/故事版数量、来源分布、潜在重复组数 + 纯 C++ `HealthReportExporter` 一键导出完整 Markdown 体检报告 `.md` 与 RFC 4180 Excel `.csv` 表格 + 一键复制报告） |
| 网络来源（WebDAV、Jellyfin、Emby、Navidrome/Subsonic、AList） | ✅ 内置 `NetworkLibraryClient` 与 `user.db` schema v10，按需连接 Subsonic / Navidrome（v1.16.1 加盐令牌认证 + 随机浏览/搜索）、Jellyfin / Emby（API Key + 音频库检索）与 WebDAV / AList（`PROPFIND` 多级目录钻取与返回），所有远程曲目直通 64 位 DSP 与精调变速链路（零后台轮询，复用代理设置） |

## 6. 收藏、歌单与历史

| 功能 | 状态与实现说明 |
|---|---|
| 喜欢歌曲 | ✅（SQLite `user.db` 独立持久化） |
| 喜欢专辑 / 艺人，单曲评分和个人标签 | ✅ `user.db` 支持单曲 1–5 星评分（含 `4★+` 智能筛选）、专辑/艺人整组喜欢收藏、单曲自定义个人标签（`#chill` / `#study` 等，在文件信息面板内联增删、歌曲页自动生成一键 `#tag` 快捷筛选胶囊，并支持 `tag:` / `#tag` 精准规则搜索）与 JSON 备份恢复 |
| 歌单、拖拽排序 | ✅（内联新建/重命名/删除、歌单列表与队列拖拽手柄直接拖拽换位、曲目上下调序、队列调序、永久洗牌/复制/反转/去重/按 BPM 排序） |
| 智能歌单、固定为普通歌单 | ✅ 一键智能筛选（含「未听过」胶囊、一键「探索未听」50 首冷门艺人去重随机串烧 `startDiscoveryShuffle`、`× 清除筛选` 一键复位与可展开 SmartQuery 语法指南卡片）+ 结构化规则查询语法与持久化智能视图 |
| 导入歌单并匹配曲库 | ✅ 支持 `.m3u` / `.m3u8` / `.xspf` / `.pls` / `.kgl` / 纯文本清单（`歌名 - 歌手`）导入，以及权限门控插件 `importPlaylist(input)` 钩子导入并自动模糊匹配本地曲库、列出缺失曲目 |
| 播放历史、统计 | ✅（播放历史视图 + 最常听排行 + 播放次数统计 + 断点续播） |
| 排行、周报 / 月报、分享卡片 | ✅ `user.db` 时间戳播放日志支持「全部 / 30 天月报 / 7 天周报」实时切换、活跃天数、连续听歌天数（Streak）、24 小时听歌活跃时段柱状图与高峰时段洞察、最常听排行与一键复制周报/月报分享卡片 |
| ListenBrainz 听歌记录 | ✅ 内置可选 ListenBrainz API v1 听歌记录器（`ListenBrainzScrobbler`，默认关闭零联网；支持官方 ListenBrainz 与自托管 Maloja/Koito/Navidrome、正在播放通知、50%/4 分钟合规上报与本地离线重试队列） |

## 7. 音游曲库

| 功能 | 状态与实现说明 |
|---|---|
| osu! stable | ✅（自动发现 + 增量扫描） |
| osu! lazer | ✅ 纯 C++ 零新依赖只读 Realm v24 解析器（`OsuLazerScanner`）：自动读取 `%APPDATA%/osu/storage.ini` 定位数据目录，只读解析 `client.realm` + 内容寻址 `files/` 全部谱面集（音频/封面/背景视频/倍速包/谱包）与 `BeatmapCollection` 收藏夹，按 `client.realm` mtime 增量缓存 |
| Malody | ✅ |
| Geometry Dash | ✅ 纯 C++ 自动识别 `%LOCALAPPDATA%/GeometryDash`（Newgrounds 自定义曲目）与 Steam `Resources/`（22 首官方原声完整标题/艺人映射 + 自动过滤游戏音效），支持 `source:gd` 规则筛选 |
| StepMania、Quaver、太鼓 | ✅ 全三款原生支持：StepMania / Etterna / ITGmania（`.sm`/`.ssc`）、Quaver（`.qua`）、太鼓 OpenTaiko / TJAPlayer3（`.tja`），均纯 C++ 解析、自动发现与 `source:` 规则筛选 |
| 倍速包 / 谱包识别，倍速版本折叠 | ✅（倍速包准确折叠、谱包独立识别） |
| 谱面背景作封面 | ✅（LIFO 视口优先异步缩略图 + OKLab 封面动态取色） |
| 背景视频同步 | ✅（纯 C++ FFmpeg `VideoDecoder` + GPU 纹理，支持 `.osu` 视频偏移同步 + 跨来源伴生谱面互相关偏移对齐 + 纯净影院模式 `C`） |
| 故事版完整还原 | ✅（纯 C++ `.osu`/`.osb` 解析求值 + 全 35 种缓动 + GPU RGB 着色与加色混合 + 伴生偏移同步 + 纯净影院模式 `C` 原画质纯黑画布无遮挡观赏） |
| 打击音模拟 | ✅ 纯 C++ 解析 `.osu` `[HitObjects]` 与 `[TimingPoints]` 音量（3 ms 和弦合并）+ 零版权程序化 4 音色合成器（Normal / Whistle / Finish / Clap），源时间混音天然同步变速与拖动，正在播放页一键开关（默认关闭保持位完美） |
| BPM / 节拍网格 / Kiai 驱动可视化 | ✅ 纯 C++ 多变 BPM 节拍网格估计器（`BeatGridEstimator` v4.2，支持 105↔155 等阶跃变速分段与 SQLite v13 `beat_grid_cache` 持久化）+ osu! `[TimingPoints]` Kiai Time 区间驱动封面光晕、律动圆球与频谱 |
| osu! 收藏夹 | ✅ 只读解析 `collection.db` 并支持一键复制为 Opus 歌单；支持显式用户触发将 Opus 歌单安全导出合并至 `collection.db`（覆盖前校验原文件并强制生成 `.bak.<时间戳>` 备份 + 原子替换） |
| 谱师、BPM、难度筛选 | ✅ 谱师搜索 + 180+ BPM / 视频故事版筛选 + 纯 C++ 只读解析 `osu!.db` 与 `osu! lazer` `client.realm` 精确谱面星级（`★ SR`）与游戏模式 + 按 BPM / 星级排序 + `sr:` / `mode:` / `bpm:` / `mapper:` / `source:` / `has:sb` 结构化规则筛选 |

## 8. 歌词与 MV

| 功能 | 状态与实现说明 |
|---|---|
| LRC、内嵌歌词 | ✅（同步/纯文本 LRC、内嵌标签歌词） |
| 逐字、翻译、罗马音 | ✅（增强 LRC / Apple Music TTML / 逐字 YRC 扫光 + 双语翻译/罗马音） |
| 点击跳转、偏移 | ✅（点击跳转 + 单曲 ±0.1 s 偏移持久化） |
| 拖放歌词文件导入 | ✅（拖放 `.lrc` 只读绑定，不写用户目录） |
| 多种歌词样式 / 场景 | ✅ `LyricsView` 支持沉浸大字（Immersive）/ 影院居中（Centered）/ 紧凑经典（Compact）三套持久化视觉样式，支持 `0.75×–1.50×` 应用内歌词字号实时缩放，以及律动圆球 3D 环绕歌词与尾奏/长间奏自动淡出 |
| 桌面歌词 | ✅（无边框透明置顶 + 原生拖拽定位 + `WS_EX_TRANSPARENT` 鼠标穿透锁 + 逐字扫光） |
| 歌词编辑和打轴 | ✅ 交互式歌词打轴工作室（`LyricsStudioPanel`）：边听边按 `Space` 敲键实时打上 `0.01 s` LRC 时间戳、逐行 `±0.1 s` 微调、双击跳听、原始 LRC 文本粘贴编辑、一键复制与只读缓存绑定到当前歌曲 |
| 在线歌词候选 | ✅ 权限门控插件 `searchLyrics(q)` 完整闭环：在正在播放页 `...` 菜单打开「在线歌词（插件）」候选面板，一键挑选并将歌词只读缓存至 Opus 本地缓存目录绑定该曲目 |
| 本地 MV 绑定、偏移同步 | ✅（谱面视频偏移同步 + 任意本地曲目拖放绑定本地 MV 视频与偏移持久化 `user.db`） |
| 在线 MV 匹配 | ✅（通过权限门控插件 `searchMetadata` / `httpGet` 扩展钩子支持） |

## 9. 外观与交互

| 功能 | 状态与实现说明 |
|---|---|
| 深色 / 浅色 / 主题 | ✅ 浅色 / 深色 / 跟随系统 + 6 款全局强调色主题预设 + 「跟随封面」全界面 OKLab 动态取色 + 自定义 JSON 主题配色文件导入与导出 |
| 自定义背景图片 / 视频（主界面、歌词页） | ✅（正在播放页支持谱面视频与本地自定义 MV 视频 + 主界面支持只读本地氛围壁纸与透明度微调） |
| Wallpaper Engine 联动 | Later |
| 可视化 | ✅（硬件加速四模式一键循环：32 柱对数 FFT 频谱 / 对称镜像频谱 / 64 点触发稳定示波器 / 工作室双声道 VU + 相位条 + 律动圆球舞台 + 低频能量驱动流体背景呼吸光晕与 96 柱全曲波形进度条，均基于 wait-free 零锁音频 tap） |
| 窄窗口重排 | ✅（`< 960 px` 自动折叠为 64 px 图标栏，支持 720 px 分屏宽度 + 40 px 紧凑列表） |
| 快捷键自定义、全局热键 | ✅ 全套播放/倍速/导航快捷键支持 `Ctrl+/` 浮层实时点击录制自定义键位（冲突自动互换 + 一键恢复默认并持久化 `settings.ini`）+ Win32 系统全局热键（设置页可随时开关） |
| 手柄操作 | ✅ 原生 Windows XInput 手柄播控（动态加载 `xinput1_4.dll` 零新依赖，无手柄自动 500 ms 休眠，设置页可随时开关） |
| 低配模式 | ✅（一键关闭实时毛玻璃模糊与弹簧动效以省电降 GPU） |
| 迷你播放器 | ✅（`Ctrl+Shift+M` 置顶无边框悬浮卡片 + 封面氛围底纹 + 交互进度条） |
| 命令面板 | ✅（`Ctrl+K` Spotlight 样式搜歌 + 46 项播控/64 位 DSP/导航/聆听场景/硬件校准/Auto-Mix/探索未听命令） |
| 一键聆听场景预设 | ✅ 设置页 + `Ctrl+K`：Hi-Fi 源码直通 / 深夜舒适聆听 / 音游渐进练习 / 卡拉 OK 伴奏，一键联动配置 DSP、变速、A-B 练习、交叉淡入与 ReplayGain |

## 10. 连接与设备

| 功能 | 状态与实现说明 |
|---|---|
| 投送到 DLNA / UPnP | ✅ 内置 `DlnaCastController`（按需 SSDP 局域网发现 DLNA / UPnP MediaRenderer 设备 + 令牌保护 HTTP `206 Partial Content` 断点无损音频流服务 + SOAP `AVTransport:1` 播控，零新依赖、零后台常驻套接字）；AirPlay / Chromecast 后续扩展 |
| 作为 DLNA 接收端 | Later |
| 手机遥控、共享曲库 | ✅ 局域网网页遥控与共享曲库（`/remote` + `/api/library` + `/api/play` + `/api/stream`），免装 App，支持 6 位 PIN 安全校验、拼音/罗马音搜全库、遥控 PC 播放或直接在手机端 HTTP Range 串流收听 |
| 一起听歌（房间） | ✅ 局域网同步一起听歌房间（`/room` + `/api/stream/current` + `trackSeq`），零账号、PIN 保护，手机/浏览器加入后自动同步封面、歌词、倍速、暂停与播放进度 |
| 无界面播放核心 + 远程控制 | ✅ `Opus.exe --headless` 无界面播放核心模式（不创建任何窗口与 GPU 上下文，直接挂载音频引擎、曲库与 HTTP 遥控/共享曲库/一起听歌服务） |
| 直播浮层（OBS 浏览器源） | ✅ 本地只读 HTTP 浮层服务（`OverlayServer`，默认关闭、`127.0.0.1:47290` 透明毛玻璃挂件 + `/api/state` JSON + `/cover` 实时封面，设置页一键开关与复制地址） |
| 网络电台 | ✅ 纯 C++ FFmpeg HTTP(S) 直播音频流解码（`Decoder::openUrl` + 自动重连 + 代理透传 + ICY 实时曲名解析，直通全套 64 位 DSP 链路）+ `user.db` 收藏电台持久化与侧边栏独立电台页 |
| 播客（RSS） | ✅ 内置 `PodcastClient`（按需拉取 RSS 2.0 / iTunes XML，零后台轮询、复用代理设置，支持单集直通 64 位 DSP 与精调变速播放）+ `user.db` 播客订阅持久化 |
| MQTT / Home Assistant | Later（走插件扩展） |
| 代理设置 | ✅ 设置页可选网络代理（支持 `http://` 与 `socks5://` 含鉴权，默认直连，统一应用于所有按需联网能力） |

## 11. 平台、插件与运维

| 功能 | 状态与实现说明 |
|---|---|
| SMTC 系统媒体控制 | ✅（含原生 Windows 系统托盘图标与可选关闭最小化到托盘） |
| macOS / Linux | Later（架构已预留） |
| 移动端 | Later |
| 插件扩展系统 | ✅ 双层权限门控插件系统（`PluginManager` + `ContainerPluginRegistry`）：JS 沙盒插件支持 `manifest.json` 细粒度权限声明（`playback.read` / `playback.control` / `library.read` / `settings.read` / `network` / `storage`）、默认全部关闭、独立 `storage.json` 持久化、`onLoad`/`onUnload`/`onTrackChanged` 生命周期与 `searchLyrics`/`searchMetadata`/`importPlaylist` 钩子；原生音频容器插件支持纯 C ABI v1（`audio.container` 权限）只读流式扩展自定义音频格式 |
| 主题和插件目录 | Later（GitHub 社区索引） |
| 设置备份恢复、第三方迁移 | ✅ JSON 用户数据备份与恢复 + 纯 C++ 第三方播放器迁移导入（Apple Music / iTunes Library XML 歌单/星级评分/喜欢/播放次数、XSPF、PLS、KGL、M3U8、纯文本，只读无损合并） |
| 诊断面板、日志导出 | ✅（设置页一键复制系统、曲库、WASAPI 与 DSP 诊断报告） |
| 重建曲库、清缓存（危险操作区） | ✅（设置页二次确认清封面缓存与重建索引，保留喜欢/歌单/响度缓存/节拍网格缓存） |
| 首次启动体验 | ✅ 空曲库页 + 自动发现（无冗长向导） |

## 12. 音频测量与核心特色

1. **原生、快、省**：纯 C++20 领域层 + Qt 6 Quick（QML），零 Electron 开销；冷启动首帧 `< 500 ms`，1.7 万首曲库内存目标 `< 250 MB`。
2. **完全免费开源**：GPL-3.0-or-later，PCM 转 DSD、64 位卷积、全部 DSP 与测量工具 100% 免费，无账号、无付费墙、无遥测。
3. **音游一等公民**：原生支持 6 大音游曲库、故事版完整还原、背景视频同步、跨来源伴生谱面互相关对齐、倍速包 / 谱包识别、osu! 收藏夹、打击音与 Kiai 律动。
4. **专业音频测量实验室**：实测 EBU R128 LUFS / 跨曲目门限真正专辑整体响度 / 4× 真峰值 dBTP / TT-DR14 动态范围 / 数字削波检测 / 高频截止带宽与假无损检测 + 全曲高分辨率 STFT 声谱图热力图 + 信号链路实时双声道 RMS/峰值电平表 + 双极立体声相位相关表（`-1..+1`）与动态波峰因子 Crest dB + 24-bit/48 kHz 音频硬件校准信号发生器 + 发烧友双盲 ABX 试听测试。
5. **交互与创作工具**：敲键歌词打轴工作室（`LyricsStudioPanel`）、滚动窗口 BPM 敲键测速器（`TapTempo`）、Quad 式单旋钮倾斜均衡器（`Tilt EQ`）、Auto-Mix 谐波 BPM 智能 DJ 串烧、24 小时听歌时钟与连续天数洞察、以及全作用域无损率与平均 BPM 实时统计。

## 13. 明确不做

| 方向 | 原因 |
|---|---|
| 账号体系 / 云同步 / 好友状态 | 本地优先、无账号与零遥测是 Opus 的核心原则 |
| 内置商业音乐平台接口或 DRM 解密 | `PRODUCT.md` §4：主仓库严格保持 GPL-3.0 洁净，平台接口与自定义加密容器仅通过外部插件 ABI 扩展 |
| 流媒体平台客户端（Spotify / Qobuz 等） | 非目标，专注本地与自托管曲库 |
