export function activate(ctx) {
    ctx.ui.registerWindow("display", function (view) {
        function update(snapshot) {
            const next = snapshot.valid && snapshot.classes[snapshot.nextClassIndex];
            view.set("subject", {text: next ? next.subject : snapshot.valid ? "今日课程已结束" : "暂无课表"});
            view.set("period", {text: next ? next.startTime + " – " + next.endTime : ""});
        }
        ctx.courses.getSnapshot(function (error, data) {
            if (error) ctx.log.error(error.message);
            else update(data);
        });
        ctx.events.on("courses.stateChanged", update);
        ctx.events.on("courses.tableChanged", update);
        return {};
    });
    ctx.ui.openWindow("display");
}
