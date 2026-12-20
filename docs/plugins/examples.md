# 示例与 Agent 开发闭环

全部示例均使用清单 v3，兼容示例使用 JS API v2，独立窗口示例使用 JS API v3。课程助手的 `mainPage` 为 `details`，常规与显示设置通过宿主 `ElaPivot` 切换；HTTP 与档案示例各含一个主页面（隐藏页签）；后台示例不声明 `mainPage`。Agent 创建模板默认无页面，新增 `pages` 时须同步声明 `mainPage`。`validate_plugin`、正式加载与隔离预览共用同一套清单校验规则；预览初始化后默认定位至 `mainPage`，向 `navigate` 传入无效目标或加载失败时会返回错误。旧清单迁移及不兼容历史版本的回滚规则见 [README](README.md)。

## 示例插件

### API v3 示例

- `org.classtopland.next-course`：基于课程快照与课程事件实时显示下节课。
- `org.classtopland.desktop-clock`：自动显示桌面时钟。点击快捷面板的「调整时钟位置」拖动时间数字，再点击「锁定位置」保存并恢复鼠标穿透；「时钟换屏」可切换目标屏幕。
- `org.classtopland.toolbox`：在插件页与快捷面板中打开点名窗口，支持复用实例、新开实例及动态分组抽签窗口。
- `org.classtopland.pomodoro`：计时任务随插件后台运行，快捷按钮可切换计时状态，关闭窗口仅隐藏。

隔离预览支持以下 API v3 操作：使用 `windows` 查询实例、`buttons` 查询全部按钮、`clickButton` 传入顶层 `id` 模拟点击；使用 `openWindow` 传入 `arguments: {id, options}` 打开清单模板；使用 `screenshot` 传入顶层 `instanceId` 截取独立窗口，或传入 `arguments: {"target": "quickPanel"}` 截取快捷面板（默认仍截取插件中心）；使用 `closeCenter` 触发插件中心关闭流程；使用 `suppressWindows` 传入 `arguments: {"hidden": true}` 模拟统一隐藏（`false` 恢复）。在 Agent 的 `inspect_plugin_preview` 中请将 `arguments` 序列化为 `arguments_json`。

### API v2 示例

- `org.classtopland.example-tools`：演示课程详情表格、动态控件创建、两页共享设置、课程条与实例设置以及课程摘要动作。`general.ui`、`display.ui` 与 `component-settings.ui` 展示标准分组、设置行及操作栏；`settings.mjs` 演示配置冲突合并和 dirty 守卫，并通过 `ActionBar.message` 反馈状态。
- `org.classtopland.background-demo`：演示无页面后台订阅与查询动作；关闭插件中心不影响后台运行。
- `org.classtopland.http-demo`：演示页面与 Agent 共用的网络动作（支持取消）；隔离预览中会明确拒绝外部网络请求。
- `org.classtopland.profile-demo`：演示档案写入与版本化设置提交，可在 Agent 中调用 `addSubject` 或 `setComponentSpacing`，请在隔离环境中体验。

## Agent 开发闭环

Agent 开发前应先调用 `list_plugins` / `open_plugin`（仅查看时传 `access=read`）。首次修改或调用 `preview_plugin` 时须取得仅限本轮、本插件的编辑授权，Yolo 模式亦不例外。修改源文件前须先调用 `read_file`；首次写入前会自动建立包检查点，编辑期间当前运行版本保持不变。

- **打包与安装**：`package_plugin({"id": "org.example.tools", "path": "org.example.tools-2.0.0.ctxpkg"})` 会先静态校验当前源文件，再导出到会话工作区（可省略 `id` 以使用当前插件）；输出路径必须位于插件目录之外且尚不存在。`install_plugin_package({"path": "org.example.tools-2.0.0.ctxpkg"})` 会打开安装窗口，待用户审阅并确认权限后返回结果。两个工具均支持绝对路径。
- **获取 SDK 文档**：`get_plugin_sdk` 按 `overview`/`ui`/`services`/`actions`/`examples`/`widgets`/`types`/`manifest` 返回对应文档。`widgets` 默认返回类名列表，指定 `widget` 可获取该类的属性、信号与操作。上下文压缩会按主题保留最新 SDK；空间不足时自动暂停，避免反复拉取或丢失最新工具结果。
- **静态校验**：`validate_plugin` 会依据页面、组件设置、课程条用途及 `layoutPreset` 校验清单、UI XML、布局、控件类别、唯一 `objectName`、包内资源与静态贡献契约。新设置页使用 `settings` 标准结构，新功能页使用 `content` 统一页面容器，课程条设置页须声明 `settingsLayoutPreset`。旧布局报告 `UI_LAYOUT_LEGACY`，旧样式的兼容诊断记入插件日志；课程条仅允许根 `QHBoxLayout` 和 `CourseBarItem`。激活时还会进一步核对 JS 注册契约。静态校验不代表 JS 业务逻辑或 UI 视觉效果正确。
- **隔离预览**：`preview_plugin` 会将源包冻结至临时目录，并启动当前应用的独立后台预览进程执行——不显示插件中心、课程条组件或弹出窗口，也不激活窗口或抢占焦点，同时完整保留控件树检查、属性读写、调用、页面导航与截图能力。预览使用临时主配置、档案、存储及模拟课程，禁用宿主 HTTP 与系统通知，不连接真实用户档案（但预览仍运行可信代码，不构成操作系统沙箱）。内部布局与 `show`/`hide` 生命周期仍会执行，`tree` 中的 `visible` 仅代表内部控件可见状态，不表示窗口已映射到桌面。
- **检查与交互**：`inspect_plugin_preview` 支持 `tree`、`logs`、`navigate`、`get`、`set`、`invoke`、`screenshot` 及上文列出的窗口与快捷面板操作。`navigate` 传 `page` 定位页面（空字符串定位 `mainPage`），也可传 `componentInstance` 定位组件实例设置。请先读取 `tree` 获取 `instanceId`/`objectName`，核对 `mode`、`layoutPreset`、`diagnostics`、`font`、`geometry`、`layout`、`layoutRole`、`hostManagedLayout`、`backgroundManaged` 和 `pending`，再通过 `arguments_json` 执行操作。`UI_UNATTACHED_WIDGET` 表示动态控件尚未挂入布局或原生页面容器；`UI_CONTENT_SLOT_EMPTY` 表示标准组件仍缺少业务内容。`invoke` 的 `click` 可点击按钮，`set` 设置输入属性时会触发插件信号。截图会展示在聊天中供人工检查；当前文本模型无法直接查看截图，请勿声称已完成视觉验收。截图保存于 `agent/previews`，进程临时数据会在 `stop_plugin_preview` 或任务停止时清理。
- **发布与回滚**：预览不会替换当前运行版本；预览后若修改了源文件，必须重新预览再发布。任务完成时会静态校验并自动热发布，保留原有停用状态；首次启用及新增权限仍需用户确认。若发布失败，将继续运行旧版本并保留源文件供修复。通过版本历史或撤销本轮修改可恢复代码与资源，私有数据不受影响。
