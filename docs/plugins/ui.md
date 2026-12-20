# 原生 UI 与控制器

## 插件级导航

清单须使用 `manifestVersion: 3` 和 `apiVersion: 2` 或 `3`。存在 `pages` 时，必须通过 `contributions.mainPage` 引用其中某个页面；无页面时则省略 `mainPage`。宿主仅为声明了页面的插件创建一个侧栏入口，并在内部以 `ElaPivot` + `QStackedWidget` 组织页面：主页面排在首位，其余按清单顺序排列，组件实例设置追加在末尾；仅有一页时自动隐藏页签。

插件可在 `manifest.json` 根节点配置 `"icon"` 与 `"sidebarIcon"`：

- `"icon"` 用于插件管理列表卡片、详情页及安装确认弹窗，支持包内相对图片路径（如 `"assets/icon.png"`，格式为 PNG、JPG、ICO、BMP、WebP，单文件不超过 `1 MiB` 且尺寸不超过 `2048×2048`）或 `ElaIconType::IconName` 枚举名（如 `"Clock"`、`"Toolbox"`）。省略或设为 `"None"` 时统一显示默认 `PuzzlePiece` 图标；无效路径、越界、不支持的格式或未知名称会导致清单校验失败。
- `"sidebarIcon"` 用于左侧栏插件入口图标，仅接受宿主所带 `ElaIconType::IconName` 的准确枚举名（区分大小写，不带 `ElaIconType::` 前缀，完整列表见 [ElaWidgetToolsDef.h](../../third_party/ElaWidgetTools-Plus/ElaWidgetTools/ElaWidgetToolsDef.h)）。`"None"` 表示隐藏侧栏图标；若省略 `sidebarIcon` 且 `"icon"` 为 `ElaIconType` 枚举名（含 `"None"`），侧栏会自动沿用 `"icon"` 的值，否则默认显示 `PuzzlePiece`。

每个插件仅占用一个侧栏入口，其下所有页面及临时组件设置入口共用 `sidebarIcon`，无需新增权限。修改清单后重新扫描并热重载即可生效，停用及失败回滚沿用原有生命周期。图标由宿主或 Ela 绘制，跟随当前主题与 DPI 缩放。

页面继续各自通过 `registerPage(id, factory)` 注册；`ctx.ui.openPage(id, callback)` 可切换至所属插件与指定页签，失败时通过回调返回 `HostError`。无需在 `.ui` 中声明宿主的 `ElaPivot`。所有页面按需加载，跨页签与跨插件切换均保留实例和草稿；点击侧栏恢复上次页签，「打开插件」则会定位到主页面。隐藏页面同样参与关闭、停用、重载与退出的保存守卫；守卫期间导航禁用，宿主会自动定位到含有未保存内容的页面。

组件实例设置在所属插件内部动态打开：同一实例复用视图，不同实例通过名称与实例 ID 区分。不含普通页面的插件允许仅运行后台能力，仅在打开实例设置时生成临时入口，并在实例删除或插件中心关闭后移除。

页面及组件设置的 `.ui` 文件以 `QWidget` 为内容根且必须安装布局；普通控件通过 `<layout>/<item>` 排布，不得依赖绝对坐标。页签、局部滚动区域和分隔器沿用 Qt 原生结构。Ela 控件通过提升为对应 Ela 类名使用，无需 Designer DLL。加载器会清除 Designer 插件路径，遇到未知类时明确报错。所有输入、动态控件和布局须具备唯一 `objectName`；禁止在 `.ui` 中内嵌 `<script>`、`<connection>` 或外部 qrc `<include>`，事件统一在 JS 中连接。

宿主为页面提供透明内容容器、水平 `24`／垂直 `20` 逻辑像素的页面外边距及按需滚动（与应用的 `AppUi` 页面共用同一实现）。内容根布局的外边距固定为 `0`；新页面无需自行添加全页面滚动区域。旧 `.ui` 中唯一的全页面滚动区域会被复用并保留 `objectName`，局部滚动区域仍可正常使用。普通容器背景由宿主管理，输入框、按钮、列表和表格保留主题外观；根尺寸与普通容器调色板不可覆盖宿主规则。

