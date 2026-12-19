---
name: classtopland-plugin-dev
description: 供外部 Agent 独立开发 ClassTopLand Next JavaScript 插件，编写独立窗口、快捷按钮、原生页面、课程条组件或后台动作，使用本地应用验证并打包或导入 .ctxpkg。
---

# ClassTopLand Next 插件开发

在本地工作区编写插件文件，用系统 ZIP 工具制作 `.ctxpkg`。实际激活与导入使用支持清单 v3 和 JS API v2/v3 的 ClassTopLand Next，通过可执行文件或插件中心操作。插件由宿主的 Qt QJSEngine 执行，页面由 QtUiTools 加载，无需项目仓库或编译。用户要求导入且能访问应用时，打开安装窗口并核对确认后的结果。

## 从这里开始

以下三个 UTF-8 文件构成可安装的功能页插件。创建真实插件时，将示例 ID、文案和交互换成用户所需的内容。更新现有插件时保留原 ID，确认已有的贡献 ID、存储格式和授权。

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

- 清单必备字段是 `manifestVersion: 3`、`apiVersion: 2` 或 `apiVersion: 3`、`id`、`name`、`version`、`entry`。插件 ID 用小写反向域名，最长 128 字符。贡献 ID 以字母开头，后接字母、数字、下划线或连字符，最长 64 字符，在同类列表中唯一。版本用 `x.y.z`，可带 `-预发布标识`，标识使用 ASCII 字母、数字、点和连字符。
- 入口、`.ui` 和资源用包内相对路径，JS 模块用相对导入（如 `import { format } from "./format.mjs"`）。`icon` 用于插件管理页面，可省略（默认显示拼图图标），支持包内图片相对路径（如 `assets/icon.png`，支持 PNG/JPG/ICO/BMP/WebP）或 Ela 图标名（如 `Clock`），写 `None` 仍显示默认图标。`sidebarIcon` 用于左侧栏导航入口，支持 Ela 图标名（`None` 可隐藏侧栏图标）；若省略 `sidebarIcon` 且 `icon` 为 Ela 图标名，则侧栏自动沿用 `icon`。
- 有至少一个页面时，`contributions.mainPage` 必须指向已声明的页面 ID。无页面时省略 `mainPage`。宿主导航使用 `ctx.ui.openPage(id, callback)`。
- `export function activate(ctx)` 必须同步注册清单中的每个页面、组件、动作、窗口模板和 callback 类型快捷按钮，ID 必须一致。激活阶段可注册、订阅、设置定时器和读取配置。包含宿主写入或网络访问的业务放在后续事件里。可选的 `deactivate(ctx)` 用于主动清理。
- 异步 API 用错误优先回调 `(error, result)`，错误携带 `code` 和 `message`。QJSEngine 没有 DOM、Node.js、`require`、`fetch` 或 `async function`。生命周期函数通过回调报告结果，返回 Promise 不会完成宿主的保存或其他生命周期操作。单次脚本调用预算为 2 秒，Windows 优先按线程 CPU 时间计算。单条桥接消息上限为 256 KiB。
- 旧清单显示「需要升级」，宿主不会执行或自动转换。更新到 v3 时补齐页面主入口，按当前契约核对 JS 和 UI，并继续读取已有设置。旧页面缺省版式可兼容运行并报告 `UI_LAYOUT_LEGACY`，新增页面使用对应的标准版式。

## 选择插件类型

### 功能页与设置页

