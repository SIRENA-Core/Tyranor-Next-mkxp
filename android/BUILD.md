# mkxp-z Android 构建与验证说明

本文档说明 mkxp-z 的 Android 交叉构建（arm64-v8a / API 26）、依赖、构建选项、产物清单与静态/主机侧验证方法。Android 宿主契约与 JNI API 详见 [README.md](README.md)。

- 上游基线：`mkxp-z/mkxp-z@a8f9d9ee331034b7778d0f6c3a5603de8b87388f`
- 目标平台：Android arm64-v8a，`minSdk=26`，NDK `30.0.16248370`（r30）
- 许可证：沿用上游 [COPYING](../COPYING)（GPL-2.0-or-later）。Android 默认构建关闭 `openssl`，因此按 GPL-2.0-or-later 分发；若开启 OpenSSL 等特性则按上游声明以 GPL-3.0-or-later 处理。

## 1. 依赖

### 1.1 宿主机工具

在 Linux 或 WSL 中执行构建，需要：

- Android NDK `30.0.16248370`（`aarch64-linux-android26-clang`、`llvm-ar`/`llvm-ranlib`/`llvm-nm`/`llvm-strip`/`llvm-objcopy`、`llvm-readelf`）
- Meson、Ninja、CMake、pkg-config（`android/toolchain/mkxp-pkg-config` 包装器会生成 NDK 系统库的 `.pc` 并隔离宿主机路径）
- Python 3、Bison、GNU patch（或 git）、curl（仅首次下载 subproject 时）
- 宿主 Ruby 3.3（`baseruby`，用于构建随包 MRI 3.1.3）
- JDK 17+（仅 probe APK 与 Java 宿主检查需要）

### 1.2 可覆盖的环境变量

| 变量 | 用途 | 默认值 |
| --- | --- | --- |
| `ANDROID_NDK_HOME` | NDK 根目录（构建脚本会同时导出 `ANDROID_NDK_ROOT`/`ANDROID_NDK`） | `$HOME/android-ndk-r30` |
| `MKXP_LOCAL_PREFIX` | 用户态宿主机工具前缀（bison、baseruby、meson、ninja、cmake 等） | `$HOME/local` |
| `MKXP_ANDROID_BUILD_DIR` | 主库 Meson 构建目录 | `<repo>/build-android` |
| `MKXP_HOST_RUBYLIB` | 宿主 Ruby 的 `RUBYLIB` | `$LOCAL_PREFIX/usr/lib/ruby/3.3.0:$LOCAL_PREFIX/usr/lib/x86_64-linux-gnu/ruby/3.3.0` |
| `MKXP_SRC_ROOT` | 独立 SDL2 构建脚本使用的源码根 | `<repo>` |
| `MKXP_SDL2_BUILD` | 独立 SDL2 构建目录 | `<repo>/build/sdl2-standalone` |
| `MKXP_SDL2_CACHE` | SDL2/probe 缓存目录 | `<repo>/build/sdl2-cache` |
| `MKXP_SDL2_SO` | `collect-artifacts.sh` 使用的 `libSDL2_mkxp.so` 路径 | `<build>/subprojects/SDL2-2.28.1/libSDL2_mkxp.so` 或 `<repo>/build/sdl2-standalone/libSDL2_mkxp.so` |
| `MKXP_WSL_SRC` | `sync-source-to-wsl.sh` 的同步目标 | `$HOME/mkxp-wsl-src` |
| `ANDROID_HOME` / `ANDROID_SDK_ROOT` | 自动探测 `ndk/<rev>` 与 `platforms/android-36/android.jar` | — |
| `ANDROID_JAR` / `JDK_HOME` / `JAVA_HOME` / `JAVAC` / `JAVA` | probe APK 与 Java 检查 | 自动探测 |
| `NDK_BIN` | `run_native_checks.sh` 的 NDK `bin` 目录 | 自动探测 `ANDROID_NDK_HOME`/`ANDROID_HOME`/`$HOME/Android/Sdk` |

`MKXP_LOCAL_PREFIX` 可选地包含用户态解压的宿主机工具（如从 Ubuntu `.deb` 提取的 bison、Ruby、meson、ninja、cmake）。`android/toolchain/host-bison-wrapper` 与 `android/toolchain/host-ruby-wrapper` 会从 `LOCAL_PREFIX` 读取对应数据目录。

### 1.3 随仓库维护的 subproject 补丁