## 页面标准版式

新页面须在清单中声明版式：`purpose: "settings"` 对应 `layoutPreset: "settings"`，`purpose: "function"` 对应 `layoutPreset: "content"`。课程条组件的设置页须同时声明 `settingsUi` 和 `settingsLayoutPreset: "settings"`。未声明版式的旧页面继续兼容加载并报告 `UI_LAYOUT_LEGACY`，宿主不会改写源文件或猜测表单含义。Agent 新建页面必须声明匹配版式；原有未迁移页面仍可继续编辑。

宿主会依据贡献的 `name` 自动生成 `24 px`、中等字重的页面标题（标题与内容间距 `16`），切勿在 `.ui` 中重复添加同名标题。标准设置页结构固定如下，各业务控件仍保留自身的 `objectName`、属性与信号：

```text
QWidget root / QVBoxLayout pageLayout
├─ PluginSection（title）
│  └─ PluginContentSlot / QVBoxLayout
│     ├─ PluginSettingRow（title、description）
│     │  └─ 一个业务编辑控件，如 ElaLineEdit
│     └─ PluginSettingRow / 一个业务编辑控件
└─ PluginActionBar（可选，唯一且位于末尾，message）
   ├─ ElaPushButton（text、primary:true）
   └─ ElaPushButton（text）
```

`PluginSection`、`PluginSettingRow` 与 `PluginActionBar` 内部不得声明布局；上图中的内容槽、编辑控件和按钮应作为直接 `<widget>` 子节点，仅根 `QWidget` 与 `PluginContentSlot` 使用 `<layout>/<item>`。完整 XML 可参考仓库示例 `org.classtopland.example-tools/general.ui`。

| 组件 | 可设置的业务属性 | 宿主提供的布局 |
| --- | --- | --- |
| `PluginSection` | `title` | `16 px` 分组标题，标题与卡片间距 `8`；圆角 `8`，卡片内边距水平 `16`／垂直 `14` |
| `PluginContentSlot` | `enabled`、`visible`、`toolTip` | 单一 VBox，边距 `0`，间距 `12`；`settings` 版式仅接受 `PluginSettingRow` |
| `PluginSettingRow` | `title`、`description` | 标题 `14`、说明 `12`，文字间距 `6`；左右间距 `20`；窄宽度下自动转为上下排列 |
| `PluginActionBar` | `message` | 位于内容末尾并随页面滚动，按钮右对齐、间距 `8`；最多包含一个 `primary` 按钮 |

所有标准组件同样支持 `enabled`、`visible`、`toolTip`，但不开放内部标题、卡片或布局句柄，也不允许自定义样式或尺寸。`_ctl` 为宿主保留的对象名称前缀，插件不得使用。行内编辑控件的尺寸由宿主按类别统一管理：开关保持自然尺寸，下拉框 `180`、数值框 `150`、日期时间框 `180`、单行输入框最小 `240` 并自动伸展；窄宽度下自适应内容区。按钮高度固定 `44`，最小宽度取 `112` 与「文字宽度 + `40`」的较大值。

标准根布局及分组内容布局的间距与边距不可修改；行编辑控件和操作栏按钮亦不可设置尺寸或影响尺寸的 QSS。静态旧属性会被忽略并提示，动态请求则会报错并拒绝整批属性。功能页和旧版页面中的 `ElaToggleSwitch` 同样保留原生最小尺寸：旧 `.ui` 中过小的约束会在加载时自动修正并报告 `UI_CONTROL_SIZE_NORMALIZED`，动态将开关设得过小则会报错，建议直接依赖布局与原生尺寸。`primary` 属性仅在 `PluginActionBar` 内的 `ElaPushButton` 上开放，可通过 `view.set` 切换（须先关闭现有主按钮，再开启另一个）。

