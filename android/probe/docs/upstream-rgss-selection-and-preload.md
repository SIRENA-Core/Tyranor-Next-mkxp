# 上游 mkxp-z 的 RGSS1/2/3 选择与 preloadScript 机制

基线：`mkxp-z/mkxp-z@a8f9d9ee331034b7778d0f6c3a5603de8b87388f`（`dev`，2026-11-22）。
以下行号均相对该基线源码，供 M0/M1 集成时复核；结论只描述上游实际行为，不代替 Android 宿主设计。

## 1. 一套 MRI，三种 RGSS 接口模式

- 依赖只有一套 MRI：`meson_options.txt:1` 默认 `mri_version=3.1`；`subprojects/ruby-3.1.wrap` 固定 Ruby `3.1.3` tarball 与补丁列表。`subprojects/packagefiles/ruby-3.1/meson.build:57-64` 以
  `--disable-shared --disable-install-doc --with-out-ext=openssl,readline,dbm,gdbm --with-static-linked-ext --disable-rubygems --without-gmp` 配置 Ruby；静态扩展与 `libruby-static.a` 直接链入可执行文件（同文件 `link_args` 中的 `ext/*.a` 列表）。
- 上游对 Ruby 3.1.3 有自有补丁（`subprojects/packagefiles/ruby-3.1-mkxp-z-patches.patch`）：放宽 `class.c` 的 superclass mismatch 检查、关闭 `vm_eval.c` 的 public/private 可见性检查（`call_anyway` 相关改动）、恢复 `sprintf.c` 旧行为等，目的是兼容老 RGSS 脚本；Android 构建沿用这套 Ruby 3.1.3 与补丁，不另换 Ruby。
- `meson.build:221-234` 安装 `scripts/`，并把 Ruby 构建产物 `dist/lib/ruby/3.1.0` 安装为随包 `stdlib/` 目录（桌面版随可执行文件安装；Android 需由宿主/打包层自行准备等价的只读运行资产）。

### 1.1 `rgssVersion` 的确定顺序

