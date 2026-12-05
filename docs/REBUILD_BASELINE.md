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

#### PR #3 复审修复（2026-11-19）

- `9363426` P1/P2：Linux 宿主构建在解包后调用与 `make prepare` 相同的
  `tools/apply-eden-patches.sh`；`IOFile::ReadObject` 的 mmap 分支在复制前检查
  `mmap_offset + sizeof(T) <= mmap_size`，短文件返回失败。新增 `eden-iofile-check`
- `51a10de` P3：`draw_lock_wait` 的结束点移到取得 `buffer_cache.mutex` 与
  `texture_cache.mutex` 之后、`CollectAttributeHandleRuns` 之前；`check-performance.py`
  增加生成源码的顺序检查
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - 干净缓存直接跑 `tools/build-headless-host.sh`：日志依次应用补丁 01–04；
    `eden-iofile-check` PASS：`profiles.dat` 只有 0x100 字节而记录为 0x650 时
    `ReadObject` 返回失败（进入 `profile_manager.cpp` 的 “smaller than expected” 恢复分支）；
    `ReadAt` 在偏移 0xF8 读 16 字节只返回 8，在文件末尾返回 0
  - 先由 `tools/apply-eden-patches.sh` 应用补丁（即 `make prepare` 的路径）再跑同一宿主
    构建：补丁步骤无重复应用，`eden-iofile-check` 同样 PASS
  - 最终 release 构建：[run 44511653151](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44511653151)，
    `success`，产物 sha256 `7cb5e7dbcd5ee30e680d2a671235e1379329c65d94f08d7165c4657795736e34`
    （42,645,557 B）；`check-performance.py` 在 native 构建中报告
    `draw lock wait ends at the locks` PASS
  - P3 开发包真机采样：**待 CI 恢复后补测**。临时 dev 构建（run 44521558712）在
    `Install the build tools` 阶段遇到 GitHub-hosted runner 的 Ubuntu 镜像连续 `503 Service
    Unavailable`，dev 包未能产出；生成源码的锁/标记/句柄收集顺序已由 release 构建的
    `check-performance.py` 验证通过。P3 只是性能计时位置，不改变渲染路径
- 最终 release 包已重新安装到 `/data/homebrew/PPSA99008` 并冷启动到 launcher：
  `build 01.005.000 (Nov 19 2026 11:16:24)`，pid 136，未再出现黑屏或 FMEM 耗尽

#### PR #3 第二轮复审修复（2026-11-19）

