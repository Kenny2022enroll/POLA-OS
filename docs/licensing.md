# POLA-OS 许可与商业化说明

> 本文件说明 POLA-OS 的双许可结构。它不是法律意见;正式商业合同签署前请咨询律师。
> 工程实现(仓库结构/构建/打包/防泄漏)见 [版本体系.md](版本体系.md)。

## 0. 授权码体系(已在固件中实现, 2026-10 版次重构)

固件内建离线授权层(`firmware/src/services/License.h`):

- 设备号 = eFuse MAC 的 12 位十六进制(About 页第 4 行可见)
- 授权码 = 23 字符 Crockford Base32, HMAC-SHA256 绑定设备, 可携带档位
  (**社区 0 / Pro 1**, 原"教育/OEM"两档已合并为 Pro, 旧授权码按 Pro 解析不失效)、
  特性位图与有效期; 在设备上 设置→高级→授权 离线输入激活, 无需联网
- 生成工具: [tools/license_gen.py](../tools/license_gen.py)
  (`gen`/`verify`, 支持 CSV 批量; `--tier community|pro`)
- 特性门: 考试模式/课堂管控指令要求 `FEAT_MDM`; **注意社区版二进制不含
  这些功能的实现**(功能本体在闭源的 Pro 目录), 授权码在社区版上只改变状态展示
- 对称密钥的取舍与更换方法见 [tools/keys/README.md](../tools/keys/README.md);
  固件/应用包签名(ECDSA P-256)配套 [tools/polasign.py](../tools/polasign.py)

## 1. 社区版: MIT(完全开源)

仓库根目录的 [LICENSE](../LICENSE) 为 MIT(Copyright (c) 2025 Kenny)。社区版包含:

- `firmware/` 下全部 C++ 固件源码(含版次开关与开源接口, 不含任何 Pro 实现)
- 根目录 MicroPython 参考实现(`apps/`、`core/`、`drivers/` 等)
- `tools/` 开发工具与 `docs/` 文档

你可以自由使用、修改、再分发, 包括用于自己的商业硬件 —— 条件是保留版权声明。

**注意**: MIT 一旦发布即不可撤回。已发布的社区版代码将永远是 MIT,
本项目商业化靠**增值闭源服务**而非封锁社区版。

## 2. Pro 版:商业专有许可(完全闭源, 零售发行)

Pro 版是独立的闭源发行版: 与社区版同一源代码基线, 叠加闭源功能与生产密钥,
在私有仓库构建, **预刷掌控板后通过闲鱼等渠道零售**。随零售包分发
`LICENSE-PRO.txt`(最终用户许可), 要点:

- 许可为随硬件附带的固件副本, 非独占、不可转让;
- 禁止逆向工程、反编译、提取、修改、再分发固件, 禁止移除版权声明;
- 固件按"现状"提供, 不含担保; 违约责任与争议解决以协议文本为准。

**社区版与 Pro 的边界**(结构性保证, 详见 [版本体系.md](版本体系.md) §5):

1. 公开仓库不存在 Pro 源码目录, 社区版构建不可能引用闭源实现;
2. Pro 二进制经路径重映射 + 去调试信息 + 打包前三项字符串校验,
   不包含可读取的源码路径/文件名/开发密钥;
3. 两版共用同一主版本号, 版本差异仅由版次标识体现。

## 3. 贡献者条款(CLA)

为了让项目未来能够发布闭源 Pro 版本, 外部贡献者提交 PR 即表示同意
[CONTRIBUTING.md](../CONTRIBUTING.md) 中的贡献者许可条款:

- 你授予项目维护者将你的贡献纳入 MIT 社区版**及闭源 Pro 版**的永久、免费许可
- 你保留对贡献的完整版权
- 你保证贡献是原创或有权提交

已按 MIT 提交的历史贡献不受影响。这是双许可开源项目的标准做法
(Firefox/MySQL/Swift 同类模式)。

## 4. 第三方组件

| 组件 | 许可 | 位置 |
| --- | --- | --- |
| devlib(MicroPython 硬件库) | MIT, © 2025 emofalling | `third_party/devlib/` |
| NimBLE-Arduino(vendor, 已裁剪) | Apache-2.0 | `firmware/lib/NimBLE-Arduino/` |
| U8g2(PlatformIO 依赖) | BSD-2-Clause | pio 包管理 |
| arduino-esp32 框架 | LGPL-2.1 | pio 包管理 |
| mbedTLS(随框架引入) | Apache-2.0 | 框架内置 |
| **文泉驿点阵宋子集(wqy12)** | **GPL-3.0-or-later + GNU 字体例外** | `firmware/src/ui/FontPola.{h,cpp}`(数据) |

字库说明(首次公开发布前必读, 详见 [开源分层与商业化方案.md](开源分层与商业化方案.md) §2.4):
`FontPola.{h,cpp}` 由文泉驿 `wenquanyi_9pt.bdf` 经 bdfconv 按
`firmware/tools/pola.map` 生成的**子集**。GPL 字体例外的含义是"把字体嵌入
文档/程序不会把程序传染成 GPL"; 但分发字体数据本身仍受 GPLv3 约束, 故该两文件
标注 `SPDX-License-Identifier: GPL-3.0-or-later WITH Font-exception-2.0`,
NOTICE 中列明来源、许可证与再生成命令(文件头注释自带)。内核其余部分为
Apache-2.0, 与字体例外兼容共存。

各发行包都须一并保留上述声明。
