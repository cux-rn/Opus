# 0004. 原生音频容器插件 ABI（Native Container Plugins）

- 状态：已接受
- 日期：2026-12-05
- 决策人：维护者

## 背景

Opus 是一款以 GPL-3.0-or-later 开源发布的本地 Hi-Fi 音乐播放器。根据 `docs/PRODUCT.md` 第 4 节，主仓库不得内置商业音乐平台的 DRM 解密代码或平台私有密钥。

然而，部分用户本地目录中存有通过第三方或自定义容器封装的音频文件，希望在**不修改原始文件、不生成临时解密文件**的前提下，以纯只读流式方式进行扫描、元数据与封面读取、`AudioHash` 去重和 64 位无损播放。

Opus 已内置基于 `QJSEngine` 的沙盒 JS 插件宿主（`PluginManager`），但音频容器流式读取发生在纯 C++ 领域层 `src/audio/`（零 Qt 依赖，且需要在后台线程以低延迟、高吞吐向 FFmpeg `AVIOContext` 供数），不适合通过 UI 线程的 JS 引擎桥接。

## 决定

在 `src/audio/` 中引入一套极简、稳定、版本化的 **纯 C ABI v1**（`opus/audio/ContainerPluginApi.h`）及线程安全注册表（`ContainerPluginRegistry`）：

1. **零跨 DLL 堆内存所有权转移**：
   - 插件只导出单个 C 符号 `opus_container_plugin_v1`，返回静态 `OpusContainerPluginV1` 函数表；
   - `read()` 写入调用方缓冲区；`read_metadata()` 与 `read_cover()` 通过调用方传入的回调函数同步回传字节视图；因此插件与宿主即便使用不同 CRT（如 MSVC Release/Debug、MinGW、Rust）也不会发生跨堆 `free()` 崩溃。
2. **严格只读与安全生命周期**：
   - ABI 只暴露 `open` / `close` / `read` / `seek` / `format_hint` / `read_metadata` / `read_cover`，不提供任何写入接口；`TagWriter` 始终拒绝写回插件容器；
   - `ContainerStream` 持有模块的 `std::shared_ptr`，即使运行期卸载插件，也保证所有已打开流安全关闭后才释放动态库。
3. **权限门控与默认关闭**：
   - 复用 `%APPDATA%/Opus/plugins/<id>/manifest.json` 发现机制，原生插件需声明 `"nativeContainer"` 相对库路径并申请 `"audio.container"` 权限；所有插件默认关闭，须由用户在设置页显式启用。
4. **主仓库零专有格式代码**：
   - 主仓库不包含任何商业平台容器解密实现；仅在测试目标中构建一个零版权的测试用虚拟 XOR 容器插件（`opus_test_xor_container`）验证 ABI 与 FFmpeg `AVIOContext` 闭环。

## 后果

- Opus 主仓库保持 100% GPL-3.0 洁净，不引入任何 DRM/商业平台合规风险；
- 社区或个人可按 `ContainerPluginApi.h` 独立编译任意只读容器扩展 `.dll` / `.so` / `.dylib` 放入插件目录，无缝接入曲库扫描、封面、标签、去重与 64 位 DSP 播放链路。
