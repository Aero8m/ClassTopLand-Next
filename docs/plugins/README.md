# JavaScript 插件 API v3 与 v2

插件采用 Qt 6.9.3 `QJSEngine`，每个插件在独立工作线程中执行 JS；原生 `QWidget`/Ela 页面由 GUI 线程通过 `QtUiTools` 动态加载 `.ui` 文件，并经由异步消息桥接。无需 WebEngine、QML 页面或插件编译器。**请仅安装可信插件**：正式插件与宿主运行于同一进程，工作线程与私有路径检查不构成安全沙箱；在 UIAccess 模式下插件共享宿主权限。

## 安装与使用

1. 从托盘打开「插件中心」，将 `.ctxpkg` 拖入窗口，或点击「安装插件包」选择文件；Windows 安装版也支持在资源管理器中双击打开。若 Windows 阻止向增强置顶模式的窗口拖放，请改用文件选择或双击安装。
2. 审阅插件信息与权限后确认安装。新插件安装后默认启用；同 ID 插件可确认替换，保留原有启用状态及私有数据。开发时也可从「更多 → 打开插件目录」进入 `plugins/`，复制标准插件目录后重新扫描并授权启用。示例见 `examples/plugins/`。
3. 每个包含页面的运行中插件仅占用一个侧栏入口，宿主在内部使用 `ElaPivot` 切换主页面与其他页面（单页时隐藏页签）。管理卡片上的设置按钮会定位到清单中的第一个设置页。
4. 在「设置 → 课程条」中添加插件组件；组件实例设置会以所属插件内部的动态页签打开，并按稳定实例 ID 独立保存。不含普通页面的插件仅在打开实例设置时显示临时入口。
5. API v3 插件可提供独立窗口与快捷面板按钮。启用后即可创建置顶、全屏、透明及接收输入的窗口，无需额外授权；UIAccess 下插件与宿主共享权限，请仅启用可信插件。在插件详情中选择「管理运行中的窗口」，可显示、隐藏、关闭单个窗口或将其移回主屏幕。

切换页面会保留视图实例与草稿。关闭插件中心时会先处理中心内页面的草稿，确认通过后销毁这些页面，而独立窗口与后台插件仍继续运行。停用、重载、移除组件及退出应用均保留「保存／放弃／取消」守卫；主设置窗口不再承载插件页面。

插件中心的「插件市场」使用云同步设置中的 CTX 服务地址，未配对时也可浏览。市场展示 GitHub 仓库所有者与 Release 标签；选择版本下载后，客户端会校验包大小和 SHA-256，再弹出相同的权限确认窗口。维护者只需将 `.ctxpkg` 附加到 GitHub Release，并在 CTX 网页提交仓库即可上架。更新时在市场选择新版本并确认替换。

## 课程条外观预设

使用清单 v3 与 API v3，在 `contributions.courseBarPresets` 数组中最多声明 32 个 `{id, name, appearance}` 项，ID 须遵循贡献 ID 规则且在同一插件内唯一（详见[海洋系列示例](../../examples/plugins/ocean-presets/manifest.json)）。纯预设插件只需保留入口 `export function activate(ctx) {}`，无需 JS 注册或额外权限。旧版宿主可能会拒绝未知贡献类型。

插件运行期间，用户可在「设置 → 课程条 → 自定义外观 → 插件」中选用预设。宿主以 `插件 ID/预设 ID` 区分来源，应用后在本地保存完整参数。插件更新或卸载均不会改动当前已应用的外观，用户可重新选择以获取新版参数。值为 `theme` 的颜色会继续跟随应用主题色变化。

`appearance` 必须为对象，下表中的分组及字段均可省略，缺省项继承经典原版。`text.color`、`text.activeColor` 和 `notification.textColor` 仅支持固定色值 `#RRGGBB`；其他颜色支持 `#RRGGBB` 或 `theme`；不透明度为 `0`～`100` 的整数（`0` 表示完全透明）；尺寸为 `49 px` 基准栏高下的整数，随栏高缩放；开关使用 JSON 布尔值。未知字段、非法类型或越界值都会导致清单校验失败。

