# PE 胶水层维护指南

这次整理从 `develop` 的 L7 基线 `29a4788` 开始，沿用 Eden `fee2923f`。PE 维护 PS5 差异、前端和构建打包。选版时遇到 Eden 本身的通用问题，按[升版计划](UPSTREAM_BUMP_PLAN.md)记录触发条件和 PS5 影响。

## 升级 Eden 时从哪里开始

1. 对照上游两个提交的文件清单，先看 [`tools/eden-patches/`](../tools/eden-patches/)，再用变更的文件名在 `headless/` 和 `tools/` 搜索。上游改动还可能影响目标定义、模块文件集和头文件优先级。
2. 同步 [`UPSTREAM.json`](../UPSTREAM.json) 的完整提交号、归档名和 SHA-256，以及 [`tools/deps.json`](../tools/deps.json) 中 Eden 的 URL、摘要、保存路径和解压路径。构建脚本通过 [`deps.py`](../tools/deps.py) 读取并核对两份清单。更新 README 和构建说明里的当前版本。
3. 从打过补丁的 Eden 源码核对每个受影响的适配。[准备步骤](../tools/prepare-build.sh) 解包后按文件名应用 [补丁](../tools/apply-eden-patches.sh)，CMake 和 Python 可能在此基础上继续派生。优先使用上游接口和 PE 现有实现，需要改上游源码时把差异留在相应适配里。
4. 按下表检查启用条件、派生文件和最终消费者。若上游已接手相同逻辑，连同失效的匹配、生成路径和对应检查一起清理。保留已有的 PS5 功能和 Linux 宿主分支。

## 按模块定位

[`inject.cmake`](../headless/inject.cmake) 等 Eden 创建目标后调用 `add_eden_headless`。[`headless/CMakeLists.txt`](../headless/CMakeLists.txt) 按依赖顺序引入各文件，共用这个函数的作用域。`PROJECT_SOURCE_DIR` 指向 Eden，`EDEN_PORT_DIR` 指向 PE 的 `headless/`，`PORT_BUILD_DIR` 存放派生文件。

| 要检查的内容 | 入口和依赖 |
|---|---|
| 编译参数、公共模块和内存 | [compiler](../headless/cmake/compiler.cmake)、[common](../headless/cmake/common.cmake)、[页表](../headless/jit-page-table.cmake) |
| JIT 和 ARM 回调 | [dynarmic](../headless/cmake/dynarmic.cmake) 与 [配套改写](../headless/dynarmic/)，再看 [arm](../headless/cmake/arm.cmake) |
| 游戏加载、内核和设备 | [core](../headless/cmake/core.cmake)、[loader](../headless/cmake/loader.cmake)、[services](../headless/cmake/services.cmake)、[kernel](../headless/cmake/kernel.cmake)、[devices](../headless/cmake/devices.cmake) |
| 渲染与后处理 | [video](../headless/cmake/video.cmake) 按条件引入 [Vulkan](../headless/vulkan.cmake) 和 [ReShade](../headless/cmake/reshade.cmake)。Vulkan 派生从 [prepare-vulkan-port.py](../tools/prepare-vulkan-port.py) 进入 [vulkan_port](../tools/vulkan_port/) |
| 联机和平台差异 | [multiplayer_packets](../headless/multiplayer_packets.cmake) 先派生联机代码。[platform](../headless/cmake/platform.cmake) 在 PS5 路径继续处理其中的 `socket_network.cpp` 和 `network_interface.cpp`，并选择可执行目标 |
| 前端与配置 | [frontend](../headless/cmake/frontend.cmake)、[launcher](../headless/cmake/launcher.cmake) 组装前端。[settings_store.h](../headless/settings_store.h) 保留配置入口，[document.h](../headless/settings/document.h) 管读写、迁移和用户隔离，[choices.h](../headless/settings/choices.h) 管选项映射，[library.h](../headless/settings/library.h) 管最近游戏、目录、模组和金手指 |
| RADV 补丁和缓存 | [radv_patches.py](../tools/radv_patches.py) 统一保存补丁顺序和构建标记。WSI 先恢复部分 Mesa 源文件，其他补丁随后应用。恢复缓存后仍核对 Mesa 和补丁摘要。新增补丁输入时同步核对 [Release 缓存键](../.github/workflows/release.yml)，保存时沿用恢复步骤生成的键 |

