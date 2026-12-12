export function activate(ctx) {
    let display = null;
    let remaining = 1500;
    let deadline = 0;
    function label() { return deadline ? "暂停" : remaining === 1500 ? "开始" : remaining ? "继续" : "重新开始"; }
    function render() {
        if (!display) return;
        const mm = ("0" + Math.floor(remaining / 60)).slice(-2);
        const ss = ("0" + remaining % 60).slice(-2);
        display.set("remaining", {text: mm + ":" + ss});
        display.set("toggle", {text: label()});
    }
    function update() {
        ctx.quickPanel.updateButton("toggle", {name: label() + "计时", checked: !!deadline});
        render();
    }
    function toggle() {
        if (!remaining) remaining = 1500;
        deadline = deadline ? 0 : Date.now() + remaining * 1000;
        update();
    }
    ctx.ui.registerWindow("display", function (view) {
        display = view;
        view.on("toggle", "clicked", toggle);
        view.on("reset", "clicked", function () {
            deadline = 0;
            remaining = 1500;
            update();
        });
        render();
        return {destroy: function () { if (display === view) display = null; }};
    });
    ctx.quickPanel.addButton({id: "toggle", name: "开始计时", icon: "Clock",
        type: "callback", closePanelOnClick: false}, toggle);
    ctx.timers.every(1000, function () {
        if (!deadline) return;
        remaining = Math.max(0, Math.ceil((deadline - Date.now()) / 1000));
        if (!remaining) {
            deadline = 0;
            ctx.ui.openWindow("display");
            update();
        } else render();
    });
}
