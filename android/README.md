# mkxp-z Android 宿主契约（Tyranor Next）

> 宿主已接入独立 `org.libsdl.mkxp.SDLActivity`/`SDLSurface` 与 `libSDL2_mkxp.so`，
> 主库唯一入口为 `SDL_main`，宿主按顺序加载 `libSDL2_mkxp.so` 与 `libmkxp-z.so`；
> `nativeStart` 不再自建 worker。构建选项、依赖、产物清单与验证命令见
> [BUILD.md](BUILD.md)。

> 状态：**宿主/JNI 契约与 Android 交叉构建实现，设备验收待补**。  
> 固定上游基线：`mkxp-z/mkxp-z@a8f9d9ee331034b7778d0f6c3a5603de8b87388f`。  
> 许可证：上游 `COPYING`（GPL-2.0-or-later；若启用 OpenSSL 等特性则按 GPL-3.0-or-later 处理，沿用上游声明）。未复制任何社区 Android 移植源码或构建脚本。

## 1. 目录与职责

| 路径 | 职责 | 状态 |
| --- | --- | --- |
| `android/platform/mkxp_host_contract.{h,cpp}` | 纯 C++14 契约：启动参数校验、会话/状态机、首帧/错误/退出回调过滤 | 宿主机与 NDK 编译通过，JVM 等价测试通过 |
| `android/platform/mkxp_managed_config.{h,cpp}` | 受管配置严格白名单（基于上游 `json5pp`） | 宿主机与 NDK 编译通过，测试通过 |
| `android/platform/mkxp_engine_bridge.{h,cpp}` | 原生控制器：工作线程、控制通道、会话过滤、退出/销毁 | 宿主机与 NDK 编译通过，假引擎回归通过 |
| `android/platform/mkxp_jni.cpp` | `com.core.mkxp.NativeMkxp` JNI 实现 | NDK 编译通过（`-c`） |
| `android/platform/mkxp_engine_entry.cpp` | Android 原生入口：受管 `Config`、SDL/GL/音频初始化、保留上游 `EventThread::process` + `rgssThreadFun` 主循环 | 已参与真实 Android 交叉构建 |
| `android/host/java/com/core/mkxp/` | Tyranor-Next `com.core.mkxp` Java 宿主（`MkxpActivity`、`MkxpSessionGate`、`MkxpLaunchSpec`、`MkxpInputSink`、`NativeMkxp`） | 纯逻辑 JVM 测试通过；Activity 用宿主编译桩 + `android.jar` 通过 `javac` 类型检查 |
| `android/tests/`、`android/host/tests/` | 原生/JVM 回归、检查脚本、编译桩（仅静态检查用） | 见第 5 节 |
| `src/host_hooks.{h,cpp}` 及上游钩子 | 不可避免的最小上游修改 | 已随 Android 交叉构建编译 |

上游修改清单（`git diff` 可核对）：

- `src/host_hooks.{h,cpp}`：新增无依赖钩子层（桌面无 sink 时保持原行为）。
- `src/display/graphics.cpp`：`swapGLBufferImpl()` 在 `SDL_GL_SwapWindow` 成功之后通知真实游戏帧（`initGL` 的初始清屏不走此路径，不计首帧）。
- `src/eventthread.{h,cpp}`：新增 `requestPause/requestResume` 用户事件与 `pauseGameplay/resumeGameplay`（OpenAL 设备暂停 + `SyncPoint::haltThreads/resumeThreads`）；SDL Android 前后台事件复用同一路径；`REQUEST_MESSAGEBOX` 在安装了宿主 sink 时改走 `SdlMessageBox` 阻塞回调。
- `src/binding/binding-mri.cpp`：脚本加载/Ruby 初始化/运行时异常处上报稳定错误码（不携带脚本正文）；`System.launch` 与 `System.mount/unmount` 受宿主能力策略控制（Android 返回禁用）。
- `src/config.{h,cpp}`：新增 `Config::readManaged()`（只应用白名单选项，不读游戏目录 `mkxp.json` 或 `userConfPath`，强制宿主路径与安全开关）与 `fontRoots` 只读挂载；`copyObject` 接受 const 源。
- `src/sharedstate.cpp`：在 RTP 之后挂载受管 `fontRoots`（最低优先级，游戏自带字体优先）。
- `src/main.cpp`：仅将 `icon.png.xxd`/`setupWindowIcon`/桌面 `main()` 包在 `#if !defined(__ANDROID__)`；`rgssThreadFun`、`initGL` 保留供 Android 入口复用（构建须定义 `MKXPZ_INIT_GL_LATER`，与上游 Meson 一致）。
- `src/meson.build`：源列表加入 `host_hooks.cpp`。

