/** Plugin API v2 and v3. Qt 6.9.3 QJSEngine, callback-based; no DOM/Node/fetch/async function. */
export type Json = null | boolean | number | string | Json[] | { [key: string]: Json };
export type Values = { [key: string]: Json };
export interface HostError { code: string; message: string; requestId?: string; }
export type Callback<T> = (error: HostError | null, result: T) => void;
export interface Disposable { dispose(): void; }
export interface Handle extends Disposable { cancel(): void; }
export interface ConfigSnapshot { exists: boolean; value?: Json; revision: string; }
export interface ConfigStore {
    read(callback: Callback<ConfigSnapshot>): Handle;
    commit(expectedRevision: string, value: Json, callback: Callback<{ revision: string }>): Handle;
}
/** Optional fields at the manifest v3 root. */
export interface PluginAppearance {
    /** Management page icon: package-relative image path (PNG/JPG/ICO/BMP/WebP) or ElaIconType::IconName key. Default: PuzzlePiece (also used when None). */
    icon?: string;
    /** Exact ElaIconType::IconName key for the plugin sidebar entry. Default: PuzzlePiece (inherits icon if icon is an ElaIconType key and sidebarIcon is omitted); None hides it. */
    sidebarIcon?: string;
}
/** Manifest v3 page. layoutPreset may be omitted for legacy layout compatibility. */
export type PageContribution = { id: string; name: string; ui: string } & (
    { purpose: "settings"; layoutPreset?: "settings" } |
    { purpose: "function"; layoutPreset?: "content" }
);
/** Host-owned navigation: mainPage is the first tab, followed by declaration order.
 * The mainPage ID must exist in pages; no-page plugins must omit mainPage.
 */
export type PageNavigationContributions =
    { mainPage: string; pages: [PageContribution, ...PageContribution[]] } |
    { mainPage?: never; pages?: [] };
