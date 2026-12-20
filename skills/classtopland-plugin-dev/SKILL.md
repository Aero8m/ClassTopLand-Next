---
name: classtopland-plugin-dev
description: 供外部 Agent 独立开发 ClassTopLand Next JavaScript 插件，编写独立窗口、快捷按钮、原生页面、课程条组件或后台动作，使用本地应用验证并打包或导入 .ctxpkg。
---

# ClassTopLand Next 插件开发

在本地工作区编写插件文件，并使用系统 ZIP 工具打包为 `.ctxpkg`。实际激活与导入需依托支持清单 v3 和 JS API v2/v3 的 ClassTopLand Next，通过可执行文件或插件中心完成。插件由宿主内置的 Qt `QJSEngine` 执行，页面由 `QtUiTools` 动态加载，无需项目仓库或编译环境。若用户要求导入且可访问本地应用，请打开安装窗口并核对用户确认后的结果。

## 从这里开始

以下三个 UTF-8 文件构成一个可安装的功能页插件。创建正式插件时，请将示例 ID、文案与交互替换为用户需求；更新现有插件时，请保留原 ID 并核对既有的贡献 ID、存储格式与授权范围。

**`manifest.json`**

```json
{
  "manifestVersion": 3,
  "apiVersion": 2,
  "id": "org.example.hello",
  "name": "问候工具",
  "version": "1.0.0",
  "entry": "main.mjs",
  "permissions": {},
  "contributions": {
    "mainPage": "main",
    "pages": [
      {"id": "main", "name": "问候", "purpose": "function", "layoutPreset": "content", "ui": "page.ui"}
    ]
  }
}
```

**`page.ui`**

```xml
<?xml version="1.0" encoding="UTF-8"?>
<ui version="4.0">
  <class>HelloPage</class>
  <widget class="QWidget" name="root">
    <layout class="QVBoxLayout" name="pageLayout">
      <item>
        <widget class="ElaText" name="status">
          <property name="text"><string>等待操作</string></property>
        </widget>
      </item>
      <item>
        <widget class="ElaPushButton" name="greet">
          <property name="text"><string>打招呼</string></property>
        </widget>
      </item>
    </layout>
  </widget>
  <resources/>
  <connections/>
</ui>
```

**`main.mjs`**

```javascript
export function activate(ctx) {
    ctx.ui.registerPage("main", function (view) {
        view.on("greet", "clicked", function () {
            view.set("status", { text: "你好！" }, function (error) {
                if (error) ctx.log.error(error.message);
            });
        });
        return {};
    });
}
```

## 宿主契约

- 清单必填字段：`manifestVersion: 3`、`apiVersion: 2` 或 `apiVersion: 3`、`id`、`name`、`version`、`entry`。插件 ID 须为小写反向域名，最长 `128` 字符；贡献 ID 须以字母开头，后接字母、数字、下划线或连字符，最长 `64` 字符，且在同类列表中唯一。版本号采用 `x.y.z`，可附 `-预发布标识`（仅含 ASCII 字母、数字、点和连字符）。
- 入口、`.ui` 与资源均使用包内相对路径，JS 模块使用相对导入（如 `import { format } from "./format.mjs"`）。`icon` 用于插件管理页面，可省略（默认显示拼图图标），支持包内图片相对路径（如 `assets/icon.png`，格式为 PNG/JPG/ICO/BMP/WebP）或 Ela 图标名（如 `Clock`），设为 `None` 时仍显示默认图标。`sidebarIcon` 用于左侧栏导航入口，支持 Ela 图标名（`None` 表示隐藏侧栏图标）；若省略 `sidebarIcon` 且 `icon` 为 Ela 图标名，则侧栏自动沿用 `icon`。
- 存在至少一个页面时，`contributions.mainPage` 必须指向已声明的页面 ID；无页面时须省略 `mainPage`。宿主内导航调用 `ctx.ui.openPage(id, callback)`。
- `export function activate(ctx)` 必须同步注册清单中声明的全部页面、组件、动作、窗口模板与 `callback` 类型快捷按钮，且 ID 完全一致。激活阶段仅可执行注册、订阅、创建定时器及读取配置；涉及宿主写入或网络访问的逻辑请放在后续事件回调中。可选的 `deactivate(ctx)` 用于主动清理资源。
- 所有异步 API 采用错误优先回调 `(error, result)`，错误对象含 `code` 和 `message`。`QJSEngine` 不含 DOM、Node.js、`require`、`fetch` 或 `async function`。生命周期函数通过回调报告结果，返回 Promise 不会完成宿主的保存或其他生命周期操作。单次脚本调用预算为 `2` 秒（Windows 优先按线程 CPU 时间计算），单条桥接消息上限为 `256 KiB`。
- 旧版清单会显示「需要升级」，宿主不会执行或自动转换。升级至 v3 时请补齐 `mainPage`，按当前契约核对 JS 与 UI，并继续兼容读取已有设置。旧页面缺省版式仍可兼容运行（报告 `UI_LAYOUT_LEGACY`），新增页面须声明对应的标准版式。