## 审查一次源码派生

### G1　确认每个模块和源文件只有一个提供者

[`derive.cmake`](../headless/cmake/derive.cmake) 的 `eden_module_override` 按模式检查模块文件集，`eden_source_override` 按目标源码目录的相对路径或绝对路径检查 `SOURCES`。原条目必须恰好一项。零项时检查文件移动和目标开关，多项时先定位重复来源。二次派生要替换上一步的输出。

| 文件集 | 被替换的原接口单元 | 入口与条件 |
|---|---|---|
| `common_modules` | `slot_vector.ixx`、`sparse_large_vector.ixx`、`memory_module.ixx` | `cmake/common.cmake` |
| `common_modules` | `page_table.ixx` | `jit-page-table.cmake` |
| `common_modules` | `emu_window.ixx` | `vulkan.cmake`，仅 PS5 Vulkan |
| `network_modules` | `packet.ixx`、`room_member.ixx` | `multiplayer_packets.cmake`，启用 `network` 目标时 |

`eden_memory.ixx` 是 PE 新增的模块分区。构建后 [check-derived-headers.py](../tools/check-derived-headers.py) 从当前 Ninja 目标核对稀疏存储、联机模块和套接字头文件。若导入方只记录了编译好的模块，还会检查已构建对象的源文件。

### G2　按改写意图选择检查

- 次数固定时用 `eden_replace_exact`。两个 Vulkan 管线头的等待对象各一处，稀疏向量的分配和释放各两处，覆盖创建、销毁和调整大小。
- 全部匹配都要改且至少要有一处时用 `eden_patch`。一组编辑共用前置条件时用 `eden_require`。整段改写用 `eden_replace_block`，替换从起点开始到终点之前的内容，保留终点标记。
- 固定的多行 C++ 片段可用 CMake 括号参数，含变量展开的片段保留双引号。普通字符串处理和可选分支按原意保留。用 `write_derived` 写出内容，避免相同结果触发重编译。Python 侧复用 [replace_once 和 replace_exact](../tools/vulkan_port/__init__.py)。

### G3　追踪到最终的编译输入

- 窗口枚举由派生的 `emu_window.ixx` 提供。公共派生头目录还服务于 Xbyak 等组件，Vulkan 管线等待对象和联机套接字各有自己的头文件目录。删路径前检查全部消费者及查找顺序。
- Vulkan 路径下，[cache.py](../tools/vulkan_port/cache.py) 从 Eden 的 `texture_cache/util.cpp` 生成带局部上传支持的 `texture_util.cpp`。[video.cmake](../headless/cmake/video.cmake) 继续应用 ASTC 分层转码，只有 `texture_cache_util.cpp` 参与编译。关闭 Vulkan 时从 Eden 原文件直接应用分层转码。此前两份实现同时进入目标，合并后要验证两段逻辑共同生效时的表现。

## 交付与回退

- 向 `develop` 提交 Draft PR，注明上游输入、适用条件、派生输出和未验证项。负责人分批合入 `beta` 并手动运行 Release build。记录候选和实际构建 SHA、Actions 链接、ZIP 名称及 SHA-256。文档独立变更可跳过构建。
- 同一 ZIP 在真机上覆盖启动、游戏库、详情、大游戏加载、读取存档、退出和切换游戏。按改动补测用户切换、全局设置与单游戏覆盖、手柄和音频、联机进房、OpenGL 启动、Vulkan 冷缓存与再次加载、多层 ASTC 转 BC1/BC3 和局部纹理更新。
- 未验证项标为待测。若模块重复、派生结果异常或 PS5 出现回归，按相应提交定位和回退，真机恢复最近验收过的 ZIP。保留失败记录和对照产物。
