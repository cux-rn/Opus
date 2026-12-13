# Opus 架构

> 选型理由见 `decisions/0001-tech-stack.md`。本文描述"是什么"和"必须怎样"。改变本文内容的设计调整需要 ADR。

## 1. 技术栈总览

| 层 | 选择 |
|---|---|
| 语言 | C++20（MSVC v143 为主，clang-cl 可选） |
| UI | Qt 6 Quick / QML，**锁定 6.11.3**（6.11 是当前 LTS 系列）。用 `tools/install_qt.py` 安装（aqtinstall 3.3 还不支持 6.11 的新仓库结构） |
| GPU | Qt RHI（Windows 默认 D3D11），自定义渲染用 `QQuickRhiItem`，着色器用 `qt_add_shaders` 在构建期编译 |
| 构建 | CMake ≥ 3.28 + Ninja，`CMakePresets.json` |
| 依赖管理 | vcpkg manifest 模式（`vcpkg.json`） |
| 测试 | GoogleTest（C++）、Qt Quick Test（QML） |
| 静态检查 | clang-format 21、clang-tidy 21、qmllint、qmlformat |
| 脚本 | Lua 5.4 + sol2 |

## 2. 模块与依赖方向

```
                    ┌──────────────────────── app ─────────────────────────┐
                    │ ViewModel、服务装配、平台集成（SMTC、任务栏、热键…）  │
                    └───┬──────────┬───────────┬──────────────┬───────────┘
                        │          │           │              │
                    render     scripting    library ──────► sources
                     │   │                   │   │            (folder / osu / malody …)
                     │   └──► storyboard     │   └──► lyrics
                     │                       │
                     └──────────► audio ◄────┘   （library 只用 audio/analysis 做探测与分析）
                                    │
                                   core
qml/ ──► 只通过 app 注册的 ViewModel 和类型访问 C++，不直接接触领域模块
```

规则：

- **`core`**：只依赖标准库和极少量 header-only 库（tl-expected、xxHash）。提供日志接口、`Result<T>`、无锁队列、线程池、路径和字符串工具、平台抽象接口（文件监视等）。
- **领域模块**（`audio`、`sources`、`storyboard`、`lyrics`、`library`）：**不包含任何 Qt 头文件**。字符串一律用 UTF-8 的 `std::string`，路径用 `std::filesystem::path`。
- **`render`**：依赖 Qt Gui / Quick / RHI，加上 `storyboard` 和 `audio` 的**只读接口**（`PlaybackClock`、分析数据通道）。
- **`app`**：唯一可以依赖所有模块的地方。QString 和 std::string 之间的转换只在这一层做。
- **`qml/`**：不写业务逻辑，只写视图逻辑。数据来自 ViewModel。每个 QML 模块是一个目录 `qml/Opus/<Module>/`（和 URI 一致），对应一个静态库 target（`opus_design`、`opus_ui`），里面同时放支撑这些 QML 的 C++ 类型（`QML_ELEMENT`）。可执行程序链接各模块的 `…plugin` target，并用 `Q_IMPORT_QML_PLUGIN` 导入。
- **翻译**：`qt_add_translations` 把 `i18n/opus_<lang>.ts` 编译成 `.qm` 嵌入可执行程序（资源路径 `:/i18n/`）。`LanguageManager` 负责安装翻译器，并用 `QQmlEngine::retranslate()` 实现运行中切换。
- 依赖方向在 CMake 里用 target 之间的 `target_link_libraries` 体现。出现反向依赖就是设计错误，必须改设计，不能绕过。

## 3. 线程模型