## 选择插件类型

### 功能页与设置页

- **功能页**声明 `purpose: "function"` 与 `layoutPreset: "content"`。以带布局的 `QWidget` 为根，控件与布局须使用唯一的 `objectName`（XML 中的 `name`），避开宿主保留的 `_ctl` 前缀。宿主统一管理标题、留白、背景和全页面滚动。事件在 JS 中连接，XML 中省略 `<connection>`、`<script>` 与外部资源 `<include>`。
- **UI 通信**：使用 `view.on(name, signal, handler)`、`view.get(name, property, callback)` 与 `view.set(name, properties, callback?)`。常用映射：`ElaPushButton` 的 `text`/`clicked`、`ElaLineEdit` 的 `text`/`textChanged`、`ElaToggleSwitch` 的 `checked`/`toggled`，以及 `ElaPlainTextEdit` 的 `plainText`/`readOnly`。动态控件先通过 `view.create(parent, className, name, callback)` 创建，再通过 `view.insert(layout, name, {index}, callback?)` 挂入布局。优先选用上述控件与属性；如需查询目标版本支持的其余控件，可在临时预览插件的按钮回调中调用 `ctx.ui.catalog(callback)`，并将对应条目写入预览日志供读取。
- **列表与样式**：列表可通过 `view.invoke(name, "setItems", {items}, callback)` 填充，表格另传二维行数组 `items` 和列标题 `columns`；选中项可通过 `select` 与 `{row, column}` 设置。若使用 QSS，选择器仅限当前控件（如 `#status`），颜色仅支持 `palette(text)` 等宿主主题色；背景、图片、尺寸及全局选择器会被宿主拒绝或忽略。
- **设置页**声明 `purpose: "settings"` 与 `layoutPreset: "settings"`，严格遵循以下直接父子结构：仅根 `QWidget` 和 `PluginContentSlot` 使用 `<layout>/<item>`，其余节点使用直接 `<widget>` 子节点；每行包含一个编辑控件，操作栏可选且最多一个。

```text
QWidget / QVBoxLayout
├─ PluginSection (title)
│  └─ PluginContentSlot / QVBoxLayout
│     └─ PluginSettingRow (title, description)
│        └─ ElaLineEdit
└─ PluginActionBar (message)
   └─ ElaPushButton (text, primary)
```

- **草稿与保存**：设置工厂应自行维护草稿。输入事件中立即调用 `view.setDirty(true)`；保存按钮调用 `view.save(callback?)`，由宿主触发控制器的 `save(done)`。通过 `view.config.read(callback)` 读取 `{exists, value?, revision}`，校验后调用 `view.config.commit(revision, value, callback)`，最终通过 `done(error)` 报告结果；`discard(done)` 须重新读取已保存值并恢复控件。共享设置时应保留其他页面负责的字段，遇到冲突需重新读取并合并差异。`view.config` 在普通页面共享插件私有设置，在课程条设置中对应各自的组件实例。切页保留草稿；关闭窗口、停用、重载或退出时，宿主会一并处理隐藏页的保存／放弃。保存失败时保留草稿，并通过 `PluginActionBar.message` 等控件显示错误。

