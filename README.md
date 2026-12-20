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


## 下载与安装

在这两处下载 Windows x64 安装包：[GitHub Releases][releases] · [Aero8m Project Autobuild][autobuild]

如果启动时提示缺少 Visual C++ 运行库，请安装 [Visual C++ 运行库][vc-runtime]

Windows x64 版本可在「设置 → 更新」检查并安装更新，源码构建也可以使用。开启自动更新后，程序会在后台下载新版，并在通过托盘退出时安装。更新会优先使用已登记的安装目录，首次安装由安装程序选择默认位置。

## 设置第一张课表

首次启动时，新手引导会带你认识课程条、托盘快捷面板和档案编辑，再逐项介绍「档案管理」「外观」「课程条」「提醒」「自动化」「桌面倒计时」和「集控」。例如，在「提醒」页可以了解如何设置课前提示，在「自动化」页可以设置只在体育课前提醒带水。

按左右方向键切换小节，按 Enter 继续。熟悉当前设置页时，点「跳过本页」直接进入下一页。按 Esc 可结束整个引导，之后可从「设置 → 新手引导」重新体验。引导不会修改课表或设置。

1. 启动程序，点击 Windows 系统托盘里的图标，打开「档案编辑」。
2. 在「科目管理」添加科目，然后在「课表管理」新建周课表，选择适用的星期，填写课程和上课时间。
3. 点击「保存」或按 `Ctrl+S`，课程条会显示当前档案的课程安排。

已有课表时，可在「设置 → 数据迁移」批量导入或导出 ClassTopLand Next、旧版 ClassTopLand、ClassIsland、Class Widgets 1、Class Widgets 2 的 JSON 课表及 CSES YAML。导入前可预览科目、时间线、周课表数量和转换提示。导入后点击「切换并重启」即可使用。原有「档案管理」仍可单独导入或导出档案。

关闭设置或档案编辑窗口后，程序仍在托盘中运行。要结束程序，请在托盘快捷面板中选择退出。

## 常用功能

- **单双周课表**　先在「档案编辑 → 基本信息 → 学期设置」填写学期第一天，再设置周课表适用的周次。托盘的「切换课程表」可选「自动匹配」或手动指定。
- **调休、换课与代课**　从托盘调整指定日期。可以套用其他星期的课表、跨天交换课程，或将某一节替换为其他科目。调整只对指定日期生效。
- **课程条与外观**　在「设置 → 课程条」调整显示内容、顺序和高度，也可开启需要管理员授权的增强置顶。展开布局预览下的「收起后仍显示」清单，可单独决定哪些组件在点击收起按钮后留在屏幕边缘；默认只保留倒计时。在「设置 → 课程条 → 自定义外观」选择内置或插件预设，调整背景、字体、高亮与进度条，也可以另存为个人预设。展开「通知外观」可预览通知，开关铃铛图标，调整图标尺寸、通知字号及配色。编辑时桌面课程条会实时预览，点击「应用」保存，取消或关闭编辑器会恢复已保存的外观。停用插件后仍保留已应用的样式。在「设置 → 外观」切换全局配色。
- **提醒与桌面倒计时**　在「设置 → 提醒」分别配置上课、下课和课前提醒。提示音和语音朗读默认关闭，可选内置音或本机 WAV、MP3 文件。朗读内容留空时使用提醒原文，也可以填写含 `{科目}`、`{节次}` 的独立文案。两项同时开启时先播放提示音，再朗读。关闭课程条会同时停用这三类提醒。关闭提醒会跳过自动化中的文字提醒，其他动作继续执行。在「设置 → 桌面倒计时」为考试等活动设置一个独立的倒计时。
- **自动化**　在「设置 → 自动化」管理当前档案的规则。旧档案加载时会自动升级已有自定义提醒。支持课表、时间、程序和系统事件，可编排提醒、命令、音频、网络请求、条件分支及循环。详见[自动化使用说明](docs/automation.md)。**请只启用可信档案**，导入或集控下发的规则也能自动运行命令、关机或发送数据。
- **集控**　在「设置 → 集控」输入管理员提供的配对码，即可接收统一下发的课表和展示设置，包括全局提醒、插件启停偏好及课程条组件的实例参数。配对后需重启一次，切换到云端档案。全局提醒下发后仍可在本机编辑。开启「允许静默安装市场插件」后，管理员可从当前配对服务的市场下发插件安装。在 Windows x64 版本中，管理员也可下发应用更新。
- **窗口拦截**　在「设置 → 窗口拦截」可临时隐藏窗口，或保存规则自动隐藏匹配的窗口。

### 课程语音缓存

在「设置 → 提醒 → 声音与朗读」选择朗读引擎。默认使用 Edge TTS，也可切换为系统语音。使用 Edge TTS 时，程序会将启用朗读的提醒文案发送给微软，优先准备今天余下的课程，再补齐当前档案中的单双周和有效特殊安排。切换在线音色、修改语速或音调会生成新的缓存，调整音量会复用原有音频。

