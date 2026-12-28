# 上游 RGSS 兼容脚本的 Ruby 3.1 兼容风险与 preloadScript 候选

基线：`mkxp-z/mkxp-z@a8f9d9ee331034b7778d0f6c3a5603de8b87388f`，随包 MRI 固定为 `3.1.3`（`subprojects/ruby-3.1.wrap`、`meson_options.txt:1`）。
本文件只列**有源码依据**的风险与候选，不新增臆测补丁；`android/probe/scripts` 之外的上游脚本未做修改。

## 1. 上游随附的兼容脚本（`scripts/preload/`）

上游只提供四个 preload 脚本，默认均未启用（`mkxp.json:353-357` 只是注释示例）：

| 文件 | 作用 | Ruby 3.1 风险/依据 | 结论 |
| --- | --- | --- | --- |
| `scripts/preload/ruby_classic_wrap.rb` | 恢复 RPG Maker 旧 Ruby 常用名称：`Hash#index`、`Object#TRUE/FALSE/NIL`、`Object#id`/`#type`、`NilClass#id`/`TrueClass#id`、`BasicObject#initialize(*args)` | 逐项核对 Ruby 3.1.3 源码：`Hash#index` 不存在（`hash.c` 无 `"index"` 定义）；`Object#TRUE/FALSE/NIL` 无定义（全树无 `rb_define_const(..., "TRUE"/"FALSE"/"NIL")`）；`Object#id`/`#type` 无定义（`object.c` 无对应 method/alias）；`BasicObject#initialize` 为 0 参私有方法（`object.c:4370`），故 `arity == 0` 分支会执行。脚本用 `unless method_defined?`/`unless const_defined?` 保护，不覆盖已存在定义。 | **推荐作为基础 preload**（覆盖 RGSS1/2/3 通用旧名兼容）。需在目标 MRI 3.1.3 上实测一次（见 §4）。 |
| `scripts/preload/mkxp_wrap.rb` | 为 Ancurio 版 mkxp 名称提供兼容：`MKXP.data_directory/puts/raw_key_states/mouse_in_window` → `System`/`Input` | 仅定义模块方法，依赖 `System`/`Input` 在调用时存在；Ruby 3.1 语法/API 正常（无已移除方法）；`raw_key_states` 返回数组对象并加 `getbyte`/`setbyte` 单例方法。 | 可选；对老 mkxp 脚本/其他 preload 有用，无 Ruby 3.1 移除风险；可与 `ruby_classic_wrap` 一起启用。 |
| `scripts/preload/win32_wrap.rb` | 提供 `Win32API` 常用子集（`GetKeyState`、`GetAsyncKeyState`、`GetKeyboardState`、`ShowCursor`、`GetCursorPos`、`GetClientRect`、`ScreenToClient`、`FindWindowA`、`Keybd_event`）及 `Scancodes` | Ruby 3.1 语法/API 正常：`String#setbyte`、`pack('ll')`、`String#[]=`、`rescue` 等均存在；`func[0] = func[0].upcase` 依赖未冻结字符串字面量（文件无 `frozen_string_literal`，3.1 默认可变）。**依赖 `Win32API` 常量存在**：只有 `MKXPZ_MINIFFI` 开启时 `MiniFFIBindingInit()` 才 `rb_define_const(rb_cObject, "Win32API", cMiniFFI)`（`binding/miniffi-binding.cpp:281`）；`meson_options.txt:6` 默认 `use_miniffi=true`，但 Android 构建若关闭 `use_miniffi`，加载此脚本会 `NameError` 并因 preload 失败中止全部游戏脚本。 | 条件候选：确认目标构建开启 MiniFFI 后再随包；用于依赖 Win32API 的 RGSS 工程。 |
| `scripts/preload/kgl2_wrap.rb` | 用纯 Ruby 模拟 KGL2.klib API（光照/阴影/bitmap 操作） | 首行 `require_relative 'win32_wrap' unless Win32API.method_defined? :mkxp_native_call`：若 `Win32API` 未定义会先 `NameError`；若已定义但尚未加载 `win32_wrap`，会 `require_relative` 同目录脚本。`require 'objspace'` 依赖静态扩展 `objspace.so`（Ruby 3.1 构建链接列表中包含 `ext/objspace/objspace.a`；`ObjectSpace._id2ref` 在 Ruby 3.1 存在，`gc.c:13584`）；`ObjectSpace._id2ref` 在 3.1 无移除。调用 `Bitmap#_kgl_*` 绑定方法（`binding/bitmap-binding.cpp:979-983`，无条件定义）。 | 条件候选：仅对使用 KGL2 的工程启用；必须保证 `win32_wrap.rb` 同目录可 `require_relative`、MiniFFI 开启且 `objspace` 扩展可用；建议排在 `win32_wrap` 之后。 |

