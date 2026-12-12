export function activate(ctx) {
    const width = 310, height = 105;
    let position = {};
    let clock = null;
    let editing = false;
    let busy = true;

    function fail(error) {
        busy = false;
        ctx.log.error(error.message);
        if (editing && clock) clock.view.set("lock", {text: "保存失败，点击重试"});
    }

    function updateControls() {
        ctx.quickPanel.updateButton("position", {
            name: editing ? "锁定时钟位置" : "调整时钟位置",
            icon: editing ? "Lock" : "ArrowsUpDownLeftRight",
            tooltip: editing ? "保存当前位置并恢复鼠标穿透" : "拖动桌面时钟，再点击锁定位置保存",
            checked: editing
        });
        ctx.quickPanel.updateButton("rotate", {enabled: !editing});
        if (clock) {
            clock.view.set("clock", {TextPixelSize: editing ? 32 : 48});
            clock.view.set("lock", {visible: editing, text: "锁定位置"});
        }
    }

    function screenFor(screens) {
        return screens.find(function (s) { return s.name === position.screen; })
            || screens.find(function (s) { return s.primary; }) || screens[0];
    }

    // Use work-area fractions so a monitor or DPI change keeps the clock on screen.
    function placement(screen, saved) {
        const area = screen.availableGeometry;
        const dx = Math.max(0, area.width - width);
        const dy = Math.max(0, area.height - height);
        return {
            screen: screen.name, anchor: "topLeft",
            offsetX: typeof saved.x === "number" ? Math.round(dx * saved.x) : Math.max(0, dx - 32),
            offsetY: typeof saved.y === "number" ? Math.round(dy * saved.y) : Math.min(dy, 82)
        };
    }

    function show(screen, adjust) {
        const options = placement(screen, position);
        options.alwaysOnTop = adjust;
        options.alwaysOnBottom = !adjust;
        options.clickThrough = !adjust;
        options.draggable = adjust;
        options.cursor = adjust ? "SizeAllCursor" : "ArrowCursor";
        ctx.ui.openWindow("display", options, function (error) {
            if (error) return fail(error);
            editing = adjust;
            busy = false;
            updateControls();
        });
    }

    function save(screen, next) {
        ctx.storage.set("position", next, function (error) {
            if (error) return fail(error);
            position = next;
            show(screen, false);
        });
    }

    function fraction(value, span) {
        return span > 0 ? Math.max(0, Math.min(1, value / span)) : 0;
    }

    function togglePosition() {
        if (busy) return;
        busy = true;
        ctx.ui.getScreens(function (error, screens) {
            if (error || !screens.length) return fail(error || {message: "没有可用屏幕"});
            if (!editing || !clock) return show(screenFor(screens), true);
            clock.win.get("geometry", function (error, rect) {
                if (error) return fail(error);
                const x = rect.x + rect.width / 2, y = rect.y + rect.height / 2;
                const screen = screens.find(function (s) {
                    const g = s.geometry;
                    return x >= g.x && x < g.x + g.width && y >= g.y && y < g.y + g.height;
                }) || screenFor(screens);
                const area = screen.availableGeometry;
                save(screen, {
                    screen: screen.name,
                    x: fraction(rect.x - area.x, area.width - rect.width),
                    y: fraction(rect.y - area.y, area.height - rect.height)
                });
            });
        });
    }

    ctx.ui.registerWindow("display", function (view, win) {
        clock = {view: view, win: win};
        function pad(n) { return ("0" + n).slice(-2); }
        function tick() {
            const now = new Date();
            view.set("clock", {text: [now.getHours(), now.getMinutes(), now.getSeconds()].map(pad).join(":")});
        }
        tick();
        ctx.timers.every(1000, tick);
        view.on("lock", "clicked", togglePosition);
        win.on("destroyed", function () {
            clock = null;
            editing = busy = false;
            updateControls();
        });
        return {};
    });

    ctx.quickPanel.registerButton("position", togglePosition);
    ctx.quickPanel.registerButton("rotate", function () {
        if (busy || editing) return;
        busy = true;
        ctx.ui.getScreens(function (error, screens) {
            if (error || !screens.length) return fail(error || {message: "没有可用屏幕"});
            const screen = screens[(screens.indexOf(screenFor(screens)) + 1) % screens.length];
            save(screen, Object.assign({}, position, {screen: screen.name}));
        });
    });
    ctx.events.on("screens.changed", function (event) {
        if (!busy && !editing && clock && event.screens.length)
            clock.win.set(placement(screenFor(event.screens), position));
    });

    function start(saved) {
        position = saved;
        ctx.ui.getScreens(function (error, screens) {
            if (error || !screens.length) return fail(error || {message: "没有可用屏幕"});
            show(screenFor(screens), false);
        });
    }
    ctx.storage.get("position", function (error, saved) {
        if (error) ctx.log.error(error.message);
        if (saved && typeof saved === "object") return start(saved);
        // Version 1.0 only stored the screen name.
        ctx.storage.get("screen", function (error, screen) {
            if (error) ctx.log.error(error.message);
            start({screen: typeof screen === "string" ? screen : ""});
        });
    });
}
