# 编译、验证与重建词图

以下命令在 Linux、仓库根目录执行。先按 [README](README.md#部署数据) 下载并校验本版 Release，解压为 `data/`。**仅编译插件不需要模型**。需要 Bash、GNU coreutils、C++17、CMake、Ninja、Boost、Python 3.11+、zip/unzip。示例用 systemd 用户 cgroup 控制内存、禁用交换并限制时间；超限停止，在其他环境用等价的硬限制。

```bash
set -euo pipefail
bounded() {
  local mem=$1 seconds=$2
  shift 2
  timeout -k 3s "$((seconds+6))s" systemd-run --user --wait --pipe -q \
    -p MemoryMax="$mem" -p MemorySwapMax=0 -p RuntimeMaxSec="$seconds" \
    --working-directory="$PWD" -- "$@"
}
assets="$PWD/data/echo"
```

## Linux 共享库

本次验证：librime 1.19.0、ONNX Runtime（ORT）1.22 C++ 头文件和 1.26 CPU 运行库。推荐使用匹配的头文件和二进制。需有 `librime.so` 的 C++ 符号和同版 [librime 源码](https://github.com/rime/librime)，仅有 `rime_api.h` 不够。另需 [ORT C++ SDK](https://github.com/microsoft/onnxruntime/releases)。将下列四个路径改为绝对路径；若 Boost 不在系统目录，向 CMake 追加 `-DBOOST_INCLUDE_DIR=...`。

```bash
RIME_SRC=/path/to/librime             # 含 src/rime 和 include
RIME_PREFIX=/path/to/rime-prefix     # 含 include/rime_api.h 和 lib/librime.so
ORT_HEADERS=/path/to/ort/include     # 含 onnxruntime_cxx_api.h
ORT_LIB=/path/to/ort/lib             # 含 libonnxruntime.so 及运行时 SONAME 链接
bounded 896M 30 cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DRIME_SOURCE_DIR="$RIME_SRC" -DRIME_LIBRARY="$RIME_PREFIX/lib/librime.so" \
  -DORT_INCLUDE_DIR="$ORT_HEADERS" -DORT_LIBRARY="$ORT_LIB/libonnxruntime.so"
bounded 896M 90 cmake --build build -j1
bounded 480M 40 bash tests/extras.sh
bounded 768M 40 bash tests/lexicon.sh
bounded 768M 40 bash tests/model.sh "$ORT_HEADERS" "$ORT_LIB" "$assets"
bounded 768M 75 bash tests/rime.sh "$RIME_PREFIX" "$ORT_LIB" "$PWD/build/librime-echo.so" "$assets"
```

最后一项用独立临时目录、真实模型和 Rime 引擎验证选字、连续纠错、光标、撤销、配置、表情、快捷短语和用户词典隔离。`broken` 故意破坏词图，出现一次 `decoder unavailable` 是预期行为。可再传入第 5 个参数，指向含 `default.yaml`、`punctuation.yaml`、`key_bindings.yaml` 的预设目录。本版默认与 BiBi 预设均通过各 18 次独立进程调用。

宿主需要在初始化前载入动态库，并在原有模块列表中加入 `echo`；不要丢掉 `default`。参考 [测试入口](tests/rime_test.cc) 的 `dlopen` 和 `traits.modules`。需要与宿主共享同一份 librime 和兼容的 C++ ABI。`src/extras.h` 使用 POSIX 文件接口，未验证 Windows、macOS 或 iOS。

## Android arm64 · Trime (BiBi) 调试集成

这是针对指定版本的适配示例，不是原版可直接安装的外置插件。仅使用**新的 Linux 检出，不初始化子模块**。`android/prepare.sh` 会向该目录解出构建依赖、编译、打补丁并复制测试和模型；不要对日常配置或有改动的检出运行。

1. [BiBi 源码](https://github.com/BryceWG/trime-bibi-keyboard) 固定在 `378cd8d85fd855f2585701840f4ac3e84dff80a4`。另下载 [3.3.12-v3](https://github.com/BryceWG/trime-bibi-keyboard/releases/tag/3.3.12-v3) 的 `arm64-v8a-release.apk`，脚本按 [摘要](android/bibi/v3.sha256) 校验。不要混用 3.3.13 的 JNI。
2. 使用 [BiBi 对应的 librime 头文件](https://github.com/rime/librime/tree/33e78140250125871856cdc5b42ddc6a5fcd3cd4)、Boost 1.92 头文件、Android NDK r27d 和 [onnxruntime-android 1.22.0 AAR](https://repo.maven.apache.org/maven2/com/microsoft/onnxruntime/onnxruntime-android/1.22.0/onnxruntime-android-1.22.0.aar)。

```bash
BIBI=/path/to/fresh-bibi
APK=/path/to/arm64-v8a-release.apk
NDK=/path/to/android-ndk-r27d
BIBI_RIME=/path/to/librime-33e7814
BOOST=/path/to/boost-root  # 内含 boost/
AAR=/path/to/onnxruntime-android-1.22.0.aar
bounded 960M 100 bash android/prepare.sh "$BIBI" "$APK" "$assets" "$NDK" "$BIBI_RIME" "$BOOST" "$AAR"
bounded 768M 75 bash tests/rime.sh "$RIME_PREFIX" "$ORT_LIB" "$PWD/build/librime-echo.so" \
  "$assets" "$BIBI/app/src/main/assets/shared"
```

[host.c](android/host.c) 让 JNI 和插件处于同一加载组；[bootstrap.cc](android/bootstrap.cc) 在 Rime 启动和重新部署后注册模块，检查实际的 `Require()`。本次验证到 arm64 原生库、资源校验和补丁应用，**不包含本公开词图的 APK 或真机验证**。

如继续构建调试版，需要 JDK 17、Android SDK 35、Build Tools 35.0.0、Gradle 9.5.1 及可用的上游依赖。示例仅为调试入口，依赖获取及 AboutLibraries 元数据生成受本地环境影响。调试包关闭录音、外部语音和共享存储权限；不要改成发布变体后假定同样的权限边界。

```bash
(cd "$BIBI"
 bounded 2800M 428 env JAVA_HOME="${JAVA_HOME:?}" ANDROID_HOME="${ANDROID_HOME:?}" \
   BUILD_VERSION_NAME=3.3.12-echo BUILD_COMMIT_HASH=378cd8d BUILD_GIT_REPO=BryceWG/trime-bibi-keyboard \
   "${GRADLE_HOME:?}/bin/gradle" --no-daemon --max-workers=1 \
   '-Dorg.gradle.jvmargs=-Xmx1240M -XX:ActiveProcessorCount=2 -XX:+UseSerialGC -XX:ReservedCodeCacheSize=160m -XX:MaxMetaspaceSize=480m -Dfile.encoding=UTF-8' \
   -Pkotlin.compiler.execution.strategy=in-process :app:assembleDebug -x installOpenCCData)
```

## 仅重建公开词图

使用固定版本的万象发布包和本版 `vectors.bin`，无需原始训练语料、私人文件或旧码表。`tools/build_lex.py` 检查两个输入的摘要并拒绝覆盖输出。Python 3.11+ 标准库即可。

```bash
gh release download v18.4.1 -R amzxyz/rime-wanxiang -p rime-wanxiang-tiger-fuzhu.zip
sha256sum -c tools/wanxiang.sha256
mkdir -p build
bounded 480M 55 python3 -BS tools/build_lex.py rime-wanxiang-tiger-fuzhu.zip \
  "$assets/vectors.bin" build/lex.bin
cmp build/lex.bin "$assets/lex.bin"
bounded 512M 60 bash bundle.sh "$assets" dist/local-test.zip
```

预期 5,510 字、403 种音码、675 种辅助码、170,843 条词图边。最后一条命令仅用于本地校验打包，不表示获得再分发权重的授权。各项许可见 [MODEL.md](MODEL.md) 和 [NOTICE.md](NOTICE.md)。