- `794e331` Linux 宿主 mmap 读取边界（PS5 路径不变：`PS5_NATIVE` 下不建立 mmap，未重跑真机用例）
  - P1 `IOFile::ReadSpan` 的 mmap 分支按 `mmap_size - mmap_offset` 计算能读出的完整元素数，
    只复制这些元素并返回实际数量；游标已在末尾或越界时返回 0，不再把短读报成成功
  - P2 `ReadObject`/`ReadSpan` 成功后按实际读取字节数推进 `mmap_offset`，第二条记录不会重复
    读到第一条；`Tell()` 与顺序读取的位置一致
  - P3 `PlatformMapReadOnly` 的映射条件由 `fd > 0` 改为 `fd >= 0`，宿主关闭标准输入后
    `open()` 返回 0 时仍能映射非空文件，大小和读取结果正常
  - P4 `headless/iofile_check.cpp` 的两个读取用例先断言 `IsMappedFile()`；新增用例覆盖两条
    不同记录的 `ReadObject`/`ReadSpan` 顺序与 `Tell()`、截短 `ReadSpan`（0xF8 只剩 8 字节
    读 2 个 `uint32_t`；0xFA 只剩 6 字节读 1 个），以及 fd 0 映射
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - `tools/build-headless-host.sh` 构建阶段完成，40/40 链接通过
  - `eden-iofile-check` PASS：`IOFile: mmap short reads, sequential offsets and descriptor 0 PASS`
  - 同批定向回归：`eden-profiles-check`、`eden-settings-check`、`eden-save-sync-check`、
    `eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、`eden-update-check`、
    `eden-update-files-check` 均 PASS

#### PR #3 第三轮复审修复（2026-11-19）

- `8b279e7` Linux 宿主 mmap 读取的两处 P2（PS5 路径不变，未重跑真机用例）
  - `RealVfsFile::Read` 在进入 1 MiB 块缓存前判断 `IOFile::IsMappedFile()`；已映射文件直接
    用 `ReadAt` 读到调用方缓冲区，小文件头不再分配 1 MiB 块；PS5 的非映射文件继续使用块缓存
  - fd 0 用例接受 `close(STDIN_FILENO)` 返回 0 或 `-1/EBADF`（测试启动前标准输入已关闭），
    其他错误仍失败；保留文件映射、大小、读取和描述符释放断言
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - `eden-iofile-check` 标准输入打开：PASS（`IOFile: mmap short reads, sequential offsets, mapped VFS reads and descriptor 0 PASS`）
  - 标准输入已关闭（`exec 0<&-`）：PASS，输出同上
  - 反向验证：临时去掉 `RealVfsFile::Read` 的 `IsMappedFile()` 分支后，用例在
    `allocated_bytes` 的块缓存分配断言处失败，确认它确实覆盖 1 MiB 分配路径
  - 同批定向回归：`eden-profiles-check`、`eden-settings-check`、`eden-save-sync-check`、
    `eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、`eden-update-check`、
    `eden-update-files-check` 均 PASS

#### PR #3 第四轮复审修复（2026-11-19）

- `d5a2ca1` Linux 宿主 mmap 路径的三处 P2（PS5 路径不变，未重跑真机用例）
  - 同一 `IOFile` 重新 `Open` 时重置 `mmap_offset`；测试先读 A，再打开更短的 B，确认
    `Tell() == 0` 且第一次读取拿到 B 的首字节
  - 移动构造和移动赋值转移映射描述符、地址、长度与游标；移动赋值先关闭目标原有映射。
    测试覆盖读一部分后移动并销毁源对象再继续读，以及目标原本已有映射时的旧描述符释放
  - `WriteSpan`/`WriteObject` 在只读映射上分别返回 0/false，不再向 `PROT_READ` 映射
    `memcpy`；测试确认写入后文件内容保持原样
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - 所有新增用例先断言 `IsMappedFile()`；`eden-iofile-check` PASS：
    `IOFile: mmap short reads, sequential offsets, reopen/move/write guards, mapped VFS reads and descriptor 0 PASS`
  - 标准输入打开和已关闭（`exec 0<&-`）两种跑法均 PASS
  - 反向验证：临时移除 `IOFile::Open` 的 `mmap_offset = 0` 后，重开文件用例在
    `Tell() == 0` 断言处失败，确认用例覆盖游标重置
  - 同批定向回归：`eden-profiles-check`、`eden-settings-check`、`eden-save-sync-check`、
    `eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、`eden-update-check`、
    `eden-update-files-check` 均 PASS

#### PR #3 第五轮复审修复（2026-11-19）

- `1acf8d7` Linux 宿主 mmap P1（PS5 路径不变，未重跑真机用例）
  - `IOFile::ReadAt` 的 POSIX 映射分支改用 `pread(mmap_fd)`，按实际读到的字节数返回；
    不再按建立映射时的 `mmap_size` 做 `memcpy`，`RealVfsFilesystem::CreateFile` 原地截断后
    旧读句柄读取返回 0，不会访问失去文件支持的映射页触发 SIGBUS
  - 回归用例覆盖直接 `IOFile` 和 `RealVfsFilesystem::CreateFile` 两条路径：旧读句柄保持存活、
    同路径文件被重建为空后读取返回 0，进程正常继续
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - `eden-iofile-check` PASS：
    `IOFile: mmap short reads, sequential offsets, reopen/move/write/rebuild guards, mapped VFS reads and descriptor 0 PASS`
  - 标准输入打开和已关闭（`exec 0<&-`）两种跑法均 PASS
  - 宿主测试目标全部构建通过；同批定向回归：`eden-profiles-check`、`eden-settings-check`、
    `eden-save-sync-check`、`eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、
    `eden-update-check`、`eden-update-files-check` 均 PASS