export interface ComponentSettingsContribution {
    settingsUi?: string;
    settingsLayoutPreset?: "settings"; // Requires settingsUi. Omitted = legacy layout.
}
export interface PluginContentSlotProperties { enabled?: boolean; visible?: boolean; toolTip?: string; }
export interface PluginSectionProperties extends PluginContentSlotProperties { title?: string; }
export interface PluginSettingRowProperties extends PluginSectionProperties { description?: string; }
export interface PluginActionBarProperties { message?: string; enabled?: boolean; visible?: boolean; toolTip?: string; }
/** ElaPushButton inside PluginActionBar only; at most one true per bar. */
export interface ActionButtonProperties { text?: string; primary?: boolean; enabled?: boolean; visible?: boolean; toolTip?: string; }
/** CourseBarItem is available only in component views; no signals or operations. */
export interface CourseBarItemProperties {
    text?: string; // Single line, plain text, at most 32768 characters.
    toolTip?: string;
    visible?: boolean;
    active?: boolean;
    progressValue?: number; // Integer 0..10000, default 10000.
    /** -1 (default): inherit the host gap share, outer edge 0. 0..100: external margin in 49px bar units. */
    leftMargin?: number;
    rightMargin?: number;
}
/** Flexible page layouts only; excludes host-managed standard layouts. Values: -1 or integer 0..256. */
export interface LayoutProperties {
    leftMargin?: number; topMargin?: number; rightMargin?: number; bottomMargin?: number;
    spacing?: number; horizontalSpacing?: number; verticalSpacing?: number;
}
export interface WidgetDefinition {
    kind: "widget" | "layout";
    contexts?: ("page" | "component" | "componentSettings" | "window")[];
    properties?: string[]; signals?: string[]; operations?: string[];
    stylePolicy?: string;
    layoutPolicy?: string;
}
export interface View {
    readonly instanceId: string;
    readonly kind: "page" | "component" | "componentSettings" | "window";
    readonly contributionId: string;
    readonly componentInstance: string;
    readonly initialSettings: Values;
    readonly config: ConfigStore;
    get(object: string, property: string, callback: Callback<Json>): Handle;
    set(object: string, properties: Values, callback?: Callback<boolean>): Handle;
    on(object: string, signal: string, handler: (...args: Json[]) => void): Disposable;
    create(parent: string, className: string, objectName: string, callback: Callback<string>): Handle;
    remove(object: string, callback?: Callback<boolean>): Handle;
    /** Standard slots/rows/actions also accept their widget ID as target; only index is allowed there. */
    insert(layout: string, child: string, options: { index?: number; stretch?: number; row?: number; column?: number }, callback?: Callback<boolean>): Handle;
    invoke(object: string, operation: "click" | "setItems" | "addPage" | "select", args: Values, callback?: Callback<Json>): Handle;
    setDirty(dirty: boolean, callback?: Callback<boolean>): Handle;
    setAvailable(available: boolean, callback?: Callback<boolean>): Handle;
    save(callback?: (error: HostError | null) => void): void;
    discard(callback?: (error: HostError | null) => void): void;
}
export interface PageController {
    show?(): void;
    hide?(): void;
    destroy?(): void;
    save?(done: (error?: HostError | null) => void): void;
    discard?(done: (error?: HostError | null) => void): void;
}
export type PageFactory = (view: View) => PageController;
export interface ActionCall {
    readonly requestId: string;
    readonly origin: "agent" | "plugin" | "automation";
    isCanceled(): boolean;
    onCancel(handler: () => void): void;
}
export type ActionHandler = (args: Json, done: Callback<Json>, call: ActionCall) => void;
export interface CourseSnapshot {
    profileSession: string; profileRevision: string; tableRevision: string; date: string; name: string; valid: boolean; error: string;
    classes: { subject: string; startTime: string; endTime: string }[];
    phase: number; currentClassIndex: number; nextClassIndex: number; remainingSeconds: number; countdownTarget: string;
}
export interface Subject { name: string; simplifiedName: string; teacher: string; }
export interface TimeRange { startTime: string; endTime: string; }
export interface TimeLine { name: string; timePoints: TimeRange[]; }
export interface ScheduledClass extends TimeRange { subject: string; }
export interface DaySchedule<T = ScheduledClass> { name: string; enableDay: number; classes: T[]; }
export interface WeekSchedule<T = ScheduledClass> { id: string; name: string; mode: "all" | "odd" | "even"; daySchedules: DaySchedule<T>[]; }
export interface ReminderRule {
    id: string; name: string; enabled: boolean; text: string; weekdays: number[];
    course: 0 | 1 | 2; subject: string; period: number; timing: 0 | 1 | 2; time: string; offsetMinutes: number;
}
type Referenced<T> = T & { ref: string };
export interface ProfileData {
    name: string;
    semesterStartDate?: string;
    activeWeekScheduleId: string;
    subjects: Referenced<Subject>[];
    timeLines: Referenced<TimeLine>[];
    schedules: WeekSchedule<Referenced<ScheduledClass>>[];
    reminderRules: ReminderRule[];
    dateOverrides: { date: string; sourceWeekScheduleId: string; sourceWeekday: number; sourceClasses: ScheduledClass[]; classes: ScheduledClass[] }[];
}
export interface ProfileSnapshot { session: string; revision: string; profile: ProfileData; canceledDates?: string[]; }
export interface ProfileCommit { session: string; revision: string; canceledDates: string[]; }
export type ProfileOperation =
    | { op: "profile.updateInfo"; value: { name?: string; semesterStartDate?: string | null } }
    | { op: "subject.add"; value: Subject }
    | { op: "subject.update"; ref: string; value: Partial<Subject> }
    | { op: "subject.remove" | "timeLine.remove"; ref: string }
    | { op: "timeLine.add"; value: TimeLine }
    | { op: "timeLine.update"; ref: string; value: Partial<TimeLine> }
    | { op: "week.add"; value: Omit<WeekSchedule, "id"> }
    | { op: "week.update"; weekId: string; value: Partial<Omit<WeekSchedule, "id">> }
    | { op: "week.remove" | "week.select"; weekId: string }
    | { op: "day.set"; weekId: string; weekday: number; value: Omit<DaySchedule, "enableDay"> }
    | { op: "class.add"; weekId: string; weekday: number; value: ScheduledClass }
    | { op: "class.update"; weekId: string; weekday: number; ref: string; value: Partial<ScheduledClass> }
    | { op: "class.remove"; weekId: string; weekday: number; ref: string }
    | { op: "date.reschedule"; date: string; weekId: string; weekday: number }
    | { op: "date.restore"; date: string }
    | { op: "date.substitute"; date: string; weekId: string; classIndex: number; subject: string }
    | { op: "date.swap"; firstDate: string; firstWeekId: string; first: number; secondDate: string; secondWeekId: string; second: number }
    | { op: "reminderRule.add"; value: Partial<ReminderRule> }
    | { op: "reminderRule.update"; id: string; value: Partial<Omit<ReminderRule, "id">> }
    | { op: "reminderRule.remove"; id: string };