### 独立窗口与快捷面板（API v3）

- 须使用 `manifestVersion: 3` 和 `apiVersion: 3`，无需新增权限。独立窗口支持全屏、置顶、透明及接收输入，在 UIAccess 模式下共享宿主权限，**请仅安装可信插件**。纯窗口插件可省略 `pages` 和 `mainPage`。
- 在 `contributions.windows` 中声明 `{"id":"tool","name":"工具","ui":"tool.ui","options":{"width":400,"height":260}}`。根 `QWidget` 自带布局并可设置根边距，控件与 QSS 规则同功能页。激活时调用 `ctx.ui.registerWindow("tool", function (view, win) { return {}; })`。调用 `ctx.ui.openWindow("tool")` 可打开或复用实例（可在激活、插件页按钮或其他事件中调用）；传入 `{newInstance: true}` 强制新开，也可调用 `ctx.ui.createWindow({ui: "tool.ui"}, factory, callback)` 动态创建。每插件最多同时持有 `16` 个实例。
- 窗口对象提供 `show`、`hide`、`close`、`destroy`、`move`、`resize`、`set`、`get` 与 `on`。桌面小组件可组合 `frameless`、`transparentBackground`、`alwaysOnBottom`、`clickThrough`、`acceptFocus`、`showInTaskbar` 与 `anchor`。调用 `ctx.ui.windowCatalog(callback)` 查看完整目录，调用 `ctx.ui.getScreens(callback)` 获取屏幕信息。隐藏保留实例；关闭默认销毁（`hideOnClose: true` 可改为隐藏）。独立窗口关闭同样走页面的草稿处理流程。
- 快捷面板按钮按需在 `contributions.quickPanelButtons` 中声明：`{"id":"go","name":"工具","icon":"Toolbox","type":"window","target":"tool"}`，或使用 `type: "page"` 打开已声明页面；`type: "callback"` 不填 `target`，在 `activate` 中通过 `ctx.quickPanel.registerButton("go", handler)` 绑定。动态按钮接口包括 `addButton`、`updateButton`、`removeButton`、`getButtons`，回调按钮示例：`ctx.quickPanel.addButton({id: "go", name: "工具", type: "callback"}, handler)`。无需为窗口额外创建插件页；若插件有页面，也可自行添加按钮调用 `openWindow`。

### 课程条外观预设