- 功能页声明 `purpose: "function"` 和 `layoutPreset: "content"`。以有布局的 `QWidget` 为根，控件和布局各用唯一的 `objectName`（XML 的 `name`），避开宿主保留的 `_ctl` 前缀。宿主管理标题、留白、背景和全页面滚动。连接事件用 JS，XML 中省略 `<connection>`、`<script>` 和外部资源 `<include>`。
- 使用 `view.on(name, signal, handler)`、`view.get(name, property, callback)`、`view.set(name, properties, callback?)` 与 UI 通信。常用映射包括 `ElaPushButton` 的 `text`、`clicked`，`ElaLineEdit` 的 `text`、`textChanged`，`ElaToggleSwitch` 的 `checked`、`toggled`，以及 `ElaPlainTextEdit` 的 `plainText`、`readOnly`。动态控件用 `view.create(parent, className, name, callback)` 创建，再用 `view.insert(layout, name, {index}, callback?)` 挂入布局。优先使用这里给出的控件和属性。需要查目标版本支持的其他控件时，可在临时预览插件的按钮回调中调用插件运行时 API `ctx.ui.catalog(callback)`，选取对应类别的条目，写入预览日志供外部读取。
- 列表可用 `view.invoke(name, "setItems", {items}, callback)`，表格传二维行数组 `items` 和列标题 `columns`。可按需用 `select` 和 `{row, column}` 设置选择。若使用 QSS，选择器仅指向当前控件，如 `#status`，颜色可用 `palette(text)` 等宿主主题色。背景、图片、尺寸和全局选择器会被宿主拒绝或忽略。
- 设置页声明 `purpose: "settings"` 和 `layoutPreset: "settings"`。按下面的直接父子关系写 XML。只有根部和内容槽用 `<layout>/<item>`，其余用直接的 `<widget>`。每行包含一个编辑控件，操作栏可省略且最多一个。

```text
QWidget / QVBoxLayout
├─ PluginSection (title)
│  └─ PluginContentSlot / QVBoxLayout
│     └─ PluginSettingRow (title, description)
│        └─ ElaLineEdit
└─ PluginActionBar (message)
   └─ ElaPushButton (text, primary)
```

- 设置工厂维护草稿。输入事件立即调用 `view.setDirty(true)`。保存按钮调用 `view.save(callback?)`，由宿主调用控制器的 `save(done)`。用 `view.config.read(callback)` 获取 `{exists, value?, revision}`，校验并调用 `view.config.commit(revision, value, callback)`，最后用 `done(error)` 报告结果。`discard(done)` 重新读取已保存值并恢复控件。在共享设置中保留其他页面负责的字段，遇到冲突要重新读取并处理差异。`view.config` 在普通页面共享插件私有设置，在课程条设置中对应各自的组件实例。切页保留草稿。关闭窗口、停用、重载或退出时，宿主也会为隐藏页处理保存／放弃。失败时保留草稿，并用 `PluginActionBar.message` 等控件展示错误。

### 独立窗口和快捷面板（API v3）

- 使用 `manifestVersion: 3` 和 `apiVersion: 3`，无需添加权限。独立窗口可全屏、置顶、透明及接收输入，UIAccess 下共享宿主权限，仅安装可信插件。只创建窗口时可省略 pages 和 mainPage。
- 在 `contributions.windows` 声明 `{"id":"tool","name":"工具","ui":"tool.ui","options":{"width":400,"height":260}}`。根 QWidget 自带布局，可设置根边距，控件与 QSS 规则沿用功能页。激活时 `ctx.ui.registerWindow("tool", function(view, win) { return {}; })`。使用 `ctx.ui.openWindow("tool")` 打开或复用实例，可在激活、插件页按钮及其他事件里调用。传 `{newInstance:true}` 新开，或用 `ctx.ui.createWindow({ui:"tool.ui"}, factory, callback)` 动态创建。每插件最多 16 个实例。
- 窗口对象提供 show、hide、close、destroy、move、resize、set、get 和 on。桌面组件可组合 frameless、transparentBackground、alwaysOnBottom、clickThrough、acceptFocus、showInTaskbar 和 anchor。用 `ctx.ui.windowCatalog(callback)` 查看完整目录，`ctx.ui.getScreens(callback)` 获取屏幕。隐藏保留实例，关闭默认销毁，hideOnClose 可改为隐藏。独立窗口关闭走与页面相同的草稿处理流程。
- 快捷面板按需使用 `contributions.quickPanelButtons`。声明 `{"id":"go","name":"工具","icon":"Toolbox","type":"window","target":"tool"}`，或用 type=page 打开已声明页面。type=callback 不填 target，在 activate 用 `ctx.quickPanel.registerButton("go", handler)` 绑定。动态按钮用 addButton、updateButton、removeButton、getButtons，回调按钮可调用 `ctx.quickPanel.addButton({id:"go",name:"工具",type:"callback"}, handler)`。无需给窗口额外创建插件页，若有页面则自行创建按钮调用 openWindow。

