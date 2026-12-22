# librime-echo

小鹤双拼整句输入，打完再用 `/` 加形码改字。Echo 是 **librime 原生插件**，复用宿主键盘和候选栏。R2 INT8 在本地 CPU 上运行，不需要联网推理、Qwen 或万象 `.gram`。

**[下载 v0.6.0 研究版模型与方案](https://github.com/NanShanFish/librime-echo/releases/tag/v0.6.0) · [模型来源、适用范围与回归结果](MODEL.md) · [编译及测试](BUILD.md)**

> 不是 APK，也不是单靠 YAML 就能导入原版同文的方案。需要宿主先编入或加载插件，并注册 `echo` 模块。源码不内置模型，纯源码压缩包不能直接试打。本版模型仅供非商业研究。

## 试一试

| 实际按键 | 行为 |
|---|---|
| `n` → `ni` → `nih` | 第一键即有候选，末字只打一键也能预测「你好」 |
| `nihc` + 空格 / Enter | 选中文「你好」 / 原样上屏 `nihc` |
| `gsmbdeqrli` | 公民的权利 |
| `gsmbdeqrli/sl` + 空格 | 公民的权力 |
| `tayzqrli/be/sl` + 空格 | 他有权利 → 她有权利 → 她有权力 |

纠错不用移动光标。完整双拼后按 `/` 加**万象虎辅两码**，找出能改的同音字，候选显示整句。在改句菜单点选或按数字，只锁这一处；再按 `/` 则锁第一条、接着改下一处。空格直接提交全局第一条。Esc 取消当前后缀；句末退格先删后续键，再逆序撤销锁定。有锁或正在纠错时，Enter 保留草稿。半码先补全再纠错。

公开版**保留 R2 编码器和字向量，重建词图**。`lex.bin` 是查字、查词、查辅助码和估算词频的表，不是用户输入记录。与早期实验版的完整虎码不通用，例如「免」用 `/wp`，不是 `/wpe`。同批旧聊天回放的整段首选正确率为 71.48%，低于旧词图的 74.10%。

## 部署数据

已集成插件的宿主可下载 `Echo-R2-wanxiang-v0.6.0.zip`。在新目录校验后，只将 `echo_flypy.schema.yaml` 和 `echo/` 放入 Rime 用户目录。先备份同名文件，不要覆盖其他方案或个人数据。

```bash
gh release download v0.6.0 -R NanShanFish/librime-echo -p 'Echo-R2-wanxiang-v0.6.0.zip' -p SHA256SUMS
sha256sum -c SHA256SUMS
unzip -q Echo-R2-wanxiang-v0.6.0.zip -d data
(cd data/echo && sha256sum -c ../assets.sha256)
```

在 `default.custom.yaml` 已有方案列表追加 `- {schema: echo_flypy}`，重新部署并选择「Echo·小鹤整句」。保留默认标点表，尤其是 `/` 的列表。只加载可信模型；缺少资源、加载失败时不会回退到其他解码器。修复后重新载入方案。

可选：新建或合并 `echo_flypy.custom.yaml`，调整后重新部署。

```yaml
patch:
  echo/max_length: 48         # 1–48 字
  echo/max_candidates: 12     # 1–12，非菜单页长
  echo/threads: 3             # 1–4
  echo/initial_candidates: true
  echo/correction: true
  echo/enable_user_dict: false
```

[完整配置与引擎顺序](echo_flypy.schema.yaml) · [C++ 处理器与翻译器](src/plugin.cc) · [词图](src/lexicon.cc) · [ONNX 推理](src/model.cc)

## 本地数据与隐私

- 学习默认关闭。选择开启后，独立的 `echo.userdb` 只记完整的 1–8 字键串偏好，默认仅学习已确认的纠错或非首选中文；不在长句里挖掘、替换局部词。关闭不等于删除旧库。
- 可选的 `echo_extra/shortcuts.txt` 和 `echo_extra/emoji.txt` 由用户提供，放在 Rime 用户目录，UTF-8、每列用 Tab 分隔。单打 `\` 列出快捷短语，继续输入按前缀筛选。示例行分别为 `示例短语<Tab>\home<Tab>100`、`你好<Tab>👋|👋🏻`。不要写入密码或敏感信息；表情映射不是受保护的私人词库，可能出现在任何请求候选的编辑器中。
- [BiBi 适配](android/)是 Android arm64 调试构建用的源码补丁，可在原键盘预编辑栏显示 `ni'hc`。不是官方升级包，不附主题、个人表、签名或 APK。调试版不可用于敏感输入。其他前端不会自动获得分组显示。

## 许可

代码采用 [GPL-3.0-or-later](LICENSE)。模型、上游权重、词图和第三方代码的授权分别说明，见 [MODEL.md](MODEL.md) 和 [第三方声明](NOTICE.md)。