API v3 的 `contributions.courseBarPresets` 最多可声明 `32` 个 `{id, name, appearance}` 项，无需注册回调或声明权限；纯预设入口保留 `export function activate(ctx) {}`。示例：`{"id":"sky","name":"天蓝","appearance":{"background":{"mode":"solid","color":"#D8ECFF","opacity":95,"radius":15},"progress":{"color":"theme"}}}`。缺省字段继承经典原版；文字色（`text.color`、`text.activeColor`、`notification.textColor`）仅限 `#RRGGBB`，其余颜色支持 `#RRGGBB` 或 `theme`，不透明度为 `0`～`100`。可配置分组包括 `background`、`border`、`text`、`highlight`、`progress`、`handle` 与 `notification`，详见[字段表](../../docs/plugins/README.md#课程条外观预设)。仅接受声明式参数。启用后在「设置 → 课程条 → 自定义外观 → 插件」中验证；应用后宿主会保存本地副本，插件更新后需重新选择才会应用新参数。

### 课程条组件

在 `contributions.courseBarComponents` 中添加 `{"id":"display","name":"状态","ui":"component.ui"}`。`component.ui` 须由根 `QWidget`、一个直接的 `QHBoxLayout` 以及若干直接的 `CourseBarItem` 组成，项模板如下：

```xml
<item>
  <widget class="CourseBarItem" name="status">
    <property name="text"><string>等待更新</string></property>
  </widget>
</item>
```

在 `activate` 中调用 `ctx.ui.registerComponent("display", { create: factory })`，工厂接收 `view` 并返回与页面相同的控制器。通过 `view.set("status", {text: "显示内容", active: true, progressValue: 5000})` 更新展示：文字为单行纯文本，进度为 `0`～`10000` 的整数；其余开放属性包括 `toolTip`、`visible`、`leftMargin` 与 `rightMargin`（边距取值 `-1` 表示宿主默认，或 `0`～`100`）。字体、尺寸、间距和高亮由宿主统一管理，展示布局中禁止嵌套布局、spacer、stretch 和 QSS。组件可在清单中声明 `previewText`，运行时调用 `view.setAvailable(available, callback?)` 切换可用状态。课程条收起后是否保留由用户在宿主中逐项决定，插件默认收起（`displayPolicy` 仅为兼容旧清单保留，不再影响显示）。如需组件设置页，请添加 `settingsUi` 与 `settingsLayoutPreset: "settings"`，并在注册对象中提供 `createSettings` 工厂。

### 后台任务与动作

- 纯后台插件可省略页面贡献，直接通过 `ctx.events.on(event, handler)` 订阅事件，或用 `ctx.timers.every(ms, handler)`、`ctx.timers.after(ms, handler)` 调度任务（定时器最短间隔 `100 ms`）。激活期间创建的订阅随停用释放，页面工厂内创建的订阅随对应视图销毁释放。
- 动作在 `contributions.actions` 中声明 `id`、`name`、`description`、`inputSchema`、`outputSchema` 和 `requiredPermissions`（仅限已声明的权限键，无权限时填 `[]`）。每份 Schema 上限 `16 KiB`，须包含显式 `type`，可用关键字：`properties`、`required`、`additionalProperties`、`items`、`enum`、`maxItems`、`maxLength`、`minimum`、`maximum`。无参数动作可使用 `{"type":"object","properties":{},"additionalProperties":false}` 并传入 `{}`。通过 `ctx.actions.register(id, function (args, done, call) { ... })` 注册，调用一次 `done(error, result)`，输入与输出均由宿主校验。默认超时 `30` 秒，清单 `timeoutMs` 可设 `100`～`60000` 毫秒；长请求请通过 `call.onCancel(handler)` 响应取消。
- 页面可调用 `ctx.actions.invoke(id, args, callback)` 复用本插件动作。可使用隔离预览确认动作注册；如需从外部验证调用结果，可在同插件页面中通过按钮触发动作并读取结果控件（纯后台插件可仅在临时验证副本中加入测试页，打包时使用正式源码）。

## 自动化选项

在 `contributions.actions` 条目中添加 `automation` 字段（取值 `trigger`、`condition`、`action` 或 `variable`），并继续使用 `ctx.actions.register` 注册。宿主会基于对象类型的 `inputSchema.properties` 自动生成参数表单。触发器和条件须返回布尔值；触发器约每秒轮询一次，在首次为真或由假变真时触发，请保持查询无副作用。变量动作的结果会写入用户指定的流程变量。回调可通过 `call.origin === "automation"` 识别调用来源。详见[动作示例](../../docs/plugins/actions.md)。

## 公共服务与权限

仅声明功能所需的最小权限。下表列出插件脚本在宿主中可调用的服务接口；外部 Agent 可配合文件与后文的预览命令验证插件行为。

| 用途 | 接口与权限 |
| --- | --- |
| 当前课程 | `"courses": "read"`。通过 `ctx.courses.getSnapshot(callback)` 获取 `valid`、`name`、`classes`、`currentClassIndex`、`nextClassIndex` 与 `remainingSeconds`（请先检查索引是否有效），课程项包含 `subject`、`startTime` 和 `endTime`。可订阅 `courses.stateChanged`、`courses.tableChanged`、`course.started`、`course.ended` 或 `course.startingSoon`。 |
| 私有数据 | `ctx.storage.get(key, callback)`、`set(key, value, callback?)`、`remove(key, callback?)`。需版本校验时改用 `ctx.config.read(key, callback)` 与 `ctx.config.commit(key, revision, value, callback)`。数据为 JSON，单插件上限 `1 MiB`。 |
| HTTP | `"network": {"origins": ["https://example.com"]}`，origin 仅包含协议、主机与必要端口。调用 `ctx.http.request({url, method, headers, body, timeoutMs}, callback)`，返回值含 `status`、`headers`、`body`；请自行校验 HTTP 状态码，必要时调用返回句柄的 `cancel()`。 |
| 档案 | `"profiles": "read-current"` 或 `"write-current"`。读取用 `ctx.profiles.getCurrent(callback)`；写入用 `ctx.profiles.applyChanges({session, expectedRevision, operations}, callback)`，会话与版本取自读取结果，实体更新使用快照中的 `ref`（例如改名操作为 `{op: "profile.updateInfo", value: {name: "新名称"}}`）。 |
| 宿主设置 | `"settings": "read-config"` 或 `"write-config"`。读取用 `ctx.settings.getConfig("ordinary", callback)`，提交用 `ctx.settings.updateConfig({expectedRevision, changes}, callback)`。插件管理等受限设置需单独的 `restrictedSettings` 权限及 `getConfig("restricted", callback)` / `manage` 接口。 |
| 声音与朗读 | `"audio": true`。在事件或定时回调中调用 `ctx.audio.play({builtin: "bell"}, callback?)`（亦支持 `{file: "assets/bell.wav"}` 或 `{url: "https://example.com/bell.mp3"}`，网络来源另需 `network.origins`）。离线朗读调用 `ctx.audio.speak({text: "准备上课", volume: 80}, callback?)`；可选 `strategy` 为 `offline`（默认）、`preferOnline`（最多等待 `3` 秒，失败回退）或 `cacheOnly`（缺失返回 `CACHE_MISS`）。在线语音及缓存另需 `"onlineTts": true` 并由用户在宿主中开启 Edge TTS。请求最小间隔 `500 ms`；另有 `getSounds`、`getVoices`、`getState`、`stop`。隔离预览仅模拟播放。详见[声音接口](../../docs/plugins/services.md#声音与语音朗读)。 |
| 系统通知 | `"notifications": true`。调用 `ctx.notifications.show({title, message}, callback?)`，最小间隔 `3` 秒。 |
| 诊断日志 | `ctx.log.debug` / `info` / `warn` / `error(message)`。记录错误上下文与错误码，避免写入凭据、完整档案或认证头。 |

## 验证与制作安装包

**隔离预览**：从用户已有安装或构建产物中定位 `ClassTopLand-Next.exe`。将插件复制到新建临时目录下的 `plugins/<插件 ID>/`，再以子进程启动 `ClassTopLand-Next.exe --plugin-preview <临时目录绝对路径> <插件 ID>`（该进程会向传入的新建临时目录写入模拟配置与档案）。双方通过 stdin/stdout 交互 UTF-8 JSON 行：等待无 `error` 的 `ready` 事件后，逐行发送请求并按 `requestId` 匹配响应。请先获取控件树，替换示例请求中的 `instanceId`，触发点击后再读取结果（异步更新可短暂轮询）。退出时发送 `{"operation":"shutdown"}` 并关闭 stdin。请为启动与每次请求设置超时，退出后清理本次创建的临时目录。

```jsonl
{"requestId":"1","operation":"tree"}
{"requestId":"2","operation":"invoke","instanceId":"实际视图 ID","arguments":{"object":"greet","operation":"click","arguments":{}}}
{"requestId":"3","operation":"get","instanceId":"实际视图 ID","arguments":{"object":"status","property":"text"}}
```

隔离预览采用模拟课表，并禁用真实 HTTP 与系统通知。可通过 `logs` 查看插件日志；通过 `navigate` 的 `page` 切换页面（空字符串定位主页面），或通过 `componentInstance` 定位实例设置。核对 `tree` 返回的 `mode`、`layoutPreset`、`diagnostics` 及控件几何尺寸：`UI_UNATTACHED_WIDGET` 表示动态控件尚未挂入布局或页面容器，`UI_CONTENT_SLOT_EMPTY` 表示标准设置结构缺少业务内容。示例中点击按钮后应显示「你好！」。如需视觉验收，请实际查看 `screenshot` 返回路径上的图片或窗口。修改源码后须重新复制最终版本进行预览。

API v3 预览另支持：`windows` 查询窗口、`buttons` 查询按钮、`clickButton`（顶层 `id`）模拟点击、`openWindow`（`arguments` 含 `id` 与可选 `options`）。调用 `screenshot` 时传入顶层 `instanceId` 可截取独立窗口，传入 `arguments: {"target": "quickPanel"}` 可截取快捷面板。使用 `closeCenter` 可验证关闭插件中心后窗口仍运行，使用 `suppressWindows`（`arguments.hidden`）可模拟统一隐藏与恢复。隔离预览不会真正映射桌面窗口，系统焦点、层级与鼠标穿透须在真实桌面环境单独确认。

**仅具备文件工具时**：请静态核对清单、贡献注册 ID、JS 与 XML、资源相对路径以及 ZIP 内容，交付源码与安装包，并在报告中将激活、交互和导入标记为「待验证」。

**外部打包**：已扫描的插件可在插件详情中点击「打包插件」，由宿主校验并导出。也可将代码和资源放入干净的源码目录，制作 ZIP 后重命名为 `.ctxpkg`。ZIP 中 `manifest.json` 可置于根目录，或唯一的外层目录内；须采用 UTF-8 路径和 Store 或 Deflate 压缩方式，上限为 `32 MiB` 压缩体积、`512` 项、`16 MiB` 解压体积。归档内使用相对路径，排除符号链接、版本控制文件、缓存、密钥与用户数据。普通 Windows 插件可在源码目录父级执行以下命令（含隐藏资源时请改用能保留隐藏文件的 ZIP 工具）：

```powershell
Compress-Archive -LiteralPath .\org.example.hello -DestinationPath .\org.example.hello-1.0.0.zip
Rename-Item -LiteralPath .\org.example.hello-1.0.0.zip -NewName 'org.example.hello-1.0.0.ctxpkg'
```

## 导入与确认运行

1. 在托盘「插件中心」点击「安装插件包」或拖入 `.ctxpkg` 文件；也可在 PowerShell 中执行 `& $appExe --install-plugin $packagePath` 打开同一确认窗口（变量取实际绝对路径）。Windows 安装版支持双击已关联的 `.ctxpkg`。导入插件与正式宿主运行于同一进程，**请仅对可信来源继续安装**。
2. 由用户在窗口中审阅来源与权限并确认。新插件将自动尝试启用；同 ID 替换会保留原有启用状态及私有数据。开发时若直接加载源码，可在「更多 → 打开插件目录」中放入插件目录，点击「重新扫描」后授权启用；修改已扫描源码后，在插件详情执行「热重载」。若候选版本激活或保存失败，请查看日志并修复源码，宿主会保留旧运行版本（回滚仅恢复代码和资源）。
3. 在插件详情核对 ID、版本、状态与「运行日志」：启用中的插件应显示「运行中」，若出现「待热重载」标记，请核对当前运行版本后再验收。课程条插件需在「设置 → 课程条」添加实例后检查展示效果。交付时请附上源码目录、包路径、预览结果及实际安装状态；若权限确认仍待完成，请明确说明「安装等待确认」。