## 2. 原生接口契约

### 2.1 LaunchRequest

`mkxp_host::LaunchRequest`（JNI `nativeCreate` 逐字段传入）：

| 字段 | 规则 |
| --- | --- |
| `sessionId` | 非空，≤128，仅 `[A-Za-z0-9._-]`；宿主每次启动生成 UUID；用于过滤旧会话回调 |
| `gameRoot` | 绝对、规范、非 `/`、存在且可读的目录；只读下层，绝不作为写入根 |
| `overlayRoot` | 绝对、规范、存在且可写的目录；不得等于/包含/位于 `gameRoot` 或 `runtimeRoot` 内 |
| `runtimeRoot` | 绝对、规范、存在且可读的目录；不得与 `gameRoot`/`overlayRoot` 互相包含 |
| `rtpRoots[]` | ≤16；绝对规范可读目录；不得位于 `gameRoot`/`overlayRoot` 内 |
| `fontRoots[]` | 同上，受管只读字体根 |
| `preloadScripts[]` | ≤16；必须位于 `runtimeRoot` 内的可读普通文件 |
| `rubyLoadpaths[]` | ≤16；必须位于 `runtimeRoot` 内的可读目录 |
| `rgssMode` | `1`/`2`/`3`（RGSS1/2/3）；拒绝 0 或其他 |
| `managedConfigJson` | ≤64 KiB；经白名单净化后的 JSON 对象 |
| `windowTitle` | ≤512 字节，拒绝 NUL/CR/LF/控制字符 |
| `width`/`height` | `0..8192`（0 表示使用配置默认/显示尺寸） |

原生与 Java `MkxpLaunchSpec` 双重校验；Java 侧用 `File.getCanonicalPath()` 解析并写回规范路径，拒绝 `content://` 等无可靠本地路径的 SAF URI。原生只做词法规范与目录/可读可写检查（不解析符号链接）；M1 覆盖层仍须按最终规范路径拒绝越界与链接逃出受管根。

### 2.2 受管配置白名单（`sanitizeManagedConfig`）

仅接受以下键，未知键、类型错误、越界值一律失败（fail closed）：

