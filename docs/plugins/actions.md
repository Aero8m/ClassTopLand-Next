# 插件业务动作

在清单 contributions.actions 中声明 id/name/description、inputSchema/outputSchema 和 requiredPermissions（权限 key 数组）；activate 中同步 `ctx.actions.register(id,handler)`。requiredPermissions 必须引用插件自身已声明的权限。

schema 支持显式 type（object/array/string/number/integer/boolean/null）、properties、required、additionalProperties（默认 false）、items、enum、maxItems、maxLength、minimum、maximum。每个 schema 最多 16 KiB；禁止使用未实现的 JSON Schema 关键字。输入与输出均由宿主校验。

```js
ctx.actions.register("summary", function(args,done,call) {
    ctx.courses.getSnapshot(function(error,snapshot) {
        done(error,error?null:{text:snapshot.name});
    });
});
// 页面复用相同动作，不复制业务规则：
ctx.actions.invoke("summary",{},function(error,result){});
```

handler 接受 `(args,done,call)`，使用 done(error,result) 完成一次。call 提供 requestId、origin、isCanceled() 和 onCancel(fn)，可解除网络请求等资源。默认 30 秒超时，清单 timeoutMs 可设 100～60000；宿主最多 64 个并发动作。停用、重载、调用者销毁或取消后旧结果不再交付，不自动重放。

Agent 用 list_plugin_actions 分页发现摘要（offset/limit，默认 20、最多 50），指定 plugin/action 获取单个动作完整 schema，再用 call_plugin_action 执行，arguments_json 是符合动作输入 schema 的 JSON 对象或数组。ReadOnly 只发现动作；Ask 每次确认；Yolo 可调用已授权插件，新插件启用或权限扩大仍须确认。插件不会得到 Agent shell、文件工具或供应商密钥；返回值只是工具数据。页面调用仅能访问本插件动作，不提供跨插件服务。

## 在自动化中提供选项

为 `contributions.actions` 中的声明添加 `automation` 字段。每条声明提供一种选项，插件可声明多个不同 ID。宿主按对象类型的 `inputSchema` 生成参数表单。数字、布尔、对象和数组按 JSON 输入，字符串直接填写。保留现有权限校验、超时和取消机制，`call.origin` 为 `automation`。

| automation | 使用方式 |
| --- | --- |
| trigger | 返回布尔值。约每秒检查一次，上一次调用结束后才发起下一次。首次为真或从假变真时触发。 |
| condition | 在条件组内调用，返回布尔值。 |
| action | 在动作列表中执行，可以保存结果。 |
| variable | 在动作列表中读取插件值，写入指定变量，后续动作使用 `{变量名}`。 |

例如，将下列声明加入动作数组。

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

在入口的 `activate(ctx)` 中同步注册。

```js
ctx.actions.register("isAfternoon", function (args, done) {
    done(null, new Date().getHours() >= args.hour);
});
```

禁用或卸载插件后，档案保留对应配置。缺少触发器时跳过检查，缺少正在调用的动作、条件或变量时终止本次流程。重新启用后可继续使用。旧版 `reminderRule.*` 接口只管理兼容的单条文字提醒。
