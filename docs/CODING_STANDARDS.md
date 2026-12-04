# Opus 编码规范

> 规范能交给工具检查的，一律交给工具（clang-format、clang-tidy、qmllint、编译器警告）。本文只写工具管不到的部分。
> 目标：保持全仓代码风格高度一致、可读、易维护。

## 1. 总则

- **一致性优先于个人偏好**：先看周围的代码怎么写，照着写。
- **小而清楚**：一个文件一个主要的类；文件尽量 ≤ 500 行，函数尽量 ≤ 60 行，超了就拆。
- **不写聪明代码**：可读性优先，性能优化要有测量数据支撑（热点路径除外，例如音频处理、故事版求值）。
- 每个源文件第一行：`// SPDX-License-Identifier: GPL-3.0-or-later`（QML 文件同样，CMake 用 `#`）。

## 2. C++

### 2.1 编译选项

- C++20。MSVC：`/W4 /WX /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc`。
- 第三方头文件以 SYSTEM / external 方式包含，不受 `/WX` 影响。
- 预设 `windows-asan` 打开 `/fsanitize=address`，修 bug 和跑测试时使用。
- clang-tidy 的配置见仓库根目录的 `.clang-tidy`（M0 时添加）。新代码不允许新增 clang-tidy 警告。

### 2.2 命名

| 对象 | 规则 | 例子 |
|---|---|---|
| 命名空间 | 小写，`opus::模块` | `opus::audio`、`opus::sources::osu` |
| 类、结构体、枚举、类型别名 | PascalCase | `WasapiOutput`、`VersionKind` |
| 函数、方法 | camelCase | `openDevice()`、`mainBpm()` |
| 变量、参数 | camelCase | `sampleRate` |
| 成员变量 | `m_` + camelCase | `m_ringBuffer` |
| 静态成员 | `s_` + camelCase | `s_instance` |
| 常量、constexpr | `k` + PascalCase | `kMaxChannels` |
| 枚举值 | PascalCase（用 `enum class`） | `VersionKind::TvSize` |
| 宏（尽量不用） | `OPUS_` + 全大写 | `OPUS_ASSERT` |
| 文件名 | 与主类同名，PascalCase | `WasapiOutput.h` / `WasapiOutput.cpp` |
| 测试文件 | `被测类名Test.cpp` | `RateTokenRulesTest.cpp` |

### 2.3 头文件

- 用 `#pragma once`。
- include 顺序由 clang-format 自动整理：本文件对应的头文件 → 项目头文件 `"..."` → 第三方 `<...>` → Qt `<Q...>` → 标准库。
- 头文件里禁止 `using namespace`。能前向声明就前向声明，减少编译依赖。

### 2.4 类型与接口

- 遵循零法则（rule of zero）；单参数构造函数加 `explicit`。
- 返回 `Result` 的函数，以及忽略返回值很可能出错的函数，加 `[[nodiscard]]`。
- 实时路径上的函数加 `noexcept`。
- 坚持 `const` 正确性；不拥有所有权的参数用 `std::span`、`std::string_view` 或常量引用。
- 用 `enum class`，不用裸 `enum`。

### 2.5 错误处理

- 可以预期的失败（文件不存在、格式错误、设备被占用）：返回 `opus::Result<T>`（`tl::expected<T, opus::Error>` 的别名），`Error` 带错误码和英文消息。
- 程序员错误（违反前置条件）：`OPUS_ASSERT`，调试版中断，发布版记录日志。
- **异常不跨越模块边界**。第三方库可能抛出的异常，在调用它的那一层捕获并转换成 `Result`。实时路径上完全不允许异常。
- 不吞错误：要么处理，要么向上返回，要么记录日志并说明为什么可以忽略。

### 2.6 内存与所有权

- 默认用 `std::unique_ptr`；只有真正共享所有权时才用 `std::shared_ptr`。
- 不写裸 `new` / `delete`（唯一例外：交给 Qt 父对象管理的 QObject）。
- 实时路径和处理线程上，预先分配好缓冲区，运行时不再分配。

### 2.7 字符串与路径

- 领域层：UTF-8 编码的 `std::string`，路径用 `std::filesystem::path`。
- `std::wstring` 只出现在 `win/` 平台代码里，并且只在调用 Win32 API 的那一行附近。
- QString 与 std::string 的转换只在 `app/` 层，用 `core` 里统一的工具函数。
- 比较、排序面向用户的文本时，用 ICU 的 collation，不要直接比较字节。

### 2.8 并发