#### PR #3 第六轮复审修复（2026-11-19）

- `f9465d5` Linux 宿主 mmap 的 P1/P2（PS5 路径不变，未重跑真机用例）
  - `ReadSpan`/`ReadObject` 的映射分支改经 `ReadAt`（POSIX 下为 `pread`），按实际读到的
    字节数返回并推进 `mmap_offset`；不再按打开时的 `mmap_size` 从映射区 `memcpy`，
    文件被另一句柄截短后不会触发 SIGBUS
  - `GetSize()` 的 POSIX 映射分支改用 `fstat(mmap_fd)` 查询当前文件长度，不再返回打开时
    缓存的 `mmap_size`
  - 扩展现有文件重建用例：旧读句柄保持存活、同路径文件清空后，`ReadSpan` 返回 0、
    `ReadObject` 返回 false、`GetSize()` 返回 0，且 `Tell()` 不因零字节读取推进
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - `eden-iofile-check` PASS：
    `IOFile: mmap short reads, sequential offsets, reopen/move/write/rebuild guards, mapped VFS reads and descriptor 0 PASS`
  - 标准输入打开和已关闭（`exec 0<&-`）两种跑法均 PASS
  - 同批定向回归：`eden-profiles-check`、`eden-settings-check`、`eden-save-sync-check`、
    `eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、`eden-update-check`、
    `eden-update-files-check` 均 PASS

#### PR #3 第七轮复审修复（2026-11-19）

- `a138571` Linux 宿主文件读取路径的三处 P2（PS5 路径不变，未重跑真机用例）
  - `ReadSpan` 先从 `GetSize()` 的当前长度算出完整元素数，再按这个长度 `ReadAt`；
    文件末尾只剩 6 字节时只写入 1 个 `uint32_t`，第二个元素保持哨兵值，游标只推进 4 字节
  - `Seek(..., End)` 使用 `GetSize()` 的当前长度；文件从 256 字节截短到 8 字节后
    `Seek(-1, End)` 得到 7，随后可读到最后一个字节
  - Linux 宿主上无法建立 mmap 的回退文件直接走 `ReadAt`，不再使用块缓存；空文件被另一
    句柄写入并关闭后，旧 `VirtualFile` 能从偏移 0 读到新字节
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - `eden-iofile-check` PASS：
    `IOFile: mmap short reads, sequential offsets, reopen/move/write/rebuild guards, mapped VFS reads and descriptor 0 PASS`
  - 标准输入打开和已关闭（`exec 0<&-`）两种跑法均 PASS
  - 同批定向回归：`eden-profiles-check`、`eden-settings-check`、`eden-save-sync-check`、
    `eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、`eden-update-check`、
    `eden-update-files-check` 均 PASS

#### PR #3 第八轮复审修复（2026-11-19）

- `136e730` P1 Linux 宿主构建不再复用旧 Eden 版本的目标文件（PS5 路径不变）
  - `tools/build-headless-host.sh` 在 `$scratch/build/.eden-archive` 记录本次构建的归档；
    源码被重新解包（`source_changed=1`）或记录与当前 `$eden_archive` 不一致时，先删除
    整个构建目录再配置；同一归档的后续构建仍保留增量缓存
  - FFmpeg 派生 Makefile 和后续检查都改用同一个 `$build` 路径，不再分散引用 `$scratch/build`
