# L0 编译探测记录

`docs/REBUILD_STRATEGY.md` 的「L0 编译探测」一步。目标不是把新 Eden 修到能编，而是**用一个便宜的
构建换两个事实**：

1. 新 Eden（`d85bad892`）能不能在这个端口里编过——如果不能，第一个失败点在哪；
2. 失败是**补丁不再匹配**，还是**PS5 工具链的标准库没有 `std::format`**。

## 方法

分支 `dsh/probe-eden-d85bad892`，从 `cc1370d` 起：

- 只做版本同步，不动任何逻辑：`tools/deps.json`、`UPSTREAM.json`、`tools/prepare-build.sh`、
  `tools/build-headless-host.sh`、`tools/check-native-queue-probe.py`、`tools/ci/build-release.sh`
  六处 Eden 版本引用与新归档校验值（`7491f0d7…`，按 `deps.json` 里那个 URL 的字节算，见下）；
- `tools/eden-patches/*.diff` **原样保留**。它打不上是预期结果，是数据，不是要修的问题；
- 新增 `tools/check-std-format.sh`：用同一套 PS5 工具链单独编译、链接一个最小 `std::format`
  程序（`tools/check-std-format.cpp`，格式串是运行时值，逼出 `vformat` 符号）；
- Release 工作流在 `make deps` 之后、正式构建之前跑这个探针，所以无论后面补丁是否打得上，
  `std::format` 的答案都会先拿到。

## 一个坑：校验值要按 URL 算

同一个提交，`github.com/…/archive/<sha>.tar.gz` 和 `codeload.github.com/…/tar.gz/<sha>` 打出来的字节**不一样**（12,171,085 vs 12,163,439 字节）。`deps.json` 钉的是前者，校验值必须对前者算；第一次探测就是在 `make deps` 这一步挂的（pinned `33187f12…`，实际 `7491f0d7…`）。

## 判读

| 日志 | 结论 |
|---|---|
| 探针通过，构建在某个 `eden-patches` 上失败 | 墙是补丁：`std::format` 可用，L3 只需要重做补丁和注入点 |
| 探针在“compiling `<format>`”处失败 | 墙是标准库：PS5 工具链没有 `std::format`，L3 需要兼容层或新 SDK |
| 探针编译过、链接失败 | 头文件在、库符号缺失：同上，兼容层是唯一不换 SDK 的路 |
| 探针通过、补丁也通过、整体编过 | 最乐观：L3 的构建风险只剩下依赖替换 |

## 结果

- run：[44435944169](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44435944169)，`failure`
  （2026-11-19 09:21 起，约 5 分钟后结束；前两轮分别因为归档哈希和推送未生效，见下）
- 探针（`Build and package` 步骤开头）：

  ```
  check-std-format: SDK …/ps5-native-app-boilerplate/.deps/native/ps5-payload-sdk
  check-std-format: <format> compiles
  check-std-format: std::format is available to the console build
  ```

- 首个失败：`tools/eden-patches/01-fast-file-reads.diff`，在 `src/common/fs/file.h` 上
  `1 out of 1 hunk FAILED`，随后 `prepare-build.sh` 报 `does not apply to Eden's source` 并中止。
- 本地复核（`patch -p1 --dry-run`，对 `d85bad892` 与 `8e81d8478` 两棵树都跑了一遍）：

  | 补丁 | `8e81d8478`（L2 目标） | `d85bad892`（L3 目标） |
  |---|---|---|
  | `01-fast-file-reads.diff` | 失败 | 失败 |
  | `02-cache-storage-title-id.diff` | 通过 | 通过 |
  | `03-local-memory-bounds.diff` | 通过 | 通过 |
  | `04-cpu-reads-reactive-flushing.diff` | 通过 | 通过 |

- 原因：上游 `41b6807f1`（2026-11-01，`[fs] use mmap() to read files`）把 `file.h` / `file.cpp`
  的读取路径改成了 mmap，正好和 01 补丁加 `IOFile::ReadAt`（`pread`）的位置重叠。也就是说
  **上游自己做了同一件事，方法不同**。

## 结论

1. **`std::format` 这面墙不存在**：PS5 工具链的标准库既能编译也能链接 `std::format`。L3 的
   主要未知数从「工具链可能不支持」变成「依赖替换和补丁重做」，属于可排期的工程量，不是阻塞。
2. **L2/L3 的唯一补丁障碍是 01**，其余三个补丁在两个目标版本上都还能干净应用。
3. 01 有两条路，留到 L2 决定，并且**要真机对比**：
   - **跟随上游**：删掉 01，用上游的 mmap 读取。它和我们的 `pread` 方案目标相同；PS5 上 mmap
     的页错误路径我们还没量过，需要看加载时间和卡顿。
   - **重做 01**：在 mmap 版本上再加 `ReadAt` 旁路，保留我们调过的读取块大小。工作量小，但两套
     读取路径并存，要确认不会互相抢页缓存。

## 探测分支的去向

`dsh/probe-eden-d85bad892` 在结论落档后已删除（2026-11-19）。它只含版本同步和探针，没有需要保留
的修复；探针本身留在本分支的 `tools/check-std-format.sh` 与 `tools/check-std-format.cpp`，下次换
SDK 或换工具链时可以直接再跑一遍。要回看当时的完整差异，用结论里那个 run 的日志即可。

## 过程中的两个坑（给下一次省时间）

- **归档校验值要按 `deps.json` 里那个 URL 的字节算**：`github.com/…/archive/<sha>.tar.gz`
  与 `codeload.github.com/…/tar.gz/<sha>` 对同一提交给出不同字节（12,171,085 / `7491f0d7…`
  对 12,163,439 / `33187f12…`）。第一次探测就死在 `make deps`。
- **推送要看结果再发起构建**：第二轮改了哈希但强推被网络打断，CI 检出的还是旧提交，于是
  报了同样的错。发起前先比对本地与远端 head。
