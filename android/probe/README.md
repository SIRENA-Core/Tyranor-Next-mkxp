# mkxp-z Android probe 目录（合并基线）

本目录包含三组互不覆盖的 probe 资产：

| 子集 | 路径 | 说明 |
| --- | --- | --- |
| SDL2 Android 后端 probe | `app/`、`build-probe-android.sh` | 独立 `org.libsdl.mkxp` + `libSDL2_mkxp.so` 的 GLES2/输入/音频/生命周期探针（见下文第 1 部分） |
| RGSS 夹具与 MRI probe | `fixtures/`、`tools/`、`mri_probe.rb`、`docs/` | 原创 RGSS1/2/3 夹具、MV/MZ/EasyRPG 扫描夹具、MRI 标准库/编码/序列化探针与上游分析（见下文第 2 部分） |
| M0 最小 Android probe | `AndroidManifest.xml`、`assets/`、`java/`、`res/`、`build-apk.sh` | M0 交叉构建用的最小探针 APK 与 `--mkxp-game=` 启动参数入口 |

各子集的构建脚本与产物目录互不重叠。

---

# mkxp-z SDL2 Android backend probe

This directory contains a minimal, non-product probe for the independent
mkxp-z SDL2 Android layer (`org.libsdl.mkxp` + `libSDL2_mkxp.so`). It is source
plus build scripts only; it does not build, publish, or ship an APK.

## What the probe verifies

- **GLES2 drawing**: raw GLES2 shaders draw colored rectangles, a moving square,
  a diamond (triangles), a progress bar, and bitmap text from a small embedded
  5x7 font atlas. No SDL_ttf or external assets are needed.
- **Key and gamepad events**: `SDL_KEYDOWN/UP`, `SDL_CONTROLLERBUTTONDOWN/UP`,
  `SDL_CONTROLLERAXISMOTION`, controller add/remove. Counters and the last
  event are drawn on screen and logged with tag `mkxp-sdl2-probe`. D-pad,
  left stick, WASD/arrows move the square; Space/M/controller A toggles the
  test tone.
- **Self-generated audio**: the probe synthesizes a 440 Hz sine wave at the
  opened device rate (100 ms chunks = 44 whole cycles, so queued chunks loop
  seamlessly) and uses `SDL_QueueAudio`. It requests SDL's `android` audio
  driver first so `SDLAudioManager` in `org.libsdl.mkxp` is exercised through
  JNI; if that fails it falls back to SDL's default driver. The selected driver
  and tone state are shown on screen.
- **Pause/resume**: `SDL_HINT_ANDROID_BLOCK_ON_PAUSE=0` makes the probe loop
  observe `SDL_APP_WILLENTERBACKGROUND` / `SDL_APP_DIDENTERBACKGROUND` and
  `SDL_APP_WILLENTERFOREGROUND` / `SDL_APP_DIDENTERFOREGROUND`; it stops
  rendering while paused and logs pause/resume counters. SDL still pauses the
  Android audio device during background.
- **Surface recreation**: foreground transitions refresh the drawable size,
  `SDL_WINDOWEVENT_SIZE_CHANGED/RESIZED` updates the GL viewport, and
  `SDL_RENDER_DEVICE_RESET` rebuilds shaders, VBO, and font texture. Java-side
  `SDLSurface` logs `surfaceCreated()/surfaceChanged()/surfaceDestroyed()` under
  tag `SDL`.
- **Absolute-path load test (optional)**: an Intent string extra
  `mkxp.probe.libdir` makes the probe load `libSDL2_mkxp.so` and
  `libsdl2_probe.so` by absolute path from that directory instead of
  `ApplicationInfo.nativeLibraryDir`. This models the future runtime-pack
  extraction path. `libSDL2_mkxp.so` is loaded first so
  `libsdl2_probe.so`'s `DT_NEEDED: libSDL2_mkxp.so` resolves through the loaded
  SONAME.
- **Audio-driver override (optional)**: an Intent string extra
  `mkxp.probe.audio_driver` is passed to the native probe as
  `--audio-driver=<name>` (`android`, `openslES`, or `aaudio`).

## Layout

```
app/src/main/AndroidManifest.xml
app/src/main/java/org/tyranor/mkxp/probe/MkxpSdlProbeActivity.java
app/src/main/jni/CMakeLists.txt
app/src/main/jni/probe_main.c
build-probe-android.sh
```