功能页 `content` 版式共用标题、外边距、背景与滚动容器，可使用表格、页签、网格等业务布局，也可复用上述标准分组。功能页分组的内容槽同样使用宿主管理的 VBox，但槽内允许放置任意受支持的业务控件及带布局的容器（不限于 `PluginSettingRow`），局部业务布局仍可调整间距。请勿使用 QSS 模拟卡片、分组或操作栏。

动态创建标准组件沿用原有接口：`view.create(section, "PluginContentSlot", name, cb)` 后为内容槽创建 VBox，再调用 `view.insert(section, slot, {})`；编辑控件与按钮分别通过 `view.insert(row, editor, {})` 和 `view.insert(actionBar, button, {index: 0})` 挂载。向标准根、内容槽或标准组件插入节点仅支持顺序 `index`，不支持 `stretch` 或网格坐标；新控件在成功挂入布局前保持隐藏。移除标准组件会同步销毁其业务子控件，已被行或操作栏接管的编辑控件无法直接移至其他容器。

图片与图标须使用现有原生属性及相对插件包根目录的路径（如 `assets/icon.png`），不得引用包外路径、远程 URL 或宿主资源。QSS 不提供图片或 URL 入口；运行时修改不会写回 `.ui`。

## 页面受限 QSS

`styleSheet` 仅允许针对当前对象 `#objectName` 编写规则，可附加 `:hover`、`:pressed`、`:checked`、`:disabled`、`:focus` 伪状态，禁止使用类型、全局、后代、属性、子控件或其他对象选择器。带样式的 `objectName` 须以字母或下划线开头，仅含 ASCII 字母、数字、下划线和连字符。

允许的属性：`font-weight`（`normal`/`bold`/`100`～`900`）、`font-style`（`normal`/`italic`）、`text-decoration`（`none`/`underline`/`line-through`）、`border-style`（`none`/`solid`/`dashed`/`dotted`）、`border-width`（`0`～`8`）、`border-radius`（`0`～`64`）、`padding`（`1`～`4` 个值）及四侧 `padding`（`0`～`256`），长度单位为逻辑像素（可附 `px`）。`color` 与 `border-color` 仅接受 `palette(role)`，其中 `role` 为 `window-text`、`text`、`button-text`、`highlight`、`highlighted-text`、`mid`、`dark` 或 `light`。

禁止设置背景、图片、URL、定位、尺寸、`qproperty-*` 和固定色值。示例：

```css
#note { font-weight: bold; padding: 2px 4px; color: palette(text); }
#localButton:hover { border-style: solid; border-width: 1px; border-color: palette(highlight); }
```

旧 `.ui` 中的违规样式会在内存中被忽略并记录兼容警告，无法解析的旧样式整段忽略；动态 `view.set` 则会直接返回错误并拒绝整批属性。清空插件样式时，宿主与 Ela 的必要样式仍会保留。

```js
export function activate(ctx) {
    ctx.ui.registerPage("main", function (view) {
        view.on("button", "clicked", function () {
            view.set("label", { text: "你好" });
        });
        return { show: function () {}, hide: function () {}, destroy: function () {} };
    });
}
```

每个 `factory` 对应一个视图实例，每次打开新实例时会重新调用。组件使用 `registerComponent(id, {create, createSettings})`，声明了 `settingsUi` 时必须提供 `createSettings`。`view` 包含 `instanceId`、`kind`、`contributionId`、`componentInstance`、`initialSettings` 和 `config`。切勿将 `QWidget` 指针传入工作线程。

