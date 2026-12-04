# 0001. 技术栈：C++20 + Qt 6 Quick

- 状态：已接受
- 日期：2026-11-30
- 决策人：维护者

## 背景

硬性要求：

1. **启动快、性能高**。维护者明确不满商业播放器启动慢。
2. Hi-Fi 音频：WASAPI 独占、ASIO、DSD、位完美、无缝播放、低延迟变速变调。
3. 在同一个时钟下用 GPU 渲染故事版（几千个精灵）、背景视频（包括 avi / flv 等老格式）和可视化。
4. Apple Music 级别的界面和动效。
5. Windows 先行，以后要跨平台。
6. 维护者熟悉 C / Python / Lua，不写 Web 前端；**代码风格和设计必须能被规范和工具约束住**。

事实：Hi-Fi 音频生态（FFmpeg、soxr、Rubber Band、libebur128、TagLib、ASIO SDK、projectM、Chromaprint）几乎全是 C / C++。

## 备选方案

| 方案 | 优点 | 缺点 |
|---|---|---|
| **Tauri 2（WebView2）+ Rust 内核** | 动画生态最好，UI 迭代最快，现成的 Web 歌词组件可以参考 | WebView 冷启动和内存开销大；视频受浏览器编解码器限制（avi / flv 放不了）；故事版、可视化、音频分属两个进程，时钟要跨进程同步；Rust 和 TypeScript 两种语言，维护者都不熟 |
| Flutter + Rust | 动画好，着色器方便，libmpv 能放所有视频 | Dart 和 Rust 两种语言；在 Windows 桌面上文本输入和滚轮手感需要额外处理；故事版和原生音频之间仍然有 FFI 边界 |
| **C++20 + Qt 6 Quick** | 原生、启动快、内存低；所有音频库直接调用；故事版、视频、可视化和音频在同一个进程里共享时钟；QML 声明式写法易读；跨平台成熟；维护者懂 C | UI 打磨比 Web 慢，需要自己建一套组件库；C++ 的内存安全要靠规范和工具保证 |
| WinUI 3 | Windows 上的原生 Fluent 体验，动画 API 强 | 只能用于 Windows，和跨平台目标冲突 |
| osu-framework（C#） | 故事版几乎现成 | 绑定闭源的 BASS；UI 是游戏框架的写法；Hi-Fi 能力受限 |
| Electron | 生态大 | 启动慢、占内存，正是维护者反感的东西 |

> 第一次讨论时推荐过 Tauri。维护者补充了"启动速度优先""不会 Web 前端""熟悉 C"之后，改为 Qt。

## 决定

- C++20 + Qt 6 Quick（QML）+ CMake + vcpkg。
- 领域层是纯 C++，不依赖 Qt，便于测试，以后也可以复用到别的平台前端。
- 界面视觉完全由自建的设计系统（`qml/Opus/Design`）约束，不使用 Qt Quick Controls 的默认样式。

## 后果

- 必须先建好设计系统（Theme、Motion、基础组件、Gallery），之后才能大规模写页面。
- C++ 安全靠工具：MSVC `/W4 /WX`、clang-tidy、调试构建开 AddressSanitizer、单元测试。
- Lua 作为插件语言，正好是维护者熟悉的。
- 风险点（文本渲染、滚动手感、故事版性能）在 M0 先验证。如果验证失败，需要新写 ADR 重新评估。