1. `Config` 默认 `rgssVersion = 0`（`src/config.cpp:130`）。
2. 读取当前目录的 `mkxp.json` 后先解析 `gameFolder`、`rgssVersion`、`defScreenW/H`（`src/config.cpp:234-255`）。若 `gameFolder` 非空会 `chdir` 到该目录（`src/config.cpp:258-260`）。
3. `readGameINI()`（`src/config.cpp:376-455`）：
   - 若配置了 `customScript`：跳过 `Game.ini`，`game.title = customScript`；`rgssVersion == 0` 时强制为 1（`src/config.cpp:377-385`）。probe 脚本走 `customScript` 时处于 RGSS1 模式，仍会执行完整的 `mriBindingInit()`（含 RGSS1 绑定与 `module_rpg1.rb`）。
   - 否则读取 `<execName>.ini`（默认 `Game.ini`，`execName` 默认 `"Game"`，`src/config.cpp:176,388`），只取 `[Game]` 下的 `Title` 与 `Scripts`，并把 `Scripts` 中的 `\` 统一成 `/`（`src/config.cpp:397-400`）。
   - `Title` 先做编码探测/转换，失败或为空时回退 `"mkxp-z"`（`src/config.cpp:413-423`）。
   - `dataPathOrg` 为空默认 `"."`，`dataPathApp` 为空默认 `game.title`；`customDataPath = prefPath(dataPathOrg, dataPathApp)`（`src/config.cpp:425-430`）。
   - `rgssVersion == 0` 时仅按 `Scripts` 路径**扩展名**猜测：`.rvdata2` → 3，`.rvdata` → 2，其余（含 `.rxdata`、缺失）→ 1（`src/config.cpp:432-450`）。
   - 默认分辨率：RGSS1 为 640×480，RGSS2/3 为 544×416（`src/config.cpp:361-367`）。
4. 之后合并 `customDataPath/mkxp.json`（用户配置）到 `optsJ`（`src/config.cpp:266-268`），再解析其余选项（`src/config.cpp:272-343`）。注意 `rgssVersion` 的 `SET_OPT` 在合并之前（`src/config.cpp:254`），之后没有重新解析，所以用户配置里的 `rgssVersion` 不会生效；但 `preloadScript`/`postloadScript`/`customScript`/`RTP`/`patches`/`rubyLoadpath`/`dataPath*` 等是在合并之后才 `fillStringVec`/解析（`src/config.cpp:318-331`），**会被用户配置覆盖**。
5. `rgssVersion` 被 clamp 到 0..3（`src/config.cpp:345`）；主进程 `assert(conf.rgssVersion >= 1 && conf.rgssVersion <= 3)` 并打印 `RGSS version N (RPG Maker XP/VX/VX Ace)`（`src/main.cpp:566-567`）。随后 `rgssThreadFun` 在独立线程执行 `scriptBinding->execute()`（`src/main.cpp:173,708`）。

### 1.2 同一 MRI 下按 `rgssVer` 分支的绑定

`SharedState::rgssVersion` 在初始化时取自配置（`src/sharedstate.cpp:187`）。`binding/binding-mri.cpp:164-292` 的 `mriBindingInit()` 按 `rgssVer` 初始化：

| 项目 | RGSS1 | RGSS2 | RGSS3 | 源码位置 |
| --- | --- | --- | --- | --- |
| Window/Tilemap 绑定 | `windowBindingInit` + `tilemapBindingInit` | `windowVXBindingInit` + `tilemapVXBindingInit` | 同 RGSS2 | `binding-mri.cpp:173-179` |
| Kernel 调试/消息接口 | `print`/`p`（弹窗实现）、`caller` 包装 | 同 RGSS1 | `rgss_main`/`rgss_stop`、`msgbox`/`msgbox_p` | `binding-mri.cpp:197-212` |
| `RGSS_VERSION` | 未定义 | 未定义 | `"3.0.1"` | `binding-mri.cpp:204` |
| 内嵌 `module_rpgN` | `module_rpg1` | `module_rpg2` | `module_rpg3` | `binding-mri.cpp:214-220` |
| 全局调试开关 | `$DEBUG` | `$TEST` | `$TEST` | `binding-mri.cpp:275-279` |
| 异常类名 | `Reset` | `Reset` | `RGSSReset` | `binding-util.cpp:46` |
| `Input::XYZ` 常量 | Integer | Integer | Symbol（同时保留内部码表） | `binding/input-binding.cpp:624-646` |
| `Bitmap#draw_text` 字符串参数 | `rb_get_args("z")` 要求 String | 允许 `to_s` 转换 | 同 RGSS2 | `binding/bitmap-binding.cpp:275-310` |
| Font 属性 | 无 shadow/outline | shadow 存在，无 outline | shadow + outline | `binding/font-binding.cpp:283-307` |
| 默认字体族/字号 | Arial | UmePlus Gothic / MS Gothic / Courier New，20，shadow | VL Gothic，24，outline | `src/display/font.cpp:953-980` |
| 加密归档扩展名 | `.rgssad` | `.rgss2a` | `.rgss3a` | `src/sharedstate.cpp:50-58` |
| 脚本段错误名格式 | `Section%03ld` | `Section%03ld` | `{%04ld}` | `binding-mri.cpp:955` |

内嵌的 `module_rpg1.rb`/`module_rpg2.rb`/`module_rpg3.rb` 以十六进制数组保存在 `binding/module_rpg{1,2,3}.rb.xxd`，编译进二进制后由 `rb_eval_string` 在绑定初始化时执行；仓库没有独立的 `scripts/module_rpg*.rb` 文件。其差异也可作为版本自检依据：

- RGSS1：`RPG::Cache`、`RPG::Weather`、`RPG::Sprite < ::Sprite`；无 `RPG::Area`。
- RGSS2：`RPG::Area`、`RPG::BaseItem`、`RPG::BGM/BGS/ME/SE`；无 `RPG::BaseItem::Feature`、无 `RPG::EquipItem`。
- RGSS3：`RPG::Map::Encounter`、`RPG::BaseItem::Feature`、`RPG::EquipItem`；`RPG::Area` 不存在。

默认字体来自内嵌资源 `assets/liberation.ttf`（`cjk_fallback_font=true` 时改为 `wqymicrohei.ttf`，`src/display/font.cpp:49-59`、`assets/meson.build`），所以原创夹具用 ASCII 文字即可不依赖 RTP/字体文件渲染；CJK 字形回退是另一个需要单独验收的选项。

### 1.3 脚本包（Scripts.rxdata / .rvdata / .rvdata2）的读取与执行

`runRMXPScripts()`（`binding/binding-mri.cpp:957-1113`）：

