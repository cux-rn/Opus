# 0002. 许可证：GPL-3.0-or-later

- 状态：已接受
- 日期：2026-11-30
- 决策人：维护者

## 背景

项目要开源、免费。维护者希望防止别人拿去闭源再卖，同时又想用最好的音频库。

## 备选方案

| 方案 | 效果 |
|---|---|
| MIT / Apache-2.0 | 最宽松：任何人都可以闭源修改后售卖。不能静态链接 GPL 库（比如 Rubber Band） |
| **GPL-3.0-or-later** | 任何分发修改版的人都必须同样开源；可以使用 GPL / LGPL / MIT 等几乎所有开源库 |
| AGPL-3.0 | 在 GPL 之上还约束网络服务；对桌面播放器没有额外意义 |

## 决定

GPL-3.0-or-later。每个源文件开头加 SPDX 标识：

```cpp
// SPDX-License-Identifier: GPL-3.0-or-later
```

## 后果

- 可以使用：MIT、BSD、Apache-2.0、Zlib、LGPL、MPL-2.0、GPL-2.0-or-later、GPL-3.0、公有领域；字体用 OFL。
- **不能使用**：闭源库（例如 BASS）、GPL-2.0-only、"仅限非商业"授权的代码或素材（例如 CC-BY-NC 授权的 osu! 素材）。
- Qt 按 LGPL-3.0 / GPL-3.0 使用，没有问题。
- 仓库根目录放 GPL-3.0 全文 `LICENSE`（在 M0 初始化仓库时从 gnu.org 获取）。