到点缺少可用缓存时立即使用系统语音。断网后保留已完成的缓存，恢复联网后自动重试，也可点「立即补全」。清理会删除所有档案和插件的语音缓存，并暂停本次运行的自动补全。Edge TTS 使用微软的非公开接口，服务不可用时无法生成新语音，已有缓存仍可用。

## 插件与 AI Agent

通过托盘的「插件中心」管理 JavaScript 插件。将 `.ctxpkg` 拖入插件中心，或点击「安装插件包」选择文件。Windows 安装版也可在资源管理器中双击 `.ctxpkg` 打开安装窗口。确认插件来源和申请的权限后即可安装。要分发自己开发的插件，可在插件详情中点击「打包插件」。[示例插件](./examples/plugins/) · [插件开发文档](./docs/plugins/README.md)

API v2、v3 插件可申请 `audio` 权限播放内置音、包内音频和离线语音，播放网络音频还需授权对应的网络来源。插件使用在线合成及语音缓存需要额外授权 `onlineTts`。详见[声音接口](./docs/plugins/services.md#声音与语音朗读)。

API v3 插件可以在托盘快捷面板添加按钮，也可以直接创建独立窗口，包括置顶、全屏、透明和接收输入的窗口。启用后这些功能无需额外授权。请仅安装可信插件，特别是在增强置顶（UIAccess）模式下。关闭插件中心后，独立窗口可以继续运行。可在插件管理详情中选择「管理运行中的窗口」。

已启用的插件发生运行故障后，宿主会尝试自动重载已授权版本。重载后短时间内再次故障时，可在插件详情查看日志并手动重试。

在「设置 → AI Agent → 模型供应商」配置模型和 API Key，再从托盘打开「AI Agent」。它可以对话、协助开发插件，并按会话权限读取文件、修改文件或执行命令。新会话默认使用「审批」模式，修改文件和执行命令前会请求确认。工具结果会发送给当前模型。

## 数据备份

在 Windows 上，先保存编辑，再打开「设置 → 数据迁移 → 导出备份」。设置密码，将 `.ctxbackup` 保存到应用数据目录之外。备份含全部档案、设置、插件及私有数据、AI 会话、供应商 API Key 和集控设备凭证。请分别保管文件和密码，遗失密码无法找回。仅分享课表时请选择课表导出。

通过「选择备份」恢复。默认追加全部档案，同名自动编号。勾选恢复设置、切换当前档案或恢复其他数据时，应用会退出并重启。导入的插件需要重新授权启用。迁移集控身份前请停用原设备，避免两个客户端同时使用同一身份。详见[数据迁移与备份格式](docs/data-migration.md)。

## 从源码构建

Windows x64 构建使用 MSVC 2022、Qt 6.9.3（`msvc2022_64`，含 Qt Multimedia、Qt Speech 和 Qt WebSockets）、CMake 4.0 或更新版本，以及 Ninja。请在启用了 x64 工具链的 Visual Studio 2022 Developer PowerShell 中执行。

```powershell
git clone --recurse-submodules https://github.com/Aero8m/ClassTopLand-Next.git
cd ClassTopLand-Next
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

依赖通过 Git 子模块随源码获取，包括 ElaWidgetTools-Plus、yaml-cpp 和 libcurl。如果已克隆仓库，可运行 `git submodule update --init --recursive` 补齐子模块。Qt 安装在其他位置时，在配置命令中用 `-DCMAKE_PREFIX_PATH` 指定 Qt 套件目录。编译完成后可运行 `build/ClassTopLand-Next.exe`。[Windows 自动构建流程](./.github/workflows/windows-autobuild.yml)

## 反馈与贡献

欢迎通过 [Issues](https://github.com/Aero8m/ClassTopLand-Next/issues) 报告问题或提出建议，通过 [Pull Requests](https://github.com/Aero8m/ClassTopLand-Next/pulls) 提交改进。

报告问题时，请说明系统版本、使用的提交或发布版本、复现步骤和预期结果。界面问题可附截图，构建问题可附构建输出。

排查运行问题时，先从托盘退出既有实例，再在 PowerShell 中进入程序所在目录并运行以下命令。复现后，从托盘退出程序以结束捕获。

```powershell
Start-Process -FilePath .\ClassTopLand-Next.exe -RedirectStandardOutput .\classtopland-console.txt -Wait
```

运行日志使用英文，时间为 UTC。反馈时可以附上包含启动构建信息和问题发生前后记录的片段。分享前请检查 Qt 诊断中是否包含本机路径等个人信息。提交代码前，请确认应用能构建并验证涉及的功能。

## 致谢

- [Qt](https://www.qt.io/)：应用框架与 Qt Widgets。
- [ElaWidgetTools-Plus](https://github.com/Aero8m/ElaWidgetTools-Plus)：项目使用的 UI 组件库，基于 [ElaWidgetTools](https://github.com/Liniyous/ElaWidgetTools) 扩展。
- [yaml-cpp](https://github.com/jbeder/yaml-cpp)：CSES YAML 解析与生成。
- [curl](https://github.com/curl/curl): 自动更新使用的下载库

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