| 分组 | 字段 |
| --- | --- |
| `background` | `mode` 取 `solid`、`acrylic` 或 `transparent`，另有 `color`、`opacity`、`radius`（`0`～`25`，不超过半栏高）。透明模式忽略底色和不透明度；系统不支持模糊时按底色与不透明度绘制。 |
| `border` | `enabled`、`color`、`opacity`、`width`（`0`～`5`） |
| `text` | `fontFamily`（`1`～`128` 字符）、`fontSize`（`12`～`32`）、`fontWeight`（`100`～`900`）、`color`、`activeColor` |
| `highlight` | `color`、`opacity`、`radius`（`0`～`25`） |
| `progress` | `enabled`、`color`、`trackColor`、`trackOpacity`、`height`（`1`～`12`）、`radius`（`0`～`6`） |
| `handle` | `color`、`opacity` |
| `notification` | `showIcon`（默认开启）、`iconSize`（`12`～`45`，默认 `35`）、`fontSize`（`12`～`38`，省略时取普通字号的 `1.2` 倍并四舍五入）、`color`（背景）、`textColor`（文字和铃铛） |

## 打包与分发

在插件中心的插件详情中点击「打包插件」，即可将当前源文件打包为 `.ctxpkg`，导出前会自动静态校验清单与资源。也可使用常用 ZIP 工具压缩插件目录，例如在 PowerShell 中执行：

```powershell
Compress-Archive -LiteralPath .\org.example.tools -DestinationPath .\org.example.tools.zip
Rename-Item -LiteralPath .\org.example.tools.zip -NewName 'org.example.tools.ctxpkg'
```

若插件包含隐藏文件，请选用能够保留隐藏文件的 ZIP 工具。安装支持 Store 与 Deflate 压缩方式及 UTF-8 文件名，`manifest.json` 可位于 ZIP 根目录或唯一外层目录内。包体积上限 `32 MiB`，解压后最多 `512` 项、`16 MiB`。请仅打包插件代码和资源，私有存储及宿主数据由应用独立管理。

AI Agent 可调用 `package_plugin` 导出当前源文件，或调用 `install_plugin_package` 打开本地插件包安装窗口（后者需用户在窗口中审阅并确认权限）。工具参数详见[示例与开发闭环](examples.md)。

## 标准目录结构

```text
org.example.tools/
  manifest.json
  main.mjs
  page.ui
  assets/
```

```json
{
  "manifestVersion": 3,
  "apiVersion": 2,
  "id": "org.example.tools",
  "name": "示例工具",
  "icon": "Toolbox",
  "sidebarIcon": "ScrewdriverWrench",
  "version": "2.0.0",
  "entry": "main.mjs",
  "permissions": {},
  "contributions": {
    "mainPage": "main",
    "pages": [{"id":"main","name":"工具","purpose":"function","layoutPreset":"content","ui":"page.ui"}]
  }
}
```

页面 `purpose` 为 `function` 或 `settings`，新页面分别声明 `layoutPreset: "content"` 或 `"settings"`；组件声明 `ui` 以及可选的 `settingsUi`、`previewText`，新组件设置页还须声明 `settingsLayoutPreset: "settings"`；动作声明输入／输出 schema 与 `requiredPermissions`。清单结构见 [manifest.schema.json](manifest.schema.json)，类型定义见 [api.d.ts](api.d.ts)，控件能力目录见 [widgets.json](widgets.json)（该目录同时供静态校验、宿主桥接与 Agent SDK 使用）。标准设置页通过 `PluginSection`、`PluginContentSlot`、`PluginSettingRow` 和 `PluginActionBar` 编排内容，共用应用原生布局；功能页在统一页面容器中保留业务布局能力。旧页面缺少版式时兼容加载并给出提示，不改写源文件。课程条仅允许标准横向 `CourseBarItem`，开放 `leftMargin` / `rightMargin`，其余字体、布局与样式由宿主管理（详见 UI 文档）；旧清单中的 `displayPolicy` 仍可加载，但不再影响收起后的显示。

当前支持 `manifestVersion: 3` 和 `apiVersion: 2` 或 `3`。其他版本会显示「需要升级」，不予执行或自动转换。迁移时请将清单版本升至 `3`，在存在 `pages` 时声明 `contributions.mainPage`（指向其中某个页面 ID）；无页面时不得声明 `mainPage`。旧插件数据、历史记录、启用偏好及课程条配置均会保留。v2 的页面工厂与既有服务保持兼容，插件应自行兼容旧 `settings` 结构，切勿静默覆盖无法识别的数据；迁移无需修改主配置版本。若尝试回滚到不兼容的旧清单，操作会在替换源文件前失败。