1. `conf.game.scripts` 为空或引擎文件系统 `exists()` 失败时弹窗并返回（`:959-970`）。
2. `kernelLoadDataInt(scriptPack, false, false)`（`binding/filesystem-binding.cpp:155-185`）：通过 `FileInt`（PhysFS 打开，支持游戏目录/RTP/归档）读整个文件，再 `Marshal.load`；`FileIntBindingInit` 还重载了 `Marshal.load`，用 `stringForceUTF8` 把 ASCII-8BIT 字符串标成 UTF-8（`binding/filesystem-binding.cpp:280-298`）。
3. 结果必须是 Ruby Array（`binding-mri.cpp:982-986`），随后赋给 `$RGSS_SCRIPTS`（`:988`）。
4. 对每个脚本项（数组）：`script[1]` 为显示名，`script[2]` 为 zlib 压缩后的源码字节；`uncompress()` 解压到从 0x1000 开始按需翻倍的缓冲区，成功后写回 `script[3]` 为 UTF-8 字符串（`:1000-1035`）。解压失败会弹窗并 `break`，但仍会继续走 preload 循环。
5. **执行 preloadScript**（`:1038-1048`），详见下一节。
6. 若 preload 阶段留下 `$!`（`rb_gv_get("$!") != Qnil`）则直接返回，不执行游戏脚本（`:1047-1049`）。
7. 循环执行每个脚本的 `script[3]`：`evalString(string, filename, &state)`；`useScriptNames` 默认 true 时文件名格式 `%03ld:<name>`，否则 `Section%03ld`/`{%04ld}`（`:1050-1103`）。遇到 `Reset`/`RGSSReset` 异常会走 reset 流程并重跑脚本循环（`:1104-1112`）。
8. 最终异常由 `showExc()` 格式化为 `Script '<name>' line <n>: <Class> occurred.\n\n<message>` 并弹窗（`:1115-1180`），不打印脚本源码；但异常 message 与 backtrace 会进入弹窗/日志，Android 宿主需要按自身诊断规范做结构化转换，不能把整段脚本或原始消息直接写日志。

**夹具数据格式结论**：`Scripts.*` 是 Marshal 4.8 的 Array，每项 `[id, name, zlib_deflate(source_bytes)]`（可带第 4 项，mkxp-z 运行时会写 `script[3]`）。`Game.ini` 的 `Scripts=` 扩展名决定 `rgssVersion`（`.rxdata`→1，`.rvdata`→2，`.rvdata2`→3），所以三套夹具只需同一格式的脚本包和对应 `Game.ini`。本仓库 `android/probe/tools/build_rgss_fixtures.py` 与 `ruby_marshal.py` 即按此生成并校验。

## 2. `preloadScript` / `postloadScript` 机制

### 2.1 配置与路径

- `mkxp.json` 中 `preloadScript`（默认空数组，`src/config.cpp:185`）与 `postloadScript`（`:186`）由 `fillStringVec` 读取：接受单个字符串或字符串数组（`src/config.cpp:40-54,318-319`）。示例见 `mkxp.json:353-366`，默认注释掉，**不会自动启用**。
- `runCustomScript(filename)`（`binding/binding-mri.cpp:848-858`）：
  - 用 `readFileSDL` 读文件；其底层 `RWFromFile`（`src/util/sdl-util.h:70-90`）先尝试 `fopen` 真实文件系统，失败后才回退 `SDL_RWFromFile`（Android 上可回退 APK assets）。
  - 以 UTF-8 字符串 + 文件名为参数执行 `eval`（`evalString`，`binding-mri.cpp:838-845`）；文件名用于 backtrace。
  - 读不到文件时 `showMsg("Unable to open '<path>'")` 并返回；**不会设置 `$!`，后续 preload/游戏脚本继续执行**。
  - 脚本抛异常时 `rb_protect` 捕获（`state` 传 NULL；Ruby 3.1 `rb_protect` 允许 NULL，`eval.c:958-976`），异常保留在 `$!`/`rb_errinfo()`；`runRMXPScripts` 在 preload 循环后检查 `$!` 并中止游戏脚本，最终由 `mriBindingExecute` 走 `showExc` 弹窗（`binding-mri.cpp:1303-1309`）。因此 **preload 脚本失败会阻止整个游戏脚本执行**，且是弹窗错误而不是静默跳过。
- 路径相对进程当前目录（`gameFolder` 或默认游戏根目录）；绝对路径同样可用（`fopen`/SDL_RWFromFile 直接打开）。Android 宿主应传入运行时只读目录下的绝对路径，避免受游戏目录内容影响。

### 2.2 执行时机与版本边界