`get`/`set`/`on`/`create`/`remove`/`insert`/`invoke` 均通过消息队列在 GUI 线程执行。`get`/`set` 使用控件目录列出的属性，`ElaToggleSwitch` 统一使用 `checked`。`create` 也可为尚无布局的 `QWidget` 创建 `QVBoxLayout`/`QHBoxLayout`/`QGridLayout`/`QFormLayout`；调用 `create(parent, className, objectName, cb)` 后控件默认隐藏，完成属性设置后再经 `insert(layout, child, options)` 挂入布局显示。空容器支持后续创建布局；未挂入布局或原生页面容器的控件会在预览中报告 `UI_UNATTACHED_WIDGET`。`insert` 支持盒布局 `index`/`stretch`、网格 `row`/`column` 以及表单行；`invoke` 的 `addPage` 接收 `{child, title}` 以添加原生页签。页面布局开放 `leftMargin`/`topMargin`/`rightMargin`/`bottomMargin`/`spacing`（`QGridLayout` 与 `QFormLayout` 另支持 `horizontalSpacing`/`verticalSpacing`），取值 `-1`（Qt 默认）或 `0`～`256` 的整数；内容根 margin 由宿主管理，不可动态修改。动态 `set` 会先校验整批属性再应用，任一项失败则保持原状态。节点删除或插件重载后旧句柄失效。

`invoke(object, "setItems", {items, columns})`：`ComboBox`/`ListWidget` 的项可为字符串或 `{text, value}`；`TableWidget`/`TableView` 使用二维行数组与 `columns` 标题；`TreeWidget`/`TreeView` 的项为 `{text, children}`；`ListView` 使用字符串数组。支持原生 Qt 及已注册的 Ela View，单次数据受消息大小和行列配额限制。`invoke(object, "select", {row, column})` 用于选择列表或表格项。预览控件树会额外返回 `model` 摘要（总行列数、当前选择及前 `10` 行／`6` 列数据）。信号参数详见控件目录；`activated` 和 `selectionChanged` 返回行与列。

## 课程条严格展示模式

`courseBarComponents[].ui` 采用专用规则，而 `settingsUi` 沿用普通页面规则；同一文件被不同用途引用时会分别校验。课程条仅允许根 `QWidget`、一个直接的 `QHBoxLayout` 以及若干直接的 `CourseBarItem`，禁止其他控件、嵌套布局、spacer、stretch、自定义 QSS 或布局／尺寸参数。

课程条收起后是否保留某个组件由用户在宿主的「收起后仍显示」清单中逐项设置，插件默认随课程条收起；`displayPolicy` 仅为兼容旧清单保留，不再影响显示行为。

```xml
<ui version="4.0">
  <class>CourseStatus</class>
  <widget class="QWidget" name="root">
    <layout class="QHBoxLayout" name="row">
      <item><widget class="CourseBarItem" name="status">
        <property name="text"><string>等待课程…</string></property>
      </widget></item>
    </layout>
  </widget>
</ui>
```

`CourseBarItem` 仅开放以下属性：`text`（单行纯文本，最长 `32768` 字符）、`toolTip`、`visible`、`active`（默认 `false`）、`progressValue`（`0`～`10000` 的整数，默认 `10000`），以及 `leftMargin`/`rightMargin`（`-1` 或 `0`～`100` 的整数，默认 `-1`）。`active` 为 `true` 时会渲染与内置课程块相同的高亮与进度装饰；进度值直接表示填充比例，时间计算由插件负责。内部文字和进度对象不对 JS 暴露。

```js
view.set("status", { text: "语文", active: true, progressValue: 5000 });
view.create("root", "CourseBarItem", "extra", function (error) {
    if (error) return;
    view.set("extra", { text: "下一节数学" });
    view.insert("row", "extra", { index: 1 });
});
```

宿主共用内置的 `CourseBarMetrics`、`CourseBarLabel` 和课程块排布规则：字体族、字号、字重、黑色文字、视觉居中、字形宽度、保护边距、栏高、高亮扩展及进度外观均由宿主统一管理。展示项可独立调整 `leftMargin`/`rightMargin`；未设置时沿用默认排布。普通项背景透明，组件间距由课程条统一提供；隐藏项不占间距，空组件不可用。课程条不执行页面主题的文字颜色转换，复杂交互请统一放在设置页。