| 线程 | 职责 | 规则 |
|---|---|---|
| UI 主线程 | QML、ViewModel、输入事件 | 不做 IO。超过 2 ms 的工作派发到别的线程 |
| Qt 渲染线程 | 场景图、`QQuickRhiItem` 渲染（故事版、视频、可视化） | 240 Hz 下每帧预算 < 4 ms |
| 音频输出线程 | WASAPI 事件回调 / ASIO 回调。MMCSS "Pro Audio" 优先级 | **实时铁律**：不分配、不加锁、不做 IO、不打日志、不抛异常。只从环形缓冲区拷贝数据并做微淡入淡出 |
| 音频处理线程 | 解码 + DSP，提前向输出环形缓冲区写数据 | 尽量避免分配；参数变化从无锁命令队列读取 |
| 播放控制线程 | `PlaybackController`（App 层）把 `audio::Player` 放在这里：打开文件、开关设备、排队、每 33 ms 取一次状态发回 UI | `Player` 的"UI 线程"接口只从这一个线程调用；UI 和它之间只走排队的调用和状态快照 |
| 视频解码线程 | FFmpeg 解码视频帧 | 按 `PlaybackClock` 决定显示、等待还是丢帧 |
| 后台任务池 | 扫描、哈希、声纹、响度分析、波形、缩略图 | 低优先级；可以暂停、恢复、取消；前台播放时自动降速 |
| 数据库写线程 | SQLite 唯一的写入者 | 读可以并发（WAL 模式） |

跨线程通信：

- UI → 音频：无锁 MPSC 命令队列（播放、拖动、参数变化）。
- 音频 → UI：原子变量快照（状态、位置）和事件队列（切歌、出错），UI 线程按帧轮询。
- 音频 → 渲染：`PlaybackClock` 快照（seqlock）和分析数据环形缓冲区（SPSC）。

## 4. 音频引擎

### 4.1 信号链

```
来源（文件 / CUE 分轨）
  → 解封装 + 解码（FFmpeg；DSD 原样输出）                         [处理线程]
  → 判断：能否走位完美路径？ ──是──────────────────────────────┐
  → DSP 图（64 位浮点）：                                       │
       响度增益 → 变速/变调 → EQ → 卷积 → 交叉馈送 → 声道工具 → 音量 → 限幅
  → 重采样到设备采样率（soxr，仅在需要时）                      │
  → 抖动 + 量化到设备格式                                       │
  → 输出环形缓冲区（SPSC，默认约 100 ms，可调）◄────────────────┘
  → 输出后端：WASAPI 共享 / WASAPI 独占 / ASIO                  [实时线程]
```

- **位完美路径**：没有启用任何 DSP，并且设备（独占模式）支持音源格式时，整条 DSP 图被跳过，数字音量固定 100%。界面显示"位完美"。
  - 实现（2026-11 技术验证 A）：环形缓冲区统一用 float32。整数音源按 `s / 2^(bits-1)` 转成浮点，输出时用 `SampleConvert.h` 的逆运算转回设备格式。float32 有 24 位尾数，所以 16 / 24 bit 音源在这一来一回里**逐位不变**，单元测试 `SampleConvert.*` 对 16 bit 和 24 bit 的全部取值做了验证。因此不需要单独的整数直通管线。
  - 例外：32 bit 整数音源（很少见）经过 float32 会丢掉低 8 位，以后要给它加整数直通，或者把环形缓冲区改成 64 位。
  - 独占模式选格式的顺序：先试音源自己的格式（16 bit → Int16，24 bit → 24-in-32 左对齐，浮点 → Float32），再试更宽的格式，都用 `IsFormatSupported` 检查。设备不支持音源采样率时目前直接报错，等 soxr 重采样接入后再提供"重采样到设备采样率"的选项。