- 显示/图形：`winResizable`、`fixedAspectRatio`、`smoothScaling`(0..3)、`smoothScalingDown`(0..3)、`bitmapSmoothScaling`(0..3)、`bitmapSmoothScalingDown`(0..3)、`smoothScalingMipmaps`、`bicubicSharpness`(0..200)、`enableHires`、`textureScalingFactor`(1..8)、`framebufferScalingFactor`(1..8)、`atlasScalingFactor`(1..8)、`vsync`、`syncToRefreshrate`、`fixedFramerate`(0..240)、`frameSkip`、`defScreenW`/`defScreenH`(0..4096)、`integerScalingActive`、`integerScalingLastMile`、`maxTextureSize`(0..16384)、`subImageFix`、`enableBlitting`
- 字体：`fontSub[]`（≤64 项、每项 ≤128 字节、禁控制字符与 `/` `\`）、`fontScale`(0..4)、`fontKerning`、`fontHinting`(0..3)、`fontHeightReporting`(0..2)、`fontOutlineCrop`
- 音频：`SESourceCount`(1..64)、`BGMTrackCount`(1..16)、`midiChorus`、`midiReverb`
- 输入：`bindingNames`（仅 `a b c x y z l r`，值为 `[A-Za-z0-9_]{1,32}`）
- 其他：`debugMode`、`displayFPS`、`printFPS`、`useScriptNames`、`pathCache`、`JITEnable`、`JITVerboseLevel`(0..3)、`JITMaxCache`(0..100000)、`JITMinCalls`(0..10000000)、`YJITEnable`

明确拒绝（由宿主强制）：`gameFolder`、`dataPathOrg`、`dataPathApp`、`customScript`、`preloadScript`、`postloadScript`、`rubyLoadpath`、`RTP`、`patches`、`allowSymlinks`、`enableSettings`、`enableReset`、`execName`、`iconPath`、`windowTitle`、`rgssVersion`、`midiSoundFont`、`solidFonts`、`anyAltToggleFS`、`winConsole`、`dumpAtlas`、`fullscreen`、`renderer`。

`Config::readManaged()` 在应用白名单前后强制：`rgssVersion`、`gameFolder=gameRoot`、`execName="Game"`、`customDataPath=overlayRoot`（不调用 SDL pref path）、`enableSettings=false`、`enableReset=false`、`anyAltToggleFS=false`、`allowSymlinks=false`、`customScript=""`、`patches=[]`、`postloadScript=[]`、`midiSoundFont=""`、`iconPath=""`、`dumpAtlas=false`、`solidFonts=[]`；`preloadScript`/`rubyLoadpath`/`RTP` 只来自宿主校验后的 LaunchRequest；`fontRoots` 由 `SharedStatePrivate::init` 挂载为最低优先级只读搜索路径。`Config::read()` 桌面路径保持原有行为（仍读 `mkxp.json`/用户覆盖）。

### 2.3 安全边界（原型已落实与仍依赖 M0/M1 的部分）

已落实：

- 游戏目录只读定位：原生不读游戏目录 `mkxp.json`，不接受游戏目录提供的配置根；`customDataPath` 固定为 `overlayRoot`。
- 受管 RTP/字体/预加载脚本/Ruby loadpath 只能来自 `runtimeRoot` 或宿主传入的只读根，配置无法改写。
- `System.launch`（进程启动）与 `System.mount/unmount`（任意路径挂载）在 Android 宿主禁用（`allowProcessLaunch=false`、`allowMountPath=false`），脚本调用抛 Ruby 异常，不执行命令。
- 不向脚本传递任何账号/凭据接口；宿主契约与 JNI 日志只输出稳定错误码/阶段，不记录路径、脚本内容或异常正文。
- 受管配置白名单拒绝路径/脚本/原生扩展相关键；M0 构建须保持 `use_miniffi=false`（关闭 Win32API/MiniFFI 原生扩展，见第 9 节未验证项），不启用非必要网络/命令执行能力。

仍依赖后续阶段（不得宣称已隔离）：

- **M1 覆盖层**：Ruby `File`/`IO`/`Dir` 与 `save_data` 的写路径、删除标记、重命名事务、下层只读保护尚未接入本原型；当前入口只把 `gameRoot` 与 `overlayRoot` 交给配置/平台层。M1 落地前不能宣称“游戏写入不会落到原目录”。`keybindings` 文件直接写入 `customDataPath`（即 overlay 根），属于私有上层目录。
- Ruby 自身 `File`/`IO`/`load`/`require` 的绝对路径读取、进程内任意文件访问仍需 M1 文件适配约束；`System.mount` 禁用后，`fileSystem` 仍只挂载游戏根、归档、RTP、受管字体根。
- 同 UID 进程不是权限沙箱；只运行可信游戏。

### 2.4 JNI API（`com.core.mkxp.NativeMkxp` ↔ `mkxp_jni.cpp`）

| Java native 方法 | 语义 |
| --- | --- |
| `nativeCreate(sessionId, gameRoot, overlayRoot, runtimeRoot, rtp[], font[], preload[], loadpaths[], rgssMode, configJson, title, w, h)` | 校验/净化配置，建立 `SessionGate` + `EngineController`；返回 `MkxpErrorCode`（0=OK）；每进程只允许一次活动会话 |
| `nativeStart()` | 启动原生工作线程（`mkxp_android_run_engine`）；须先有当前 Surface |
| `nativeSetCallback(Callback)` | 设置/清除 Java 回调（全局引用）；方法签名缺失时清除异常并拒绝安装；销毁期间可并发替换，旧引用由本调用释放 |
| `nativeAttachSurface(Surface, generation, w, h)` | 用 `ANativeWindow_fromSurface` 绑定 Surface；`generation` 必须严格递增；旧 generation 的迟到首帧被过滤 |
| `nativeDetachSurface(generation)` | 解除当前 Surface 并释放 `ANativeWindow`；之后首帧回调因无 Surface 被丢弃 |
| `nativePause()` / `nativeResume()` | 转成 SDL 用户事件，事件线程执行音频暂停 + `SyncPoint::haltThreads()` / 恢复；未发布控制表时锁存待处理 |
| `nativeRequestExit()` | 请求 `SDL_QUIT`，事件循环退出后等待 RGSS 线程 ack（最多 10 s）；超时记 `ENGINE_STUCK` |
| `nativeDestroy()` | 标记会话销毁、请求退出、最多等待 5 s join；等待期间保持 callback global ref 有效以接收 `ENGINE_STUCK`/`EXIT_STUCK` 等回调，`destroy()` 返回后加锁释放并清空 callback（与并发 `nativeSetCallback` 串行化，不重复释放）；超时保留工作线程与 `SessionGate` 泄漏（宿主随后结束进程） |
| `nativeSendKey/Touch/MouseButton/MouseMove` | 向 SDL 事件队列注入事件，复用上游 `EventThread` 输入状态 |

`Callback` 回调（均在原生线程触发，Java 侧 `post` 到主线程再次过滤）：

- `onFirstFrame(sessionId, surfaceGeneration)`
- `onError(sessionId, surfaceGeneration, errorCode, stage)`
- `onExit(sessionId, surfaceGeneration, exitReason, exitCode)`
- `int onMessageBox(sessionId, title, message, flags)`：**同步阻塞原生线程**，宿主在 UI 线程用 `SdlMessageBox`（`KrDialogStyle`）显示；`onDestroy` 必须先 `SdlMessageBox.close()` 再 `nativeDestroy()`，解除等待并返回 `-1`。

错误码（`mkxp_host::ErrorCode` / `MkxpErrorCode` 数值一致）：

- `0 OK`；`1..16` 校验/宿主码：`INVALID_ARGUMENT`、`INVALID_SESSION`、`INVALID_GAME_ROOT`、`INVALID_OVERLAY_ROOT`、`INVALID_RUNTIME_ROOT`、`INVALID_RTP_ROOT`、`INVALID_FONT_ROOT`、`INVALID_PRELOAD_SCRIPT`、`INVALID_RUBY_LOADPATH`、`UNSUPPORTED_RGSS_MODE`、`INVALID_CONFIG`、`INVALID_WINDOW`、`SESSION_CONFLICT`、`ALREADY_STARTED`、`ENGINE_LIBRARY_UNAVAILABLE`、`HOST_STARTUP_TIMEOUT`（仅 Java 120 s 超时）
- `20..29` 引擎码：`ENGINE_SDL_INIT_FAILED`、`ENGINE_WINDOW_CREATE_FAILED`、`ENGINE_GL_INIT_FAILED`、`ENGINE_AUDIO_INIT_FAILED`、`ENGINE_RUBY_INIT_FAILED`、`ENGINE_SCRIPT_LOAD_FAILED`、`ENGINE_SCRIPT_RUNTIME_ERROR`、`ENGINE_NATIVE_RUNTIME_ERROR`、`ENGINE_STUCK`、`ENGINE_ABORTED`
- 退出原因：`0 NORMAL`、`1 USER_REQUESTED`、`2 SCRIPT_ERROR`、`3 STARTUP_FAILED`、`4 DESTROYED`、`5 STUCK`

### 2.5 回调过滤规则（原生 `SessionGate` 与 Java `MkxpSessionGate` 双重执行）

| 回调 | 会话 | Surface 代际 | 次数/状态 |
| --- | --- | --- | --- |
| `onFirstFrame` | 必须等于当前会话且未销毁 | 必须已附加 Surface 且 `generation == activeGeneration`（`0` 或旧代际丢弃） | 每会话最多接受一次；`pause/resume` 与 Surface 重建后不重新武装；`Failed/Exiting/Exited/Destroyed` 后拒绝 |
| `onError` | 必须等于当前会话且未销毁 | `generation != 0` 且当前有 Surface 时，必须等于 `activeGeneration`；`generation == 0` 的启动错误按会话接受 | 每会话只接受第一次（重复丢弃）；置 `Failed`，停止首帧计时；错误后仍接受一次退出回调 |
| `onExit` | 必须等于当前会话且未销毁 | 同上（`generation == 0` 或当前 Surface 代际；旧代际丢弃） | 每会话只接受一次；`Destroyed` 后全部丢弃 |
| `onMessageBox` | 当前会话、未销毁/未退出 | 不按代际过滤（模态框属于会话） | `canShowMessageBox`；`dispose/destroy` 后返回 `-1` |

`pause/resume` 不改变 `firstFrameDelivered` 与 120 s 剩余时间；`markDestroyed()` 立即令所有后续回调失效。

## 3. 原生入口与主循环（`mkxp_engine_entry.cpp`）

初始化顺序：解析净化配置 → `Config::readManaged()` → 安装 `host_hooks` sink → `SDL_Init`（游戏控制器/计时器/视频）→ `SDL_CreateWindow`（GLES、HIGHDPI）→ `EventThread::allocUserEvents` → `IMG_Init`/`TTF_Init`/`Sound_Init` → `alcOpenDevice` → `EventThread` → `RGSSThreadData`（GL 上下文由 `rgssThreadFun` 在 `MKXPZ_INIT_GL_LATER` 下创建，不重复建上下文）→ 投递窗口/尺寸/按键绑定消息 → 发布控制通道并消费锁存的 pause/exit/surface → `SDL_CreateThread(rgssThreadFun)` → `eventThread.process(rtData)`（上游主循环）→ 退出时置 `rqTerm`，最多等 10 s ack → `SDL_WaitThread` → 释放 GL/事件/音频/窗口 → 上报退出。

- **首帧**：只在 `Graphics::swapGLBufferImpl()` 成功 `SDL_GL_SwapWindow` 后经 `notifyFramePresented(window)` 上报；`initGL` 的初始清屏与 `repaintWait` 的静态重绘不计首帧。不读取像素，黑帧有效。Surface 未附加（generation=0）时丢弃。
- **错误**：`binding-mri.cpp` 在 Ruby 初始化失败、脚本包缺失/读取/解码失败、运行时异常处调用 `notifyScriptError`（只传稳定码与阶段，不传脚本正文/路径）；入口在 SDL/窗口/图片/字体/声音/音频初始化失败、RGSS 线程错误、脚本超时卡死处调用 `onError`；`SessionGate` 只放行第一次。
- **消息框**：上游 `REQUEST_MESSAGEBOX` 在安装 sink 时调用 `onMessageBox`，阻塞原生事件线程直到 Java `SdlMessageBox` 返回；`showMsg` 的脚本错误文本只进入用户可见弹窗，不进入诊断字段。
- **退出**：正常脚本结束/用户退出 → `EXIT_NORMAL`/`EXIT_USER_REQUESTED`；启动阶段错误 → `EXIT_STARTUP_FAILED`；首帧后脚本错误 → `EXIT_SCRIPT_ERROR`；RGSS 线程 10 s 未 ack → `ENGINE_STUCK` + `EXIT_STUCK`，之后入口不再返回（阻塞等待宿主进程终止，避免释放仍被 RGSS 线程引用的栈对象）。
- **暂停/恢复**：`requestPause/requestResume` 通过 SDL 用户事件进入事件线程，与 SDL Android 前后台事件共用 `pauseGameplay/resumeGameplay`；暂停期间事件线程仍处理 SDL_QUIT，退出流程会先 `resumeThreads()` 唤醒 RGSS 线程。
- **已知风险（未验证）**：若 RGSS 线程在首次到达同步点前（例如启动阶段脚本报错退出）收到暂停请求，`SyncPoint::haltThreads()` 可能一直等待 reply（上游既有同步点语义）。需在 M0 真机/故障注入验证；必要时在上游同步点增加超时/终止感知（原型未改该语义）。

**Surface/SDL 依赖（M0 阻塞项）**：`SDL_CreateWindow()` 在 Android 上依赖独立维护的 SDL2 官方 Android Java 后端（建议 `org.libsdl.mkxp` 命名空间）先把 Java Surface/EGL 表面交给 SDL；`nativeAttachSurface()` 只携带契约代际并更新 `ANativeWindow` 引用与 generation 原子量，**不直接创建 SDL EGL 表面**。宿主须保证旧 Surface 销毁/EGL 表面释放早于新代际 attach；真实绑定由 M0 的 SDL2 Android 后端适配完成。M0 若改为自定义 ANativeWindow 直连，可在 `mkxp_engine_entry.cpp` 的 `SDL_CreateWindow` 处接入该适配层，不需要改动契约与过滤逻辑。

## 4. Java 宿主原型（`com.core.mkxp`）

### 4.1 LaunchContract 输入（原型新增键，见 `MkxpLaunchExtras`）

复用现有键：`LaunchContract.LAUNCH_MODE`（值 `internal.mkxp`）、`PATH`/`GAME_PATH`（规范本地游戏目录）、`GAMES_TITLE`、`GAME_COVER_URI`、`STARTUP_APP_ICON`、主题色、`UI_LANGUAGE_TAG`、`ORIENTATION`、诊断三元组、`ROOT_URI` 与 `PLAYTIME_SESSION_*`。

新增（App 准备后传入，建议合并进 `LaunchContract`）：

| 键 | 类型 | 含义 |
| --- | --- | --- |
| `mkxpRgssMode` | int | 1/2/3，由扫描/受管元数据确定；冲突不猜测 |
| `mkxpOverlayRoot` | String | 每游戏稳定私有上层根（可写） |
| `mkxpRuntimeRoot` | String | 受管运行资源根（Ruby 标准库、shader、preload 脚本、字体等只读） |
| `mkxpRtpRoots` | String[] | 受管 RTP 根（按 RGSS 版本匹配；不含商业 RTP） |
| `mkxpFontRoots` | String[] | 受管字体根（随包/用户导入字体） |
| `mkxpPreloadScripts` | String[] | `runtimeRoot` 内受管预加载脚本 |
| `mkxpRubyLoadpaths` | String[] | `runtimeRoot` 内 Ruby loadpath |
| `mkxpManagedConfig` | String | 由 mkxp 设置页/单游戏覆盖生成的受管 JSON（白名单键） |

App 侧必须先完成：游戏目录规范化（拒绝无法映射本地路径的 SAF URI，返回类型化准备失败）、`NativeRuntimePack.ensure(context, "mkxp")`、覆盖层/元数据恢复、RTP/字体/运行资源就绪、`GamePlaytimeRepository` 会话参数。`assets/mkxp/` 独立资源包（含 Ruby 标准库/脚本/字体/清单）按版本校验、暂存、原子发布，不塞进 32 项分片的 Runtime Pack。

### 4.2 生命周期时序（`MkxpActivity`）

1. `onCreate`：`EngineHostDiagnostic.bind` → `EnginePlayerOrientation.lockOnCreate` → `super.onCreate` → 建 `SurfaceView` + `EngineStartupOverlay`（`attachTo(root)` 覆盖可绘制窗口）→ `SdlMessageBox` → 注册返回回调 → `OneShotPreDrawListener` 等首帧可绘制。
2. 首次可绘制 + `onResume`：`maybeStartEngine()` 校验 `internal.mkxp` 与 `MkxpLaunchSpec` → `NativeRuntimePack.libraryPath(this,"mkxp","libmkxp-z.so")` → `NativeMkxp.load(absPath)` → `nativeSetCallback` → `nativeCreate(...)`（失败按错误码 `overlay.fail(message, diagnostic)`）→ `EngineSessionRegistry.record(this,"mkxp",gameRoot)` → 安装 `InputRemapController` → 等 Surface 就绪后 `nativeAttachSurface(surface, generation, w, h)` + `nativeStart()` → 启动 250 ms 计时器。
3. `surfaceCreated/Changed/Destroyed`：generation 严格递增；`Changed` 重建代际并重新 `attachSurface`；`Destroyed` 先 `nativeDetachSurface(oldGen)` 再 `gate.detachSurface(oldGen)`；不重新显示/重播加载遮罩。
4. 首帧：原生 `onFirstFrame` → 主线程 `gate.onFirstFrame(sessionId, generation)` 接受后 `overlay.reveal()`；停计时器。黑帧有效（原生不读像素）。
5. 120 s 超时：计时器每 250 ms `gate.onClock(SystemClock.elapsedRealtimeNanos())`；仅当 `resumed && focused && modalCount==0 && 启动未完成` 累计，暂停/失焦/模态弹窗期间暂停计时，恢复后续算不重置；到 120 s 调 `failStartup(HOST_STARTUP_TIMEOUT)`。
6. `onPause`：`gate.setForeground(false)`、停计时器、`gate.pause()` + `nativePause()`、`inputSink.releaseAll()`、`remap.onPause()`；`onResume`：`gate.setForeground(true)`、`gate.resume()` + `nativeResume()`、`remap.onResume()`、续跑计时器；**不重播加载遮罩、不重新 reveal**。
7. 失败：`failStartup(code)` 置 `startupFailed`、停计时器、`overlay.fail(engine_return_and_retry, diagnostic)`（只记录一次）、通知游玩时长失败监听、`nativeRequestExit()`；失败面板可返回（返回键直接 `finish()`）；失败后 `onExit` 不再关闭 Activity。
8. 正常/运行时退出：`gate.onExit` 接受后停计时器；若仍在加载且未失败 → `failStartup(exitCode 或 ENGINE_NATIVE_RUNTIME_ERROR)`；若已 reveal → `finish()`。
9. `onDestroy`：`destroyed=true`、停计时器、移除 pre-draw/surface 回调、`overlay.dispose()`、`messageBox.close()`（先解除原生线程阻塞）、`nativeDestroy()`（join 最多 5 s；等待期间保留 callback 以接收 `ENGINE_STUCK`/`EXIT_STUCK`，返回后由 `nativeDestroy()` 释放并清空 callback，不再在调用前 `nativeSetCallback(null)`）、`gate.dispose()`、`remap.onDestroy()`、`EngineSessionRegistry.clear`、记录终止原因；`isFinishing()` 时按既有宿主协议结束 `:mkxp` 进程（避免残留 RGSS 线程/音频）。

### 4.3 弹窗、输入、诊断、游玩时长

- **弹窗**：`onMessageBox` 在原生线程调用 `SdlMessageBox.show(title, message, {3}, {0}, {"OK"}, false, -1)`（`KrDialogStyle`，Enter/Esc 均返回按钮 id 0，本地化 `engine_ok`）；`SdlMessageBox.show` 自己 `post` 到 UI 线程并阻塞原生线程。`onDestroy` 在 `nativeDestroy()` 前调用 `messageBox.close()`，保证等待线程解除且只回传一次。
- **输入**：`InputRemapController.Companion.install(this, gameContent, gameId, palette, MkxpInputSink(), false)`；`MkxpInputSink` 把 canonical 键/鼠标键转 SDL scancode/按钮经 `nativeSendKey/MouseButton` 注入 SDL 事件队列；`releaseAll` 在 `onPause/onDestroy` 释放全部按键。物理触摸/手柄由 M0 的 SDL Android 后端与 `InputRouter` 共同接入；滚轮在原型中忽略。
- **诊断**：宿主边界按错误码映射到拟新增的 `EngineHostDiagnostic.ENGINE_MKXP_*`（见第 5 节）并由 `overlay.fail(..., diagnostic)` 记录一次；运行时错误在 `overlay` 已揭开后由 `diagnostic.record(this)` 记录一次；只传错误码/阶段/终止原因，不传路径、脚本、异常正文或凭据；`EngineHostDiagnostic.recordAdmission` 处理 `singleInstance` 重复启动。
- **游玩时长**：依赖 App 的 `GamePlaytimeRuntime` 在 `Application.ActivityLifecycleCallbacks` 中识别 `com.core.mkxp.MkxpActivity`（对应 `EngineType.MKXP_Z`）并在 `onActivityCreated` 注册 `setStartupFailureListener { onPaused(activity) }`；`hasStartupFailed()` 供失败时不计时。Activity 保持 `singleInstance` 与原 Intent 的 `ROOT_URI`/`PLAYTIME_SESSION_*`。
- **Tyranor-Next 宿主待补（本目录外）**：
  1. `EngineHostDiagnostic` 增加：`ENGINE_MKXP_LAUNCH_INVALID`、`ENGINE_MKXP_LIBRARY_UNAVAILABLE`、`ENGINE_MKXP_NATIVE_INIT_FAILED`、`ENGINE_MKXP_RUBY_INIT_FAILED`、`ENGINE_MKXP_SCRIPT_LOAD_FAILED`、`ENGINE_MKXP_SCRIPT_RUNTIME_FAILED`、`ENGINE_MKXP_NATIVE_RUNTIME_FAILED`、`ENGINE_MKXP_FIRST_FRAME_TIMEOUT`。
  2. `EngineSessionRegistry.HOST_MKXP = "mkxp"`（并纳入 `isHostAlive` 白名单）。
  3. `NativeRuntimePack.PACK_MKXP = "mkxp"` 与 `app/build.gradle.kts` 的 `bundledEngineRuntimePacks` 对齐；`libmkxp-z.so` 由 `NativeRuntimePack.libraryPath` 返回绝对路径。
  4. `GamePlaytimeRuntime.hostIdentity` 增加 `MkxpActivity` → `EngineType.MKXP_Z`（失败时排除）与失败监听；`GamePlaytimeRepository.supportedEngines` 纳入 `MKXP_Z`（M2）。
  5. `LaunchContract` 合并 `MkxpLaunchExtras` 键（或直接引用常量）。
  6. `engine/src/main/AndroidManifest.xml` 增加 `com.core.mkxp.MkxpActivity`：`exported=false`、`process=":mkxp"`、`launchMode="singleInstance"`、`taskAffinity="com.core.Mkxp"`、`screenOrientation="sensorLandscape"`、`configChanges` 与既有宿主一致、黑色全屏主题（可新增 `Theme.Mkxp` 或复用既有宿主主题）、`PROPERTY_COMPAT_ALLOW_RESTRICTED_RESIZABILITY=true`；`:mkxp` 进程在主 App 中已按同 UID 运行。
  7. 新增三语言文案（若需具体错误提示）与 `NativeRuntimePack` 分片；本原型复用 `engine_launch_failed`/`engine_return_and_retry`/`engine_fb_back_again_to_exit` 既有文案，无新增硬编码文案。

## 5. 构建与静态检查

参考环境：Linux/WSL（g++、JDK 17+ `--release 17`）、Android SDK（`android-37.2`/`android-36`）、NDK `30.0.16248370`。完整交叉构建说明见 [BUILD.md](BUILD.md)。

实际执行并通过的命令：

```bash
# WSL/Linux：宿主 g++ 回归 + NDK arm64 API 26 编译检查 + 入口桩语法检查
bash android/tests/run_native_checks.sh
# 结果：
# mkxp_host_contract_test: all checks passed
# mkxp_jni_callback_test: OK
# mkxp_engine_bridge_test: all checks passed
# NDK compile-only: OK (arm64-v8a API 26 objects in build/host-checks)
# engine entry syntax-only: OK

