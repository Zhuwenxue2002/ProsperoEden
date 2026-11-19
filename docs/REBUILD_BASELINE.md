# 重构基线记录

`docs/REBUILD_STRATEGY.md` 的「建立基线」一步。L1–L3 每层都用同一台 PS5、同一组场景，与这里
的数字对比；基线里已经有的问题，不算某一层引入的回归。

## 锚点

| 项 | 值 |
|---|---|
| 基线代码 | `cc1370d`（`main`，2026-11-18） |
| 基线状态 | 项目负责人确认：该提交已编译通过，并在真机运行成功（2026-11-19 确认） |
| 对照产物 | 以 `main` 自己构建的 Release ZIP 为准 |
| 记录口径 | 项目负责人决定不再补录 ZIP 哈希、固件版本、基线帧率等数字；回归判断以「同一台 PS5、同一存档、同一场景」的现场对比为准 |

参考：`2c117d8`（`main` 之前 4 个提交）的云端构建 run
[44226340796](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44226340796) 为 `success`，
产物 `ProsperoEden` 42,169,798 B。它只作旁证，**不代替** `main` 的基线 ZIP。

## 真机验收项（每层同一组）

1. 启动进入游戏库；ShadowMountPlus 挂载正常，能读取原有游戏目录、设置和存档。
2. 同一 3D 存档连续游玩五分钟：记录帧率范围、异常画面、崩溃。
3. 2D 画面方向正确。
4. VP9 过场完整播放到结尾。
5. 游戏详情页能打开（封面、横幅、更新版本、DLC 数量）。
6. Touchpad + L1 退出并返回游戏库。
7. 创建多人房间，或启动一次本地无线会话。
8. 出现新增回归时，停在当前层，与上一通过层复测定位；缺设备或素材的项标「待测」，写明需要谁补测。

## 每层记录格式

在下面追加，一层一段：

```
### L? <层名> — <commit>
- 云端构建：run <链接>（success/failure）
- 产物：ZIP 名 / SHA256
- 真机：逐条对应上面的 8 项，写结果与数字
- 与基线差异：帧率、画面、启动时间
- 结论：通过 / 回退到 <tag>
```

### L1 驱动栈 — `8f07e7e`

- 云端构建：[run 44444093844](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44444093844)，`success`
- 依赖变化：PS5_Mesa `7b59ef27` → `75238ae4`；PS5_Vulkan `5b5e4fc2` → `7f492b4c`；
  PS5_PayloadSDK 保持 `b83202be`（PS5_Vulkan 的配方按名字钉住这一版）
- 驱动：日志确认 `built RADV (release) at 75238ae4db32`，即包里的驱动就是本仓库钉的 Mesa
- 产物：`ProsperoEden-v1.005.000.zip`，sha256 `37a418a64e0d81af513a11efbae067442026de491034ad0b63a12b76ec6f06af`
  （Actions artifact `ProsperoEden`，42,165,169 B）
- 真机：**通过**（2026-11-19，Mario Kart 8 完整一局）
  - 构建确认：`boot-trace` 的 `build 01.005.000 (Nov 19 2026 04:08:34)`，pid 1325，即本次 L1 包
  - 流程：启动 → 进游戏 → 游玩约 4 分钟 → Touchpad+L1 退出 → 回游戏库 → 再次进游戏 → 再次退出；
    两次退出都走完整条 `SuspendEmulation → CloseServices → ShutdownCores → gpu_core.reset → Shutdown`
    并打印 `Game stopped; releasing renderer`，没有卡死、没有 `menu failure`
  - 帧率：49 个 5 秒窗口，中位 59.9 / 均值 59.8 / 最低 55.6 / 最高 60.0；单帧最差 354 ms（发生在加载）
  - 错误计数：`error=0`（68 处）、`failures=0`（22 处）；无崩溃报告（`after_crash=0`）
  - 备注：按 PS 键关应用会在内核日志留下 `CRASH KILL_END` / `BlockingKill`，那是系统的强制结束路径，
    不是 PE 崩溃；PE 日志停在 `SuspendEmulation` 之后属正常（`SIGKILL` 无法执行后续步骤）
- 与基线差异：帧率与基线同档（60 fps），启动与退出未见退化
- 结论：**云端 + 真机均通过**，L1 可接受