- **参数变化**：从 UI 经命令队列传到处理线程，带平滑过渡（避免拉链噪声）。生效延迟约等于输出缓冲区长度。"低延迟模式"可以把缓冲区降到 20–40 ms。
- **拖动**：实时线程先做 10 ms 淡出 → 丢弃旧音频 → 解码器 seek（处理线程）→ 10 ms 淡入。实现（`Player`，2026-11）：
  - UI 线程写目标（曲目 + 来源帧），再把"拖动代数"`seekGeneration` 加一（release）。处理线程看到新代数就 seek 解码器，往**标记队列**（第二个 SPSC）写一条 `{环形缓冲区帧号, 来源帧, 曲目, 代数}`，然后接着写新音频。曲目切换也是一条标记（代数 0）。
  - 实时线程是环形缓冲区唯一的消费者，所以"清空"只能由它来做：看到新代数先淡出；音量到 0 后丢弃数据，一直丢到这次拖动的标记为止，然后从 0 淡入。处理线程从不等待实时线程。
  - 正确性的关键：实时线程每次回调**先**读可读量，**再**看标记。标记总是先于它的音频写入，所以凡是已经可见的新音频，它的标记一定也可见，不会把新音频当旧音频丢掉。
  - 位置换算：实时线程把每条标记换算成"设备帧 → 来源帧"的分段，经第三个 SPSC 交给 UI。UI 用设备时钟（`IAudioClock`）找到正在发声的分段。标记之后的音频还没到时不登记分段（静音等待），欠载之后补登一段，所以设备时间轴上的静音不会让位置漂移。拖动还没传到扬声器时，`positionSeconds()` 直接返回目标位置，进度条不会往回跳。
  - 暂停：淡出到 0 的那一帧就是恢复点，精确到帧（单元测试验证误差 ≤ 2 帧，这几帧是以 0 增益"播放"的）。
  - 单元测试用"自带帧号"的测试信号（左声道 = 帧号，右声道 = 恒定参考）：任意增益下左 / 右都能还原帧号，右声道的任何跳变就是爆音。
- **无缝播放**：播放队列在当前曲目结束前提前打开下一首的解码器并预解码第一块，处理线程在采样级别精确切换。格式不同（例如采样率变化）时：共享模式下重采样；独占模式下按设置选择"重开设备（有短暂间隙）"或"重采样到当前设备采样率"。
- **播放顺序与队列**（已实现，2026-11-30）：顺序是纯 C++ 的 `audio::PlayOrder`（列表 / 随机；循环：关、全部、单曲。随机时当前这首放在最前，之后的顺序固定，这样"接下来播放"列出来的就是真的接下来播放的；单曲循环时"下一首"照样往下走，只有自然播完才重复）。App 层的 `PlaybackController` 保存"条目"（播放时那一刻的列表快照）和顺序，提前把后面最多 30 首 `enqueue` 给 `Player` 做无缝衔接。改模式或在队列里跳转时，用 `Player::replaceUpcoming()` 换掉还没被处理线程认领的曲目（处理线程读到路径的那一刻算认领，`claimedTracks()` 返回认领数），正在解码的那首不受影响，所以不会断音。状态快照带队列代数，过期快照直接丢弃（同一位置开始新队列时不会显示旧歌信息）。
- **DSP 节点接口**：每个节点报告自己的延迟和速率变化，处理线程据此维护"输出帧 → 来源帧"的映射，保证时钟准确。

### 4.2 播放时钟 `PlaybackClock`

- 发布一个快照：`{ trackId, sourceFrame, hostTimeQpc, sourceFramesPerSecond }`。
- 由设备真实播放位置（WASAPI `IAudioClock::GetPosition` 加 QPC 时间戳）减去管线延迟，再通过上面的帧映射换算成来源时间。
- 渲染端外推：`sourceTime(now) = sourceFrame + (now - hostTimeQpc) × rate`。
- 精度目标：抖动 < 2 ms，每个回调都做漂移校正。故事版、视频、歌词、可视化**全部**只用这个时钟。
- 现状（2026-12）：已完成纯 C++ 无锁 seqlock `PlaybackClock` 与 `ClockSmoother`（`src/audio/PlaybackClock.h/.cpp`），WASAPI `WasapiOutput::position()` 已采集 `IAudioClock::GetPosition(&pos, &qpc100ns)` 并以 `QueryPerformanceCounter` 做有界（≤120 ms）亚毫秒平滑外推，`Player::clock()` 与 `PlaybackController::extrapolatedPosition()` 全链路透传。

### 4.3 输出与设备

- 抽象接口 `IAudioOutput`。Windows 实现：`WasapiOutput`（共享 / 独占、事件驱动）、`AsioOutput`。以后加 CoreAudio、PipeWire / ALSA、AAudio。
- 用 `IMMNotificationClient` 监听设备增删和默认设备变化。共享模式下跟随默认设备；独占模式下设备拔出时暂停并提示。
- DSD：DoP（例如 DSD64 封装成 176.4 kHz / 24 bit，走 WASAPI 独占）；通过 ASIO 原生输出；DSD 转 PCM。