## 2. 内嵌 RGSS 兼容模块（`module_rpg1/2/3.rb`）

- 三个模块由 `binding/module_rpg*.rb.xxd` 嵌入，在 `mriBindingInit()` 中 `rb_eval_string` 执行（`binding-mri.cpp:214-220`），内容为纯 ASCII（已检查无任何非 ASCII 字节），不依赖 `String#each`、`Fixnum`、`taint`、`Hash#index`、`Object#id/type` 等已移除接口。
- 静态检查：`ruby -c` 在 Ruby 3.3.8 下对三个模块均通过；在本地 stub harness 中按 RGSS1/2/3 分别加载对应模块并运行原创夹具脚本通过。这是静态/桩验证，不是 mkxp-z Android 运行验收。
- `module_rpg3.rb` 中 `RPG::UsableItem::Damage#eval` 使用 `Kernel.eval(@formula)`（`module_rpg3.rb:333-334`）；Ruby 3.1 支持该写法，但属于对游戏数据字符串求值，安全边界应按“仅运行可信游戏”处理，不是兼容缺陷。

## 3. Ruby 3.1 仍保留但 3.2+ 会移除/已警告的接口

以下在 Ruby 3.1.3 中仍可用（部分带弃用警告），因此 **3.1 基线不需要 preload 补丁**，但记录为未来升级 Ruby 时的风险：

- `Fixnum`/`Bignum`：Ruby 3.1 存在但为 deprecated constant（`numeric.c:6296-6297`、`bignum.c:7173-7174`）；引用会告警，Ruby 3.2 移除。
- `Object#taint/untaint/tainted?/trust/untrust/untrusted?`：Ruby 3.1 存在且为 no-op，带 `to_remove_at(3.2)` 警告（`object.c:1113-1192,4551-4556`）；3.2 移除。
- `File.exists?`（`file.c:6750`）、`Dir.exists?`（`dir.c:3267,3389`，3.1 已告警 deprecated）：3.1 可用，3.2 移除。
- `String#each`（Ruby 1.8 接口）在 Ruby 3.1 **不存在**，上游四个 preload 脚本均未恢复。RGSS1/2 老脚本若使用它会出现 `NoMethodError`。**这是已确认的覆盖缺口**，但目前没有真实游戏证据表明必须恢复；按“不要凭空写伪补丁”的要求，本目录不添加该 monkeypatch，待实样本复现后再评估。

## 4. 本地验证记录与限制

- 验证使用系统 **Ruby 3.3.8 x86_64**（来自 Ubuntu ruby3.3 deb，非项目随包 MRI 3.1.3）做逻辑验证；当前没有 M0 已完成的 Android arm64 可运行环境。
- 在 Ruby 3.3.8 上：`ruby_classic_wrap.rb` 的 `BasicObject#initialize` 重定义会触发 Ruby 3.3.8 自身 `[BUG] Segmentation fault`（最小复现 `ruby -e 'class BasicObject; def initialize(*args); end; end'`，调用栈 `rb_estimate_iv_count`）。Ruby 3.1.3 源码树中不存在 `rb_estimate_iv_count`（全树 grep 无结果），该崩溃不能直接推及 3.1.3；但在随包 MRI 3.1.3 上实际加载 `ruby_classic_wrap.rb` 前，不能宣称该脚本已实测通过。本目录未修改该上游脚本。
- 为验证其余逻辑，本地测试用去掉 `BasicObject` 分支的临时副本在 Ruby 3.3.8 加载了 `ruby_classic_wrap`（验证 `Hash#index`、`Object#id/type`、`TRUE/FALSE/NIL`、`nil.id==4`、`true.id==2`、`Hash#index` 反查）、`mkxp_wrap`（定义 `MKXP`）、`win32_wrap`（stub `Win32API`/`System`/`Graphics`/`Input` 下别名与 `GetKeyState` 返回 0）、`kgl2_wrap`（定义 `KGL2_Impl::KglVersion`），全部加载通过。临时脚本不在仓库内。
- 结论：随包 preloadScript 首选 `ruby_classic_wrap.rb`；`mkxp_wrap.rb` 可一并启用；`win32_wrap.rb`/`kgl2_wrap.rb` 仅在确认 MiniFFI 与 `objspace` 可用、且有对应游戏需求时启用；`postloadScript` 不可替代 preloadScript。最终候选清单需在 M0 产出可运行 MRI 3.1.3 后复测。
