<p align="center">
  <img width="128" alt="ClassTopLand Next 图标" src="./res/images/icon.png">
</p>

<h1 align="center">ClassTopLand Next</h1>

<p align="center">
  基于 Qt 6 和 ElaWidgetTools-Plus 的桌面课程显示组件
</p>

<p align="center">
  <a href="https://github.com/Aero8m/ClassTopLand-Next">
    <img src="https://img.shields.io/badge/C%2B%2B-17-00599C" alt="C++17">
  </a>
  <a href="./CMakeLists.txt">
    <img src="https://img.shields.io/badge/Qt-6.9%2B-00599C" alt="Qt 6.9+">
  </a>
  <a href="./LICENSE">
    <img src="https://img.shields.io/badge/License-GPLv2-00599C" alt="GPLv2">
  </a>
  <img src="https://img.shields.io/badge/Build-Windows-00599C" alt="Windows 构建">
</p>

## 界面预览

<p align="center">
  <img src="./docs/images/coursebar-default.png" alt="课程条默认外观（经典原版）" width="100%">
</p>

| 课程条设置与外观预览 | 档案与课表编辑 | 托盘快捷面板 |
| :---: | :---: | :---: |
| <img src="./docs/images/settings-coursebar.png" alt="课程条设置" width="320"> | <img src="./docs/images/profile-edit.png" alt="档案编辑与课表管理" width="320"> | <img src="./docs/images/tray-menu.png" alt="托盘快捷面板" width="210"> |

## 下载与安装

可在以下渠道下载 Windows x64 安装包：[GitHub Releases][releases] · [Aero8m Project Autobuild][autobuild]

若启动时提示缺少 Visual C++ 运行库，请先安装 [Visual C++ 运行库][vc-runtime]。

Windows x64 版本支持在「设置 → 更新」中检查并安装更新（源码构建同样适用）。开启自动更新后，程序会在后台下载新版本，并在通过托盘退出时完成安装。更新时优先使用已登记的安装目录，首次安装则由安装程序选择默认路径。

## 设置第一张课表

首次启动时，新手引导会带你认识课程条、托盘快捷面板和档案编辑，随后逐页介绍「档案管理」「外观」「课程条」「提醒」「自动化」「桌面倒计时」和「集控」（例如在「提醒」页了解课前提示，在「自动化」页配置仅在体育课前提醒带水）。

引导期间可按左右方向键切换小节，按 `Enter` 继续；熟悉当前设置页时可点击「跳过本页」进入下一页；按 `Esc` 结束引导。之后可随时在「设置 → 新手引导」重新体验，引导过程不会修改任何课表或设置。

1. 启动程序，点击 Windows 系统托盘图标，打开「档案编辑」。
2. 在「科目管理」中添加科目，再到「课表管理」新建周课表，选择适用星期并填写课程与上课时间。
3. 点击「保存」或按 `Ctrl+S`，课程条即会显示当前档案的课程安排。

若已有现成课表，可在「设置 → 档案管理」导入或导出 ClassTopLand Next、旧版 ClassTopLand、ClassIsland、Class Widgets 1、Class Widgets 2 的 JSON 课表以及 CSES YAML。导入会自动识别格式并预览科目、时间线、周课表数量和转换提示；导入后可在档案列表中切换并重启使用。

关闭设置或档案编辑窗口后，程序会继续在系统托盘中运行。如需退出，请在托盘快捷面板中选择退出。

## 常用功能

- **单双周课表**：先在「档案编辑 → 基本信息 → 学期设置」填写学期第一天，再为周课表设置适用周次。托盘的「切换课程表」支持「自动匹配」或手动指定。
- **调休、换课与代课**：通过托盘调整指定日期——可套用其他星期的课表、跨天交换课程，或将某一节替换为其他科目，所有调整仅对指定日期生效。
- **课程条与外观**：
  - 在「设置 → 课程条」调整显示内容、顺序和高度，也可开启需管理员授权的增强置顶。
  - 展开布局预览下的「收起后仍显示」清单，可逐项决定点击收起按钮后留在屏幕边缘的组件（默认仅保留倒计时）。
  - 在「设置 → 课程条 → 自定义外观」选择内置或插件预设，调整背景、字体、高亮与进度条，也可另存为个人预设；展开「通知外观」可预览通知并调整铃铛图标、尺寸、字号及配色。编辑时桌面课程条会实时预览，点击「应用」保存，取消或关闭编辑器则恢复已保存样式；停用插件后已应用的样式仍会保留。
  - 在「设置 → 外观」切换全局配色。