### 4.4 分析数据通道

- 在 DSP 前（音源）和 DSP 后（实际听到的）各有一个分析接入点，写入 SPSC 环形缓冲区。
- 频谱（pffft）、电平、LUFS 在分析线程或渲染线程计算，**绝不在实时线程里算**。

### 4.5 变速与变调（技术验证 B，2026-11-30）

工具：`opus-stretch <文件> <输出目录>`，把同一段音乐交给每种方法，按实时管线的方式（每块 512 帧）处理，测 CPU 和延迟，并导出 WAV 试听。Release 版，维护者的机器上实测，两首歌（人声、电子各一首，20 s 片段）：

| 方法 | 单核 CPU | 延迟 | 稳态双音杂散 | 备注 |
|---|---|---|---|---|
| soxr VHQ 固定比率（Nightcore） | 0.1% | 7–16 ms | ≈ −150 dB | 速度不能平滑变化 |
| soxr HQ 可变速率（Nightcore） | 0.2–0.35% | ≈ 2 ms | −118 至 −124 dB | **Nightcore 用这个**：滑杆可以连续变化，杂散远低于 16 bit 噪声底 |
| Rubber Band R3 | 5–7% | 43–46 ms | −26 至 −33 dB | 稳态正弦反而不如短窗，要靠听感判断 |
| Rubber Band R3 短窗 | 2–2.5% | 27–29 ms | −49 至 −54 dB | |
| Rubber Band R2 | 1.6–2% | 21–23 ms | −14 至 −18 dB | 响度掉约 2 dB，不考虑 |
| Signalsmith 默认 | 1% | 100–140 ms | −58 至 −67 dB | 延迟最大，但拖动滑杆时这点延迟可以接受 |
| Signalsmith 省电档 | 0.6–0.8% | 83–117 ms | −27 至 −35 dB | |

（"稳态双音杂散"：1 kHz + 17 kHz 双音信号处理后，两个音以外的能量相对两个音的分贝数，越低越干净。复现：`python tools/spike_b/tonetest.py make <目录>` → `opus-stretch <目录>/twotone.wav <目录> --start 0 --tag twotone` → `python tools/spike_b/tonetest.py analyse <目录>`。峰值统计用 `tools/spike_b/wavstats.py`，盲听素材用 `tools/spike_b/listen.py` 生成。需要 numpy。）

结论：
- **CPU 不是问题**：最重的 R3 也只占单核 5–7%，ARCHITECTURE §10 的风险 5 已排除。
- **Nightcore 式**：用 soxr 可变速率模式（`SOXR_HQ | SOXR_VR`，`soxr_set_io_ratio` 改速度），速度改变平滑、无爆音。
- **保持音调**：候选是 R3、R3 短窗、Signalsmith 默认，**默认用哪个等维护者盲听后决定**（素材已生成，不入库）。三个都可以做成"算法可选"（PRODUCT §3.2，P1）。
- **削波**：时间拉伸会破坏瞬态之间的相位关系，响度很大的母带（RMS −7 dBFS 的电子曲）峰值最多高出约 6 dB，99.99% 分位从 +0.8 dB 升到 +4 dB；母带有余量的人声曲几乎不受影响。所以**变速开启时信号链里必须有限幅器**（真峰值、前瞻式），否则独占模式下整数输出会硬削波。重采样（Nightcore）只有母带本来就有的样本间峰值，影响小得多。