- 每个类或者函数，在注释里标明它在哪个线程运行：`// [thread: ui]`、`// [thread: audio-rt]`、`// [thread: audio-proc]`、`// [thread: render]`、`// [thread: worker]`、`// [thread: any]`。
- `audio-rt`：不分配内存、不加锁、不做 IO、不打日志、不抛异常、不做系统调用（WASAPI / ASIO 自己的调用除外）。
- 跨线程通信用 `core` 里的 `SpscQueue` / `MpscQueue` 和原子变量。原子操作写明内存序。
- 不忙等。线程池任务必须支持取消。

### 2.9 日志

- 领域层通过 `core` 的日志接口写日志（按模块分类：`audio`、`library`、`sources`、`storyboard`、`lyrics`、`render`、`app`）。`app` 层把日志转发到 Qt 日志系统和日志文件。
- 实时线程只能把诊断信息写进无锁的 `RtLog` 环形缓冲区，由别的线程读出来再记录。
- 日志用英文。不在日志里记录用户的完整路径以外的隐私信息。

### 2.10 注释

- 英文。解释**为什么**，而不是复述代码在做什么。
- 公共接口用 `///` 写简短的说明：做什么、前置条件、所在线程、错误情况。
- 引用外部规范时附上出处（例如 osu! wiki 的页面名、RFC 编号）。

### 2.11 平台代码

- 平台相关的实现只放在 `win/`、`mac/`、`linux/` 子目录里。
- `#ifdef _WIN32` 只出现在这些目录，或者选择实现的工厂函数里。

### 2.12 禁止

- `goto`、C 风格类型转换、`std::endl`、可变的全局状态（`app` 层统一管理的服务除外）。
- 除日志、断言、平台检测之外的宏。
- 在领域模块里包含任何 Qt 头文件。

## 3. Qt / app 层

- ViewModel 是 `QObject`：属性用 `Q_PROPERTY` 声明并带 `NOTIFY`；用 `QML_ELEMENT` / `QML_SINGLETON` 配合 `qt_add_qml_module` 注册。**不要用** context property。
- 大列表用 `QAbstractListModel` 子类，role 名用 camelCase。数据量大时用 `canFetchMore` / `fetchMore` 分批加载，或者用按需取数据的虚拟模型。
- 后台任务交给 `core` 的线程池，完成后用 `QMetaObject::invokeMethod(..., Qt::QueuedConnection)` 把结果送回 UI 线程。
- ViewModel 不包含业务规则，只负责把领域层的数据转换成视图需要的形式。

## 4. QML

- 每个文件开头写 `pragma ComponentBehavior: Bound`。
- 一个文件一个组件，文件名用 PascalCase；`id` 用 camelCase。
- 属性都写类型；委托使用 `required property`。
- 对象内部的书写顺序：`id` → 属性声明 → 信号 → JS 函数 → 普通属性赋值 → anchors / Layout → states / transitions → 子对象。
- **视觉数值只能来自 `Theme` / `Motion`，组件只能来自 `Opus.Design`**（见 DESIGN_SYSTEM）。
- 不在 QML 里写业务逻辑。JS 函数控制在 10 行以内，复杂逻辑放进 C++。
- 性能：
  - 重页面用 `Loader { asynchronous: true }` 延迟加载。
  - 图片设置 `sourceSize`，并开启 `asynchronous: true`。
  - `ListView` 设置 `reuseItems: true`。
  - 除了设计系统组件内部，不随便开 `layer.enabled`。
  - 避免每帧都会重新求值的绑定。
- `qmllint` 零警告（CI 里把警告当错误）；格式由 `qmlformat` 统一。

## 4a. 多语言（i18n）

开源项目面向全世界：界面从第一个版本起就提供 English / 简体中文 / 日本語。

- **源字符串一律用英文**：QML 里用 `qsTr()`，C++ 里用 `tr()` / `QCoreApplication::translate()`。不允许出现没有包进翻译函数的、给用户看的字符串。
- 英文文案风格：按钮、菜单项、页面标题用 Title Case（`Add Music Folder…`）；说明文字、提示用 Sentence case。会打开对话框或下一步的操作，结尾加省略号 `…`。
- **不拼接句子**：用 `qsTr("%1 songs").arg(n)` 加占位符，让译者能调整语序。复数用 `qsTr("%n song(s)", "", n)`。
- 有歧义的词给译者写注释：QML 里用 `//:`，C++ 里用 `//:` 或 `tr("…", "disambiguation")`。
- **语言名称永远用本族语写**（English、简体中文、日本語），不翻译，方便用户在看不懂的界面里找到自己的语言。
- 领域模块（`audio/`、`library/` 等）**不产生面向用户的文字**，只返回错误码或枚举，由 `app/` 和 `qml/` 翻译成文字。
- 改了界面文字之后运行 `pwsh tools/build.ps1 -Target update_translations` 更新 `i18n/*.ts`，**同一次提交里补上中文和日文翻译**。
- 示例文本（例如 Gallery 里的字体样张）可以不翻译，但要写注释说明是故意的。
- README 以英文为主，另附 `README.zh-CN.md`；`docs/BUILDING.md` 用英文。内部设计文档暂时用中文。

