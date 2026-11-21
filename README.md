[English](README.en.md)

<p align="center">
  <img src="sce_sys/icon0.png" width="128" alt="ProsperoEden 图标">
</p>

<h1 align="center">ProsperoEden</h1>

<p align="center">
  <strong>面向 PlayStation 5 自制软件环境的非官方 Eden 模拟器移植版</strong>
</p>

## 重构、重置与回退

本仓库分阶段升级 PS5 驱动栈、Eden 核心及其依赖。每个阶段按对应提交构建和真机验收，保留通过验收的 ZIP 供对照和回退。`main` 用于稳定发布，`beta` 用于集成和真机测试。

- **版本回退** 使用为本轮重构保留的稳定基线包 `v1.005.001`。关闭 ProsperoEden 后，解压稳定版 ZIP，
  用其中 `PPSA99008` 目录下的文件覆盖原安装目录中的对应文件。默认目录为 `/data/homebrew/PPSA99008`，
  USB 安装目录例如 `/mnt/usb0/homebrew/PPSA99008`。重新打开 ProsperoEden 后，在 **关于** 确认版本为 `v1.005.001`。
  存档和设置位于独立的 `/data/prosperoeden`。如需恢复测试前的存档和设置，请在开始测试前备份其中的 `user` 和 `config`。
  [下载回退包与校验文件](https://github.com/Zhuwenxue2002/ProsperoEden/releases/tag/v1.005.001)
- **重置按键映射** 时，打开 **设置 > 操作 > 按键映射**，按方块键恢复默认映射。也可以从游戏库打开某个游戏的操作设置，单独调整该游戏使用的映射。[按键映射说明](docs/SETTINGS.md#button-mapping)

**ProsperoEden 是 Eden 模拟器的非官方 PlayStation 5 移植版。** Eden 是一款注重准确性和性能的模拟器，模拟器核心的成果归 Eden 项目及其贡献者所有。本项目独立于 Eden 团队与 Sony，双方均未为本项目背书。[Eden 源码](https://github.com/eden-emulator/mirror)

项目目前处于早期 Alpha 阶段。视频、音频、手柄输入和存档均已验证可用，兼容性和性能因游戏而异。当前发布版本为 **v1.005.001**。[v1.005.001 更新日志](https://github.com/Zhuwenxue2002/ProsperoEden/blob/v1.005.001/docs/CHANGELOG.md#v1005001)

<a name="source-code"></a>

## 源码与构建

本仓库包含 ProsperoEden 的完整源码。PS5 前端和启动器位于 `headless/`，构建与打包工具位于 `tools/`。在 Linux（Ubuntu 26.04，也支持 WSL）上运行 `make`，会获取固定版本的依赖并将发布文件写入 `dist/`。运行 `make help` 可查看其他目标。[构建说明](docs/BUILDING.md)

对于 BlackBearReloaded 仓库在 v1.000.090 之后通过 GitHub Actions 发布并附有证明的 ZIP，可用 GitHub CLI 的 `gh attestation verify <ZIP> -R blackbearreloaded/ProsperoEden` 核验构建来源。

通过 Eden 房间进行本地无线联机的功能自 v1.000.110 起提供，目前处于实验阶段。Tailscale 转发尚待验证。[设置指南与当前限制](docs/MULTIPLAYER.md) · [验证状态](docs/MULTIPLAYER_IMPLEMENTATION.md)

<a name="project-foundation"></a>

## 项目基础

> [!IMPORTANT]
> **PS5 Native App Boilerplate** 提供 PS5 原生应用结构、运行时、打包和自制软件部署基础。ProsperoLight 也使用这套基础。[PS5 Native App Boilerplate](https://github.com/drakmor/ps5-native-app-boilerplate)

> [!IMPORTANT]
> **ps5-opengl** 为 Eden 的图形后端提供 PS5 原生 OpenGL 渲染层。[ps5-opengl](https://github.com/darkxex/ps5-opengl)

> [!IMPORTANT]
> **Mihawk 的 PS5 Mesa 和 PS5 Vulkan** 为 ProsperoEden 的 Vulkan 渲染提供 Mesa/RADV 驱动。感谢 Mihawk 为驱动及相关 PS5 项目所做的工作。[PS5 Mesa](https://github.com/mihawk-99/PS5_Mesa) · [PS5 Vulkan](https://github.com/mihawk-99/PS5_Vulkan) · [Mihawk 的其他 PS5 项目](https://github.com/mihawk-99)

> [!IMPORTANT]
> 感谢 mpereiraesaa 提供 **ps5-vulkan**，这是面向 PS5 原生自制软件的实验性 Vulkan 图形与计算 API。[ps5-vulkan](https://github.com/mpereiraesaa/ps5-vulkan)

<a name="features"></a>

## 功能

- **Vulkan 渲染（推荐）** 是默认后端，使用 Mihawk 的 PS5 Mesa（RADV）驱动。
- **OpenGL 渲染** 由 ps5-opengl 提供，可在 **设置 > 视频** 中切换渲染后端。
- **渲染分辨率与缩放** 支持以游戏原始分辨率的 0.5 倍至 4 倍渲染。可在 **设置 > 视频** 选择输出到电视时使用的滤镜，包括双线性、AMD FSR、双三次或最近邻。PS5 GPU 无法直接读取的 ASTC 纹理默认转为 BC3 压缩纹理，占用的显存约为解码后的四分之一。在全局视频设置或单个游戏设置中，将 **ASTC 纹理** 设为 **完整画质** 可保留解码后的纹理，显存占用约为默认的四倍，超过 1 倍分辨率时部分游戏可能耗尽显存。
- **输出分辨率** 可在 **设置 > 视频 > 输出分辨率** 选择 1080p、1440p 或 2160p。菜单也按该分辨率绘制，再由 PS5 缩放以适配电视。
- **复杂场景下更稳定的帧率** 适用于会自行计时的游戏。有些游戏一旦某一帧耗时略长，就会从 30 FPS 降到 20 FPS，或从 60 FPS 降到 30 FPS。ProsperoEden 会在这些时刻让游戏时钟最多放慢 15%，使游戏轻微减速以维持帧率。
- **120 Hz 输出** 适用于支持 120 Hz 的显示设备。在 **设置 > 视频** 或单个游戏的设置中选择 **刷新率**。略晚的一帧可在约 8 毫秒后显示，60 Hz 下约为 17 毫秒。超过 60 FPS 的补丁也需要此模式。菜单以 60 Hz 运行。
- **帧生成** 会在游戏自身绘制的两帧之间插入一帧，让 30 FPS 的画面看起来像 60 FPS。可在 **设置 > 视频** 或单个游戏的设置中启用 **帧生成**。应用内置 **MihawkGen**，也支持你自行提供的 Lossless Scaling。[帧生成说明](docs/SETTINGS.md#frame-generation)
- **后期处理（ReShade FX）** 由 Vulkan 渲染后端应用，可在 **设置 > 视频** 或单个游戏的设置中选择。内置 Anime、Cinematic、Clean、Dreamy、Retro 和 Vivid 六种预设。自定义预设（`.fxp`）放在 `/data/prosperoeden/user/post_presets/`，使用的效果（`.fx` 及其包含的 `.fxh`）放在 `/data/prosperoeden/user/post_shaders/`。只想供某个游戏使用时，把预设和效果放到该游戏目录的 `reshade/`。重启后可在列表中找到新增内容。[后期处理说明](docs/SETTINGS.md#post-processing)
- **游戏文件存放位置** 可选 PS5 能读取的任何目录。密钥、固件和游戏可存放在内置存储、M.2、外置硬盘或 USB 设备上。
- **目录浏览器** 位于 **设置 > 游戏文件**。它会显示每个目录中的密钥、固件和游戏数量，长按 L1 或 R1 可快速翻页。
- **游戏库** 以封面展示游戏，旁边显示当前选中游戏的详情。主页提供 **继续游戏** 和 **最近游玩**，移动文件后也能继续使用。
- **启动器** 采用 OpenGL 绘制动画界面，在游戏加载时展示封面。音效音量可在 **设置 > 音频** 调整。启动时，标志从主机启动画面过渡到菜单中的位置，按任意键可跳过。左侧导航包含主页、游戏库、多人游戏、设置和关于，按 L1 或 R1 切换，从页面左边缘按方向键左可打开导航。主页还会显示已连接的手柄。
- **主题** 可在 **设置 > 主题** 选择，内置 Canopy 主题。[主题说明](docs/THEMES.md)
- **壁纸** 可用自己的图片替换菜单背景。把 PNG、JPEG、BMP、GIF、TGA 或 DDS 文件放入 `/data/prosperoeden/wallpapers`，再到 **设置 > 外观 > 壁纸** 选择。[壁纸说明](docs/WALLPAPERS.md)
- **玩家档案** 各自保存存档、设置和最近游玩记录，可在 **设置 > 玩家档案** 管理。[玩家档案说明](docs/SETTINGS.md#profiles)
- **按游戏设置** 支持为单个游戏调整视频、性能、音频、操作和语言，也可以独立选择掌机模式或 TV 模式。在游戏库选中游戏后按三角键即可进入。[按游戏设置说明](docs/SETTINGS.md#settings-per-game)
- **按键映射** 可为游戏中的各个按键选择对应的 DualSense 按键。全局映射在 **设置 > 操作** 中设置，单个游戏也可使用自己的映射。[按键映射说明](docs/SETTINGS.md#button-mapping)
- **界面语言** 跟随 PS5 的系统语言，支持 29 种语言，其他情况使用英语。
- **无障碍设置** 提供更大的文字、高对比度和减少动态效果等选项，可在 **设置 > 无障碍** 调整。
- **存档导入与导出** 支持从指定目录或 Ryujinx 数据目录导入，也可以导出存档副本。在游戏库选中游戏后按三角键，再打开 **存档数据**。
- **游戏更新与 DLC** 可将每个游戏放在 `roms/` 下的独立目录，将其 NSP 或 XCI 格式的更新与 DLC 放在同一目录中。启动游戏时会应用这些内容，详情页会显示更新版本和 DLC 数量。[游戏文件目录说明](docs/INSTALL.md#game-files-folder)
- **下载源** 可把网络内服务器上的游戏与主机上的游戏一起显示在库中，例如 RomM 服务器。可以开始游玩时下载，也可以提前加入下载队列。游戏在主机上本地运行，下载需要主机运行 FTP 服务器。[RomM](https://github.com/rommapp/romm) · [下载源说明](docs/DOWNLOADS.md#download-sources)
- **存档同步** 类似 Steam。每个玩家档案都可以把存档同步到 RomM 等服务器。同步在游戏启动前和退出后进行，两台设备都改过同一份存档时，可选择保留哪个版本。扫描二维码即可配对玩家档案与服务器。[存档同步说明](docs/SAVES.md#save-sync)
- **Mod 与金手指** 分别从游戏目录的 `mods/` 和 `cheats/` 加载，Mod 可以包含补丁和替换文件。在游戏库选中游戏后按三角键，进入对应列表，可逐项开启或关闭，也可使用总开关。
- **性能开关** 提供七项可在准确性和速度之间取舍的设置，例如提前编译游戏代码、异步着色器和加速 GPU、CPU 或 DMA 模拟。入口为 **设置 > 性能**。[性能设置说明](docs/SETTINGS.md#performance-settings)
- **着色器缓存** 会在启动游戏时载入此前编译的着色器，减少效果再次出现时的卡顿。
- **游戏内快捷键** 可使用触摸板 + R1 打开或关闭性能叠加层，使用触摸板 + L1 结束游戏并返回游戏库。退出最多需要十秒，游戏加载期间也可操作。
- **集中保存设置** 使用 `/data/prosperoeden` 下的一个 JSON 文件，保存游戏音量、静音和详细日志等选项。日志会保留上一次会话的记录。
- **速度限制** 可在 **设置 > 性能 > 速度限制** 或单个游戏的设置中选择 150%、200%、300% 或不限速。主机性能充足时，锁定 30 FPS 的游戏在 200% 下可达到 60 FPS。游戏逻辑按帧计时的游戏也会随之加速。[速度限制说明](docs/SETTINGS.md#speed-limit)
- **从菜单更新** 时，如果 homebrew.page 上列有较新版本，ProsperoEden 每次打开都会提示安装。选择 **跳过** 可继续使用当前版本。在 **设置 > 诊断** 关闭 **更新通知** 可停止弹出提示，**关于** 仍会显示可用的新版本。[homebrew.page](https://homebrew.page/ps5) · [更新说明](docs/INSTALL.md#updating)
- **崩溃报告** 会连同该会话的日志保存。应用重启后会显示报告位置，**设置 > 诊断** 也可查看 FTP 日志目录。反馈时请附上带日期的 `crash-*.txt` 和对应日志。
- **手柄、音频与存档** 支持最多四个 DualSense 手柄，每个已登录的 PS5 用户对应一个。开箱即支持振动、体感、游戏音频和存档。游戏为某位玩家分配单只 Joy-Con 时，该玩家用一整只 DualSense 操作，图形键对应 Joy-Con 的四个按键，方向键和任一摇杆对应它的摇杆，L1/R1 和 L2/R2 对应它的肩键。游戏将 Joy-Con 作为横握手柄时，DualSense 仍可按平常方式握持，摇杆、按键和体感会按横握方向映射。
- **按游戏选择控制器类型**。有些游戏先接受 Pro Controller，随后需要切换到另一种控制器才能正常操作。打开 **游戏库 > 游戏设置 > 操作 > 控制器类型** 可选择 Pro Controller、掌机控制器、双 Joy-Con、左 Joy-Con 或右 Joy-Con。选择 **自动** 时会使用游戏支持的类型，优先考虑 Pro Controller。
- **输入文字** 时，例如游戏要求输入角色名或事件答案，PS5 会打开系统屏幕键盘，并把输入交给游戏。主机支持的 USB 或蓝牙键盘也可以使用。

<a name="install"></a>

## 安装

> [!TIP]
> 请使用 **ShadowMountPlus 1.7beta12 或更新版本**。它负责挂载应用，并为应用提供数据和游戏所在的存储卷。[ShadowMountPlus 1.7beta12](https://github.com/drakmor/ShadowMountPlus/releases/tag/1.7beta12)

1. 下载并解压发布版 ZIP。
2. 将其中的 `PPSA99008` 目录复制到 PS5 的 `/data/homebrew/PPSA99008`，或放到 ShadowMountPlus 会扫描的其他位置，例如 `/mnt/usb0/homebrew/PPSA99008`。
3. 从应用菜单更新需要本地 ELF 加载器，也可以手动更新。[更新说明](docs/INSTALL.md#updating)
4. 将从自己拥有的硬件和软件合法导出的密钥、固件和游戏放入 **游戏文件目录**。该目录可以位于 PS5 可读取的内置存储、M.2、外置硬盘或 USB 设备上。[游戏文件目录结构](docs/INSTALL.md#game-files-folder)
5. 启动 **ProsperoEden**，打开 **设置 > 游戏文件**，浏览并选择该目录。默认路径为 `/data/prosperoeden`。
6. 关闭并重新打开 ProsperoEden，再进入 **游戏库**。应用会在启动时检查配置，因此更换目录或添加密钥和固件后需要重新启动。

<a name="guides"></a>

## 使用指南

<a name="game-files-folder"></a><a name="app-data"></a><a name="updating"></a><a name="going-back-to-the-previous-version"></a><a name="moving-save-data"></a><a name="mods"></a><a name="quick-start-with-romm"></a><a name="download-sources"></a><a name="romm"></a><a name="save-sync"></a><a name="romm-1"></a><a name="performance-settings"></a><a name="frame-generation"></a><a name="post-processing"></a><a name="profiles"></a><a name="settings-per-game"></a><a name="button-mapping"></a><a name="language-and-accessibility"></a><a name="upgrading-from-an-earlier-alpha"></a><a name="roadmap"></a>

| 指南 | 内容 |
|---|---|
| [游戏文件、应用数据与更新](docs/INSTALL.md) | 游戏文件的目录结构，设置、存档和日志的位置，以及从菜单或手动更新、退回旧版本的方法 |
| [设置](docs/SETTINGS.md) | 性能开关、后期处理（ReShade FX 预设）、帧生成、玩家档案、按游戏设置、按键映射、语言和无障碍 |
| [存档数据](docs/SAVES.md) | 存档导入、导出和服务器同步 |
| [下载源与 RomM](docs/DOWNLOADS.md) | 访问网络内的游戏服务器和使用下载队列 |
| [Mod 与金手指](docs/MODS.md) | 补丁、替换文件和各游戏的金手指列表 |
| [多人游戏](docs/MULTIPLAYER.md) | 通过 Eden 房间进行本地无线联机的设置和当前限制 |
| [游戏快捷入口](docs/FORWARDER.md) | 从 PS5 主页上的独立图标启动某个游戏 |
| [主题](docs/THEMES.md) | 启动器主题的制作 |
| [壁纸](docs/WALLPAPERS.md) | 自定义背景图片的目录和支持格式 |
| [构建](docs/BUILDING.md) | 从源码构建和发布版本 |
| [更新日志](docs/CHANGELOG.md) | 各版本的改动 |
| [路线图](docs/ROADMAP.md) | 项目的后续计划 |

从发布 ZIP 阅读此文件时，可以在线查看这些指南。[在线文档](https://github.com/blackbearreloaded/ProsperoEden/tree/main/docs)

<a name="in-game-shortcuts"></a>

## 游戏内快捷键

触摸板需要按下。单按左半边会触发减号键或该处映射的按键，右半边会触发加号键。轻按会在松开时发送输入，长按会保持按键按下。如果无法获取触摸位置，应用会使用已配置的触摸板映射。触摸板与 L1 或 R1 的组合在两侧均有效，专用于 ProsperoEden 的快捷操作。[按键映射说明](docs/SETTINGS.md#button-mapping)

| 快捷键 | 功能 |
|---|---|
| 触摸板 + R1 | 打开或关闭性能叠加层 |
| 触摸板 + L1 | 结束当前游戏并返回游戏库 |

<a name="issues-and-reports"></a>

## 问题反馈

欢迎在 GitHub 提交问题或建议。反馈特定游戏的问题时，请写明游戏名称、问题现象和发生位置。[GitHub Issues](https://github.com/blackbearreloaded/ProsperoEden/issues)

为便于复现和排查，请在报告中附上以下信息。

- 游戏及其版本，以及使用中的更新或 Mod。
- ProsperoEden 版本、PS5 型号、系统软件版本和运行环境，包括 kstuff-lite 或 etaHEN，以及 ShadowMountPlus 的版本。
- 渲染后端、分辨率和所用的性能开关。
- 调试日志 ZIP。打开 **设置 > 诊断 > 详细日志**，复现问题后压缩 `/data/prosperoeden/logs`。如果发生崩溃，请附上崩溃报告及同目录下的日志。
- 如果问题发生在游戏中的某个位置，请附上到达该位置前的存档 ZIP。在游戏库选中游戏后按三角键，选择 **存档数据 > 导出副本**，然后压缩写入 `/data/prosperoeden/save-export` 的目录。这样排查者可以从该存档直接复现问题。

**请仅使用自己拥有并自行导出的游戏。** 项目的任何渠道都禁止索要、发布或链接游戏文件、密钥或固件，也禁止询问这些文件的获取途径。违规帖子会被移除。

<a name="thanks"></a>

## 致谢

感谢在自己的主机上测试 ProsperoEden 并反馈结果的各位。

- **Jones** 协助测试。[X](https://x.com/Jonesskulls) · [GitHub](https://github.com/AgentJonesy)
- **Phronesis** 协助测试。
- **szampan** 协助测试。[GitHub](https://github.com/heni0xyz)
- **BunkinBacon** 协助测试。
- **Cold** 协助测试，并提交了游戏独立预设和应用内兼容性报告的原型（该 PR 尚未合并）。[GitHub](https://github.com/JMUtechnologies) · [#127](https://github.com/blackbearreloaded/ProsperoEden/pull/127)

也感谢贡献代码、文档与翻译的各位，其中一些人也参与了测试。

- **Mihawk** 提供 Vulkan 渲染所用的驱动和 MihawkGen 帧生成，支持逐项选择金手指，修复启用金手指的游戏退出时崩溃、部分游戏缺少控制数据的问题，让驱动着色器缓存可以在主机上工作，并集中管理驱动构建所需的版本。[GitHub](https://github.com/mihawk-99)
- **quatrixone** 贡献了性能设置与其中的七个开关，支持为各个游戏单独设置，也加快了游戏代码的首次编译。[GitHub](https://github.com/quatrixone)
- **Martin Pham** 实现了直接从路径启动游戏，PS5 主页的游戏快捷入口使用了这项功能。[GitHub](https://github.com/MartinPham)
- **matschi95** 实现了 RomM 集成，可从自有服务器浏览、下载和游玩游戏并同步存档，也定位并修复了日志写入造成的周期性卡顿。[GitHub](https://github.com/matschi95)
- **v0ltfault** 定位并修复了系统软件 7.40 上每个游戏都会在首帧退出的问题，并记录了排查结果。[GitHub](https://github.com/v0ltfault)
- **gyn7561** 将帧生成移植到 PS5，加入相应设置和说明启用状态的日志。[GitHub](https://github.com/gyn7561)
- **Bauls Deep** 参与测试，贡献了 Slate 主题、强调色预设和界面打磨、自定义壁纸、菜单按键映射、Vulkan 提交修复、可用一条命令配置构建环境的 Nix shell、纹理回收器的预先扫描（半秒级卡顿修复由此开始）、开发用计时器和输入录制回放、结合系统监控的 FPS 叠加层，以及应用内的 MihawkGen 帧生成集成。[GitHub](https://github.com/bawsdeep)
- **lunar-me** 修正了 README 中的一处内容。[GitHub](https://github.com/lunar-me)
- **OverkillLabs** 参与测试，修复了开启更快 CPU 模拟时独占内存访问未走快速路径的问题，并加入 PS5 Pro 内存模式。[GitHub](https://github.com/OverkillLabs3)
- **EIREXE** 加入了按游戏指定 RNG 种子的功能，使通过游戏加载地址区分模拟器和主机的 Mod 可以工作。[GitHub](https://github.com/EIREXE)
- **rpromas** 定位并修复了游戏打开麦克风时发生的崩溃。[GitHub](https://github.com/rpromas)
- **mzet97** 定位并修复了纹理回收器不再释放显存的问题。该问题会使显存在高于 1 倍分辨率时占满。[GitHub](https://github.com/mzet97)
- **Guilherme Amado** 通过 DualSense 的音频触觉反馈实现高清振动，并支持回退到振动马达。[GitHub](https://github.com/GuilhermeAmado)
- **Tiang-88** 加入了按游戏选择主机内存布局的功能，并在性能叠加层显示游戏自身的分辨率。[GitHub](https://github.com/Tiang-88)
- **kasobos67** 实现了自定义启动器支持、从更新源更新启动器包，以及更快的启动器包库。[GitHub](https://github.com/kasobos67)
- **Rockiu0** 贡献了 JIT 和内存访问优化、GPU 命令和纹理缓存改进、Vulkan 渲染修复、CPU 调度与垂直同步调整、OpenGL 队列调优、构建工具和 OnionHEN 提权支持。[GitHub](https://github.com/Rockiu0)
- **cippy-9** 提供了马来语（ms-MY）翻译。[GitHub](https://github.com/cippy-9)
- **Oliv3rmoon** 让使用大量管线的游戏能够启动，在写入中断时保留驱动的管线缓存，在崩溃报告中标出失败的内存分配，并让游戏语言设置能读取打包更新中提供的语言。[GitHub](https://github.com/Oliv3rmoon)

<!-- bbr-footer:start -->
<!-- Generated by ps5-homebrew-dev-protocol/scripts/readme-footer. Edit the template there, not here. -->

<a name="credits"></a>

## 第三方鸣谢

项目使用 John Törnblom（ps5-payload-dev）开发的 PS5 Payload SDK 构建。第三方组件、作者和许可证见鸣谢文件。[PS5 Payload SDK](https://github.com/ps5-payload-dev/sdk) · [第三方组件与许可证](THIRD_PARTY_NOTICES.md)

<a name="license"></a>

## 许可证

版权所有 © 2026 BlackBearReloaded。本项目采用 GPL-3.0-or-later 许可。第三方组件沿用各自的许可证。二进制发布包由本仓库中相应标签的源码构建。[许可证全文](LICENSE)

<a name="disclaimer"></a>

## 免责声明

- **项目独立性。** 本项目是独立的自制软件项目，与 Sony Interactive Entertainment 无隶属关系，也未获其认可或赞助。“PlayStation”“PS5”及相关标识是 Sony Interactive Entertainment Inc. 的商标。本项目与 Eden 项目无隶属关系，也未获 Eden 项目背书。
- **专有材料。** 本项目不包含 Sony SDK、固件、加密密钥或解密后的系统模块。
- **担保。** 在法律允许的范围内，本项目按原样提供，不附带任何形式的担保。详见 GPL 第 15 节和第 16 节。
- **使用风险。** 运行自制软件需要经过修改的主机，可能导致保修失效、违反平台服务条款或造成数据丢失。相关风险由使用者承担。
- **合法使用。** 请仅使用你拥有的硬件、账号和内容。本项目不支持或协助盗版。

<a name="ai-assistance"></a>

## AI 辅助

本项目开发过程中使用了 OpenAI 和／或 Anthropic 的 AI 工具辅助。
<!-- bbr-footer:end -->