- `subprojects/packagefiles/sdl2-mkxp-android.patch`：独立 `org.libsdl.mkxp` Java 命名空间、`libSDL2_mkxp.so` SONAME、GLES2 与 Android 生命周期适配。
- `subprojects/packagefiles/sdl2-android-hidapi.patch`：为 Android 启用 `src/hidapi/android/hid.cpp`。
- `subprojects/packagefiles/sdl2_ttf-android.patch`：避免 SDL_ttf 2.0.18 在 Android 上硬编码 SHARED/自带非 PIC FreeType 的分支。
- `subprojects/packagefiles/fluidsynth-android-pic.patch`：为 FluidSynth 的 CMake 静态/OBJECT 目标显式启用 `-fPIC`。
- `subprojects/packagefiles/ruby-3.1/meson.build`：Android 使用 `--with-coroutine=arm64`、扩展链接 `LD=<NDK clang> -shared`，并省略不存在的 `ext/socket/socket.a`。
- `subprojects/common/sonametool.py`：Android 的 FluidSynth 库名为 `libfluidsynth.so`。

## 2. 构建主库

```bash
export ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-$HOME/android-ndk-r30}"
export MKXP_LOCAL_PREFIX="${MKXP_LOCAL_PREFIX:-$HOME/local}"

# setup | compile | reconfigure | all（默认 all）
bash android/build-android.sh all
```

`setup` 阶段的 Meson 选项（见 `android/build-android.sh`）：

| 选项 | 值 | 原因 |
| --- | --- | --- |
| `--cross-file` | `android/cross/aarch64-linux-android26.ini` | arm64-v8a / API 26 交叉编译，`pkg-config` 使用 `android/toolchain/mkxp-pkg-config` |
| `--buildtype` | `release` | 发布构建 |
| `default_system` | `disabled` | 不使用宿主机系统库，全部走 Meson subproject |
| `openssl` | `disabled` | Android 不随包 OpenSSL，避免额外运行时依赖 |
| `angle` | `disabled` | 使用 SDL GLES2 路径，不构建 ANGLE |
| `extra_shaders` | `disabled` | 不构建额外着色器资源 |
| `use_miniffi` | `false` | 关闭 Win32API/MiniFFI 原生扩展 |
| `cjk_fallback_font` | `true` | 默认回退字体使用随包 `wqymicrohei.ttf` |
| `workdir_current` | `true` | 保持当前工作目录语义，由受管配置指定游戏目录 |
| `alsa`/`jack`/`oss`/`pipewire`/`pulseaudio` | `disabled` | Android 音频走 SDL/OpenSL ES/AAudio |

`src/meson.build` 在 Android 下还会：

- 通过 `ANDROID_NDK_HOME`（或 `ANDROID_NDK_ROOT`/`ANDROID_NDK`）定位 NDK，并向 CMake subproject 传入 `ANDROID_ABI=arm64-v8a`、`ANDROID_PLATFORM=android-26`、`CMAKE_POSITION_INDEPENDENT_CODE=TRUE`；
- 为 CMake 桥接目标设置 `b_staticpic=true`；
- 将 `gl` 置为空依赖（GLES/EGL 由 NDK sysroot 与 SDL 提供），不拉取 Mesa；
- 将 SDL2 作为独立共享库构建（`default_library=shared`），启用 `use_hidapi=auto`，关闭 `use_video_opengl`；
- 关闭 SDL_image 的 JPEG XL（`SDL2IMAGE_JXL=false`）；
- 使用 FluidSynth 的 OBJECT 库目标（`libfluidsynth_OBJ`）以获得 PIC。

顶层 `meson.build` 在 `host_system == 'android'` 时改为 `subdir('android')`，构建 `libmkxp-z.so`（源包含 `android/platform/*.cpp` 与上游 `libmkxp`，链接参数含 `-Wl,-u,SDL_main -llog -landroid`）。

## 3. 独立 SDL2 后端（可选）

若只需刷新 `libSDL2_mkxp.so`，可独立构建 SDL2 2.28.1：

```bash
bash android/build-sdl2-standalone.sh
```

脚本会校验下载 tarball 的 SHA-256、应用 `android/sdl2/patches/0001-sdl2-2.28.1-mkxp-android.patch`，并检查产物 SONAME、`DT_NEEDED`、16 KB LOAD 对齐、`org.libsdl.mkxp` JNI 符号与 `SDL_main` 不得导出等约束。共享校验函数位于 `android/sdl2/verify-artifacts.sh`。

## 4. 收集与校验产物