export interface CourseBarComponentConfig {
    typeId: string; instanceId: string; enabled?: boolean; text?: string; courseSpacing?: number; settings?: Values;
}
export interface OrdinarySettings {
    appearanceConfig: { themeColor: string; themeMode: "system" | "light" | "dark";
        windowEffect: "normal" | "elaMica" | "mica" | "micaAlt" | "acrylic" | "dwmBlur" };
    courseBarConfig: { enable: boolean; height: number; componentSpacing: number; components: CourseBarComponentConfig[] };
    desktopCountdownConfig: { enable: boolean; targetDateTime: string; labelTag: string; englishTag: string;
        showMilliseconds: boolean; screenName: string; useLegacyPlacement: boolean; rightMargin: number; bottomMargin: number; scalePercent: number };
    reminderConfig: { enable: boolean; classStarted: boolean; classEnded: boolean; startingSoon: boolean;
        advanceMinutes: number; startedText: string; endedText: string; soonText: string };
    windowInterceptionConfig: { rules: { exePath: string; className: string; titleContains?: string; enabled?: boolean }[] };
    automaticUpdates: boolean;
}
export type OrdinarySettingsChanges = { [K in keyof OrdinarySettings]?: Partial<OrdinarySettings[K]> };
export interface SettingsSnapshot<T> { revision: string; config: T; }
export interface PluginPermissions {
    courses?: "read"; profiles?: "read-current" | "write-current";
    settings?: "read" | "write" | "read-config" | "write-config";
    restrictedSettings?: "read" | "write"; notifications?: boolean; audio?: boolean; onlineTts?: boolean; network?: { origins: string[] };
}
export interface AgentProvider {
    id?: string; name: string; preset: string; baseUrl: string;
    models: { id: string; name: string; contextWindow: number }[];
}
export interface CloudSettings {
    revision: string; origin: string; enabled: boolean; busy: boolean; bound: boolean; hasCredential: boolean; profileId: string;
}
export interface RestrictedSettings {
    profileId: string; profiles: { id: string; name: string; valid: boolean; current: boolean }[];
    uiAccessEnabled: boolean; uiAccessActive: boolean; recoveryNextStart: boolean;
    plugins: { id: string; version: string; fingerprint: string; enabled: boolean; state: string; updatePending: boolean;
        permissions: PluginPermissions; grantedPermissions: PluginPermissions; approved: boolean }[];
    agent: { providers: (AgentProvider & { id: string; hasApiKey: boolean })[]; defaultProvider: string;
        defaultModel: string; workspaces: string[]; defaultWorkspace: string; saveHistory: boolean };
    cloud: CloudSettings;
}
export type CloudSettingsOperation = { expectedRevision: string } & (
    | { op: "cloud.setOrigin"; origin: string }
    | { op: "cloud.setEnabled"; enabled: boolean }
    | { op: "cloud.pair"; code: string }
    | { op: "cloud.unbind" });
export type HostSettingsOperation = { expectedRevision: string } & (
    | { op: "profile.select"; profileId: string }
    | { op: "uiAccess.set"; enabled: boolean }
    | { op: "plugin.recover" }
    | { op: "plugin.authorize"; pluginId: string; fingerprint: string; granted: boolean }
    | { op: "plugin.setEnabled"; pluginId: string; fingerprint: string; enabled: boolean }
    | { op: "agent.saveProvider"; provider: AgentProvider; apiKey?: string }
    | { op: "agent.removeProvider"; providerId: string }
    | { op: "agent.setProviderKey"; providerId: string; apiKey: string }
    | { op: "agent.setDefaultModel"; providerId: string; modelId: string }
    | { op: "agent.setSaveHistory"; enabled: boolean }
    | { op: "agent.setWorkspaces"; paths: string[]; defaultPath: string });