**限幅器**（`opus/audio/Limiter.h`，2026-11-30 完成，**还没接入播放器**）：
- 前瞻式砖墙限幅，所有声道共用一个增益。增益 = 所需增益 → 指数释放（默认 80 ms，只会更低）→ 最近 L 帧取最小 → 再对最近 L 帧取平均（L = 前瞻，默认 2 ms）。可以证明增益到达峰值时一定已经降够，并且是一条直线斜坡，不会跳变。最后有一道安全钳位，被触发的次数计入 `clampedSamples()`，测试要求为 0。
- 真峰值检测：8 倍过采样，每相 32 抽头的 Blackman 窗 sinc。孤立瞬态上最多低估 0.11 dB（16 kHz 以下）/ 0.5 dB（18 kHz 以下）；ITU BS.1770 式的 4 倍 12 抽头在同样条件下会低估 1–2 dB（`tools/spike_b/tpdetector.py`，真值用 FFT 对采样点做带限重建）。
- 低于上限时完全透明：输出是延迟后的输入，逐位相同（单元测试验证）。释放结束后会精确回到 1.0。延迟 = 前瞻帧数 + 16 − 1（48 kHz 下 111 帧，约 2.3 ms）。
- 真实音乐（上面那首电子曲，每种变速方法的输出各过一遍，`opus-stretch --limit`）：采样峰值全部正好 −1.00 dB，钳位 0 次。独立测量（8 倍 FFT）的真峰值大多在 −0.98 至 −1.00 dBTP，1.5 倍 Nightcore 把内容推到 15–22 kHz，最差 −0.65 dBTP。CPU 约为单核 0.5%（44.1 kHz 立体声）。
- 代价：这首电子曲在保持音调变速 + 限幅后，RMS 从 −6.8 dB 降到约 −10.8 dB（变速本身掉约 1 dB，其余是限幅）。接入时要考虑和响度均衡一起设计。
- 接入时的规则：**只在可能产生过载的处理打开时才放进信号链**（变速、EQ 增益、正的 ReplayGain），否则跳过，保持位完美。它的延迟要算进位置换算：标记的环形缓冲区帧号加上限幅器延迟；seek 时 `reset()`，开头那段静音会被实时线程当作旧音频丢掉。

## 5. 渲染

- Qt Quick 使用多线程渲染循环，Windows 上默认 D3D11 RHI。
- 自定义 GPU 元素都继承 `QQuickRhiItem`：`StoryboardItem`、`VisualizerItem`、`FluidBackgroundItem`、`LiquidGlassItem`。着色器用 Vulkan 风格 GLSL 编写，构建期编译成 `.qsb`。
- **故事版**：
  - `storyboard` 模块提供不可变的 `Storyboard`（解析结果）和 `StoryboardEvaluator`。后者输入时间 t，输出可见精灵实例列表（位置、缩放、旋转、颜色、透明度、混合方式、帧、翻转、原点），按图层和顺序排好。
  - 按生存区间建索引，每帧开销只和"当前活跃的精灵数"成正比。
  - `StoryboardItem` 用纹理图集加实例化四边形批量绘制，按图集和混合方式（alpha / additive）合并批次。纹理在后台加载后上传。
- **背景视频**：自研 `VideoDecoder`（FFmpeg，尽量用 D3D11VA 硬解），在视频线程按 `PlaybackClock` 输出帧，经 `QVideoSink` 给 QML 的 `VideoOutput` 显示。**不用 `QMediaPlayer`**，因为它有自己的时钟，没法跟我们的音频严格同步。
- **动画**：只改变换和透明度的动画优先用 Animator 类型（在渲染线程执行，UI 线程卡顿时也不掉帧）。弹簧动画用设计系统里的 `Motion` 实现（见 DESIGN_SYSTEM）。
- **窗口**：用 QWindowKit 做无边框窗口：自绘标题栏，保留 Windows 11 的贴靠布局（Snap Layouts）；Windows 11 上开 Mica，Windows 10 上退回亚克力或纯色。
- **文本**：默认用 Qt 的距离场渲染（缩放动画平滑）。小字号（< 13 px）用哪种渲染方式更清晰，在 M0 的界面验证里实测后定。

## 6. 数据与存储

