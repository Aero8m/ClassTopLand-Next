# API v2 与 v3 公共服务

具体参数定义以 [api.d.ts](api.d.ts) 为准。所有异步服务均采用 `(error, result)` 回调，并返回 `cancel`/`dispose` 句柄；取消操作不会撤销已完成的原子提交。请勿自动重试可能改变业务语义的冲突操作。

- **`courses.getSnapshot`**：需 `courses: "read"`。返回当前已解析课表及当前／下一节课程状态，不依赖课程条是否开启。可订阅 `courses.stateChanged`、`courses.tableChanged`、`course.started`、`course.ended` 或 `course.startingSoon` 获取变化。
- **`profiles.getCurrent` / `applyChanges`**：需 `profiles: "read-current"` / `"write-current"`。提交时携带快照的 `session`、`revision`（请求字段 `expectedRevision`）与实体 `ref`，单批支持 `1`～`64` 项。`week.select` 传 `weekId: ""` 恢复自动匹配；`profile.updateInfo` 传 `semesterStartDate: null` 清除学期起始日；`date.substitute` 的 `classIndex` 从 `0` 开始；`reminderRule.*` 按规则 ID 定位。返回值中的 `canceledDates` 列出因课表来源变化而取消的日期。
- **旧版 `settings.get` / `update`**：需 `settings: "read"` / `"write"`（`read-config` / `write-config` 也可调用对应旧接口），支持主题色、主题模式、课程条开关、高度（`24`～`200`）和组件间距（`0`～`100`）。
- **`theme.changed`**：广播当前色彩与主题模式；Ela 控件会自动跟随宿主主题。
- **`storage.get` / `set` / `remove`**：插件私有 JSON 键值存储。文件损坏或存在未知 schema 时报错并保留原文件，不会以默认值覆盖。
- **`config.read(key)` / `commit(key, expectedRevision, value)`**：私有存储的版本校验接口。`revision` 为字符串，每次写入都会推进版本；旧 `schemaVersion: 1` 缺少 `revision` 时按 `0` 读取，首次写入时原子补齐字段。缺失键返回 `exists: false`，存储 `null` 返回 `exists: true` 与 `value: null`。
- **`view.config`**：页面操作私有 `settings` 键；组件操作主配置中对应的实例，数据结构由插件自定义。
- **`http.request`**：需 `network.origins`。支持 `GET`、`POST`、`PUT`、`PATCH`、`DELETE`、`HEAD`；最多 `8` 并发，超时 `100 ms`～`60 s`，最多 `5` 次重定向（重定向重新检查授权，跨 origin 移除认证头）；非 2xx 状态通过 `status` 返回，不忽略 TLS 错误。
- **`notifications.show`**：需 `notifications: true`，单插件两次调用间隔至少 `3` 秒。隔离预览中禁止真实 HTTP 和系统通知。
- **`timers`、`events`、`log`**：在 `activate` 中创建的资源随插件停止释放；在页面和独立窗口工厂中创建的资源随视图销毁释放（隐藏窗口时保留）。
- **屏幕变化（API v3）**：可通过 `ctx.events.on("screens.changed", handler)` 获取更新后的屏幕列表。窗口、屏幕及快捷面板接口详见[独立窗口与快捷面板](ui.md#独立窗口与快捷面板)。

## 声音与语音朗读

API v2、v3 均可用。请在清单中声明 `"permissions": {"audio": true}`（更新新增权限需重新授权）；播放网络音频还须在 `network.origins` 中声明来源。以下示例在激活时注册定时器，并在回调中播放提示音：

```javascript
export function activate(ctx) {
    ctx.timers.after(1000, function () {
        ctx.audio.play({ builtin: "bell", volume: 60 }, function (error) {
            if (error) ctx.log.warn(error.message);
        });
    });
}
```

| 调用 | 行为 |
| --- | --- |
| `ctx.audio.play({file: "assets/bell.wav"}, cb)` | 播放包内相对路径的音频，支持 WAV 和 MP3。 |
| `ctx.audio.play({url: "https://example.com/bell.mp3"}, cb)` | 由宿主下载后播放，支持 HTTP 与 HTTPS。单文件上限 `16 MiB`，下载超时 `15` 秒，最多 `5` 次重定向（每次重新校验来源）。 |
| `ctx.audio.speak({text: "请准备上课", locale: "zh-CN", rate: 0, pitch: 0}, cb)` | 使用系统语音朗读。文本长度 `1`～`1000`，语速与音调范围均为 `-1`～`1`；可用 `voice` 指定语音名称，省略语言与语音时使用系统默认值。 |
| `ctx.audio.getSounds(cb)` | 返回内置音 ID 数组，当前包含 `bell`、`soft`、`double`。 |
| `ctx.audio.getVoices(cb)` | 返回可用语音对象数组，每项含 `name` 和 `locale`。 |
| `ctx.audio.getState(cb)` | 返回本插件当前状态：`idle`、`downloading`、`queued` 或 `playing`。 |
| `ctx.audio.stop(cb)` | 取消本插件正在加载、排队或播放的声音。 |

`play` 的 `builtin`、`file`、`url` 三选一。播放与朗读共用每插件 `500 ms` 的最小请求间隔，音量 `volume` 为 `0`～`100` 的整数（默认 `80`）。新请求会替换本插件的旧任务；宿主按顺序播放，正式课程提醒会打断插件声音。停用与重载会清理旧实例任务，课程条及提醒开关不影响插件主动发声。

播放完成后触发回调；失败时请检查 `error.code`（如 `PERMISSION_DENIED`、`RATE_LIMITED`、`AUDIO_ERROR`、`CANCELED`）。调用返回句柄的 `cancel()` 会同时移除回调。隔离预览仅校验参数并返回 `{simulated: true}`，不下载也不发声。普通设置接口不开放本机提醒声音配置。

### 朗读策略

`ctx.audio.speak()` 默认使用系统语音。如需自然语音，请在清单中同时声明 `"audio": true` 和 `"onlineTts": true` 并取得用户授权；提醒设置默认启用 Edge TTS，关闭后插件不会发起在线合成请求。在线合成会将朗读文本发送至微软，插件不可指定服务地址，该授权亦不包含通用网络访问权限。

```javascript
ctx.audio.speak({text: "请带好雨具。", strategy: "preferOnline"}, function (error) {
    if (error) ctx.log.warn(error.message);
});
```

| `strategy` | 行为 |
| --- | --- |
| `offline`（默认） | 仅使用系统语音，不读取在线语音缓存。 |
| `preferOnline` | 命中缓存时直接播放；缺失时最多等待 `3` 秒，超时、失败、离线、未授权或未启用时回退至系统语音。 |
| `cacheOnly` | 仅读取缓存，缺失时返回 `CACHE_MISS`；未获在线授权或未启用时返回 `PERMISSION_DENIED`。 |

在线音色由宿主设置决定，`voice` 与 `locale` 仅对系统语音生效。未知策略返回 `INVALID_ARGUMENT`。等待合成期间状态为 `queued`，停用、重载或取消会终止请求。隔离预览仅模拟调用，不访问真实缓存或网络。动态音频缓存上限为 `32 MiB`，按写入时间淘汰最早条目。Edge TTS 使用微软非公开接口，服务不可用时无法生成新缓存。

## 应用设置

普通读取使用 `settings: "read-config"`，普通写入使用 `settings: "write-config"`。`settings.getConfig("ordinary", callback)` 返回外观、课程条、桌面倒计时、提醒、窗口拦截规则和自动更新设置。使用快照中的版本调用 `settings.updateConfig({ expectedRevision, changes }, callback)`：对象按字段合并，数组整体替换；组件 `settings` 仅对所属插件可见与可写，调整其他插件的组件布局时，宿主会按相同的 `instanceId` 与 `typeId` 保留其设置。存在未知字段或无效参数时整批拒绝；若写盘成功但系统应用失败，回调会返回 `APPLY_FAILED` 及已保存版本。

受限读取使用 `restrictedSettings: "read"`，受限写入使用 `restrictedSettings: "write"`。`settings.getConfig("restricted", callback)` 返回当前档案、增强置顶、插件、Agent 与集控设置。`settings.manage({ expectedRevision, op, ...args }, callback)` 每次执行单项操作：`cloud.*` 使用 `config.cloud.revision`，其余操作使用快照顶层的 `revision`。

| 操作 | 行为 |
| --- | --- |
| `profile.select`、`uiAccess.set`、`plugin.recover` | 通过宿主准备重启，`restartAccepted` 表示重启已交接。未保存编辑或并发操作会阻止重启；Windows 负责增强置顶所需的系统授权。 |
| `plugin.authorize`、`plugin.setEnabled` | 传入目标插件的 `pluginId` 与当前版本的 `fingerprint`。可批准或撤销该版本声明的整组权限（含受限写入）；撤权会同步停用目标插件，启用前需已有授权。 |
| `agent.saveProvider`、`agent.removeProvider`、`agent.setProviderKey` | 管理模型供应商。向 `setProviderKey` 传入 `apiKey: ""` 可清除密钥；读取结果仅返回 `hasApiKey`。 |
| `agent.setDefaultModel`、`agent.setWorkspaces`、`agent.setSaveHistory` | 配置默认模型、工作区与对话历史保存偏好。 |
| `cloud.setOrigin`、`cloud.setEnabled`、`cloud.pair`、`cloud.unbind` | 配对完成后返回集控快照，如需切换云端档案请另行调用 `profile.select`。已绑定时须先解绑再更改地址；配对码仅作输入，设备密钥由集控服务保管。 |

已授权的调用无需再次确认；隔离预览允许编辑普通设置的临时副本。错误码 `CONFLICT` 表示版本已变更，`EDITOR_DIRTY` 表示存在未保存草稿，`SAVE_FAILED` 表示落盘失败。主配置与档案分别采用原子提交，集控、凭据存储及重启交接各自由对应服务处理。

插件 ID 须为小写反向域名，最长 `128` 字符；局部贡献 ID 须以字母开头，仅含字母、数字、下划线或连字符，最长 `64` 字符。扩大清单权限后需重新授权。