## 4b. 目录约定

- C++ 模块的公共头文件放在 `src/<模块>/include/opus/<模块>/`，以 `#include "opus/<模块>/X.h"` 引用；私有头文件和源文件放在模块目录里。
- 每个 QML 模块对应一个目录 `qml/Opus/<Module>/`（目录名和 URI 一致），里面放 QML 文件，以及**直接支撑这些 QML 的 C++ 类型**（`QML_ELEMENT`、ViewModel）。领域逻辑不放这里。
- `src/app/` 只放可执行程序：进程入口、平台集成、服务装配。

## 5. CMake

- 每个模块一个 target：`opus_core`、`opus_audio`、`opus_library`、`opus_sources`、`opus_storyboard`、`opus_lyrics`、`opus_render`、`opus_scripting`、`opus_app`；可执行文件 `Opus`。
- 只用 `target_*` 系列命令，不用全局的 `include_directories` / `add_definitions`。
- 警告选项集中在一个接口 target `opus_warnings` 里。
- 预设：`windows-debug`、`windows-release`、`windows-asan`（`CMakePresets.json`）。
- 第三方库通过 vcpkg + `find_package` 引入；不得不放进仓库的小库放在 `third_party/<名字>/`，附上许可证文件。

## 6. 测试

- C++ 单元测试用 GoogleTest，放在 `tests/unit/<模块>/`；测试名格式 `被测对象_条件_期望结果`。
- 夹具放在 `tests/fixtures/`，只放自己构造的最小样例（单个 < 100 KB）。测试音频由 `tools/` 里的脚本生成（例如几秒的正弦波），**不提交真实歌曲**。
- 修 bug 时尽量先补一个能复现问题的测试。
- 设计系统组件写 QML 测试，覆盖各个状态。M2 起加截图对比测试。

## 7. Git

- `main` 永远可以编译、测试全部通过。
- 每个任务在分支上做：`feat/<主题>`、`fix/<主题>`、`spike/<主题>`。任务完成、检查通过后合并回 `main`。
- 提交信息用 Conventional Commits，**英文**：

  ```
  type(scope): imperative summary within 72 chars

  Why this change is needed (optional body).
  ```

  - `type`：`feat` `fix` `perf` `refactor` `docs` `test` `build` `chore` `style`
  - `scope`：`core` `audio` `library` `sources` `storyboard` `lyrics` `render` `app` `qml` `design` `scripting` `build` `docs`
- 一次提交只做一件事。重构和功能分开提交。
- 永远不提交：构建产物、`tools/env.local.ps1`、用户数据、受版权保护的素材、密钥。

## 8. 完成标准（Definition of Done）

一个任务只有同时满足下面全部条件，才算完成：

- [ ] 零警告编译通过（Debug 和 Release）。
- [ ] 单元测试全部通过；新逻辑有测试。
- [ ] clang-format、qmlformat 已经格式化（`pwsh tools/format.ps1` 通过，它和 CI 检查的是同一批文件，包括还没 `git add` 的新文件）；clang-tidy、qmllint 没有新增警告。
- [ ] UI 只使用设计系统的令牌和组件；新组件已经加进 Gallery。
- [ ] 没有违反分层和实时线程规则。
- [ ] 性能预算没有退化（涉及启动、滚动、播放的改动要实测）。
- [ ] 相关文档已经更新（结构变了改 ARCHITECTURE，新组件或令牌改 DESIGN_SYSTEM，数据模型变了改 LIBRARY_MODEL）。
- [ ] ROADMAP 勾选对应完成项。

## 9. 代码审查清单

合并前对改动逐项检查：

1. 有没有硬编码的视觉数值，或者绕开设计系统的组件？
2. 动画是不是都用了 `Motion` 预设？有没有固定时长的位移动画？
3. 领域模块里有没有混进 Qt？依赖方向对不对？
4. 实时线程路径上有没有分配内存、加锁、IO、打日志？
5. 命名、文件组织、错误处理是否符合本文？
6. 新逻辑有没有测试？测试是否真的会失败（不是恒真的空测试）？
7. 有没有和任务无关的改动或"顺手重构"？
8. 文档、ROADMAP 是否和代码一致？