- `136e730` P2 `ReadSpan` 只复制完整元素（PS5 路径不变，未重跑真机用例）
  - mmap 分支先按 `GetSize()` 限定的完整元素数把字节读入临时缓冲区，再按 `pread` 实际
    返回的 `bytes_read / sizeof(T)` 复制完整元素；并发截短时部分元素的字节不会写进调用方
    span
  - `headless/iofile_check.cpp` 新增确定性用例：拦截测试进程的 `pread64`，让 `GetSize()`
    仍报 8 字节而第一次读取只返回 6 字节；断言 `ReadSpan<uint32_t>(2)` 返回 1、
    `Tell() == 4`、第二个 `uint32_t` 的哨兵仍为 `0x5A5A5A5A`
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18；日志 `.local/l2-round8-host.log`、
  `.local/l2-round8-switch.log`）：
  - 版本切换：先以 `8e81d8478` 源码构建旧版本（`game_settings.cpp.o` 时间
    `2026-11-19 10:53:42`）；再换入一份源码时间戳为 `2025-01-01`、带唯一字符串的测试归档
    （只用它模拟归档切换；`d85bad892` 需要 clang 19，当前宿主不能构建）。用旧构建直接
    `ninja` 新源码不会编译 `game_settings.cpp`（对象时间不变，二进制仍是旧字符串），复现
    了 P1 的条件；重新跑 `make -o deps test` 后日志在 `[814/1515]` 重新编译
    `game_settings.cpp.o`，二进制包含 `[archive probe 8e81-test]`，旧目标文件没有复用
  - 宿主构建 1515/1515 目标链接通过；`check-sparse-header.py` 与
    `check-multiplayer-headers.py` PASS
  - `eden-iofile-check` PASS（标准输入打开与 `exec 0<&-` 两种跑法）：
    `IOFile: mmap short reads, concurrent short pread, sequential offsets, reopen/move/write/rebuild guards, mapped VFS reads and descriptor 0 PASS`；
    反向把 `ReadSpan` 临时改回直接写调用方缓冲区，用例在第二个元素的哨兵断言处失败，
    确认用例覆盖该问题
  - 同批定向回归：`eden-profiles-check`、`eden-settings-check`、`eden-save-sync-check`、
    `eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、`eden-update-check`、
    `eden-update-files-check`、`eden-mods-check`、`eden-shader-cache-check`、
    `eden-devices-check` 均 PASS
  - `make -o deps test`（`deps` 会拉取与本轮无关的 PS5 原生工具链，宿主依赖已在缓存，
    故跳过该前置）的 `check-heap-growth.py` 在 TSAN 子用例被 SIGKILL（`exit -9`）；改动前
    同一环境（`.local/l2-mmap-round2-host.log`）同样如此，宿主机可用内存约 6 GB，
    与本轮改动无关。其余检查已单独跑完，全部 PASS

#### PR #3 第九轮复审修复（2026-11-19）

- `d240303` P1 原生构建目录按 Eden 归档隔离
  - `tools/build-headless-native.sh` 从 `$scratch/source/.unpacked-from` 读取当前归档，在
    `$scratch/native-local/.eden-archive` 记录；记录不一致时删除整个 `native-local` 后再
    配置。这样 `make test` 先解包新源码、随后 `make package` 走原生构建时，也不会把
    L1 的目标文件链接进 L2 包
- `d240303` P2 `ReadSpan` 限制临时内存
  - 单字节元素直接读入调用方数组，不再申请与请求等大的临时缓冲区；多字节元素用 4 KiB
    栈缓冲分块读取，每块只复制 `bytes_read / sizeof(T)` 个完整元素
- 验证（Linux 宿主，容器 Ubuntu 24.04 / clang-18）：
  - 原生缓存定向验证：在 `$scratch/native-local` 放入 L1 归档标识和 `OLD-OBJECT`，把
    source `.unpacked-from` 切到 `8e81d8478`，运行 `tools/build-headless-native.sh` 的
    原生入口（用 stub `cmake`/`ninja` 只验证缓存目录的选择，不伪造 PS5 产物）；旧对象被
    删除、`cmake` 重新 configure、`.eden-archive` 写成 `8e81d8478.tar.gz`（日志
    `.local/l2-round9-native-cache.log`）
  - 实际打包：云端 [run 44557450206](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44557450206)，
    `success`，head `d240303`；`ProsperoEden-v1.005.000.zip` 42,645,742 B，sha256
    `826abd4b7492d1ccd26c9f416f9bf6767dda68300f6aa20b586c26e4a8f293e6`，
    `Check the ZIP and its checksum` 步骤通过。该次云端构建恢复的是 ccache/RADV 缓存，
    不是本地 L1 `native-local` 缓存；旧 native 缓存路径由上一条定向验证覆盖
  - `eden-iofile-check` PASS（标准输入打开和 `exec 0<&-` 两种跑法）：
    `IOFile: mmap short reads, concurrent short pread, bounded spans, sequential offsets, reopen/move/write/rebuild guards, mapped VFS reads and descriptor 0 PASS`；
    新增 1 MiB `char` 读取断言 `allocated_bytes` 不增加，1 MiB `uint32_t` 分块读取也不
    产生临时分配；短读用例仍返回 1、`Tell() == 4`、第二个 `uint32_t` 的哨兵保持
    `0x5A5A5A5A`
  - 反向验证：把 `ReadSpan` 临时改回旧的等大临时分配后，1 MiB `char` 用例在
    `allocated_bytes == before` 断言处失败，确认用例覆盖 P2
  - 同批宿主定向回归：`eden-profiles-check`、`eden-settings-check`、`eden-save-sync-check`、
    `eden-romfs-check`、`eden-ryujinx-check`、`eden-patch-library-check`、`eden-update-check`、
    `eden-update-files-check`、`eden-mods-check`、`eden-shader-cache-check` 均 PASS；
    `check-sparse-header.py` 与 `check-multiplayer-headers.py` PASS
  - 真机说明：本轮新包**未安装到 PS5**，只做了云端打包和宿主验证；`ReadSpan` 的 mmap 分支
    只在宿主使用（`PS5_NATIVE` 下 mmap 关闭），原生构建改动只影响构建目录选择。现有 L2
    真机记录仍对应 `c1ef7f8`，不能当作 `d240303` 新包的真机结果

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

### L2 核心中间版 — `c1ef7f8`

- 云端构建：[run 44495175466](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44495175466)，`success`
- 依赖变化：Eden `67bada77` → `8e81d8478`（72 个提交）；PS5_Mesa `75238ae4`、PS5_Vulkan `7f492b4c`、
  PS5_PayloadSDK `b83202be` 保持 L1
- 补丁：L2 首个构建按计划删掉 `01-fast-file-reads.diff`，跟上游 mmap；真机启动时 launcher 扫描游戏文件，
  `MAP_PREFAULT_READ` 把整个游戏文件预读，FMEM 耗尽（klog `LOW FMEM` / `FMEM allocation timeout`），
  黑屏死机。已恢复 PS5 版 01：`PS5_NATIVE` 下关闭 mmap，改用 `IOFile::ReadAt` + `RealVfsFile` 1 MiB
  块缓存；宿主仍走 mmap。02/03/04 不变
- 产物：`ProsperoEden-v1.005.000.zip`，sha256
  `84117af7737c063c893b5e7a3a91f9291e3e0e9db436950e46f157d5b26d360c`（Actions artifact `ProsperoEden`，
  42,645,197 B）
- 真机：**通过**（2026-11-19，同一台 PS5）
  - 构建确认：`boot-trace` 的 `build 01.005.000 (Nov 19 2026 09:29:17)`，pid 115/116，即本次 L2 包
  - 1 启动/挂载/存档：通过。ShadowMountPlus 在运行，launcher 读取原有游戏目录、设置和存档；两局都从原存档启动
  - 2 3D 五分钟：Mario Kart 8 约 7 分 43 秒，91 个 5 秒窗口，中位 **59.94** / 均值 59.78 / 最低 53.17 /
    最高 60.0；单帧最差 370.9 ms（加载阶段）；`after_crash=0`、`EDEN_CRAM failures=0`，无崩溃报告
  - 3 2D 方向：Super Mario Bros. Wonder 通过（约 8 分 32 秒，100 个窗口，中位 59.94 / 均值 59.69；
    项目负责人现场确认方向正确）
  - 4 VP9 过场：Wonder 过场完整播放到结尾（项目负责人现场确认）
  - 5 详情页：封面、横幅、更新版本、DLC 数量正常（项目负责人现场确认）
  - 6 Touchpad + L1：两局均完整走
    `SuspendEmulation → CloseServices → ShutdownCores → gpu_core.reset → kernel.Shutdown → Game stopped; releasing renderer`，
    launcher 随后重新打开（ready_ms 286–1053）
  - 7 多人：进入本地无线房间，正常（项目负责人现场确认）
  - 8 回归：L2 首版的 mmap 预读导致启动黑屏/死机，修复后复测通过；无新增回归
- 与基线差异：帧率同档（中位 59.9）；启动 launcher ready 0.3–1.1 s，游戏加载约 0.3–1.3 s；未见异常
- 结论：**云端 + 真机均通过**，L2 可接受并保留为回退点

### 边界修正（2026-11-20）— 只保留 PS5 文件读取适配

按 `AGENTS.md` 的项目与补丁边界，PE 只维护 PS5 平台适配。上面第一至第九轮复审里针对 Linux
宿主 mmap 的修复属于 Eden `8e81d8478` 的通用缺陷，已从 `01-fast-file-reads.diff` 撤回；
`eden-iofile-check` 和它的构建入口一并删除。同一批提交里的宿主/原生构建缓存修复属于 PE
自己的构建流程，保留。

撤回的通用缺陷记录（供选版时判断，不在 PE 内继续修）：

- 影响版本：Eden `8e81d8478`；触发条件：Linux 宿主建立 mmap 的只读文件读取
- 表现：短读按请求长度报告成功、顺序读取游标不前进；移动/重新打开后映射状态错误；对只读
  映射写入；文件被另一句柄截短后读取触发 SIGBUS；`open()` 返回 fd 0 时映射失败
- 对 PS5 的影响：无。PS5 在 `__PROSPERO__` 下不建立 mmap，继续走 `pread` + 1 MiB 块缓存，
  即 `c1ef7f8` 真机验收过的路径；这些缺陷只影响 Linux 宿主构建和测试

回滚后的状态：

- `01` 为 175 行，除 `#if !defined(__PROSPERO__)` 关闭 mmap 外，所有新增代码都在
  `__PROSPERO__` 分支内；Linux 宿主编入的代码与原版 Eden 一致