- `preloadScript`：在 `runRMXPScripts` 内、脚本包解压完成后、**任何游戏脚本执行之前**运行（`binding-mri.cpp:1038-1045`）。对 RGSS1/2/3 都生效；此时 `mriBindingInit()` 已完成，即 `module_rpgN`、`System`、`CFG`、`Graphics`/`Input`/`Audio` 绑定、`$DEBUG`/`$TEST`、`RGSS_VERSION` 等都已就绪，但游戏脚本尚未定义任何常量/类。这是唯一适合跨 RGSS1/2/3 注入兼容层的入口。
- `customScript` 模式**不执行** `preloadScript`：`mriBindingExecute` 在 `customScript` 非空时直接 `runCustomScript(customScript)`，否则才 `runRMXPScripts`（`binding-mri.cpp:1297-1301`）。因此 probe 脚本若走 `customScript`，不会触发 preloadScript；若需要同时验证 preload 机制，应把 probe 作为脚本包或另用 preloadScript 配合普通游戏工程。
- `postloadScript`：只在 `mriRgssMain()` 开头执行（`binding-mri.cpp:860-870`），而 `mriRgssMain` 只注册给 RGSS3 的 `rgss_main`（`:197-199`）。RGSS1/2 没有 `rgss_main`，RGSS3 游戏若不调用 `rgss_main` 也不会执行 postloadScript。因此**不能用 postloadScript 做通用兼容**。

### 2.3 加载路径与安全边界（宿主必须处理）

- `mriBindingExecute()` 在 `ruby_options` 后清空 `$:`，只加入 `rubyLoadpath` 配置或当前目录（`binding-mri.cpp:1273-1289`）；`mkxp.json:456-468` 明确说明“独立分发时不预置 load path，建议把所需扩展静态链接”。Ruby 静态扩展由 `Init_ext()` 在 `ruby_options` 阶段注册（Ruby 3.1 `ruby.c:1652`），`require 'zlib'`、`require 'stringio'`、`require 'objspace'`、`require 'digest/sha2'` 等静态扩展可解析；**纯 Ruby 标准库文件（如 `json.rb`、`digest.rb`）不在 `$:` 中时 `require 'json'` 会失败**，除非宿主把随包 `stdlib/` 目录写进受管配置的 `rubyLoadpath`。`android/probe/mri_probe.rb` 的 `S09_JSON`/`S07_DIGEST` 阶段会把这一点暴露为稳定阶段码。
- 配置合并顺序带来安全注意点：
  - 基础配置是当前目录的 `mkxp.json`；若宿主把游戏目录作为 CWD，游戏自带 `mkxp.json` 会被上游自动读取，可设置 `preloadScript`/`customScript`/`gameFolder` 等。
  - 用户配置位于 `prefPath(dataPathOrg, dataPathApp)/mkxp.json`，而 `dataPathApp` 缺省取 `Game.ini` 的 `Title`（游戏可控）；该文件在合并后可覆盖 `preloadScript`/`postloadScript`/`customScript`/`rubyLoadpath`/`RTP` 等。
  - 上游没有配置白名单。Android 宿主按方案“只传白名单配置”时，必须控制 CWD/`dataPathOrg`/`dataPathApp`，并避免或限制游戏目录/偏好目录中的 `mkxp.json` 覆盖受管 `preloadScript` 与 `rubyLoadpath`（属于 M0/M1 宿主层工作，本目录只记录上游行为，未改上游代码）。

## 3. 给 M0/M1 的落地建议

1. `rgssVersion` 仍以工程证据为准（`Game.ini` 的 `Scripts` 扩展名/受管元数据）；冲突时按方案不写回猜测。可在宿主受管配置里显式设置 `rgssVersion`（1/2/3）以避免游戏改动 `Game.ini` 影响模式。
2. 三套原创夹具可直接作为 M0 的 `rgss1/2/3` 输入；`Game.ini` 的 `Scripts` 扩展名就是模式选择器。若要验证 `preloadScript` 机制，可在受管 `mkxp.json` 里加入 `preloadScript: ["<runtime>/scripts/preload/..."]` 并用一个记录 `preloaded=yes` 的探针脚本观察。
3. 随包 `preloadScript` 候选与 Ruby 3.1 兼容依据见 `ruby31-compat-and-preload-candidates.md`；Android 宿主应把 `stdlib` 目录加入受管 `rubyLoadpath`，否则只含纯 Ruby 文件的标准库（`json` 等）不可 `require`。
