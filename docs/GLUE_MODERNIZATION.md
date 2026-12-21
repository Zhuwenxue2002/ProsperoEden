# PE 胶水层现代化计划

基线为 `develop` 合并 L7 后的 `29a4788`，Eden 固定在 `fee2923f`。本次只提交计划。合并记录不能代替 Release ZIP 和真机结果，后续工单应注明实际采用的对照产物和 SHA。

目标是让上游变化时需要审查的代码更少，让失效的适配在配置阶段指出具体文件和原因。保留现有 PS5 功能、编译器和构建入口。依赖升级、前端改版、全面迁移 C++ Modules 各自独立评估。

## L7 盘点

| 路径 | 已有机制 | 升版时要核对的地方 |
|---|---|---|
| [模块替换](../headless/CMakeLists.txt#L17) | `eden_module_override` 修改 CMake 模块文件集 | 7 处调用共用同一个函数。它检查文件集是否存在，过滤后直接追加派生文件，未核对被移除的条目数 |
| [内存](../headless/CMakeLists.txt#L151)与[页表](../headless/jit-page-table.cmake#L17) | `eden_sparse_replace` 支持指定次数，页表函数只检查存在性 | 稀疏分配和释放各有两处，不能统一假定只命中一次 |
| [联机](../headless/multiplayer_packets.cmake) | 按顺序派生模块和实现，部分操作依赖起止标记 | 分清单点、整段和多处替换，保留线协议和调用顺序 |
| [Vulkan](../tools/vulkan_port/__init__.py) | Python 的 `replace_once` 校验单次命中，输出变化时才写入 | 保留已有实现，核对生成路径和 [CMake 消费目标](../headless/vulkan.cmake) |
| [源码补丁](../tools/apply-eden-patches.sh) | 按文件名应用 11 个补丁，已应用的可跳过 | 先核对上游变更文件，再看派生步骤是否读取已打补丁的内容 |

主 CMake 文件中有 257 行包含 `string(REPLACE`，其中也有计数和非源码操作。这个数字不能当作独立注入点数或重构进度。上述检查缺口尚未证明 L7 存在运行回归。

## 工单顺序

### G1　检查模块替换是否准确

首个实现 PR 只改 `eden_module_override` 和必要的调用参数。按以下清单逐项审查，区分已启用和未启用的路径。

| 文件集 | 原接口单元 | 调用位置 |
|---|---|---|
| `common_modules` | `slot_vector.ixx`、`sparse_large_vector.ixx`、`memory_module.ixx` | `headless/CMakeLists.txt` |
| `common_modules` | `page_table.ixx` | `headless/jit-page-table.cmake` |
| `common_modules` | `emu_window.ixx` | `headless/vulkan.cmake`，PS5 Vulkan 路径 |
| `network_modules` | `packet.ixx`、`room_member.ixx` | `headless/multiplayer_packets.cmake` |

- 修改文件集前按原匹配条件统计条目。仅命中一项时替换，零项或多项时报告目标、文件集、匹配条件、实际数量及候选路径。保留文件集目录、其他成员顺序和原有目标条件。
- 验收时逐项对照启用路径的原文件和派生文件，确认每项只有一个提供者。审查零命中及多命中分支，云端配置和模块扫描须通过。无需修改任何 `.ixx` 内容。
- 当前函数也被内存、联机和图形共用。真机重点覆盖大游戏加载、进入房间、Vulkan 首帧及退出。

### G2　先用两个管线头文件试点精确替换

选取 [pipeline_wait_old](../headless/CMakeLists.txt#L71) 所在循环。当前逻辑找到一次后会替换全部匹配。复用 `eden_sparse_replace` 的计数思路，给 CMake 提供可指定预期次数的操作。首批只迁移图形与计算管线两个头文件，各自预期一次。

- 保持 `write_derived` 的按需更新、头文件优先级和 `StripedCondition`、`StripedMutex` 语义。核对两个派生头的内容和使用目标，真机覆盖冷缓存编译及再次进入游戏。
- 试点通过后，按子系统单独审查其他调用。多次命中必须说明原因，函数块继续用边界定位。已有精确检查的 Python 代码保留。若仅增加包装层而无可检查的收益，停止推广。

### G3　减少对上游实现的依赖

从 [Vulkan 窗口适配](../headless/vulkan.cmake#L14) 开始，追踪 `emu_window.ixx`、生成的 include 目录及所有消费者。先列出目录中的其他生成头和查找顺序，再决定能否移除旧头文件覆盖。只凭历史注释不能删目录。

对每个候选点依次检查上游公开接口、PE 自有实现、目标级源文件或模块替换，最后才保留必要的源码派生。若已有接口无法表达 PS5 行为，记录原因并保留最小改动。首个 PR 应列出实际消除的上游路径或源码片段依赖，确认 PS5 窗口枚举只有一份定义，覆盖 Vulkan 和 OpenGL 启动。没有可安全消除的依赖时只记录结论。

内存提交顺序、JIT、存档写入和联机协议涉及运行语义，单独立项。不得为了减少替换数量顺带改变这些行为。

## 交付与回退

1. 每个实现工单从当时的 `develop` 开独立分支，Draft PR 写明上游输入、目标条件、派生产物、预期命中次数及前后差异。检查 Linux 和 PS5 各自编入的路径。下一次升版先用上游变更清单与这些输入取交集。
2. 负责人按批次合入 `beta` 并手动触发 Release build。记录 PR SHA、实际构建 SHA、Actions 链接、ZIP 名称和 SHA-256。仅文档变更跳过构建。本地不建立编译或测试环境。
3. 同一 ZIP 在真机上完成启动、游戏库、详情、加载游戏、读取存档、退出，再补充工单场景。记录机型、游戏、渲染器和结果，缺项标为待测。没有对照数据时不宣称性能改善。
4. 出现模块重复、派生内容意外变化或 PS5 回归时暂停推广，定位到对应工单并独立回退。真机恢复最近已验收的 ZIP，保留失败记录。原版 Eden 通用问题按[升版计划](UPSTREAM_BUMP_PLAN.md)记录选版风险。