The SDL2 Java backend classes come from the patched SDL2 2.28.1 source tree
(`android-project/app/src/main/java/org/libsdl/mkxp/*.java`), built by
`../sdl2/build-sdl2-android.sh`. Do not add an `org.libsdl.app` copy to the
probe.

## Build

In WSL/Linux, from the fork root:

```bash
export ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-$HOME/android-ndk-r30}"
export MKXP_SDL2_CACHE="${MKXP_SDL2_CACHE:-$PWD/build/sdl2-cache}"

bash android/sdl2/build-sdl2-android.sh
bash android/probe/build-probe-android.sh
```

The probe script runs CMake with the NDK toolchain for `arm64-v8a` API 26,
links against `libSDL2_mkxp.so`, and verifies `DT_NEEDED` contains
`libSDL2_mkxp.so`. It also compiles the Java backend + Activity with `javac`
when `javac` and `android.jar` are available. When the build host has no
`javac`, compile the Java classes with a JDK 17 (`-source 8 -target 8`) against
`android-36/android.jar` and pass `JAVAC` / `ANDROID_JAR`.

Outputs are under `$MKXP_SDL2_CACHE/out/`:

- `sdl2/arm64-v8a/libSDL2_mkxp.so`
- `probe/arm64-v8a/libsdl2_probe.so`
- `probe/java/` (when Java compilation ran)

## Avoiding duplicate SDL main startup (Java vs native)

There is exactly one owner of the `SDL_main` call:

1. **Java owns the single launch.** `org.libsdl.mkxp.SDLActivity.handleNativeState()`
   creates the `SDLMain` thread only when `mSDLThread == null`, the surface is
   ready, the activity is resumed, and it has focus. `SDLMain.run()` calls
   `nativeRunMain()` once. `nativeRunMain()` in `libSDL2_mkxp.so` dlopens the
   main library and resolves `SDL_main` with `dlsym` before invoking it once.
2. **Native SDL2 does not start the app.** `libSDL2_mkxp.so`'s `JNI_OnLoad`
   only calls `RegisterNatives` for the `org.libsdl.mkxp` Java classes. It does
   not call `SDL_main`, create a game loop, or spawn an app thread.
3. **The probe does not start the app either.** `probe_main.c` defines `main`
   with `SDL.h` included. On Android, SDL's `SDL_main.h` maps `main` to
   `SDL_main`, which is the symbol `nativeRunMain()` looks up. The probe library
   has no `JNI_OnLoad` and no constructor that calls `SDL_main`. Do not define
   `SDL_MAIN_HANDLED` in the app entry source, or `SDL_main` disappears and
   `dlsym` fails. A defensive one-shot guard in `SDL_main` logs and returns 2 if
   it is entered a second time.

The same rule applies to mkxp-z's future Android entry: expose `SDL_main` from
the main library, keep initialization in the SDL main thread, and let
`SDLActivity` be the only caller.

## Device verification checklist (pending real device/emulator)

No device run is claimed here; the build artifacts are compiled only. When a
local probe APK is assembled from the compiled classes and `.so` files, use:

```bash
# Launch (optional driver / absolute lib dir examples):
adb shell am start -n org.tyranor.mkxp.probe/.MkxpSdlProbeActivity
adb shell am start -n org.tyranor.mkxp.probe/.MkxpSdlProbeActivity --es mkxp.probe.audio_driver aaudio

# Clear logcat, then filter:
adb logcat -c
adb logcat -s mkxp-sdl2-probe SDL
```

Expected log lines include `SDL_main entered ... sdl=2.28.1`,
`GL renderer ready: <w>x<h>`, `audio subsystem initialized driver=android`,
`audio device opened ...`, `tone active driver=android queued=...`, and
`leaving main loop: ...`.

1. **GLES text and shapes**: screen shows title, backend/JNI lines, GLES2 size,
   audio/tone status, key/pad/axis counters, pause/resume/resize counters, last
   event, moving square, diamond, and progress bar.
2. **Keys**: `adb shell input keyevent KEYCODE_DPAD_RIGHT` (22) or a physical
   keyboard; logcat shows `key ...`, `KEYS` increments, `LAST` updates, square
   moves. `KEYCODE_SPACE` (62) toggles `TONE ON/MUTED`.
3. **Gamepad**: pair/connect a gamepad; logcat shows `controller opened ...`.
   Press A/D-pad/stick; `controller button ...` / `controller axis ...`,
   `PAD`/`AXIS` counters and `LAST` update; D-pad/left stick moves the square;
   A toggles the tone.
