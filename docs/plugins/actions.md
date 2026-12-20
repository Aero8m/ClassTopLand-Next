# 插件业务动作

在清单 `contributions.actions` 中声明 `id`、`name`、`description`、`inputSchema`、`outputSchema` 与 `requiredPermissions`（权限键数组），并在 `activate` 中同步调用 `ctx.actions.register(id, handler)`。`requiredPermissions` 仅可引用插件自身已声明的权限。

Schema 支持显式 `type`（`object`/`array`/`string`/`number`/`integer`/`boolean`/`null`）、`properties`、`required`、`additionalProperties`（默认 `false`）、`items`、`enum`、`maxItems`、`maxLength`、`minimum`、`maximum`。每份 Schema 上限 `16 KiB`，禁止使用未实现的 JSON Schema 关键字。输入与输出均由宿主校验。

```js
ctx.actions.register("summary", function (args, done, call) {
    ctx.courses.getSnapshot(function (error, snapshot) {
        done(error, error ? null : { text: snapshot.name });
    });
});
// 页面复用相同动作，避免复制业务规则：
ctx.actions.invoke("summary", {}, function (error, result) {});
```

`handler` 接收 `(args, done, call)`，通过 `done(error, result)` 完成一次回调。`call` 提供 `requestId`、`origin`、`isCanceled()` 和 `onCancel(fn)`，可用于取消网络请求等资源。默认超时 `30` 秒，可通过清单的 `timeoutMs` 设为 `100`～`60000` 毫秒；宿主最多支持 `64` 个并发动作。停用、重载、调用者销毁或取消后，旧结果不再交付，也不会自动重放。

AI Agent 通过 `list_plugin_actions` 分页发现摘要（`offset`/`limit`，默认 `20`、上限 `50`），指定 `plugin`/`action` 获取单个动作的完整 Schema，再通过 `call_plugin_action` 执行（`arguments_json` 为符合输入 Schema 的 JSON 对象或数组）。`ReadOnly` 仅发现动作；`Ask` 每次调用均需确认；`Yolo` 可直接调用已授权插件，但新插件启用或权限扩大仍须确认。插件无法获取 Agent shell、文件工具或供应商密钥，返回值仅作为工具数据。页面调用仅限本插件动作，不提供跨插件服务。

## 在自动化中提供选项

为 `contributions.actions` 中的声明添加 `automation` 字段。每条声明提供一种选项，插件可声明多个不同 ID。宿主会依据对象类型的 `inputSchema` 自动生成参数表单：数字、布尔、对象和数组按 JSON 输入，字符串直接填写。原有权限校验、超时和取消机制均予保留，`call.origin` 为 `"automation"`。

| `automation` | 使用方式 |
| --- | --- |
| `trigger` | 返回布尔值。宿主约每秒检查一次（上一次调用结束后才发起下一次），首次为真或由假变真时触发。 |
| `condition` | 在条件组内调用，返回布尔值。 |
| `action` | 在动作列表中执行，可选保存输出结果。 |
| `variable` | 在动作列表中读取插件值并写入指定变量，后续动作通过 `{变量名}` 引用。 |

例如，将以下声明加入动作数组：

```json
{
  "id": "isAfternoon",
  "name": "已到下午",
  "description": "按本机时间判断是否已过指定小时",
  "automation": "condition",
  "inputSchema": {
    "type": "object",
    "properties": {"hour": {"type": "integer", "minimum": 0, "maximum": 23}},
    "required": ["hour"],
    "additionalProperties": false
  },
  "outputSchema": {"type": "boolean"},
  "requiredPermissions": []
}
```

然后在入口的 `activate(ctx)` 中同步注册：

```js
ctx.actions.register("isAfternoon", function (args, done) {
    done(null, new Date().getHours() >= args.hour);
});
```

禁用或卸载插件后，档案会保留相应配置：缺少触发器时跳过检查，缺少正在调用的动作、条件或变量时终止本次流程；重新启用后即可恢复使用。旧版 `reminderRule.*` 接口仅用于管理兼容的单条文字提醒。