```bash
export ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-$HOME/android-ndk-r30}"
export MKXP_ANDROID_BUILD_DIR="${MKXP_ANDROID_BUILD_DIR:-$PWD/build-android}"
bash android/collect-artifacts.sh <dest-dir>
```

脚本在 `/tmp` 暂存并 fail-closed 校验后写入 `<dest-dir>`：

```
<dest-dir>/
├── libs/arm64-v8a/
│   ├── libmkxp-z.so
│   ├── libSDL2_mkxp.so
│   └── libc++_shared.so            # 来自 NDK sysroot（存在时）
├── stripped/arm64-v8a/
│   ├── libmkxp-z.so
│   └── libSDL2_mkxp.so
├── evidence/
│   ├── summary.txt                 # size / SONAME / NEEDED / LOAD align / RUNPATH
│   ├── readelf-mkxp-z.txt
│   ├── readelf-SDL2_mkxp.txt
│   ├── symbols-mkxp-z.txt
│   └── symbols-SDL2_mkxp.txt
├── manifest.json
└── SHA256SUMS
```

收集脚本用 Python 3 生成 `manifest.json`。顶层 `hostApiVersion`、`runtimeDataVersion`、`overlayFormatVersion` 均为整数 `1`。`library`、`size`（字节）和 `sha256` 取自 `stripped/arm64-v8a/libmkxp-z.so`，与 `libraries` 中唯一的主库记录一致。数组按 `name`、`size`、`sha256` 记录两份 stripped 库，仅当本次收集复制了 NDK 的 `libc++_shared.so` 时才追加该库。

主仓导入相同文件时，将这些字段合并到 `engine/src/main/jniLibs/arm64-v8a/libmkxp-z.provenance.json`，保留并核实其他来源信息，不要用清单直接替换完整来源记录。清单回归：`python3 android/tests/test_artifact_manifest.py`。

`verify-artifacts.sh` 校验项：

- `libSDL2_mkxp.so`：SONAME 为 `libSDL2_mkxp.so`，无 `libSDL2.so`/`libSDL2x.so` 依赖，LOAD 对齐 ≥ 16 KB，存在 `org.libsdl.mkxp` JNI 符号且无 `org.libsdl.app/app32` 旧符号，`JNI_OnLoad` 恰好 1 个，导出 `SDL_Init`/`SDL_CreateWindow`/`SDL_GL_SwapWindow`/`SDL_GL_SwapWindowWithResult`，不得导出 `SDL_main`。
- `libmkxp-z.so`：SONAME 为 `libmkxp-z.so`，`DT_NEEDED` 含 `libSDL2_mkxp.so` 且不含旧库，LOAD 对齐 ≥ 16 KB，导出 `SDL_main` 与 `Java_com_core_mkxp_NativeMkxp_*`，`JNI_OnLoad` 恰好 1 个，不得导出 `Java_org_libsdl_*`。
- 输出目录与源目录中不得出现遗留的 `libSDL2.so`/`libSDL2.so.0`。

## 5. Probe APK（可选）

`android/probe/` 包含三组探针：SDL2 GLES2/输入/音频/生命周期探针（`build-probe-android.sh`）、RGSS1/2/3 与 MV/MZ/EasyRPG 夹具及 MRI probe（`fixtures/`、`tools/`、`mri_probe.rb`）、以及最小 M0 探针 APK（`build-apk.sh`）。详见 [probe/README.md](probe/README.md)。

```bash
# 需要 Android SDK build-tools 37.0.0、platforms/android-36/android.jar 与 JDK 17+
# 并已将 libmkxp-z.so / libSDL2_mkxp.so（及可选 libc++_shared.so）放入 android/out/libs/arm64-v8a/
bash android/probe/build-apk.sh
```

## 6. 主机侧回归与静态检查

### 6.1 原生/NDK 检查

```bash
bash android/tests/run_native_checks.sh
```

运行内容：

1. 宿主机 `g++`（C++14）编译并运行 `mkxp_host_contract_test`（契约、受管配置、宿主钩子）、`mkxp_pause_state_test`（`EventThread` 暂停/恢复，桩 SDL/AL）、`keybindings_path_test`、`mkxp_jni_callback_test`（最小 JNI 桩验证 callback 生命周期）。
2. `mkxp_engine_bridge_test`（假引擎入口）。
3. 若找到 `aarch64-linux-android26-clang++`（通过 `NDK_BIN`、`ANDROID_NDK_HOME`、`ANDROID_HOME` 或 `$HOME/Android/Sdk`），对 `android/platform/*.cpp` 与 `src/host_hooks.cpp` 做 arm64 API 26 `-c` 编译，并对 `mkxp_engine_entry.cpp`、`src/eventthread.cpp` 做 `-fsyntax-only` 语法检查（使用 `android/tests/stub_sdl` 编译桩，不代表真实链接）。