4. **Audio**: 440 Hz tone is audible; `tone active` logs appear; toggling mutes
   and unmutes. Optionally launch with `mkxp.probe.audio_driver=openslES` or
   `aaudio` and compare `AUDIO <driver>` on screen.
5. **Pause/resume**: press Home then return to the activity; logcat shows
   `SDL_APP_WILLENTERBACKGROUND`/`DIDENTERBACKGROUND`, then
   `SDL_APP_WILLENTERFOREGROUND`/`DIDENTERFOREGROUND context=present`, with
   `PAUSE`/`RESUME` counters incrementing and tone resuming.
6. **Surface recreation**: press Home/return, toggle screen off/on, or resize
   in split-screen. Logcat `SDL` lines show `surfaceDestroyed()` /
   `surfaceCreated()` / `surfaceChanged()`; probe lines show foreground events,
   `drawable size changed` when resized, and `SDL_RENDER_DEVICE_RESET` if the
   EGL context was lost. The probe rebuilds GL resources on reset and continues
   drawing; `RESET`/`RESIZE` counters reflect it.
7. **Absolute path load**: for a debuggable local build, copy both `.so` files
   into the app's private files directory (e.g. via `run-as`) and launch with
   `--es mkxp.probe.libdir /data/data/<pkg>/files/probe-libs`. Confirm the same
   behavior; this exercises `SDL.loadLibrary`/`getMainSharedObject` absolute
   path handling and `DT_NEEDED` SONAME resolution.

---

# Tyranor mkxp-z probe：原创夹具、MRI probe 与上游分析

本目录仅包含原创测试夹具、probe 脚本、生成/校验工具与上游分析文档；**不包含任何商业 RTP、字体、游戏脚本或社区 Android 移植代码**。

- 上游基线：`mkxp-z/mkxp-z@a8f9d9ee331034b7778d0f6c3a5603de8b87388f`（`dev`，2026-11-22）
- 分析文档：
  - [upstream-rgss-selection-and-preload.md](docs/upstream-rgss-selection-and-preload.md)：一套 MRI 下 RGSS1/2/3 选择、`preloadScript`/`postloadScript` 机制与宿主注意点
  - [ruby31-compat-and-preload-candidates.md](docs/ruby31-compat-and-preload-candidates.md)：Ruby 3.1 兼容风险与随包 `preloadScript` 候选依据

## 目录

```
android/probe/
├── mri_probe.rb                 # MRI 标准库/编码/序列化探针（可独立 Ruby 或 mkxp-z customScript）
├── docs/                        # 上游机制与 Ruby 3.1 兼容分析
├── tools/
│   ├── ruby_marshal.py          # Marshal 4.8 最小编码/解码器（夹具与无 Ruby 校验共用）
│   ├── build_rgss_fixtures.py   # 生成/校验 RGSS1/2/3 Scripts.* 与测试音 WAV
│   └── verify_fixtures.py       # 校验全部夹具结构与 Tyranor 扫描标记
└── fixtures/
    ├── rgss1/                   # RGSS1：Game.ini + Data/Scripts.rxdata + Audio/SE/probe_tone.wav + scripts/main.rb
    ├── rgss2/                   # RGSS2：Game.ini + Data/Scripts.rvdata + 同结构
    ├── rgss3/                   # RGSS3：Game.ini + Data/Scripts.rvdata2 + 同结构
    ├── mv/                      # MV 扫描/迁移夹具：www/index.html + www/js/rpg_core.js + www/data/System.json
    ├── mz/                      # MZ 扫描/迁移夹具：index.html + js/rmmz_core.js + data/System.json
    └── easyrpg/                 # EasyRPG 扫描/迁移夹具：根目录 RPG_RT.ldb + RPG_RT.lmt + RPG_RT.ini（占位）
```

## 1. RGSS1/2/3 原创夹具

三套夹具是**原创、可交互的最小 RGSS 工程**，用于 M0/M1 在 mkxp-z 上验证窗口、GLES 绘制、输入、测试音、版本分支与退出/重开；不依赖商业 RTP 或额外字体（mkxp-z 内嵌 Liberation 字体，默认字号/颜色由各 RGSS 版本初始化）。