export interface SettingsService {
    get(callback: Callback<{ revision: string; themeColor: string; themeMode: number; courseBarEnabled: boolean; courseBarHeight: number; componentSpacing: number }>): Handle;
    update(request: { expectedRevision: string; changes: { themeColor?: string; themeMode?: number; courseBarEnabled?: boolean; courseBarHeight?: number; componentSpacing?: number } }, callback: Callback<{ revision: string }>): Handle;
    getConfig(scope: "ordinary", callback: Callback<SettingsSnapshot<OrdinarySettings>>): Handle;
    getConfig(scope: "restricted", callback: Callback<SettingsSnapshot<RestrictedSettings>>): Handle;
    updateConfig(request: { expectedRevision: string; changes: OrdinarySettingsChanges }, callback: Callback<{ revision: string }>): Handle;
    manage(request: CloudSettingsOperation, callback: Callback<CloudSettings>): Handle;
    manage(request: HostSettingsOperation, callback: Callback<{ revision: string; providerId?: string; restartAccepted?: boolean }>): Handle;
}
export type BuiltinSound = "bell" | "soft" | "double";
export type AudioSource = { volume?: number } & (
    { builtin: BuiltinSound; file?: never; url?: never } |
    { file: string; url?: never; builtin?: never } |
    { url: string; file?: never; builtin?: never }
);
export interface AudioService {
    play(options: AudioSource, callback?: Callback<null | { simulated: true }>): Handle;
    speak(options: { text: string; strategy?: "offline" | "preferOnline" | "cacheOnly"; volume?: number; voice?: string; locale?: string; rate?: number; pitch?: number },
          callback?: Callback<null | { simulated: true }>): Handle;
    stop(callback?: Callback<void>): Handle;
    getState(callback: Callback<"idle" | "downloading" | "queued" | "playing">): Handle;
    getSounds(callback: Callback<BuiltinSound[]>): Handle;
    getVoices(callback: Callback<{ name: string; locale: string }[]>): Handle;
}
export interface ContextV2 {
    readonly apiVersion: 2;
    courses: { getSnapshot(callback: Callback<CourseSnapshot>): Handle };
    events: { on(name: "course.started" | "course.ended" | "course.startingSoon" | "courses.tableChanged" | "courses.stateChanged" | "profile.changed" | "theme.changed", handler: (event: any) => void): Disposable };
    timers: { after(ms: number, handler: () => void): Handle; every(ms: number, handler: () => void): Handle };
    storage: { get(key: string, callback: Callback<Json | undefined>): Handle; set(key: string, value: Json, callback?: Callback<boolean>): Handle; remove(key: string, callback?: Callback<boolean>): Handle };
    config: { read(key: string, callback: Callback<ConfigSnapshot>): Handle; commit(key: string, expectedRevision: string, value: Json, callback: Callback<{ revision: string }>): Handle };
    http: { request(options: { url: string; method?: "GET" | "POST" | "PUT" | "PATCH" | "DELETE" | "HEAD"; headers?: Record<string, string>; body?: string | Values | Json[]; timeoutMs?: number }, callback: Callback<{ status: number; headers: Record<string, string>; body: string }>): Handle };
    profiles: { getCurrent(callback: Callback<ProfileSnapshot>): Handle; applyChanges(request: { session: string; expectedRevision: string; operations: ProfileOperation[] }, callback: Callback<ProfileCommit>): Handle };
    settings: SettingsService;
    ui: { registerPage(id: string, factory: PageFactory): Handle; registerComponent(id: string, factories: { create: PageFactory; createSettings?: PageFactory }): Handle; openPage(id: string, callback?: Callback<void>): Handle; catalog(callback: Callback<Record<string, WidgetDefinition>>): Handle };
    actions: { register(id: string, handler: ActionHandler): Handle; invoke(id: string, args: Json, callback: Callback<Json>): Handle };
    audio: AudioService;
    notifications: { show(options: { title: string; message: string }, callback?: Callback<void>): Handle };
    log: { debug(message: string): void; info(message: string): void; warn(message: string): void; error(message: string): void };
}
export interface WindowRect { x: number; y: number; width: number; height: number; }
export interface PluginScreen {
    name: string; primary: boolean; geometry: WindowRect; availableGeometry: WindowRect; dpi: number; scale: number;
}
export interface WindowOptions extends Partial<WindowRect> {
    title?: string; icon?: string; enabled?: boolean; visible?: boolean; geometry?: WindowRect;
    minimumWidth?: number; minimumHeight?: number; maximumWidth?: number; maximumHeight?: number;
    type?: "window" | "dialog" | "tool" | "popup"; resizable?: boolean; frameless?: boolean;
    transparentBackground?: boolean; opacity?: number; backgroundColor?: string; cornerRadius?: number; shadow?: boolean;
    alwaysOnTop?: boolean; alwaysOnBottom?: boolean; showInTaskbar?: boolean; hideOnClose?: boolean;
    acceptFocus?: boolean; clickThrough?: boolean; activateOnShow?: boolean; draggable?: boolean;
    titleBarHeight?: number; titleBarVisible?: boolean; windowButtons?: string[];
    screen?: string; offsetX?: number; offsetY?: number;
    anchor?: "topLeft" | "top" | "topRight" | "left" | "center" | "right" | "bottomLeft" | "bottom" | "bottomRight";
    font?: string; styleSheet?: string; palette?: Record<string, string>;
    sizePolicy?: {horizontal: string; vertical: string};
    baseSize?: {width: number; height: number}; sizeIncrement?: {width: number; height: number};
    windowFlags?: string[]; attributes?: Record<string, boolean>; windowModality?: string; cursor?: string;
    mouseTracking?: boolean; tabletTracking?: boolean; updatesEnabled?: boolean; acceptDrops?: boolean;
    autoFillBackground?: boolean; windowModified?: boolean; windowFilePath?: string; inputMethodHints?: string[];
    toolTip?: string; toolTipDuration?: number; statusTip?: string; whatsThis?: string; locale?: string;
    accessibleName?: string; accessibleDescription?: string; accessibleIdentifier?: string;
    focusPolicy?: string; contextMenuPolicy?: string; layoutDirection?: string;
}
export interface WindowContribution { id: string; name: string; ui: string; options?: WindowOptions; }
export type WindowEvent = "show" | "hide" | "focusIn" | "focusOut" | "move" | "resize" | "screenChanged" |
    "stateChanged" | "closeRequested" | "closed" | "destroyed";