| 内容 | 位置（安装版） | 说明 |
|---|---|---|
| 设置 `settings.toml` | `%APPDATA%\Opus\` | 人类可读，可以手改 |
| 用户数据 `user.db` | `%APPDATA%\Opus\` | **珍贵**：收藏、歌单、手动修正、合并/拆分决定、播放历史。每天自动备份，保留 7 份 |
| 曲库缓存 `library.db` | `%LOCALAPPDATA%\Opus\` | **可以重建**：扫描结果。删掉会自动重新生成，用户数据不受影响 |
| 缩略图、波形、声纹缓存 | `%LOCALAPPDATA%\Opus\cache\` | 按内容哈希命名 |
| 日志 | `%LOCALAPPDATA%\Opus\logs\` | 滚动保留 |

- 便携模式：以上全部放在 `<exe 所在目录>\data\`。
- SQLite：WAL、`synchronous=NORMAL`；FTS5 全文索引（trigram 分词，支持中日韩子串搜索），另加罗马音和拼音列。
- 两个数据库的划分和关联方式见 `LIBRARY_MODEL.md`。

## 7. 平台抽象

| 能力 | 接口位置 | Windows 实现 |
|---|---|---|
| 音频输出 | `audio/output/` | WASAPI、ASIO |
| 文件监视 | `core/platform/` | `ReadDirectoryChangesW` |
| 系统媒体控制 | `app/platform/` | SMTC（`ISystemMediaTransportControlsInterop`） |
| 任务栏 / 托盘 / 全局热键 / 单实例 | `app/platform/` | Win32 / COM |
| 窗口效果 | `app/platform/` + QWindowKit | DWM（Mica / 亚克力） |

平台相关代码只放在名为 `win/`、`mac/`、`linux/` 的子目录里，其他代码只依赖接口。

**系统媒体控制（已实现，2026-11-30）**：接口 `src/app/platform/MediaControls.h`，Windows 实现在 `win/MediaControls.cpp`（C++/WinRT，`ISystemMediaTransportControlsInterop::GetForWindow` 拿到窗口的 SMTC）。`MediaControlsBinder` 把 `PlaybackController` 的状态接过去：首帧之后才创建（不占启动时间）；时间轴最多每秒更新一次；封面用 `SHCreateMemStream` + `CreateRandomAccessStreamOverStream` 同步交给系统（UI 线程是 STA，不能等 WinRT 异步操作）。每个 SMTC 调用都包在 `guarded` 里，系统组件出错只记日志，不影响播放。已从应用外部验证：系统媒体会话里能看到 Opus、标题、艺人、封面、时间轴，系统发来的播放 / 暂停能控制 Opus。

## 8. 性能预算

| 指标 | 目标 |
|---|---|
| 冷启动到首帧（包括曲库首屏） | **< 500 ms** |
| 热启动到首帧 | < 250 ms |
| 点击播放到出声（本地 SSD） | < 100 ms |
| 拖动后恢复出声 | < 50 ms |
| 10 万首曲库：打开列表 | < 100 ms |
| 搜索：每次按键到结果 | < 30 ms |
| 滚动和动画 | 不掉帧，跟上显示器刷新率（最高 240 Hz） |
| 空闲内存（没开视频和故事版时） | < 150 MB |
| 播放中内存，1.7 万首曲库 | < 250 MB |
| 后台播放 CPU（界面最小化） | < 1% |
| 安装包 | < 60 MB |

### 启动流程（首帧之前只做必要的事）

1. `main()`：解析参数 → 单实例检查（已有实例就把参数转过去后退出）→ 读 `settings.toml` → 创建 `QGuiApplication` → 加载预编译的 QML 根组件 → 显示外壳和骨架屏。
2. 只读打开 `library.db`，查询首屏数据（上次停留的视图），通常 < 50 ms。
3. 首帧之后：恢复上次的队列和位置（不自动播放）；音频设备在第一次播放时打开，或者空闲 1 秒后预热；FFmpeg 等大 DLL 延迟加载（`/DELAYLOAD`）。
4. 空闲 2 秒后：启动增量扫描、文件监视、插件。

每个版本都要用内置的启动计时日志测量这些指标，退化了就当 bug 修。测量方法：`pwsh tools/build.ps1 -Preset windows-release -Capture x.png`，报告 JSON 里有各阶段的时间点（进程创建 → main → QGuiApplication → 字体 → 语言 → QML 加载完成 → 首帧）。

**实测（2026-11-30，维护者机器，Release，热缓存）**

| 阶段 | 优化前 | 优化后 |
|---|---|---|
| 进入 main | 33 ms | 33 ms |
| QGuiApplication 创建完成 | 97 ms | 97 ms |
| QML 加载完成 | 650 ms | 207 ms |
| 首帧 | 970 ms | 520 ms |

- 主窗口里除了歌曲页，其他页面（专辑、艺人、Gallery）都是第一次显示时才创建（`Loader`），不算进首帧。加专辑 / 艺人页时在同一台机器上和上一个提交对比过，首帧没有变化（各 5 次，中位数 642 ms 对 625 ms；这一天机器整体偏慢，绝对值比上表高）。
- 最大的坑是**字体回退**：给 Inter 配 CJK 替换链后，第一次排版文字时 Qt 查询系统回退列表，多花约 350 ms（568 个系统字体）。改为"每段文字只用一种字体"（DESIGN_SYSTEM §3.1）后消除。
- **2026-12-13 又踩了一次**：首帧回退到约 1.2 s（中文界面）。用 `qmlprofiler`（临时给 `main.cpp` 定义 `QT_QML_DEBUG_NO_WARNING` 并包含 `qqmldebug.h`）和 `--qml` 最小页面二分定位：①关闭对话框（启动时创建、默认隐藏）里一个 `✓` 字符，雅黑没有这个字形，首帧前触发系统回退搜索，约 0.4 s；②播放条的歌名 / 艺人和它们的字体由同一个信号更新，文字先到时日文歌名会先用 Inter 排版一次（英文界面），同样触发回退。修法见 DESIGN_SYSTEM §3.1（符号用 `Icon`；文字等 `font.family` 到位）。C++ 单例的构造合计约 40 ms（几乎都是 `PluginManager` 扫描插件目录），不是原因。
  - 修复前后（同一台机器，新旧两个 exe 按 ABBA 交替各启动 8 次，首帧中位数）：中文 1221 → 803 ms，日文 742 → 649 ms，英文 640 → 约 620 ms。仍超 500 ms 预算：这台机器上一个空窗口（引擎 + 首帧渲染）本身就要约 500 ms。
  - **测量方法的坑**：这台机器后台程序多，单次波动可达 ±150 ms；连续两次启动，第二次系统性地偏慢；新 exe 紧跟旧 exe 运行时会多约 0.15 s（切换 exe 的副作用）。比较两个版本时要两个 exe 交替、按 ABBA 顺序跑，看中位数，并留意紧跟切换的那一次。
  - 试过在后台线程预先打开字体，结论见 DESIGN_SYSTEM §3.1：效果和测量偏差一样大，已撤掉。
- 剩余的约 310 ms 在"QML 加载 → 首帧"：D3D11 设备创建、运行时编译 HLSL 着色器、首次渲染。已经设置了 Qt Quick 的管线缓存文件，但 D3D11 后端没有写出缓存，需要继续调查（候选：预编译 DXBC 的着色器、检查 D3D11 是否支持管线缓存、首帧推迟加载玻璃材质和 MultiEffect）。

## 9. 依赖与许可证

> 新增依赖必须登记在这里。"引入方式"在 M0 搭骨架时逐个确认。
> 随程序分发的组件还要同时登记到仓库根目录的 `THIRD_PARTY_NOTICES.md`，并把许可证文本加进 `tools/package.ps1` 的清单（打包时缺一个就报错）；发布包里是 `licenses/` 文件夹，设置 → 关于里能打开。

| 依赖 | 用途 | 许可证 | 引入方式 |
|---|---|---|---|
| Qt 6（Core、Gui、Qml、Quick、Multimedia、Svg、ShaderTools） | UI、视频显示 | LGPL-3.0 / GPL-3.0 | 官方安装器或 `tools/install_qt.py`（aqtinstall 不支持 6.11） |
| FFmpeg（avformat、avcodec、avutil） | 解码、视频 | LGPL-2.1+ | vcpkg |
| TagLib 2 | 标签读写 | LGPL-2.1 / MPL-1.1 | vcpkg |
| SQLite 3（含 FTS5） | 数据库 | 公有领域 | vcpkg |
| libsoxr | 重采样、Nightcore 式变速（可变速率模式） | LGPL-2.1+ | vcpkg（0.1.3），`cmake/OpusStretch.cmake` → `opus::soxr` |
| Rubber Band | 高质量变速 / 变调 | GPL-2.0-or-later | vcpkg（4.0.0），`opus::rubberband`。在 x64 Windows 上会一起拉进 sleef（FFT，BSL-1.0）和 libsamplerate（BSD-2-Clause），都兼容 |
| Signalsmith Stretch | 低延迟变速 / 变调 | MIT | vcpkg（1.1.0，带 signalsmith-dsp，MIT，纯头文件），`opus::signalsmith` |
| libebur128 | 响度分析 | MIT | vcpkg |
| Chromaprint | 声纹（去重） | LGPL-2.1+ | vcpkg |
| pffft | FFT | BSD 类（FFTPACK） | 放进 third_party |
| libbs2b | 耳机交叉馈送 | MIT | vcpkg 没有：按 bs2b 算法自己实现（很短），注明出处 |
| Lua + sol2 | 脚本 | MIT / MIT | vcpkg 提供 Lua 5.5.1 和 sol2 3.5；sol2 对 5.5 的兼容性待验证，不行就固定 Lua 5.4 |
| toml++ | 设置文件 | MIT | vcpkg |
| nlohmann/json | JSON（Malody 等） | MIT | vcpkg |
| xxHash | 哈希 | BSD-2-Clause | vcpkg |
| tl-expected | `Result<T>` | CC0 | vcpkg |
| QWindowKit | 无边框窗口、Mica | Apache-2.0 | vcpkg 没有。先直接用 DWM API（目前已做标题栏深浅色），需要完整无边框时再以源码引入 |
| ASIO SDK | ASIO 输出 | **接入前必须核实授权**（据悉 Steinberg 已提供 GPLv3 授权） | 待确认 |
| projectM 4 | MilkDrop 预设 | LGPL-2.1 | P2 再评估 |
| GoogleTest | 测试 | BSD-3-Clause | vcpkg |
| Inter | 西文界面字体 | OFL-1.1 | `resources/fonts` |
| Phosphor Icons | 图标 | MIT | `resources/icons` |

## 10. 已知技术风险

| # | 风险 | 应对 |
|---|---|---|
| 1 | 重度故事版（几千个精灵、几十万条命令）的帧率 | M0 验证 D：挑最重的故事版实测 |
| 2 | 视频和音频的同步精度 | 自研 VideoDecoder 由 PlaybackClock 驱动；M0 验证 |
| 3 | 小字号文本的清晰度，以及缩放动画下的文本质量 | M0 验证 E：对比距离场渲染和原生渲染 |
| 4 | Qt Quick 在 Windows 上的鼠标滚轮滚动不够顺滑 | 自研平滑滚动（带惯性的弹簧）；M0 验证 E |
| 5 | ~~Rubber Band R3 的 CPU 占用和延迟~~ | 已排除（验证 B，§4.5）：实时模式单核 5–7%，延迟约 45 ms |
| 10 | 变速（保持音调）让响度很大的母带削波：峰值最多高出约 6 dB | 真峰值限幅器已完成并用真实音乐验证（§4.5），接入播放器时一起打开 |
| 6 | projectM 依赖 OpenGL，和 D3D11 RHI 互操作 | P2 再评估：切 OpenGL 后端、用 `WGL_NV_DX_interop`，或者用独立窗口 |
| 7 | ASIO SDK 的授权 | 核实之后再接入 |
| 8 | 独占模式切换采样率会有短暂间隙 | 提供"保持设备采样率 + 重采样"选项 |
| 9 | 首次扫描：几千首歌全量哈希加声纹，在机械硬盘上可能要几分钟 | 先出列表、后台补全；可以暂停和恢复 |