| 夹具 | `Game.ini` `Scripts=` | 自动推断 `rgssVersion` | 默认画面 | 版本自检（脚本内） |
| --- | --- | --- | --- | --- |
| `fixtures/rgss1` | `Data/Scripts.rxdata` | 1（RPG Maker XP） | 640×480 | `RPG::Cache`/`RPG::Weather` 存在；无 `RPG::Area`/`RGSS_VERSION`；`Reset` 存在且无 `RGSSReset`；`Input::C` 为 Integer |
| `fixtures/rgss2` | `Data/Scripts.rvdata` | 2（RPG Maker VX） | 544×416 | `RPG::Area` 存在；无 `RPG::Cache`/`RPG::BaseItem::Feature`/`RPG::EquipItem`/`RGSS_VERSION`；`Reset` 存在；`Input::C` 为 Integer |
| `fixtures/rgss3` | `Data/Scripts.rvdata2` | 3（RPG Maker VX Ace） | 544×416 | `RGSS_VERSION == "3.0.1"`、`rgss_main` 存在、`RPG::BaseItem::Feature`/`RPG::Map::Encounter` 存在；无 `RPG::Area`/`Reset`；`RGSSReset` 存在；`Input::C == :C`；`$TEST` 为布尔 |

脚本行为（三套一致，仅版本自检/标题/配色/日志前缀不同）：

- 用 `Bitmap` + `Sprite` 绘制标题（`RGSS1/2/3 PROBE`）、Ruby/mkxp-z 版本、操作提示与实时状态（`x/y/color/frames/confirms`）。
- 方向键（`Input.press?`）移动方块；`C`/`Z`（`Input.trigger?(Input::C)`）切换颜色并播放 `Audio/SE/probe_tone.wav`；`B`/`Esc` 记录退出并结束脚本。
- 通过 `System.puts` 输出稳定里程碑（Android 上经 `Debug()` 写 logcat tag `mkxp`）：
  `RGSSn_PROBE version_check=ok ...`、`start`、`tone_play=ok`、`confirm ...`、`first_frame=ok`、`exit ...`。
- 测试音由 `tools/build_rgss_fixtures.py` 合成（880 Hz 正弦、0.30 s、22050 Hz、16-bit 单声道 WAV，约 13 KB），不来自任何外部素材。
- `scripts/main.rb` 是可读源码；`Data/Scripts.*` 是由它生成的 Marshal 4.8 脚本包（`[[1, "Main", zlib_deflate(source)]]`）。修改 `.rb` 后运行生成器刷新并 `--check`。

**运行方式**：在 mkxp-z 中把 `gameFolder` 指向对应夹具目录（或把夹具内容复制到工作目录），`execName` 保持默认 `Game`。若要同时验证 `preloadScript`，在受管 `mkxp.json` 中加入绝对路径的 `preloadScript`（`customScript` 模式不会执行 preloadScript，见分析文档）。夹具不写游戏目录；M1 覆盖层验收使用执行清单中的单独脚本。

## 2. MV / MZ / EasyRPG 最小夹具（扫描/迁移用途）

| 夹具 | 识别标记（与 Tyranor-Next 宿主扫描规则一致） | 说明 |
| --- | --- | --- |
| `fixtures/mv` | `www/index.html` + `www/js/rpg_core.js`（`hasIndex` + `hasRpgMvCore`）→ `RPG_MV` | 原创最小 HTML/Canvas 页面与核心占位 JS；`www/data/System.json`、`Game.rpgproject` 为原创最小 JSON。**不是完整可运行 RPG Maker MV 工程**（不含专有 `rpg_core.js` 及数据库），只用于扫描/迁移/路径布局验收（同时覆盖 `www/` 布局）。 |
| `fixtures/mz` | 根 `index.html` + `js/rmmz_core.js`（`hasIndex` + `hasRpgMzCore`）→ `RPG_MZ` | 同上，覆盖 MZ 根布局（`js/rmmz_core.js`、`data/System.json`、`game.rmmzproject`）；**不是完整 MZ 运行时工程**。 |
| `fixtures/easyrpg` | 根目录 `RPG_RT.ldb` + `RPG_RT.lmt` → `EASYRPG`（`internal.easyrpg`） | `RPG_RT.ldb`/`RPG_RT.lmt` 是**明确标注的占位文件**（内容以 `TYRANOR_EASYRPG_PROBE_PLACEHOLDER` 开头），`RPG_RT.ini` 提供标题；仅用于扫描/迁移/存档目录验收，**不可被 EasyRPG 实际加载**。完整 EasyRPG 运行验收需要另行提供合法的原创/开源工程。 |

三个 Web/EasyRPG 夹具的 `index.html`/`js` 可被浏览器打开显示原创 Canvas 画面与按键交互，但不会启动 RPG Maker 游戏逻辑；不得把它们当作 MV/MZ 引擎兼容性验收样本。

