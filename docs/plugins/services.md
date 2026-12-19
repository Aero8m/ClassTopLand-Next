# API v2 与 v3 公共服务

具体参数以 [api.d.ts](api.d.ts) 为准。全部异步服务使用 `(error,result)`，返回 cancel/dispose 句柄；取消不撤销已经完成的原子提交。不要自动重试会改变业务含义的冲突操作。

- courses.getSnapshot：需要 courses=read；返回当前已解析课表及当前／下一节课程状态，不依赖课程条是否开启。订阅 courses.stateChanged/tableChanged 或 course.started/ended/startingSoon 获取变化。
- `profiles.getCurrent/applyChanges` 使用 `profiles: read-current / write-current`。提交时携带快照的 `session`、`revision`（请求字段 `expectedRevision`）和实体 `ref`。一批可提交 1～64 项。`week.select` 的 `weekId: ""` 恢复自动匹配，`profile.updateInfo` 的 `semesterStartDate: null` 清除学期起始日。`date.substitute` 的 `classIndex` 从 0 开始，`reminderRule.*` 用规则 ID 定位。提交结果的 `canceledDates` 列出因课表来源变化而取消的日期。
- 旧版 `settings.get/update` 使用 `settings: read / write`，支持主题色、主题模式、课程条开关、高度（24～200）和组件间距（0～100）。`read-config / write-config` 也可调用对应的旧接口。
- theme.changed：广播当前色彩和主题模式；Ela 控件自行跟随宿主主题。
- storage.get/set/remove：插件私有 JSON key/value；损坏或未知 schema 报错并保留文件，不自动恢复默认值覆盖。
- config.read(key)/commit(key,expectedRevision,value)：私有存储的版本检查接口。revision 为字符串，任何私有存储写入推进 revision。旧 schemaVersion=1 缺少 revision 时按 0 读取，首次写入原子添加字段。缺失 key 返回 exists=false，存储 null 返回 exists=true/value=null。
- view.config：页面操作私有 settings key；组件操作主配置对应实例，业务数据结构由插件定义。
- http.request：需要 network.origins；支持 GET/POST/PUT/PATCH/DELETE/HEAD。最多 8 并发、100ms～60s、5 次重定向，重定向重新授权，跨 origin 移除认证头；非 2xx 通过 status 表达，不忽略 TLS 错误。
- notifications.show：需要 notifications=true，每插件至少间隔 3 秒。预览中禁止 HTTP 和系统通知。
- timers、events、log：后台 activate 中创建的资源随插件停止释放；页面和独立窗口工厂中创建的资源随视图销毁释放。隐藏窗口会保留这些资源。
- API v3 可通过 `ctx.events.on("screens.changed", handler)` 获取更新后的屏幕列表。窗口、屏幕和快捷面板接口见 [独立窗口与快捷面板](ui.md#独立窗口与快捷面板)。

## 声音与语音朗读

API v2、v3 均可用。清单声明 `"permissions": {"audio": true}`，更新时新增权限需要重新授权。播放网络音频还要在 `network.origins` 声明来源。以下示例在激活时注册定时器，在定时回调里播放一次提示音。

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
| `ctx.audio.play({file:"assets/bell.wav"}, cb)` | 使用包内相对路径，支持 WAV 和 MP3。 |
| `ctx.audio.play({url:"https://example.com/bell.mp3"}, cb)` | 通过宿主下载后播放，支持 HTTP 和 HTTPS。单文件最大 16 MiB，下载超时 15 秒，每次重定向重新检查来源，最多 5 次。 |
| `ctx.audio.speak({text:"请准备上课", locale:"zh-CN", rate:0, pitch:0}, cb)` | 使用系统语音。文字长度为 1～1000，语速和音调各为 -1～1。可用 `voice` 指定语音名称，省略语言及语音时使用系统默认值。 |
| `ctx.audio.getSounds(cb)` | 返回内置音 ID 数组，目前有 `bell`、`soft`、`double`。 |
| `ctx.audio.getVoices(cb)` | 返回可用语音对象数组，每项含 `name` 和 `locale`。 |
| `ctx.audio.getState(cb)` | 返回本插件状态 `idle`、`downloading`、`queued` 或 `playing`。 |
| `ctx.audio.stop(cb)` | 取消本插件正在加载、排队或播放的声音。 |

`play` 的 `builtin`、`file`、`url` 三选一。播放和朗读共用每插件 500 毫秒的最短请求间隔，音量 `volume` 为 0～100 的整数，默认 80。新请求替换本插件之前的任务。宿主按顺序播放，正式课程提醒会打断插件声音。停用和重载会清理原运行实例的任务。课程条与提醒开关不控制插件主动播放的声音。

播放完成后回调，失败时检查 `error.code`，例如 `PERMISSION_DENIED`、`RATE_LIMITED`、`AUDIO_ERROR`、`CANCELED`。调用返回句柄的 `cancel()` 会同时移除回调。隔离预览只校验请求并返回 `{simulated:true}`，不下载、不发声。普通设置接口不开放本机提醒声音配置。

### 朗读策略

`ctx.audio.speak()` 默认使用系统语音。需要自然语音时，在清单中同时声明 `"audio":true` 和 `"onlineTts":true`。用户需授权新增权限；提醒设置默认启用 Edge TTS，关闭后插件不会提交在线合成请求。在线合成会把朗读文本发给微软，插件不能指定合成服务地址，授权不包含通用网络访问。

```javascript
ctx.audio.speak({text: "请带好雨具。", strategy: "preferOnline"}, function (error) {
    if (error) ctx.log.warn(error.message);
});
```

| strategy | 行为 |
| --- | --- |
| `offline`（默认） | 使用系统语音，不读取在线语音缓存。 |
| `preferOnline` | 命中缓存就播放。缺失时最多等待 3 秒，超时、失败、离线、未获在线授权或未启用时回退到系统语音。 |
| `cacheOnly` | 只读缓存，缺失返回 `CACHE_MISS`。未获在线授权或未启用时返回 `PERMISSION_DENIED`。 |

在线音色由宿主设置决定，`voice`、`locale` 只用于系统语音。未知策略返回 `INVALID_ARGUMENT`。等待合成时状态为 `queued`。停用、重载或取消会终止请求。隔离预览只模拟调用，不访问真实缓存或网络。动态音频缓存上限为 32 MiB，按写入时间清理最早的条目。Edge TTS 使用微软的非公开接口，服务不可用时无法生成新缓存。

## 应用设置

普通读取使用 `settings: "read-config"`，普通写入使用 `settings: "write-config"`。`settings.getConfig("ordinary", callback)` 返回外观、课程条、桌面倒计时、提醒、窗口拦截规则和自动更新。用该快照的版本调用 `settings.updateConfig({ expectedRevision, changes }, callback)`。对象按字段合并，数组整体替换。组件 `settings` 仅对组件所属插件可见和可写。调整其他插件的组件布局时，宿主按相同的 `instanceId` 和 `typeId` 保留其设置。未知字段或参数无效时整批拒绝。写盘成功而系统应用失败时，回调返回 `APPLY_FAILED` 和已保存的版本。

受限读取使用 `restrictedSettings: "read"`，受限写入使用 `restrictedSettings: "write"`。`settings.getConfig("restricted", callback)` 返回当前档案、增强置顶、插件、Agent 和集控设置。`settings.manage({ expectedRevision, op, ...args }, callback)` 每次执行一项操作。`cloud.*` 使用 `config.cloud.revision`，其他操作使用快照顶层的 `revision`。

| 操作 | 行为 |
| --- | --- |
| `profile.select`、`uiAccess.set`、`plugin.recover` | 通过宿主准备重启。`restartAccepted` 表示重启已交接。未保存的编辑或并发操作会阻止重启。Windows 负责增强置顶所需的系统授权。 |
| `plugin.authorize`、`plugin.setEnabled` | 传入其他插件的 `pluginId` 和当前版本的 `fingerprint`。可批准或撤销该版本声明的整组权限，包括受限写入。撤权同时停用目标。启用要求已有授权。 |
| `agent.saveProvider`、`agent.removeProvider`、`agent.setProviderKey` | 管理模型供应商。用 `apiKey: ""` 在 `setProviderKey` 中清除密钥。读取时仅返回 `hasApiKey`。 |
| `agent.setDefaultModel`、`agent.setWorkspaces`、`agent.setSaveHistory` | 设置默认模型、工作区和对话历史保存偏好。 |
| `cloud.setOrigin`、`cloud.setEnabled`、`cloud.pair`、`cloud.unbind` | 配对完成后返回集控快照。使用 `profile.select` 单独切换云端档案。已绑定时先解绑才能更改地址。配对码只作输入，设备密钥由集控服务保管。 |

授权后的调用无需再次确认。隔离预览可编辑普通设置的临时副本。`CONFLICT` 表示版本已变化，`EDITOR_DIRTY` 表示有未保存的草稿，`SAVE_FAILED` 表示保存失败。主配置和档案各自原子提交，集控、凭据存储和重启交接各自走对应服务。

插件 ID 为小写反向域名，最长 128 字符。局部贡献 ID 为字母开头的字母、数字、下划线或连字符，最长 64 字符。扩大清单权限需要重新授权。