左右边距既可在 `.ui` 的 `CourseBarItem` 上通过 `<property name="leftMargin"><number>0</number></property>` 声明，也可在运行时经 `view.set()` 设置，并通过 `view.get()` 与预览 `tree` 读取。取值仅限 `-1` 或 `0`～`100` 的整数：`-1` 为默认值，表示继承相邻宿主间距的一半（奇数间距余数归前一项右侧），最外侧继承 `0`；显式值以 `49 px` 栏高为基准，随栏高和 DPI 缩放。相邻项间距为前一项 `rightMargin` 与后一项 `leftMargin` 之和，计入组件总宽度；隐藏项及其边距均不占空间。

例如将时间与日期的间距调整为 `8`：

```javascript
view.set("time", { rightMargin: 4 });
view.set("date", { leftMargin: 4 });
// 两侧均设为 0 可取消该间距；均设为 -1 可恢复宿主默认排布。
```

动态创建仅允许在根下创建 `CourseBarItem`；插入仅支持 `index`（`-1` 表示末尾），不允许 `stretch`/`row`/`column`。根与根布局不可删除或修改。旧字体属性 `TextPixelSize`/`TextPointSize` 仅可读实际值，不可写入。

旧 UI 兼容策略：根横向布局中的 `QLabel`/`ElaText` 可转换为标准项；仅含单个文字项的根纵向布局可转换为横向。转换时会保留名称、文字、提示及可见状态，忽略旧外观，并将静态换行替换为空格（同时记录提示）。其余结构直接报错，不自动推断布局或进度关联，也不改写源文件。运行时写入换行或违规属性会直接返回错误。

## 诊断与预览

控件目录中，`contexts` 描述适用视图，`stylePolicy` 描述受限样式，`layoutPolicy` 描述标准槽规则。预览 `tree` 会返回 `mode`（`page`/`component`/`componentSettings`）、`layoutPreset`（`legacy`/`settings`/`content`）、`diagnostics`，以及各节点的 `font`、`geometry`、`layout`、`layoutRole`、`hostManagedLayout`、`backgroundManaged`、`pending`。动态标准分组缺少内容槽或设置行缺少编辑控件时，会报告 `UI_CONTENT_SLOT_EMPTY`。每条诊断包含 `code`/`severity`/`object`/`property`/`message`（静态诊断另附 `file`/`line`/`column`）。清单检查、正式加载与预览共用同一套诊断规则。

兼容警告会写入插件日志，动态接口则通过回调返回违规原因。交付前请处理所有布局错误、未挂载控件及本次新增的兼容警告。截图仅供人工检查，文本模型获取截图并不代表完成视觉验收；密码内容会继续从快照中剔除。

## 配置与保存

输入校验、保存按钮与错误提示由插件自行实现。`view.config.read(cb)` 返回 `{exists, value?, revision}`：普通页面共享插件私有 `settings` 键，组件及组件设置则读写对应实例的配置。`view.config.commit(expectedRevision, value, cb)` 执行原子保存，失败时保留原值，并明确区分缺失键与 `null`。共享设置页应仅合并自身负责的字段；示例 `settings.mjs` 演示了如何重新读取、比对基线并提交，避免不同页面相互覆盖。

```js
// 在 factory 内维护 draft 与 revision；保存按钮调用 view.save()。
return {
    save: function (done) {
        view.config.commit(revision, draft, function (error, result) {
            if (!error) revision = result.revision;
            done(error); // 仅在成功落盘后报告成功
        });
    },
    discard: function (done) { /* 重新读取并恢复表单后 */ done(null); }
};
```