## 3. 生成与校验

```bash
# 从 fixtures/rgss{1,2,3}/scripts/main.rb 重新生成 Scripts.* 与 probe_tone.wav
python android/probe/tools/build_rgss_fixtures.py

# 只检查已提交文件是否与源脚本一致（不写入）
python android/probe/tools/build_rgss_fixtures.py --check

# 校验全部夹具：Marshal 4.8 结构、zlib 解压与源文件一致、WAV 参数、扫描标记
python android/probe/tools/verify_fixtures.py

# 单独自测 Marshal 编解码器
python android/probe/tools/ruby_marshal.py
```

`ruby_marshal.py` 仅实现夹具所需的 Marshal 4.8 子集（Array、Fixnum 负载、UTF-8 字符串带 `:E` ivar、二进制字符串、true/false/nil、Symbol）；其编码框架与 Ruby 3.1/3.3 `Marshal.dump` 对相同值逐字节一致，zlib 压缩流因 zlib 实现不同（如 Python zlib-ng 与 Ruby 系统 zlib）可能字节不同但可互相解压。已用 Ruby 3.3.8 验证 `Marshal.load` + `Zlib::Inflate.inflate` 与源脚本一致、用同一压缩字节重 dump 与提交文件逐字节一致。

## 4. MRI probe（`mri_probe.rb`）

用途：在 mkxp-z 的 MRI 或独立 MRI 上验证标准库、UTF-8/Shift_JIS 编码转换、Marshal+zlib 往返与序列化，并以稳定阶段码回报失败；**不输出源码、异常 message/backtrace 或 Marshal 内容**。

### 4.1 运行

- 独立 Ruby（逻辑验证）：`ruby android/probe/mri_probe.rb`；成功退出码 0，失败退出码 1。
- mkxp-z：在受管 `mkxp.json` 设置 `"customScript": "<绝对路径>/mri_probe.rb"`（`rgssVersion` 缺省会因 customScript 归 1，脚本不依赖 RGSS 绑定）。注意 `customScript` 模式不执行 `preloadScript`；`mriBindingInit` 已执行且 `$:` 被清空，仅保留 `rubyLoadpath` 或当前目录。Android 上 `System.puts` 输出到 logcat tag `mkxp`；mkxp-z 会把脚本内的 `SystemExit` 当正常退出处理，因此**失败时进程退出码仍可能是 0，宿主/probe harness 必须以 `TYRANOR_PROBE_RESULT` 行或日志为准**。

### 4.2 输出协议（稳定阶段码）

每行单行、字段为 `key=value`（值不含空格）：

```
TYRANOR_PROBE_INFO version=1 ruby=<ver> engine=<engine> platform=<platform> mkxp=yes|no mkxp_version=<ver|none> default_external=<enc> default_internal=<enc|nil> load_path_entries=<n>
TYRANOR_PROBE_INFO zlib=<Zlib::VERSION>
TYRANOR_PROBE_STAGE id=<STAGE> code=<CODE> result=ok
TYRANOR_PROBE_STAGE id=<STAGE> code=<CODE> result=error err=<WhitelistedExceptionClass>
TYRANOR_PROBE_RESULT status=ok code=OK stage=ALL checks=<passed>/<total>
TYRANOR_PROBE_RESULT status=error code=<CODE> stage=<STAGE> checks=<passed>/<total> err=<WhitelistedExceptionClass>
```

- 失败时只输出稳定的 `STAGE`/`CODE` 与白名单化的异常类名（正则 `\A[A-Z][A-Za-z0-9_:]*\z`，否则 `Exception`），不输出异常 message、backtrace、源码片段、Marshal 数据或路径。
- `TYRANOR_PROBE_SELFTEST=<STAGE>` 环境变量可在指定阶段注入受控失败，用于验证错误行格式（默认不设置，不影响正常检查）。

