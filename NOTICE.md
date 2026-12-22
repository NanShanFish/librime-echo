# 署名和依赖

本项目为社区实验，与以下上游无官方隶属关系。除另有声明外，本项目源码、脚本和方案按 GNU GPL 第 3 版或后续版本提供，见 [LICENSE](LICENSE)。该授权不覆盖模型、词库或独立第三方依赖。

- [Trime (BiBi) / BryceWG](https://github.com/BryceWG/trime-bibi-keyboard/tree/378cd8d85fd855f2585701840f4ac3e84dff80a4)，基于 [Trime](https://github.com/osfans/trime)，Rime community 及各贡献者，[GPL-3.0-or-later](https://github.com/BryceWG/trime-bibi-keyboard/blob/378cd8d85fd855f2585701840f4ac3e84dff80a4/LICENSE)。`android/bibi.patch` 是本项目对该版本的修改，涉及原生模块加载、隔离目录与权限、日志、主题键名、预编辑分组和光标映射等；保留上游版权声明。此版本的补丁于 2026-12-22 修改整理。构建所需的 BiBi 3.3.12-v3 APK 及其 JNI、OpenCC 和默认方案等不在本仓库或数据包内，使用与再分发须另行遵守各上游许可。
- [librime](https://github.com/rime/librime)（BSD-3-Clause）、[Boost](https://www.boost.org/users/license.html)（BSL-1.0）、[ONNX Runtime](https://github.com/microsoft/onnxruntime)（MIT）为外部构建或运行依赖，未随源码或数据包分发。
- [万象拼音](https://github.com/amzxyz/rime-wanxiang) 与 [万象拼音数据](https://github.com/amzxyz/rime-wanxiang-data)：amzxyz 及贡献者，CC BY 4.0。感谢[虎码](https://www.tiger-code.com/)的输入方案设计。本版只取万象公开发布的虎辅两码，不附独立虎码码表。
- BERT（Google，Apache-2.0）基础权重、Echo R2 非商业研究用途及万象词图改编详情见 [MODEL.md](MODEL.md)。