- 四个补丁对 `8e81d8478` 的 `patch --dry-run` 通过
- 回滚提交的云端构建：[run 44684818347](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44684818347)，
  `success`，`ProsperoEden-v1.005.000.zip` sha256
  `05ff7c8504f81def8bb3d4298e980b1d6e66f11052afc3fe8a24377f0a5496be`
- 待测：用该 ZIP 按原游戏库做冷启动和游戏内读取复测；通过前不把 L2 当作新的回退点

#### L2 选版风险（记录，不在 PE 修）

- **Dynarmic 常量池越界**：Eden `8e81d8478` 的 `ConstantPool::GetConstant()` 直接写
  `pool[it->second]`，而 `BlockOfCode::ClearCache()` 只重置代码指针，常量索引跨缓存清理
  累积；2 MiB 池可容纳 131,072 个 `u128`，写满后继续写入会覆盖相邻 JIT 区域。PS5 与
  Linux 宿主共用这套 JIT，L3 的 `d85bad892` 也有同样实现。触发条件：累计加入超过
  131,072 个不同常量后继续编译。真机若出现相关崩溃，先回退到已验收的 L1 包，等 Eden
  上游修复后再评估升级。
- **Vulkan 纹理属性槽位和内联索引来源**：`texture_pass.cpp` 的转换丢失句柄来源槽位，
  `vk_rasterizer.cpp` 的 `CollectAttributeHandleRuns()` 在内联索引绘制时读取另一份索引。
  触发条件：绘制先声明整数精灵 ID 再声明纹理句柄，或使用 inline index draw。属 Eden
  通用渲染逻辑，按选版风险跟踪，PE 不在本地修。