### 6.2 Java 宿主检查

```bash
bash android/host/tests/run_java_checks.sh
```

1. `javac --release 17` 编译纯 Java 逻辑类并运行 `MkxpHostLogicTest`、`MkxpMessageBoxTest`、`MkxpInputSinkTest`。
2. 找到 `android.jar`（通过 `ANDROID_JAR`、`ANDROID_HOME`、`ANDROID_SDK_ROOT` 或 `$HOME/Android/Sdk`、`$HOME/AppData/Local/Android/Sdk`）时，用 `android/host/tests/compile_stubs/` 的宿主桩对 `MkxpActivity` 等做 `javac` 类型检查，并再次运行 `MkxpInputSinkTest`。

### 6.3 Probe 夹具校验

```bash
python android/probe/tools/build_rgss_fixtures.py --check
python android/probe/tools/verify_fixtures.py
python android/probe/tools/ruby_marshal.py
```

## 7. GitHub Actions

| 事件 | 结果 |
| --- | --- |
| 推送 `tyn-dev`、PR 目标 `tyn`（打开、重新打开、更新）、手动运行 `Android development build` | 先检查，再交叉编译；仅生成 14 天 Artifact，不写 Release |
| 同仓 `tyn-dev` → `tyn` PR 已合并且当前 SHA 等于合并提交 | 使用合并后的源码重新检查与构建；成功后独立发布任务创建 `native-arm64-<12 位提交>-<run_number>` 标签和正式 Release |
| 直接推送 `tyn`、`tyranor-integration` 或 PR 目标 `tyn-dev` | 仅 Android 宿主检查；不发布 |
| 未合并关闭、其他来源分支合入 | 不发布 |

- `android-dev.yml`、`android-release.yml` 共用 `android-build.yml` → `android-checks.yml`。`autobuild.yml` 仍处理上游桌面分支。仓库须启用 Actions 并允许发布任务使用 `contents: write`；其余任务只读。新工作流首次进入默认分支前，手动触发入口可能不可用，先用 `tyn-dev` 推送验收。
- Ubuntu 24.04、JDK 17、Android 平台 37.2、NDK r30；交叉编译宿主 Python 3.12、Ruby 3.3、Meson 1.10.1、Ninja 1.13.0、CMake 4.2.3。只缓存 Meson `subprojects/packagecache` 下载目录，不恢复旧 build 目录。Meson 失败时查看 `meson-logs-*`。
- 从 Actions 运行摘要下载 `mkxp-android-arm64-<完整 SHA>-<attempt>`。解压后运行 `sha256sum --check --strict SHA256SUMS`，核对 `manifest.json` 的 `sourceCommit`、三项兼容版本和三库身份。发行文件为两个 stripped 库及 NDK `libc++_shared.so`；`mkxp-symbols.zip` 保存未剥离的两库与 ELF 证据，`mkxp-source.tar.xz` 含提交源码 `mkxp-z/`、依赖缓存和应用补丁后的 SDL_image 快照 `dependencies/`。不要把已打补丁的快照直接覆盖到 Meson 源目录再次打补丁。
- 只有同一次运行的构建产物会进入发布任务。重跑不会覆盖已有 Release；若上传中断，先检查草稿和标签，标签必须仍指向同一提交。CI 不修改 Tyranor 主仓，不自动替换用户设备内核。正式采用前仍需核对主仓宿主、SDL、Ruby 资源、覆盖层兼容性及真机行为。

## 8. 产物与限制

- 上述校验为静态编译、ELF 符号/对齐检查与宿主机回归，不构成真机安装、游戏兼容性、音频/输入/生命周期验收。
- 独立 SDL2 的 `DT_NEEDED` 可能包含 NDK 的 `libstdc++.so` 桩；主库静态链接 libc++，probe APK 额外携带 `libc++_shared.so`。
- Android 构建省略了 Ruby `socket` 扩展（`ext/socket/socket.a`），`require 'socket'` 未验证。
- 设备验收项（RGSS1/2/3 首帧、输入、音频、字体/RTP、存读档、前后台、Surface 重建、关闭系统动画、低内存/杀进程）仍需在 arm64 设备或模拟器上完成。
