# JavaScript 插件 API v3 与 v2

插件采用 Qt 6.9.3 QJSEngine，在每插件工作线程执行 JS；原生 QWidget/Ela 页面由 GUI 线程使用 QtUiTools 动态加载 `.ui`，通过异步消息桥接。无需 WebEngine、QML 页面或插件编译器。仅安装可信插件：正式插件与宿主同进程，工作线程和私有路径检查不构成安全沙箱，UIAccess 下共享宿主权限。

## 安装和使用

1. 从托盘打开「插件中心」。将 `.ctxpkg` 拖入窗口，或点击「安装插件包」选择文件。Windows 安装版也可在资源管理器中双击打开。如果 Windows 阻止向增强置顶模式中的窗口拖放，请使用文件选择或双击打开。
2. 审阅插件信息和权限，然后确认安装。新插件安装后启用。同 ID 的插件可确认替换，保留原启用状态及私有数据。开发时也可从「更多 → 打开插件目录」进入 `plugins/`，复制标准插件目录，重新扫描并授权启用。示例见 `examples/plugins/`。
3. 每个有页面的运行中插件只占一个侧栏入口；宿主在内部使用 ElaPivot 切换主页面和其他页面，单页隐藏页签。管理卡的设置按钮定位清单中第一个设置页。
4. 在「设置 → 课程条」添加插件组件；实例设置以所属插件内部的动态页签打开，按稳定实例 ID 独立保存。无普通页面的插件仅在打开实例设置时出现临时入口。

5. API v3 插件可以提供独立窗口和快捷面板按钮。插件启用后即可创建置顶、全屏、透明及接收输入的窗口，无需额外授权。UIAccess 下插件与宿主共享权限，请仅启用可信插件。可在插件管理详情中选择「管理运行中的窗口」，显示、隐藏、关闭单个窗口或将其移回主屏幕。

切换页面保留实例与草稿。关闭插件中心处理中心内页面草稿，通过后销毁这些页面，独立窗口与后台插件继续运行。停用、重载、移除组件和退出均保留保存／放弃／取消守卫。主设置窗口不再拥有插件页面。

插件中心的「插件市场」使用云同步设置中的 CTX 服务地址，未配对也可以浏览。市场显示 GitHub 仓库所有者和 Release 标签。选择版本下载后，客户端核对包大小和 SHA-256，再打开相同的权限确认窗口。维护者把 `.ctxpkg` 附加到 GitHub Release，在 CTX 网页填写仓库即可投稿。更新时可在市场选择已上架的新版本，确认替换。

## 课程条外观预设

使用清单 v3、API v3，在 `contributions.courseBarPresets` 数组中声明最多 32 个 `{id, name, appearance}`，ID 遵循贡献 ID 规则，同一插件内唯一。参见[海洋系列示例](../../examples/plugins/ocean-presets/manifest.json)。纯预设插件保留入口 `export function activate(ctx) {}`，无需 JS 注册或额外权限。旧版宿主可能拒绝未知贡献类型。

插件运行时，用户在「设置 → 课程条 → 自定义外观 → 插件」选择预设。宿主按 `插件 ID/预设 ID` 区分来源，应用后在本地保存完整参数。插件更新、卸载不会修改已有外观。用户可以重新选择以获取新版。值为 `theme` 的颜色仍随应用主题色变化。

`appearance` 必须为对象，以下分组及组内字段均可省略，缺省项继承经典原版。`text.color`、`text.activeColor`、`notification.textColor` 仅支持固定颜色 `#RRGGBB`。其他颜色可使用 `#RRGGBB` 或 `theme`，不透明度为 0～100 的整数，0 表示完全透明。尺寸为 49 px 基准栏高下的整数，随栏高缩放。开关使用 JSON 布尔值。未知字段、非法类型和越界值会导致清单校验失败。

| 分组 | 字段 |
| --- | --- |
| `background` | `mode` 取 `solid`、`acrylic` 或 `transparent`，另有 `color`、`opacity`、`radius`（0～25，最多半栏高）。透明模式忽略底色和不透明度。系统不支持模糊时按底色和不透明度绘制。 |
| `border` | `enabled`、`color`、`opacity`、`width`（0～5） |
| `text` | `fontFamily`（1～128 字符）、`fontSize`（12～32）、`fontWeight`（100～900）、`color`、`activeColor` |
| `highlight` | `color`、`opacity`、`radius`（0～25） |
| `progress` | `enabled`、`color`、`trackColor`、`trackOpacity`、`height`（1～12）、`radius`（0～6） |
| `handle` | `color`、`opacity` |
| `notification` | `showIcon`（默认开启）、`iconSize`（12～45，默认 35）、`fontSize`（12～38，省略时取普通字号的 1.2 倍并四舍五入）、`color`（背景）、`textColor`（文字和铃铛） |

## 打包和分发

在插件中心打开插件详情并点击「打包插件」，即可将当前源文件打包为 `.ctxpkg`。导出前会静态校验清单与资源。也可以用常见 ZIP 工具压缩插件目录，例如在 PowerShell 中运行以下命令。

```powershell
Compress-Archive -LiteralPath .\org.example.tools -DestinationPath .\org.example.tools.zip
Rename-Item -LiteralPath .\org.example.tools.zip -NewName 'org.example.tools.ctxpkg'
```