普通应用设置与受限管理设置分别授权（受限写入包含为其他插件授权与撤权）。档案批量编辑与设置接口详见[公共服务](services.md)。

主页面显示为首个页签，其余页面按清单顺序排列，动态实例设置追加在末尾。首次进入插件显示主页面，从侧栏再次进入会恢复本窗口内的上次页签；「打开插件」则会明确定位至主页面。`ctx.ui.openPage(id)` 用于切换至所属插件及指定页签，加载失败时通过回调返回错误。所有页面按需加载，跨插件切换保留草稿；保存守卫同样覆盖隐藏页面，并定位到当前待处理页面。

API v3 另支持[独立窗口和快捷面板](ui.md#独立窗口与快捷面板)。声明窗口不会自动生成侧栏入口，插件可自行在页面中添加按钮；纯窗口插件无需声明 `pages`。

## 开发主题

- [UI 与控制器](ui.md)：Designer、动态控件、信号、保存守卫。
- [公共服务](services.md)：课程、档案、设置、网络、[音频与 TTS](services.md#声音与语音朗读)及原子配置。
- [动作](actions.md)：页面、Agent 与自动化共用的业务入口。
- [示例与开发闭环](examples.md)：隔离预览、校验、发布与回滚。

JS 运行环境不含 DOM、Node.js、`require`、`fetch` 或原生 npm；实测不支持 `async function`，请使用 callback，且不要在生命周期中返回 Promise。建议将纯 JS 依赖打包为 `.mjs`。

支持用相对路径静态导入和再导出同一插件快照中的模块，例如 `import { build } from "./lib/view.mjs"`。模块路径使用正斜杠，文件名大小写须与包内清单一致。每个模块最大 2 MiB，整包最大 16 MiB。正式运行和隔离预览都会校验依赖内容，拒绝包外路径、绝对路径、URL 和动态导入。

## 生命周期与资源

请在 `activate(ctx)` 中同步注册所有声明的贡献，否则激活将失败；`deactivate(ctx)` 为可选清理钩子。激活阶段仅允许注册、订阅、创建定时器和读取配置，其他操作应延后至事件回调中执行。停用后宿主会释放相关资源，旧代次回调结果不再交付。

已启用且进入运行状态的插件发生故障时，宿主会在旧实例停止约 `2` 秒后尝试重启同一已授权版本。仅当重载成功并连续运行 `60` 秒后，才会恢复下一次自动重载机会。若启动失败或短时间内再次故障，宿主将保留故障记录，供用户在插件详情中手动重试。恢复模式下跳过自动重载。

宿主最多同时运行 `16` 个插件。Windows 上模块加载与单次脚本调用的预算为 `2` 秒线程 CPU 时间（不可读取时回退为实际经过时间）。事件循环持续忙满 `2` 秒后，宿主会投递一次探测；若未响应，再按 `2` 秒线程 CPU 时间（不可用时按实际经过时间）判定超时。空闲插件不运行宿主心跳。

每个插件的配额上限：`128` 个待完成请求、每秒 `200` 个服务请求、`64` 个定时器（最短间隔 `100 ms`）、`128` 个待交付事件；单条消息 `256 KiB`、存储 `1 MiB`、插件包 `512` 项／`16 MiB`；页面 XML `1 MiB`；列表与表格建议分页，单次最多 `2000` 行、`64` 列；日志最多 `200` 条、每条 `2048` 字符。请勿将密钥、完整认证头或完整档案写入日志。

更新并替换源包后，可在管理详情中执行热重载、审阅权限并处理草稿。不可变运行副本位于 `plugin-versions/`，直接编辑源文件不影响当前运行版本；激活或配置保存失败时会自动恢复旧运行版本。检查点与历史位于 `plugin-history/`，恢复日志位于 `plugin-recovery/`，私有存储位于 `plugin-data/<id>/storage.json`。回滚代码不会回滚私有存储或已产生的业务副作用。

启动参数 `--disable-plugins` 或管理页的恢复模式可跳过插件自动启动，保留故障记录并允许手动重新授权重试；恢复模式不会清除启用偏好。目前暂不支持插件间依赖或原生 DLL 插件。