### L3 目标核心 — `56e3cd2`

- 依赖变化：Eden `8e81d8478` → `d85bad892`（GitHub mirror archive，sha256
  `7491f0d7e6958c37bb7408f3b67ee05458671249bfdba83ab2ceb2a2f4df2084`）；移除 fmt 输入，
  端口前端继续使用固定版本的 nlohmann/json 3.12.0（单头文件）。
- 工具链：`d85bad892` 要求 Clang 19+。PS5 构建从 clang-18 换到 clang-21，C++ 标准库使用
  Payload SDK 自带的 libc++ 头文件（`tools/ps5.cmake` 的
  `-isystem $PS5_PAYLOAD_SDK/target/include/c++/v1`），不传 `-stdlib=libc++`，避免混入宿主
  libc++；Linux 宿主测试使用 clang-21 + libc++ 21。
- 依赖替换：Eden 自己的 JSON/HTTP 已换成 jacinth/hydrocarbon（C++20 模块）；端口前端的
  `nlohmann/json` 保留为 PE 输入。`fmt` 在端口 glue 中改为 `std::format`，包括
  `headless/main.cpp`、`crash_site.h`、`watch.h` 以及 `headless/CMakeLists.txt` 注入的
  `service.cpp` / `patch_manager.cpp` / `bis_factory.cpp` 片段。