- **提醒与桌面倒计时**：在「设置 → 提醒」分别配置上课、下课和课前提醒。提示音和语音朗读默认关闭，支持内置音效或本机 WAV、MP3 文件；朗读内容留空时沿用提醒原文，也可填写含 `{科目}`、`{节次}` 的自定义文案。两者同时开启时先播提示音、再朗读。关闭课程条会同步停用这三类提醒；关闭提醒会跳过自动化中的文字提醒，但不影响其他动作执行。另可在「设置 → 桌面倒计时」为考试等活动添加独立倒计时。
- **自动化**：在「设置 → 自动化」管理当前档案的规则，旧档案加载时会自动升级已有自定义提醒。支持课表、时间、程序和系统事件，可编排提醒、命令、音频、网络请求、条件分支及循环。详见[自动化使用说明](docs/automation.md)。**请仅启用可信档案**——导入或集控下发的规则同样可以运行命令、关机或发送数据。
- **集控**：在「设置 → 集控」输入管理员提供的配对码，即可接收统一下发的课表与展示设置（含全局提醒、插件启停偏好及课程条组件实例参数）。配对后需重启一次以切换至云端档案，下发后的全局提醒仍可在本地编辑。开启「允许静默安装市场插件」后，管理员可从当前配对服务的市场下发插件安装；在 Windows x64 版本中，也可下发应用更新。
- **窗口拦截**：在「设置 → 窗口拦截」中临时隐藏指定窗口，或保存规则以自动隐藏匹配的窗口。

### 课程语音缓存

在「设置 → 提醒 → 声音与朗读」中选择朗读引擎，默认使用 Edge TTS，也可切换为系统语音。使用 Edge TTS 时，程序会将已启用朗读的提醒文案发送至微软服务，优先缓存今天余下的课程，再补齐当前档案中的单双周与有效特殊安排。切换在线音色或修改语速、音调会生成新缓存，调整音量则复用现有音频。

到点缺少可用缓存时将立即回退至系统语音。断网期间会保留已完成缓存，联网恢复后自动重试，也可点击「立即补全」。点击清理会删除所有档案与插件的语音缓存，并暂停本次运行的自动补全。由于 Edge TTS 依赖微软非公开接口，服务不可用时无法生成新语音，但已有缓存不受影响。

## 插件与 AI Agent

通过托盘中的「插件中心」管理 JavaScript 插件。将 `.ctxpkg` 拖入窗口，或点击「安装插件包」选择文件即可安装；Windows 安装版也支持在资源管理器中双击 `.ctxpkg` 打开安装窗口。确认来源与申请权限后完成安装。如需分发自研插件，可在插件详情中点击「打包插件」。[示例插件](./examples/plugins/) · [插件开发文档](./docs/plugins/README.md)