### 课程条外观预设

API v3 的 `contributions.courseBarPresets` 可声明最多 32 个 `{id,name,appearance}`，无需注册回调或权限。纯预设入口使用 `export function activate(ctx) {}`。示例 `{"id":"sky","name":"天蓝","appearance":{"background":{"mode":"solid","color":"#D8ECFF","opacity":95,"radius":15},"progress":{"color":"theme"}}}`。未填字段继承经典原版，文字颜色（`text.color`、`text.activeColor`、`notification.textColor`）只用 `#RRGGBB`，其他颜色可用 `#RRGGBB` 或 `theme`，不透明度 0～100。可配置 background、border、text、highlight、progress、handle、notification，详见[字段表](../../docs/plugins/README.md#课程条外观预设)。只接受声明式参数。启用后在「设置 → 课程条 → 自定义外观 → 插件」验证，应用后保存本地副本，更新插件后需重新选择才会使用新参数。

### 课程条组件

在 `contributions.courseBarComponents` 添加 `{"id":"display","name":"状态","ui":"component.ui"}`。将 `component.ui` 写成根 `QWidget`、一个直接的 `QHBoxLayout` 和若干直接的 `CourseBarItem`。用下面这一项作为布局内的模板。

```xml
<item>
  <widget class="CourseBarItem" name="status">
    <property name="text"><string>等待更新</string></property>
  </widget>
</item>
```

在 `activate` 中调用 `ctx.ui.registerComponent("display", { create: factory })`。工厂接收 `view` 并返回控制器，和页面相同。通过 `view.set("status", {text: "显示内容", active: true, progressValue: 5000})` 更新展示，文字为单行纯文本，进度为 0～10000 的整数。其它开放属性为 `toolTip`、`visible`、`leftMargin`、`rightMargin`。边距取 `-1`（宿主默认）或 0～100。字体、尺寸、间距和高亮由宿主管理，展示布局中省略嵌套布局、spacer、stretch 和 QSS。组件可在清单声明 `previewText`，运行时用 `view.setAvailable(available, callback?)` 更新可用状态；课程条收起后是否保留由用户在宿主中逐项设置，插件默认收起。`displayPolicy` 仅为兼容旧清单保留，不再影响显示。需要组件设置时添加 `settingsUi` 和 `settingsLayoutPreset: "settings"`，并在注册对象中提供 `createSettings` 工厂。

### 后台任务与动作

- 纯后台插件可省略页面贡献。用 `ctx.events.on(event, handler)` 订阅变化，或用 `ctx.timers.every(ms, handler)`、`ctx.timers.after(ms, handler)` 调度任务。定时器最短间隔 100 ms。激活期间创建的订阅随停用释放，页面工厂内创建的订阅随该视图销毁释放。
- 动作在 `contributions.actions` 声明 `id`、`name`、`description`、`inputSchema`、`outputSchema` 和 `requiredPermissions`。权限数组使用已声明的权限键，无需权限时填 `[]`。每份 Schema 上限 16 KiB，使用显式 `type`，可用 `properties`、`required`、`additionalProperties`、`items`、`enum`、`maxItems`、`maxLength`、`minimum`、`maximum`。无参数可用 `{"type":"object","properties":{},"additionalProperties":false}` 并传 `{}`。用 `ctx.actions.register(id, function (args, done, call) { ... })` 注册，调用 `done(error, result)` 一次，输入和输出均由宿主核对。默认超时 30 秒，可用清单的 `timeoutMs` 设为 100～60000 毫秒，长请求用 `call.onCancel(handler)` 取消。
- 页面可用 `ctx.actions.invoke(id, args, callback)` 复用本插件动作。使用隔离预览检查动作注册。需要从外部验证调用结果时，通过同插件页面按钮触发动作，再读取显示结果的控件。纯后台插件可以只在临时验证副本中加测试页，打包时使用正式源码。

## 自动化选项

在 `contributions.actions` 的条目上添加 `automation`，取值为 `trigger`、`condition`、`action` 或 `variable`，继续使用 `ctx.actions.register`。宿主根据对象类型的 `inputSchema.properties` 生成表单。触发器和条件必须返回布尔值。触发器约每秒轮询，首次为真或从假变真时触发，请使用无副作用的查询。变量的结果写入用户指定的流程变量。回调可根据 `call.origin === "automation"` 识别来源。详见[动作示例](../../docs/plugins/actions.md)。

## 公共服务与权限

只声明功能用到的权限。下表是插件脚本在宿主中可调用的接口，外部 Agent 通过文件和后文的预览命令验证插件行为。

| 用途 | 接口和权限 |
| --- | --- |
| 当前课程 | `"courses":"read"`。用 `ctx.courses.getSnapshot(callback)` 获取 `valid`、`name`、`classes`、`currentClassIndex`、`nextClassIndex`、`remainingSeconds`。检查索引是否有效。课程项包含 `subject`、`startTime` 和 `endTime`。可订阅 `courses.stateChanged`、`courses.tableChanged`、`course.started`、`course.ended` 或 `course.startingSoon`。 |
| 私有数据 | `ctx.storage.get(key, callback)`、`set(key, value, callback?)`、`remove(key, callback?)`。需要版本检查时使用 `ctx.config.read(key, callback)` 和 `ctx.config.commit(key, revision, value, callback)`。数据使用 JSON，单插件存储最多 1 MiB。 |
| HTTP | `"network":{"origins":["https://example.com"]}`，origin 只含协议、主机和必要的端口。调用 `ctx.http.request({url, method, headers, body, timeoutMs}, callback)`，结果含 `status`、`headers`、`body`。自行检查 HTTP 状态码，需要时调用返回句柄的 `cancel()`。 |
| 档案 | `"profiles":"read-current"` 或 `"profiles":"write-current"`。读取用 `ctx.profiles.getCurrent(callback)`。写入用 `ctx.profiles.applyChanges({session, expectedRevision, operations}, callback)`，会话和版本取自读取结果，实体更新用该快照提供的 `ref`。例如更新档案名称的操作是 `{op:"profile.updateInfo", value:{name:"新名称"}}`。 |
| 宿主设置 | `"settings":"read-config"` 或 `"settings":"write-config"`。用 `ctx.settings.getConfig("ordinary", callback)` 读取，用 `ctx.settings.updateConfig({expectedRevision, changes}, callback)` 提交。插件管理等受限设置使用独立的 `restrictedSettings` 权限与 `getConfig("restricted", callback)` / `manage` 接口。 |
| 声音与朗读 | `"audio":true`。在事件或定时回调中调用 `ctx.audio.play({builtin:"bell"}, callback?)`，也可传 `{file:"assets/bell.wav"}` 或 `{url:"https://example.com/bell.mp3"}`，网络来源还需 `network.origins` 授权。用 `ctx.audio.speak({text:"准备上课",volume:80}, callback?)` 进行离线朗读。可选 `strategy` 为 `offline`（默认）、`preferOnline`（最多等 3 秒，失败回退）或 `cacheOnly`（缺失返回 CACHE_MISS）。使用在线语音及缓存需额外申请 `"onlineTts":true` 并由用户在宿主中开启 Edge TTS。两次请求至少间隔 500 ms。可调用 getSounds、getVoices、getState、stop。隔离预览仅模拟播放。详见[声音接口](../../docs/plugins/services.md#声音与语音朗读)。 |
| 系统通知 | `"notifications":true`。调用 `ctx.notifications.show({title, message}, callback?)`，两次之间至少间隔 3 秒。 |
| 诊断 | `ctx.log.debug/info/warn/error(message)`。记录错误上下文和代码，避免写入凭据、完整档案或认证头。 |

## 验证和制作安装包

**隔离预览。** 从用户已有安装或构建产物中定位 `ClassTopLand-Next.exe`。先复制插件到新建临时目录下的 `plugins/<插件 ID>/`，再用子进程启动 `ClassTopLand-Next.exe --plugin-preview <临时目录绝对路径> <插件 ID>`。该进程会写入模拟配置和档案，数据参数使用新建临时目录。通过 stdin/stdout 传输 UTF-8 JSON 行。等待无 `error` 的 `ready` 事件，再逐行发送请求并用 `requestId` 匹配响应。先取控件树，再替换示例请求中的 `instanceId`，触发点击后读取结果，异步更新可短暂轮询。退出时发送 `{"operation":"shutdown"}` 并关闭 stdin。给启动与每次请求设置超时，退出后清理本次创建的临时目录。

```jsonl
{"requestId":"1","operation":"tree"}
{"requestId":"2","operation":"invoke","instanceId":"实际视图 ID","arguments":{"object":"greet","operation":"click","arguments":{}}}
{"requestId":"3","operation":"get","instanceId":"实际视图 ID","arguments":{"object":"status","property":"text"}}
```

隔离预览使用模拟课表，禁用实际 HTTP 和系统通知。用 `logs` 读取插件日志。用 `navigate` 的 `page` 选择页面，传 `""` 定位主页面，或用 `componentInstance` 定位实例设置。检查 `tree` 的 `mode`、`layoutPreset`、`diagnostics` 与控件几何尺寸。`UI_UNATTACHED_WIDGET` 表示动态控件尚未挂入布局或页面容器，`UI_CONTENT_SLOT_EMPTY` 表示标准设置结构缺少业务内容。示例点击后应显示「你好！」。需要视觉验收时实际查看 `screenshot` 返回路径上的图片或窗口。修改源码后，重新复制最终版本进行预览。

API v3 预览可用 `windows` 查询窗口、`buttons` 查询按钮，`clickButton` 传顶层 id 模拟点击，`openWindow` 传 arguments 含 id 和可选 options。用 `screenshot` 传顶层 instanceId 截取独立窗口，或传 `arguments: {"target":"quickPanel"}` 截取面板。用 closeCenter 验证关闭中心后窗口仍运行，用 suppressWindows 传 arguments.hidden 模拟统一隐藏和恢复。隔离预览不实际映射窗口，系统焦点、层级和鼠标穿透需在真实桌面单独确认。

**只有文件工具时。** 检查清单、贡献注册 ID、JS 与 XML、资源相对路径和 ZIP 内容，并交付源码和安装包。宿主未运行时将激活、交互和导入标为待验证。

**外部打包。** 已扫描的插件可从插件详情点击「打包插件」，由宿主校验并导出。也可将代码和资源放进干净的源码目录，制作 ZIP 并使用 `.ctxpkg` 后缀。ZIP 可以在根目录放 `manifest.json`，也可以只包含一个内部有 `manifest.json` 的外层目录。使用 UTF-8 路径和 Store 或 Deflate，最多 32 MiB 压缩体积、512 项、16 MiB 解压体积。归档中使用相对路径，排除符号链接、版本控制文件、缓存、密钥和用户数据。普通 Windows 插件可在源码目录的父目录运行以下命令，含隐藏资源时使用能保留这些文件的 ZIP 工具。

```powershell
Compress-Archive -LiteralPath .\org.example.hello -DestinationPath .\org.example.hello-1.0.0.zip
Rename-Item -LiteralPath .\org.example.hello-1.0.0.zip -NewName 'org.example.hello-1.0.0.ctxpkg'
```

## 导入并确认运行

1. 在托盘「插件中心」点击「安装插件包」或拖入文件。也可在 PowerShell 用 `& $appExe --install-plugin $packagePath` 打开同一确认窗口，变量为应用和安装包的实际绝对路径。Windows 安装版支持双击已关联的 `.ctxpkg`。导入的插件和正式宿主同进程，仅对可信来源继续安装。
2. 由用户在窗口审阅来源与权限后确认。新插件会尝试启用。同 ID 替换保留原启用状态及私有数据。若开发时选择直接加载源码，可在「更多 → 打开插件目录」放入插件目录，点「重新扫描」后授权启用。已扫描源码的改动从插件详情执行「热重载」。候选版本激活或保存失败时检查日志并修复源码，宿主保留旧运行版本。回滚只恢复代码和资源。
3. 在插件详情核对 ID、版本、状态和「运行日志」。启用的插件应显示「运行中」，有「待热重载」标记时核对当前运行版本后再验收。课程条插件从「设置 → 课程条」添加实例后检查展示。把源码目录、包路径、预览结果和实际安装状态交给用户。若权限确认仍待完成，明确说安装等待确认。