- 补丁与注入点：01–04 对 `d85bad892` 的 `patch --dry-run` 全部通过；`prepare-vulkan-port.py`
  的 `window_adapt_pass.cpp` lambda 锚点已跟随上游 `[=, this]`；`kernel.cpp` 上游已自行在
  服务释放前清空 cheat engines，端口旧的 `cheat_engine.reset()` 注入已删除；`nso.cpp` 和
  `patch_manager.cpp` 的 cheat 注入改为上游新的 `CheatList` API。
- Linux 宿主构建（容器 Ubuntu 24.04 / clang-21 / libc++ 21）：1421/1421 目标编译链接通过；
  `eden-headless` 链接通过；Sparse header、multiplayer headers、audio shutdown、mods、profiles、
  save-sync、shader cache、settings、devices 等检查通过。`check-heap-growth.py` 的 TSAN 子用例
  被 SIGKILL（容器约 6 GB 内存，与 L2 基线同因），`check-remote` 缺 libcurl 头、`check-romm`
  未开 ROMM_CHECK，均按环境限制记录。
- 云端构建：[run 44724635775](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44724635775)，
  `success`，`ProsperoEden-v1.005.000.zip` sha256
  `f6cff223fecd12ff19fa797a5c534c795399c6b168f5df0cb802599de24ba19e`
  ；ZIP 校验、NSO/内存、音频关闭、mods、profiles、save-sync 等构建后检查通过
- 真机：待测（同一台 PS5、同一组场景；L2 最终回滚提交的复测也仍待补）。

### L4 最新稳定收尾 — `e3454290`

- 依赖变化：Eden `d85bad892` → `4089cfc`（7 个提交）；HarfBuzz `12.3.2` → `15.2.0`；pacbrew `v0.40.2` → `v0.41.1`；PS5_PayloadSDK 保持 `b83202be`。
- 适配：上游 `CompileBegin`/`CompileEnd` 多核 gate 接进 `headless/dynarmic/jit_impl.inc` 和 `headless/jit-compile-batch.inc`；`RunThread` 的 gate 循环保留每次 JIT run 后的性能采样；HarfBuzz 路径改为 15.2.0。云端构建强制 Vulkan headers 与 utility libraries 都使用 bundled 版本，避免 runner 系统包造成部分安装。
- 云端构建：[run 44902911158](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44902911158)，`success`（attempt 2）；`ProsperoEden-v1.005.000.zip` sha256 `60f0fb009f78c859052ed0b25f21b11647e722db8f5a9c1d040672a122470093`，76 个条目、全部 0777，ZIP 与校验和检查通过。
- 构建后检查：Sparse header、multiplayer derived headers、NSO loader、JIT 预算与生产 alias、性能设置、启动检查、native package inventory 等全部 PASS；`check-performance.py` 的 `ARM32/ARM64 JIT budgets and development-only CPU sampling PASS`。
- 真机：待测（同一台 PS5、同一组场景）。