输入事件处理器应先立即调用 `setDirty(true)`，再发起异步操作。宿主在执行关闭检查前，会等待已发出的控件事件被工作线程处理完成，避免快速输入后立即关闭造成草稿丢失。`view.save`/`discard` 仅在成功回调后清除 dirty 状态，失败则保留。在关闭插件中心、停用、重载、删除组件或退出／重启时，宿主会依次请求 `save`/`discard`；用户取消或超过 `10` 秒超时都会中止整个操作。页面必须向用户呈现校验与保存错误。守卫期间宿主会暂停新的业务写入，但允许当前守卫及其异步回调完成必要保存，不支持阻塞式 JS 保存。

页面关联的请求、定时器与事件订阅会在视图销毁时自动解除；也可在 `destroy` 中显式释放自定义资源。在后台 `activate` 中创建的订阅不受页面关闭影响。课程条需配合 `setAvailable` 与宿主 `metrics` 使用；标准展示项的字体和绘制完全由宿主管理，内容、布局或可用状态变化会自动通知课程条重算尺寸。

## 独立窗口与快捷面板

使用清单 v3 与 JS API v3 即可启用，无需声明新权限。独立窗口与快捷按钮归属对应插件，在停用、故障及重载时自动回收。窗口支持全屏、置顶、透明及接收输入；开启 UIAccess 后插件与宿主共享进程权限，请仅使用可信来源。

### 注册与打开窗口

在 `contributions` 中添加以下字段，可与 `pages`、`mainPage`、`courseBarComponents` 及 `actions` 并存：

```json
{
  "windows": [
    {"id":"tool","name":"工具箱","ui":"tool.ui","options":{"width":420,"height":280}}
  ],
  "quickPanelButtons": [
    {"id":"open","name":"工具箱","icon":"Toolbox","type":"window","target":"tool"},
    {"id":"toggle","name":"切换置顶","icon":"Thumbtack","type":"callback"}
  ]
}
```

```js
export function activate(ctx) {
    ctx.ui.registerWindow("tool", function (view, win) {
        view.on("closeButton", "clicked", function () { win.close(); });
        return {};
    });
    ctx.quickPanel.registerButton("toggle", function () {
        ctx.ui.openWindow("tool", function (error, win) {
            if (error) return ctx.log.error(error.message);
            win.get("alwaysOnTop", function (e, value) {
                if (!e) win.set({ alwaysOnTop: !value });
            });
        });
    });
}
```

- 请在 `activate` 中同步注册每个窗口模板。工厂函数接收 `view` 和窗口对象 `win`，可返回页面控制器。窗口内容以带布局的 `QWidget` 为根，直接使用根布局边距，不添加页面标题或整页滚动框；控件目录、包内资源校验与受限 QSS 规则同页面一致，窗口外观通过 `options` 或 `win.set` 配置。
- 插件页面可在按钮回调中调用 `ctx.ui.openWindow("tool")`，窗口内也可调用 `ctx.ui.openPage("home")` 跳回已声明页面。纯窗口插件无需声明 `pages` 与 `mainPage`。
- `ctx.ui.openWindow(id, options?, callback?)` 默认复用最近使用的实例，传入 `{newInstance: true}` 可强制新建；`options` 会覆盖模板默认值。如需动态创建（无需清单模板），可调用 `ctx.ui.createWindow({ui: "tool.ui", title: "工具箱"}, factory, callback?)`。激活期间发出的创建请求会在发布成功后执行。
- `ctx.ui.getWindow(instanceId, callback)` 与 `getWindows(callback)` 用于查询自有实例。包含隐藏窗口在内，每个插件最多同时持有 `16` 个实例。异步接口均使用错误优先回调，创建回调会在工厂执行完成后收到窗口对象。
- `win.hide()` 保留实例，`win.show()` 恢复显示。`win.close()` 默认销毁实例，若配置 `hideOnClose: true` 则改为隐藏；`win.destroy()` 始终请求销毁。`ctx.ui.closeAllWindows()` 遵循各窗口的关闭策略。关闭请求会触发 `closeRequested`；若存在未保存内容，则走 `view.setDirty` 及控制器的 `save`/`discard` 流程，取消或保存失败时保留实例。
- 工厂内创建的订阅、回调与定时器随视图销毁释放，隐藏期间仍可继续更新。窗口状态建议由插件自行通过 `ctx.storage` 持久化。全局统一隐藏优先于单个显示请求，恢复时仅重新显示仍处于显示状态的窗口。

