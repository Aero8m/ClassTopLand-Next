export function activate(ctx) {
    ctx.ui.registerPage("home", function (view) {
        view.on("open", "clicked", function () { ctx.ui.openWindow("display"); });
        view.on("another", "clicked", function () {
            ctx.ui.openWindow("display", {newInstance: true});
        });
        view.on("dynamic", "clicked", function () {
            ctx.ui.createWindow({ui: "window.ui", title: "分组抽签", width: 340, height: 240}, function (view) {
                return picker(view, 8);
            });
        });
        return {};
    });

    function picker(view, count) {
        view.set("draw", {text: "抽取 1 至 " + count + " 号"});
        view.on("draw", "clicked", function () {
            view.set("number", {text: "第 " + (1 + Math.floor(Math.random() * count)) + " 号"});
        });
        view.on("home", "clicked", function () { ctx.ui.openPage("home"); });
        return {};
    }
    ctx.ui.registerWindow("display", function (view) { return picker(view, 40); });
}