- **声音与语音**：API v2、v3 插件申请 `audio` 权限后，可播放内置音、包内音频和离线语音；播放网络音频还需授权对应的网络来源。如需使用在线合成及语音缓存，请额外授权 `onlineTts`。详见[声音接口](./docs/plugins/services.md#声音与语音朗读)。
- **快捷面板与独立窗口**：API v3 插件可在托盘快捷面板添加按钮，也可直接创建置顶、全屏、透明及接收输入的独立窗口，启用后无需额外授权。**请仅安装可信插件**，在增强置顶（UIAccess）模式下尤须谨慎。关闭插件中心后独立窗口仍可运行，可在插件详情的「管理运行中的窗口」中进行管理。
- **故障恢复**：已启用的插件发生运行故障后，宿主会尝试自动重载已授权版本；若重载后短时间内再次故障，可在插件详情中查看日志并手动重试。

在「设置 → AI Agent → 模型供应商」配置模型与 API Key 后，即可从托盘打开「AI Agent」。它支持对话、协助开发插件，并按会话权限读取文件、修改文件或执行命令。新会话默认采用「审批」模式，修改文件和执行命令前会请求确认；工具执行结果会发送给当前模型。

## 数据备份

在 Windows 上，先保存所有编辑，再打开「设置 → 数据迁移 → 导出备份」，设置密码并将 `.ctxbackup` 保存至应用数据目录之外。备份包含全部档案、设置、插件及其私有数据、AI 会话、供应商 API Key 和集控设备凭证。请妥善分别保管备份文件与密码，遗失密码无法找回；若仅需分享课表，请使用课表导出功能。

通过「选择备份」进行恢复。默认追加全部档案，同名自动编号；勾选恢复设置、切换当前档案或恢复其他数据时，应用将退出并重启。导入的插件需重新授权启用。迁移集控身份前请先停用原设备，避免两台客户端同时使用同一身份。详见[数据迁移与备份格式](docs/data-migration.md)。

## 从源码构建

Windows x64 构建环境要求：MSVC 2022、Qt 6.9.3（`msvc2022_64`，含 `Qt Qml` 及匹配版本的私有头文件、`Qt Multimedia`、`Qt TextToSpeech`、`Qt WebSockets`）、CMake 4.0 或更新版本，以及 Ninja。请在已启用 x64 工具链的 Visual Studio 2022 Developer PowerShell 中执行：

```powershell
git clone --recurse-submodules https://github.com/Aero8m/ClassTopLand-Next.git
cd ClassTopLand-Next
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

项目依赖（ElaWidgetTools-Plus、yaml-cpp 和 libcurl）通过 Git 子模块随源码获取。若此前已克隆仓库，可执行 `git submodule update --init --recursive` 补齐子模块。Qt 安装在其他路径时，在配置命令中通过 `-DCMAKE_PREFIX_PATH` 指定 Qt 套件目录。构建完成后运行 `build/ClassTopLand-Next.exe`。[Windows 自动构建流程](./.github/workflows/windows-autobuild.yml)

## 反馈与贡献

欢迎通过 [Issues][issues] 反馈问题或提出建议，通过 [Pull Requests][pulls] 提交改进。

提交问题时，请尽可能附上系统版本、使用的提交或发布版本、复现步骤与预期结果；界面问题可附截图，构建问题可附构建日志。

如需排查运行问题，可在「设置 → 调试」中直接查看、筛选并导出本次运行的日志。若遇到启动阶段即退出的问题，请先从托盘退出已运行的实例，然后在 PowerShell 中进入程序所在目录执行以下命令，复现问题后再从托盘退出以结束捕获：

```powershell
Start-Process -FilePath .\ClassTopLand-Next.exe -RedirectStandardOutput .\classtopland-console.txt -Wait
```

运行日志为英文且采用 UTC 时间戳。反馈时可截取包含启动构建信息及问题发生前后的片段，分享前请检查 Qt 诊断信息中是否包含本机路径等敏感内容。提交代码前请确认应用可正常构建，并验证改动涉及的功能。

## 致谢

- [Qt](https://www.qt.io/)：应用框架与 Qt Widgets。
- [ElaWidgetTools-Plus](https://github.com/Aero8m/ElaWidgetTools-Plus)：项目使用的 UI 组件库，基于 [ElaWidgetTools](https://github.com/Liniyous/ElaWidgetTools) 扩展。
- [yaml-cpp](https://github.com/jbeder/yaml-cpp)：CSES YAML 解析与生成。
- [curl](https://github.com/curl/curl)：自动更新使用的下载库。

## 贡献者

- GPT 6.1 Sol
- GPT 6.2 Sol
- GPT 6.3 Astra
- DeepSeek V4.1 Flash 0910
- DeepSeek V4.1 Flash 1017
- DeepSeek V4.1 Flash 1214
- Gemini 4 Hydrogen
- Gemini 4 Neon

## 许可证

本项目采用 [GNU General Public License v2](./LICENSE) 开源。复制、修改或分发本项目时，请遵守许可证中的相应条款。

[releases]: https://github.com/Aero8m/ClassTopLand-Next/releases
[autobuild]: https://autobuild.aero8m.cn/ClassTopLand-Next
[vc-runtime]: https://learn.microsoft.com/zh-cn/cpp/windows/latest-supported-vc-redist?view=msvc-170
[issues]: https://github.com/Aero8m/ClassTopLand-Next/issues
[pulls]: https://github.com/Aero8m/ClassTopLand-Next/pulls