| 顺序 | 阶段 ID | 失败码 | 检查内容 |
| --- | --- | --- | --- |
| 1 | `S01_ZLIB_REQUIRE` | `E_ZLIB_REQUIRE` | `require 'zlib'`，`Zlib::Deflate.deflate` / `Zlib::Inflate.inflate` 可用 |
| 2 | `S02_ENCODING_DEFAULTS` | `E_ENCODING_DEFAULTS` | `Encoding.default_external == UTF-8`；mkxp-z 下要求 `default_internal == UTF-8`（独立 Ruby 允许 nil）；`__ENCODING__` 与 `"中文"`/`"日本語"` 字面量为 UTF-8、字节数 6/9、Unicode 转义一致 |
| 3 | `S03_TRANSCODE` | `E_TRANSCODE` | UTF-8 ↔ Shift_JIS（`日本語` 的 SJIS 字节 `93 FA 96 7B 8C EA`）与 UTF-16LE 往返 |
| 4 | `S04_MARSHAL_ROUNDTRIP` | `E_MARSHAL_ROUNDTRIP` | 方案要求的 `require 'zlib'; value = ['中文', '日本語', 42]; blob = Zlib::Deflate.deflate(Marshal.dump(value)); raise 'roundtrip' unless Marshal.load(Zlib::Inflate.inflate(blob)) == value`，另查 Marshal 4.8 头、inflate 字节一致、还原字符串编码/字节数/整数类型 |
| 5 | `S05_MARSHAL_TYPES` | `E_MARSHAL_TYPES` | nil/true/false、多边界整数（含 `2**40`）、Float、Symbol、UTF-8 字符串、嵌套 Array/Hash 往返与编码保持 |
| 6 | `S06_STRINGIO` | `E_STRINGIO` | `require 'stringio'`，UTF-8 写入/回绕/读取与二进制流 |
| 7 | `S07_DIGEST` | `E_DIGEST` | `require 'digest'` + `require 'digest/sha2'`，`Digest::SHA256.hexdigest("中文日本語42") == 7a21ce8ebfbc650ed6f01c4aed338c21df0d784db8aa7b77c34e75807f074bb5` |
| 8 | `S08_OBJSPACE` | `E_OBJSPACE` | `require 'objspace'`，`ObjectSpace._id2ref(obj.object_id).equal?(obj)`（`kgl2_wrap.rb` 依赖） |
| 9 | `S09_JSON` | `E_JSON` | `require 'json'`，UTF-8 内容的 `JSON.generate`/`parse` 往返（在 mkxp-z 中若 `rubyLoadpath` 未包含随包 `stdlib/`，纯 Ruby 的 `json.rb` 不可达，本阶段会失败并暴露该集成问题） |

### 4.3 与宿主错误阶段码的对应建议

脚本内失败已有稳定 `CODE`/`STAGE`；宿主/M0 平台层把更早的失败（Ruby 初始化、脚本包、preload、游戏脚本）映射为同等稳定的诊断码时，建议保持同一套词表并禁止携带原始脚本或异常正文：

| 阶段 | 建议宿主码 | 触发点（上游位置） |
| --- | --- | --- |
| Ruby 初始化/JIT 选项 | `E_RUBY_INIT` | `binding-mri.cpp:1225-1244` |
| `Game.ini`/脚本包缺失 | `E_SCRIPT_PACK_MISSING` | `binding-mri.cpp:959-970` |
| 脚本包 Marshal/IO 失败 | `E_SCRIPT_PACK_LOAD` | `binding-mri.cpp:974-980` |
| 脚本包结构/解压失败 | `E_SCRIPT_PACK_DECODE` | `binding-mri.cpp:982-1034` |
| preload 文件缺失 | `E_PRELOAD_SCRIPT_MISSING` | `runCustomScript` 的 `readFileSDL` 失败（`:851-855`，上游仅弹窗并继续） |
| preload 执行异常 | `E_PRELOAD_SCRIPT_EVAL` | `runRMXPScripts` 的 `$!` 检查（`:1047-1049`） |
| 游戏脚本异常 | `E_GAME_SCRIPT_EVAL` | `showExc`（`:1115-1180`） |
| probe 各阶段 | `E_ZLIB_REQUIRE` … `E_JSON` | `mri_probe.rb` |

本目录只定义/验证脚本级阶段码格式，未修改上游 `binding-mri.cpp`；宿主层接入时需按诊断日志规范只记录稳定码、阶段和会话归属。

## 5. 限制与未完成项

- 未在 Android arm64 / mkxp-z 随包 MRI 3.1.3 上实际运行夹具或 probe（本目录只做了 Ruby 3.3.8 x86_64 逻辑验证与 Python/Ruby 夹具校验）。
- MV/MZ/EasyRPG 夹具仅覆盖扫描/迁移路径与布局，不是完整运行时工程；EasyRPG 的 LDB/LMT 是占位文件，不能实际加载。
- 未修改上游源码；`preloadScript` 配置覆盖/安全边界与宿主白名单属于 Android 宿主实现，需在接入时处理。
- 商业游戏、商业字体、RTP、社区 Android 移植源码均未引入。