export interface PluginWindow {
    readonly instanceId: string;
    readonly contributionId: string;
    on(event: WindowEvent, handler: (value: any) => void): Disposable;
    get(property: keyof WindowOptions | "state", callback: Callback<Json>): Handle;
    set(properties: WindowOptions, callback?: Callback<boolean>): Handle;
    move(x: number, y: number, callback?: Callback<boolean>): Handle;
    resize(width: number, height: number, callback?: Callback<boolean>): Handle;
    setGeometry(rect: WindowRect, callback?: Callback<boolean>): Handle;
    center(screen?: string, callback?: Callback<boolean>): Handle;
    center(callback: Callback<boolean>): Handle;
    show(callback?: Callback<boolean>): Handle;
    hide(callback?: Callback<boolean>): Handle;
    close(callback?: Callback<boolean>): Handle;
    destroy(callback?: Callback<boolean>): Handle;
    minimize(callback?: Callback<boolean>): Handle;
    maximize(callback?: Callback<boolean>): Handle;
    fullscreen(callback?: Callback<boolean>): Handle;
    restore(callback?: Callback<boolean>): Handle;
    raise(callback?: Callback<boolean>): Handle;
    lower(callback?: Callback<boolean>): Handle;
    activate(callback?: Callback<boolean>): Handle;
}
export type WindowFactory = (view: View, window: PluginWindow) => PageController | void;
export interface WindowApi {
    registerWindow(id: string, factory: WindowFactory): Handle;
    openWindow(id: string, options?: WindowOptions & { newInstance?: boolean }, callback?: Callback<PluginWindow>): Handle;
    openWindow(id: string, callback: Callback<PluginWindow>): Handle;
    createWindow(options: WindowOptions & { ui: string }, factory: WindowFactory, callback?: Callback<PluginWindow>): Handle;
    getWindow(instanceId: string, callback: Callback<PluginWindow>): Handle;
    getWindows(callback: Callback<PluginWindow[]>): Handle;
    getScreens(callback: Callback<PluginScreen[]>): Handle;
    closeAllWindows(callback?: Callback<boolean>): Handle;
    windowCatalog(callback: Callback<Values>): Handle;
}
export interface ButtonAppearance {
    name: string; icon?: string; tooltip?: string; visible?: boolean; enabled?: boolean;
    checked?: boolean; closePanelOnClick?: boolean;
}
export type QuickPanelButton = ButtonAppearance & {id: string} & (
    {type: "window"; target: string; newInstance?: boolean} |
    {type: "page"; target: string} | {type: "callback"}
);
export type QuickPanelHandler = (event: {id: string}) => void;
export interface QuickPanel {
    registerButton(id: string, handler: QuickPanelHandler): Handle;
    addButton(button: QuickPanelButton & {type: "callback"}, handler: QuickPanelHandler, callback?: Callback<boolean>): Handle;
    addButton(button: QuickPanelButton & {type: "page" | "window"}, callback?: Callback<boolean>): Handle;
    updateButton(id: string, properties: Partial<ButtonAppearance> & {target?: string; newInstance?: boolean}, callback?: Callback<void>): Handle;
    removeButton(id: string, callback?: Callback<boolean>): Handle;
    getButtons(callback: Callback<QuickPanelButton[]>): Handle;
    show(callback?: Callback<void>): Handle;
    hide(callback?: Callback<void>): Handle;
}
export interface ContextV3 extends Omit<ContextV2, "apiVersion" | "ui" | "events"> {
    readonly apiVersion: 3;
    ui: ContextV2["ui"] & WindowApi;
    quickPanel: QuickPanel;
    events: ContextV2["events"] & {
        on(name: "screens.changed", handler: (event: {screens: PluginScreen[]}) => void): Disposable;
    };
}
export type Context = ContextV2 | ContextV3;
export declare function activate(ctx: Context): void;
export declare function deactivate(ctx: Context): void;