### L5 Eden 十二月重构 — 待验收

- 依赖变化：Eden `4089cfc` → `8caacfe`（33 个提交）；其余基座保持 L4 版本：PS5_Mesa、PS5_Vulkan、PS5_MihawkGen、ps5-opengl、pacbrew、HarfBuzz、ShadowMountPlus 与 nlohmann/json 均已是最新，PS5_PayloadSDK 仍按 PS5_Vulkan 配方钉 `b83202be`，ps5-homebrew-ui 取用文件在最新 HEAD 未变。
- 适配：上游 #4746 把 `src/core/frontend/*` 移到 `src/common/frontend/*`、`src/hid_core/resources/**` 移到 `src/core/hle/service/hid/resources/**`、`src/frontend_common/play_time_manager.*` 移到 `src/core/`；端口改 5 处 `headless/main.cpp` include 与 `graphics.cpp`、`graphics.h`、`vulkan_surface.cpp` 各一处，npad / resource_manager 注入从 `hid_core` 改挂 `core` target，`prepare-vulkan-port.py` 两个锚点跟随新路径，并把生成的 `common/frontend/emu_window.h` 加进 `common` 的 include 路径（`common` 现在自己编 `emu_window.cpp`，必须和 core / video_core / 前端看到同一份枚举）。ASTC 等待点在 `8caacfe` 已删除，`vk_compute_pass.cpp` 的等待点预期改为 0，旧的 `Finish()`→`Flush()` 替换和该文件的生成副本一并删除。音频适配器改用 `AudioCore::Host&`（`devices.h` 声明、`audio.cpp` 定义与两个流构造函数），宏恢复脚本匹配 `MacroJIT_SendThunk(VideoCore::Host*, ...)`，并新增 `07-video-host-dirty-memory.diff`：给 `VideoCore::Host` 加 `MarkGPUDirtyMemory`、由 `Core::System` 转发到现有 `GPUDirtyMemoryManager::Collect`，注入的 `memory_manager.cpp` 改调它。新增 `08-openssl-3-5-host-name.diff`：上游改用 `SSL_set1_dnsname` / `SSL_set1_ipaddr`，这两个接口从 OpenSSL 3.6 起才有，控制台用的是 pacbrew 的 3.5.2，按 `OPENSSL_VERSION_NUMBER` 回落到 `SSL_set1_host`。8 个 `tools/eden-patches/*.diff` 在新树上全部应用。云端构建还暴露两处 `VideoCore::Host` 收窄后的适配：注入的 fence / 信号量等待改用 `IsPoweredOn`（上游 `DispatchCalls` 同一标志），nvdrv 会话注入经 `Core::System` 取内核。
- 功能变化：ASTC 解码后不再单独提交一次 GPU 命令（旧端口已把 `Finish()` 换成异步 `Flush()`，这次连提交一并去掉）；Vulkan texture cache 的 `ReinterpretImage` / `PendingDownload` 修复；多 applet-resource 场景的 npad 断开事件能到达应用。
- 云端构建：[run 47487474858](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/47487474858)，`success`；`ProsperoEden-v1.005.005.zip` sha256 `a6d51bbbcd7f7b60419530588ea3af2828915ade5f6ccd27809b3b76c1e57c2d`。
- 真机：待测（同一台 PS5、同一组场景）。