### 窗口配置与事件

可通过 `ctx.ui.windowCatalog(callback)` 查询受支持的属性、枚举、标志、操作及事件，详见 `api.d.ts` 中的 `WindowOptions`。窗口 API 仅传递 JSON 数据及 JS 包装对象，原生句柄、预览隔离与销毁均由宿主托管。

- **几何与层级**：`win.get("geometry", callback)` 返回 `x`、`y`、`width`、`height`（Qt 逻辑像素）。支持 `move`、`resize`、`setGeometry`、`center`、`minimize`、`maximize`、`fullscreen`、`restore`、`raise`、`lower` 和 `activate`。
- **桌面组件外观**：`win.set({frameless: true, transparentBackground: true, alwaysOnBottom: true, acceptFocus: false, clickThrough: true, showInTaskbar: false})` 可将窗口配置为桌面小组件。背景支持色值或 `palette(window)`，`opacity` 取值 `0`～`1`。置顶与沉底互斥；`type` 支持 `window`、`tool`、`dialog`、`popup`。
- **标志与样式**：`windowFlags` 与 `windowButtons` 为符号名数组（如 `["WindowStaysOnTopHint"]`、`["MinimizeButtonHint", "CloseButtonHint"]`），`attributes` 为布尔映射（如 `{"WA_ShowWithoutActivating": true}`），具体可用名以目录为准。Qt 内部状态及宿主生命周期标志不对脚本开放。`font` 使用 `QFont` 序列化字符串，`palette` 按 `QPalette` 颜色角色名设置，`sizePolicy` 指定 `horizontal` 与 `vertical`。窗口 `styleSheet` 仅匹配 `#window` 并沿用受限 QSS 规则。注意窗口管理器可能会限制激活、层级及任务栏表现。
- **多屏定位**：`ctx.ui.getScreens(callback)` 返回各屏幕的 `name`、主屏标识、`geometry`、`availableGeometry`、`dpi` 及 `scale`。通过 `screen` 指定目标屏幕，配合 `anchor`（九宫格位置）及有符号偏移 `offsetX`、`offsetY` 定位；支持副屏负坐标，找不到目标屏幕时回退至主屏。订阅 `ctx.events.on("screens.changed", handler)` 可接收含 `screens` 数组的变更事件。
- **生命周期事件**：`win.on("move", handler)` 与 `resize` 回调会收到窗口矩形；另可订阅 `show`、`hide`、`focusIn`、`focusOut`、`stateChanged`、`screenChanged`、`closeRequested`、`closed` 和 `destroyed`。返回对象支持 `dispose`。

### 快捷按钮

清单中的 `quickPanelButtons` 与动态按钮共用 ID 空间，每个插件最多 `32` 项。`window` 与 `page` 类型的 `target` 引用本插件已声明的模板或页面；`callback` 类型必须在 `activate` 中调用 `registerButton` 注册。插件也可不声明任何按钮。

```js
ctx.quickPanel.addButton({
    id: "start", name: "开始计时", icon: "Clock",
    type: "callback", closePanelOnClick: false
}, function () {
    ctx.quickPanel.updateButton("start", { name: "计时中", checked: true });
});
```

支持的属性包括 `name`、`icon`、`tooltip`、`visible`、`enabled`、`checked`、`closePanelOnClick` 及窗口按钮专用的 `newInstance`。图标接受 Ela 枚举名或包内图片路径；默认可见、可用，点击后关闭面板并恢复已有窗口。`updateButton` 可修改外观与目标；如需修改 ID 或类型，请先 `removeButton` 再 `addButton`。`getButtons` 用于查询本插件全部按钮，`show` 与 `hide` 用于请求显示或隐藏快捷面板。