# Linux/WSL 或 Windows Git Bash（JDK + android.jar）：纯 Java 逻辑回归 + Activity 桩编译
bash android/host/tests/run_java_checks.sh
# 结果：
# MkxpHostLogicTest: all checks passed
# Java compile-only check: OK
```

说明：

- NDK 检查只对 `mkxp_host_contract.cpp`、`mkxp_managed_config.cpp`、`src/host_hooks.cpp`、`mkxp_engine_bridge.cpp`、`mkxp_jni.cpp` 做了 `-c` 编译（生成 aarch64 ELF `.o`），未链接、未打包 `.so`。
- `mkxp_jni_callback_test` 使用 `android/tests/stub_jni/` 最小 JNI 桩在 host 上验证 `nativeDestroy()` 等待期间保留 callback global ref、并发 `nativeSetCallback()` 替换及返回后释放/清空的顺序；它不能替代 Android 真机 JNI 验证。
- `mkxp_engine_entry.cpp` 仅用 `android/tests/stub_sdl/` 的**编译桩**做 `-fsyntax-only`；这些桩不是产品头文件，不能证明 SDL2/OpenAL/上游 API 的真实链接与运行时行为。
- `MkxpActivity.java` 仅用 `android/host/tests/compile_stubs/` 的宿主桩 + `android.jar` 做 `javac` 类型检查；桩中已声明 Tyranor-Next 宿主待补的 `EngineHostDiagnostic.ENGINE_MKXP_*` 等符号，不代表宿主仓库现有代码可直接编译。
- `android/build-android.sh` 与 `android/collect-artifacts.sh` 可完成完整 Android 交叉构建与 ELF 校验，详见 [BUILD.md](BUILD.md)。

## 6. 未验证项 / 阻塞

1. **M0 交叉构建与链接**：NDK 30 + Meson Android cross file、SDL2 官方 Android 后端（独立 `org.libsdl.mkxp` Java 命名空间/SONAME/JNI 注册）、MRI Ruby 3.1、OpenAL、SDL2_image/ttf/sound、pixman/FreeType/zlib/libiconv/PhysFS/uchardet/Ogg/Vorbis/Theora 等依赖尚未就绪；`libmkxp-z.so` 未产出。
2. **SDL Android 表面绑定**：`SDL_CreateWindow` 需要 M0 Java 后端先发布 Surface；`nativeAttachSurface` 的 generation 与 EGL 表面重建时序需真机验证（旧代际首帧丢弃、Surface 重建后不重播遮罩）。
3. **M1 覆盖层**：游戏目录只读+每游戏覆盖层、Ruby `File`/`IO`/`Dir`/`save_data` 统一解析、删除标记/事务/空间不足/中断恢复均未实现；当前不能宣称写入隔离完成。
4. **上游修改未编译**：`Config::readManaged`、`EventThread` 暂停/恢复/消息框钩子、`binding-mri` 错误码钩子、`graphics` 首帧钩子未经过真实编译与运行；需在 M0 构建中逐一验证，尤其 `copyObject` const 化与 `Config` 重排是否保持桌面行为。
5. **暂停/恢复边界**：启动阶段 RGSS 线程尚未到达同步点时暂停可能阻塞 `haltThreads`（上游既有语义，未改）；暂停期间退出、消息框阻塞期间退出、`onDestroy` 5 s join 超时泄漏、`System.exit` 与卡死脚本（`EXIT_STUCK` 阻塞等待进程终止）均需故障注入测试。
6. **消息框**：`onMessageBox` 同步 JNI 回调到 `SdlMessageBox` 的线程/生命周期（Activity 销毁时 `close()` 解除等待、只回传一次、Enter/Esc 映射）需真机与 JVM 注入验证；当前只验证了原生 bridge 假引擎与 Java 逻辑门。
7. **输入**：`MkxpInputSink` 的 Android KeyCode→SDL scancode 映射、虚拟按键/手柄/物理触摸/鼠标坐标、`releaseAll`、与 SDL Android 后端物理事件是否重复注入均未在设备验证；滚轮忽略。
8. **诊断与游玩时长**：`EngineHostDiagnostic.ENGINE_MKXP_*`、`GamePlaytimeRuntime`、`EngineSessionRegistry`、`NativeRuntimePack` 尚未合并进 Tyranor-Next 宿主；`MkxpActivity` 未在宿主工程编译/运行。
9. **安全能力**：`use_miniffi=false`、OpenSSL/HTTP 取舍、Ruby 标准库裁剪、Android 系统 `chroot`/同 UID 文件访问边界需在 M0 构建选项与设备上核实；当前只落实了配置白名单、宿主路径强制与 `System.launch/mount` 禁用。
10. **设备验收**：无 arm64 真机/模拟器上的 RGSS1/2/3 原创工程首帧、输入、音频、字体/RTP、存读档、重启、前后台、Surface 重建、关闭系统动画、低内存/杀进程证据；不得把本原型静态检查或合成夹具当作游戏兼容性验收。