如果插件使用隐藏文件，请选用能保留这些文件的 ZIP 工具。安装支持 Store 和 Deflate、UTF-8 文件名，`manifest.json` 可位于 ZIP 根目录或唯一的外层目录内。包最多 32 MiB，解压后最多 512 项、16 MiB。请打包插件代码和资源，私有存储和宿主数据由应用独立管理。

AI Agent 可以用 `package_plugin` 导出当前源文件，也可用 `install_plugin_package` 打开本地包的安装窗口。后者需要用户在窗口中审阅并确认权限。工具参数见[开发闭环](examples.md)。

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

页面 purpose 为 `function` 或 `settings`，新页面分别声明 `layoutPreset:"content"` 或 `"settings"`；组件声明 `ui`、可选 `settingsUi/previewText`，新组件设置页还声明 `settingsLayoutPreset:"settings"`；动作声明输入／输出 schema 和 requiredPermissions。清单见 [manifest.schema.json](manifest.schema.json)，类型见 [api.d.ts](api.d.ts)，控件能力目录见 [widgets.json](widgets.json)。控件目录同时供静态校验、宿主桥接与 Agent SDK 使用。标准设置页通过 PluginSection、PluginContentSlot、PluginSettingRow 和 PluginActionBar 编排业务内容，共用应用原生布局；功能页在统一页面容器中保留业务布局能力。旧页面缺省版式时兼容加载并提示，不改写源文件。课程条仅允许标准横向 `CourseBarItem`，开放展示项 `leftMargin` / `rightMargin`，其他字体、布局和样式沿用宿主，详见 UI 文档；旧清单的 `displayPolicy` 仍可加载，但不再影响收起后的显示。

支持 manifestVersion=3 和 apiVersion=2 或 3。其他版本显示「需要升级」，不执行或自动转换。迁移时将清单版本改为 3，并在有 pages 时声明 contributions.mainPage，引用其中一个页面 ID；没有页面时不得声明 mainPage。旧插件数据、历史、启用偏好和课程条配置保留。v2 的页面工厂与既有服务保持兼容，插件应自行读取旧 settings 结构，不得静默覆盖无法识别的数据。无需修改主配置版本。回滚到不兼容的旧清单会在替换源文件前失败。

普通应用设置与受限管理设置分别授权。受限写入包括为其他插件授权和撤权。档案批量编辑与设置接口详见 [公共服务](services.md)。

主页面显示为第一个页签，其余页面按清单声明顺序排列，动态实例设置追加在末尾。首次进入插件显示主页面，侧栏再次进入恢复本窗口内上次页签；“打开插件”明确定位主页面。ctx.ui.openPage(id) 选择所属插件及指定页签，加载失败通过回调返回错误。所有页面按需加载，跨插件切换保留草稿；保存守卫也覆盖隐藏页面，并定位正在处理的页面。

API v3 可增加 [独立窗口和快捷面板](ui.md#独立窗口与快捷面板)。声明窗口不自动生成侧栏入口，插件可自行在页面中放置按钮。纯窗口插件无需声明页面。

## 开发主题

- [UI 与控制器](ui.md)：Designer、动态控件、信号、保存守卫。
- [公共服务](services.md)：课程、档案、设置、网络、[音频和 TTS](services.md#声音与语音朗读)与原子配置。
- [动作](actions.md)：页面、Agent 与自动化共用业务入口。
- [示例与开发闭环](examples.md)：隔离预览、校验、发布与回滚。

JS 无 DOM、Node.js、require、fetch 或原生 npm；实测不支持 async function，使用 callback，不在生命周期返回 Promise。推荐将纯 JS 依赖打包为 `.mjs`。

## 生命周期与资源

`activate(ctx)` 中同步注册所有声明的贡献，否则激活失败；可选 `deactivate(ctx)`。激活阶段允许注册、订阅、定时器及配置读取，其他操作放到后续事件。停用后宿主释放资源，旧代次结果不再交付。

已启用且进入运行状态的插件发生故障时，宿主在旧实例停止后等待约 2 秒，并尝试重新启动同一已授权版本。重载成功并连续运行 60 秒后，才恢复下一次自动重载的机会。启动失败或短时间内再次故障时，保留故障记录，可在插件详情手动重试。恢复模式跳过自动重载。

最多同时运行 16 个插件。Windows 上模块加载和单次脚本调用的预算为 2 秒线程 CPU 时间，无法读取线程 CPU 时间时使用实际经过时间。事件循环持续忙 2 秒后，宿主投递一次探测。探测未响应时，再按 2 秒线程 CPU 时间（不可用时按实际经过时间）检查。空闲插件没有宿主心跳。

每个插件最多保留 128 个待完成请求、每秒 200 个服务请求、64 个定时器（最短 100ms）、128 个待交付事件。单条消息 256 KiB，存储 1 MiB，包 512 项／16 MiB。页面 XML 1 MiB；列表／表格建议分页，单次最多 2000 行、64 列。日志最多 200 条、每条 2048 字符。不要写入密钥、完整认证头或完整档案。

更新替换源包后在管理详情热重载，审阅权限并处理草稿。不可变运行副本位于 `plugin-versions/`，编辑源文件不改变当前版本；激活或配置保存失败恢复旧运行版本。检查点与历史位于 `plugin-history/`，恢复日志位于 `plugin-recovery/`，私有存储位于 `plugin-data/<id>/storage.json`。回滚代码不回滚私有存储或已发生的业务副作用。

`--disable-plugins` 或管理页恢复模式可跳过自动启动；故障记录保留，手动重新授权重试。恢复模式不清除启用偏好。暂不提供插件依赖或原生 DLL 插件。
