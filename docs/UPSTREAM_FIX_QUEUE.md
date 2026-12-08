# Upstream fix queue

> **2026-12-05 L5 目标**：Eden master 已到 `8caacfe`（`4089cfc` 之后 33 个提交，含 #4746 库解耦）；L5 的升级范围以 `UPSTREAM_BUMP_PLAN.md` 的 L5 节为准。
>
> **2026-11-21 L4 目标**：Eden master 已到 `4089cfc`（`d85bad892` 之后 7 个提交）；本文件仍以 2026-11-18 的 `67bada77` 调研为基线，L3/L4 的升级范围以 `UPSTREAM_BUMP_PLAN.md` 为准。
>
> **2026-11-20 边界修正**：按 `AGENTS.md`，本文件只作选版调研。原版 Eden 的通用缺陷由 Eden
> 上游修复，PE 不把它们的补丁加进 `tools/eden-patches/`；下面的 “port / land” 措辞是调研
> 当时的记录，保留作历史，执行时以 `AGENTS.md` 为准。

Bugs that the projects ProsperoEden is built on have already fixed and that the port does not
have yet, in the order worth taking them. This is a working backlog for the port, not a release
note: nothing here is promised to a version, and a row leaves the file once its fix is ported
(and named in the changelog of the release that carries it).

Survey date: 2026-11-18. Eden pin `67bada77` (2026-10-08), Eden `master` `d85bad892`
(2026-11-16). The survey is repeatable: [Re-running the survey](#re-running-the-survey) has the
commands.

## Where the port's fixes come from

| Input | Pinned at | Date | Head upstream | Ahead by |
|---|---|---|---|---|
| [Eden](https://github.com/eden-emulator/mirror) (the emulator core) | `67bada77` | 2026-10-08 | `d85bad892` | 99 commits |
| [PS5_Mesa](https://github.com/mihawk-99/PS5_Mesa) (RADV, the Vulkan driver) | `7b59ef27` | 2026-10-04 | `75238ae4` | 13 PS5 commits |
| [PS5_Vulkan](https://github.com/mihawk-99/PS5_Vulkan) (driver build and link recipes) | `5b5e4fc2` | 2026-10-06 | `7f492b4c` | mostly Wine work |
| [PS5_PayloadSDK](https://github.com/mihawk-99/PS5_PayloadSDK) (SDK fork RADV builds with) | `b83202be` | 2026-09-28 | `88d6e41e` | 24 commits |
| [ShadowMountPlus](https://github.com/drakmor/ShadowMountPlus) (mounts; required since v1.006) | release 1.7beta12 | 2026-11-08 | branch `1.7` | docs, translations |
| [ps5-native-app-boilerplate](https://github.com/drakmor/ps5-native-app-boilerplate) | `dd44bbdc` | 2026-09-29 | `470695e0` | none (pin is newer) |
| [ps5-opengl](https://github.com/darkxex/ps5-opengl) | v1.0.2 | — | v1.0.2 | none |
| [ps5-homebrew-ui](https://github.com/leolobato/ps5-homebrew-ui) | `aed286b8` | 2026-10-11 | `a936bab2` | 1 commit, not used by us |
| [PS5_MihawkGen](https://github.com/mihawk-99/PS5_MihawkGen) | `c57232a9` | — | `c57232a9` | none |

Two things decide whether a fix can be taken:

- **A patch to Eden's own source** goes in `tools/eden-patches/*.diff`, which
  `tools/prepare-build.sh` applies once, in name order, to the freshly fetched Eden tree. That
  takes a fix without moving the pin, so it is the cheap path — as long as the diff still matches
  the pinned tree.
- **Everything else** means moving a pin: the emulator core, the driver, the SDK. Those are
  listed separately below, because each one is a small project of its own.

"Applies" below means `git apply --check` succeeded against an unpacked copy of the pinned Eden
archive (`sha256 d42b6fb4…`, the digest `tools/deps.json` pins).

## Ready to port: verified to apply to the pin

Ten patches, in the order they should land. Each one is self-contained, and each is a bug a game
can hit on the console. Suggested names follow the existing `NN-name.diff` scheme; the last free
number is 05.

**L2 note (2026-11-19):** the port's pin is now `8e81d8478`. Items 1, 3, 4, 5, 6 and 8 are
already in that pin; items 2, 7, 9 and 10 are still to port. The verification digest at the top
of this file (`67bada77`) is the survey baseline, not the current pin. Patch 01 is back as a
PS5-specific file-read path (mmap disabled under `PS5_NATIVE`); see `UPSTREAM_BUMP_PLAN.md`.

| # | File | Upstream | Date | Size | What it fixes |
|---|---|---|---|---|---|
| 1 | `05-vulkan-viewport-y-flip.diff` | `035f4611c` | 2026-10-30 | `vk_rasterizer.cpp` +6/−1 | Viewport Y flip when `scale_y` is negative — the picture comes out upside down or mirrored in games that set a negative Y scale. |
| 2 | (same file, after #1) | `1d8134d75` | 2026-11-15 | `vk_rasterizer.cpp` +3/−6 | The follow-up: the same flip for 2D games, which the first fix got wrong the other way. The two must be taken together, in this order. |
| 3 | `06-shader-f2i-abs-neg.diff` | `6e24dcb4b` | 2026-11-08 | `floating_point_conversion_integer.cpp` +3/−3 | Abs and neg bits swapped when decoding F2I — wrong lighting/colour in Disco Elysium and anything using the same pattern. |
| 4 | `07-vk-unknown-format.diff` | `3e6a5566c` | 2026-10-30 | `vk_buffer_cache.h` +7/−3 | An unreachable "unknown format 255" path in the buffer cache, which could take a game down instead of being skipped. |
| 5 | `08-shader-bindless-phi-handles.diff` | `0689f7314` | 2026-10-26 | `breadth_first_search.h` +11, `texture_pass.cpp` +79/−19 | Conditional Phi inputs are resolved when tracking bindless texture handles, so a texture picked by a branch is bound instead of a stale one (wrong textures, missing effects). |
| 6 | `09-host1x-vp9.diff` | `0731f40f4` | 2026-10-30 | `codec_types.h` +8, `vp9.cpp` +32/−19 | VP9 video playback: frames of the wrong size, and a stream that never finished. Games that play VP9 cutscenes. |
| 7 | `10-vulkan-drawtexture-state.diff` | `1848b2312` | 2026-11-13 | `blit_image.cpp` +56, `blit_image.h` +6, `vk_rasterizer.cpp` +29 | DrawTexture scissor, aliasing and blit state — stretched or clipped 2D blits, and leftovers from a previous blit. **Take the `bsd.cpp` part of this commit separately** (see below): `headless/multiplayer_packets.cmake` rewrites `bsd.cpp` as text, so its hunks need checking against that surgery. The rest of the commit reports the real `sockaddr_in` length, which is a multiplayer fix. |
| 8 | `11-texture-tir-mixed-samples.diff` | `d85005b2b` | 2026-11-07 | `vk_texture_cache.cpp` +133, `.h` +30, `texture_cache.h` +21 | TIR mixed-sample textures (Civilization VII): the sample count of a texture view now follows the image. |
| 9 | `12-query-publication-order.diff` | `d3afbfd29` | 2026-11-15 | `query_cache.h` +21/−3 | Occlusion query results are published in submission order, so a game that reads a result the frame it wrote it does not see a stale value (flickering objects, wrong visibility). Not on `master` yet: it is the one commit of branch `xbzk/occlusion-query-publication-order`. |
| 10 | `13-nca-missing-art.diff` | `b4e39d9ae` (rewrite for the pin) | 2026-11-15 | `nca.cpp` +6/−2 | **Our pin is worse than the version upstream fixed.** `AppLoader_NCA::ReadBanner` and `ReadLogo` call `logo->GetFile("StartupMovie.gif")->ReadAllBytes()` with no null check at all, so an NCA whose logo partition has no banner dereferences a null pointer — a crash from opening a game's details, not from playing it. Upstream's commit checks the right variable in a version that already had (the wrong) check; the two checks have to be added here. |

Notes for whoever lands these:

- Patch 1 and 2 touch the same function in the same file; apply 1 first or 2 will not match.
- `1848b2312` and `d85005b2b` both grow the Vulkan rasterizer's blit path near what
  `headless/vulkan_*.inc` and `tools/patch-radv-*.py` do. The inc files are included into Eden
  sources at build time, so check the include sites after applying, not just the patched files.
- Every one of these is GPU or shader work, so a build that compiles is the floor, not the proof:
  the console test is what says whether the game it came from is right.

## Needs a hand-merge

Fixes worth having whose diff does not match the pin, or that collide with the port's own
changes.

| Upstream | Date | Size | Why it is not just a patch |
|---|---|---|---|
| `3d3ed4b7d` | 2026-11-01 | 8 files, +189/−12 | Draw sprites whose texture handle comes from a vertex attribute. Real missing-sprite fix, but the rasterizer changed enough since the pin that the diff has to be rebuilt by hand. |
| `6a767ac43` | 2026-11-09 | 9 files, +79/−16 | EDS3 depth clamp and async shader fixes. RADV has native depth clip, so most of the value is the async-shader half — which is next to the pipeline-lock work this port already carries. |
| `35f0dd7c1` | 2026-11-08 | 17 files, +512/−15 | Seven A32 and x64 defects in dynarmic. **x64 is the backend we run**, so this is the most interesting unmerged item — but the port rewrites dynarmic source at build time (`headless/dynarmic/*.cmake` and `.inc`), which is exactly where these hunks land. |
| `cf654052c` | 2026-11-10 | 19 files, +527/−52 | Indexed texture handles (Sacred 2 Remaster). A feature-sized fix; it depends on the same texture-handle tracking as item 5 above, so it should follow that one. |
| `26a03d247` | 2026-10-26 | — | Upstream **reverted** "Improve asynchronous shader building" (#2560), which the pin still contains. The port builds its own asynchronous shader and pipeline-cache behaviour on top, so taking the revert means deciding what happens to those features first. |
| `5274828c9` | 2026-11-16 | 68 files, +162/−1002 | Removes Eden's old room/lobby JWT and auth code and fixes a few bugs in it. The port's multiplayer is its own layer (`headless/multiplayer*.{cpp,h}`), so only the bugs matter here, not the removal. |
| `943f1fc76` | 2026-10-30 | 1 file, −1 | Drops Eden's own affinity pinning of the GPU thread, which upstream says cost BOTW performance. The port starts that thread itself (`headless/native_gpu_thread.inc`), so check whether the same pinning is there before taking it. |
| `41b6807f1` | 2026-11-01 | — | `mmap()`-based file reads. The port already has its own file-read patch (`tools/eden-patches/01-fast-file-reads.diff`) and PS5 fault semantics are not what upstream tested on. |
| `07677aa50`, `b7c1ded15`, `895d8ede2` | 2026-11 | 1–5 lines each | Small hardening: a bcat delivery-cache file-name check, a log line when newer keys are needed, and `-I` quoting in the glslang command. Cheap, additive, take them whenever the file is open anyway. |

## Eden `master`, one row per commit (99)

Verdicts: **PORT** = verified to apply, see above · **HAND** = hand-merge · **BUMP** = only with a
version bump · **NO** = not applicable to the PS5 port, with the reason.

| # | Commit | Date | What | Verdict |
|---|---|---|---|---|
| 1 | `c74698220` | 10-11 | Fix clangarm64 compilation | BUMP — another target's build |
| 2 | `fecc1b4ee` | 10-11 | Revert the PUBGMobile/UE VkInfo masquerade | NO — the masquerade is `#ifdef __ANDROID__` |
| 3 | `635261242` | 10-12 | Buffer update corrections (#3690) | NO — the landing commit only changes whitespace |
| 4 | `9580e54f2` | 10-12 | Transifex translations | NO |
| 5 | `4dc69c06f` | 10-12 | Remove the GCC 12 vector ADL workaround | BUMP — host compiler hygiene |
| 6 | `218c6705d` | 10-13 | constexpr HLE dispatch maps, version gating | BUMP — 392 files |
| 7 | `6b3cb5772` | 10-13 | Docs: AI policy | NO |
| 8 | `a594c8d60` | 10-14 | Missing shader subgroups on QCOM/Turnip | NO — Qualcomm |
| 9 | `fb51a1253` | 10-14 | Drop the SDL vibration thread | NO — the port's pad layer is native |
| 10 | `14da4482a` | 10-14 | Enumerate SDL devices only when SDL says so | NO — SDL only |
| 11 | `e255c20db` | 10-15 | Revert #6 | NO |
| 12 | `aaa0bcb9b` | 10-15 | Runtime TLS patch (NCE) | NO — NCE is the arm64 host path, and the rest is Android/Qt |
| 13 | `d8c6c59b6` | 10-16 | Check strings after 4523 | NO — follow-up to #12 |
| 14 | `e0d47f279` | 10-16 | macOS: force lz4 static | NO |
| 15 | `de7e6e01d` | 10-18 | Revert #10 | NO |
| 16 | `989768aa4` | 10-19 | **Fix the multithreading refactor (#4254)**: skip compositing when no layer is visible, bound the composites in flight | **PORT** — `hardware_composer.cpp` +21/−1; a real frame-rate regression in several games |
| 17 | `305f40100` | 10-25 | Fix aarch64 and Android builds | NO |
| 18 | `eb88a40a8` | 10-25 | Qt graphics-API toggle | NO |
| 19 | `05f36d990` | 10-26 | Re-add `out/` to .gitignore | NO |
| 20 | `58968bd12` | 10-26 | Block-compressed NSZ/XCZ | BUMP — 18-file loader feature |
| 21 | `a95efaf18` | 10-26 | TOTK dark squares | NO — Qualcomm/Turnip subpixel rounding only |
| 22 | `0689f7314` | 10-26 | Conditional Phi inputs for bindless texture handles | **PORT** (item 5) |
| 23 | `0e11fe8b5` | 10-26 | Readback for NCE invalidations | NO — NCE is arm64 |
| 24 | `5239cbe2a` | 10-26 | Duplicate NCE interrupts | NO — NCE is arm64 |
| 25 | `a3debcf73` | 10-26 | Old buffer-cache logic when Optimized Vertex Buffers is off | NO — the non-Android path is `constexpr true` |
| 26 | `cbd4cf2d8` | 10-26 | Hang/freeze fix, revert microsleep | NO — the pin has no microsleep |
| 27 | `b7c1ded15` | 10-26 | Log when newer keys are needed | HAND — one line |
| 28 | `26a03d247` | 10-26 | Revert "Improve asynchronous shader building" | HAND — collides with the port's shader work |
| 29 | `a2aa4d97e` | 10-29 | Docs | NO |
| 30 | `d89e02d3a` | 10-30 | Remove the LA/EOW bloom fix | NO — Android-only |
| 31 | `3e6a5566c` | 10-30 | Unknown format 255 in the buffer cache | **PORT** (item 4) |
| 32 | `0731f40f4` | 10-30 | VP9 playback fixes | **PORT** (item 6) |
| 33 | `b4d576001` | 10-30 | Revert 4490/4531 | NO — neither is in the pin |
| 34 | `69665063a` | 10-30 | Runtime cheat toggles | NO — the port ships its own Cheats list |
| 35 | `ea92c081b` | 10-30 | Faster NCZ reads, skip double AES | BUMP — loader performance, not a bug |
| 36 | `035f4611c` | 10-30 | Viewport Y flip, negative `scale_y` | **PORT** (item 1) |
| 37 | `072da7751` | 10-30 | Android About icon | NO |
| 38 | `943f1fc76` | 10-30 | Drop GPU-thread affinity pinning | HAND — see the table above |
| 39 | `a845100bf` | 11-01 | dynarmic CMake cleanup | NO |
| 40 | `bd071e346` | 11-01 | dynarmic SM3/SM4 tests | NO |
| 41 | `802531c45` | 11-01 | Cross-compilation fixes (riscv64, openssl) | NO — other targets |
| 42 | `e903d70d9` | 11-01 | Docs | NO |
| 43 | `db83070bf` | 11-01 | FUNDING.yml | NO |
| 44 | `be21ccce2` | 11-01 | Docs | NO |
| 45 | `3d3ed4b7d` | 11-01 | Sprites whose texture handle comes from a vertex attribute | HAND — see the table above |
| 46 | `972860ac8` | 11-01 | Re-optimized assets | NO |
| 47 | `be972d7fd` | 11-01 | dynarmic: redundant constant pool ops | BUMP |
| 48 | `2bec66c09` | 11-01 | dynarmic: redundant configure struct | BUMP |
| 49 | `41b6807f1` | 11-01 | `mmap()` file reads | HAND — see the table above |
| 50 | `2c40328a2` | 11-01 | macOS network interfaces | NO |
| 51 | `c6fa5c1f7` | 11-01 | Hand-rolled string conversions | BUMP |
| 52 | `7a6d05509` | 11-01 | Desktop loading-screen race | NO |
| 53 | `92f54a034` | 11-02 | Android driver docs | NO |
| 54 | `060026dc2` | 11-02 | Translations | NO |
| 55 | `9c3bdeffc` | 11-02 | X11/Wayland preference | NO |
| 56 | `8d29148af` | 11-03 | Qt 6.6 minimum | NO |
| 57 | `fa03b58f0` | 11-03 | Docs | NO |
| 58 | `07677aa50` | 11-03 | bcat delivery-cache file-name check | HAND — one line |
| 59 | `5df599128` | 11-04 | Qt loading screen | NO |
| 60 | `885b333c0` | 11-06 | Force lz4 bundled | NO |
| 61 | `873fde41d` | 11-07 | Controller assignment modes | NO — Qt/SDL |
| 62 | `d85005b2b` | 11-07 | TIR mixed samples (Civilization VII) | **PORT** (item 8) |
| 63 | `c769b33e0` | 11-07 | dynarmic A64 deferred emits, page-table sign bit | NO — arm64 backend |
| 64 | `7f1bc0c9d` | 11-07 | Desktop migration button | NO |
| 65 | `083b77850` | 11-08 | Android dynarmic link | NO |
| 66 | `626568290` | 11-08 | Docs | NO |
| 67 | `895d8ede2` | 11-08 | `-I` quoting in glslang commands | HAND — build hygiene |
| 68 | `63a94c0ca` | 11-08 | NCE interpreter: register 31 as zero | NO — NCE is arm64 |
| 69 | `35f0dd7c1` | 11-08 | Seven A32 and x64 dynarmic defects | HAND — see the table above |
| 70 | `656cdd948` | 11-08 | dynarmic gdb-stub debugging | NO |
| 71 | `6e24dcb4b` | 11-08 | Swapped abs/neg bits in F2I | **PORT** (item 3) |
| 72 | `8e81d8478` | 11-08 | Android About logo | NO |
| 73 | `83fde0738` | 11-08 | nlohmann→jacinth, httplib→hydrocarbon | BUMP — dependency rewrite |
| 74 | `bfa72a22a` | 11-08 | Preserve GPU writes during NCE fault handling | NO — NCE is arm64 |
| 75 | `ae60f8e7f` | 11-08 | Nightly updater build | NO |
| 76 | `295823040` | 11-09 | Translations | NO |
| 77 | `d3ee883e5` | 11-09 | fmt→`std::format`, C++26 migration | BUMP — tree-wide |
| 78 | `6a767ac43` | 11-09 | EDS3 depth clamp, async shader fixes | HAND — see the table above |
| 79 | `89d1a1cd7` | 11-10 | qlaunch commands for firmware 23.5 | NO — the port runs games, not qlaunch |
| 80 | `cf654052c` | 11-10 | Indexed texture handles (Sacred 2) | HAND — see the table above |
| 81 | `98485e5f9` | 11-11 | Android startup crash | NO |
| 82 | `e9661b2a0` | 11-12 | Docs | NO |
| 83 | `8b4416b25` | 11-13 | Docs | NO |
| 84 | `3cc996dfb` | 11-13 | Android library reload | NO |
| 85 | `70960ba2c` | 11-13 | Remove `YUZU_NON_COPYABLE`/`_MOVEABLE` | BUMP — tree-wide churn |
| 86 | `c17bb9052` | 11-13 | `fs_paths` macros to constexpr | BUMP |
| 87 | `63e957b1c` | 11-13 | Cheat codes grouped | NO — the port ships its own Cheats list |
| 88 | `1848b2312` | 11-13 | Real `sockaddr_in` length; DrawTexture scissor, aliasing, blit state | **PORT** (item 7, split the `bsd.cpp` hunks) |
| 89 | `4a2c92341` | 11-14 | Android shader progress | NO |
| 90 | `6828dc59d` | 11-14 | Ounce metadata, extracted NSP loading | BUMP — 624-line loader feature |
| 91 | `221e86d07` | 11-15 | Remove `-fprofile-use` from Qt targets | NO |
| 92 | `6647b49cc` | 11-15 | Tests build with old macros | NO |
| 93 | `21b6eb3f6` | 11-15 | Android controller overlay | NO |
| 94 | `98b22ef78` | 11-15 | Cheat engine fixes and overlay | NO — the port ships its own UI |
| 95 | `e3b18a899` | 11-15 | NCE: arm64 ST4 | NO — arm64 |
| 96 | `1d8134d75` | 11-15 | Viewport Y flip for 2D games | **PORT** (item 2, after item 1) |
| 97 | `b4e39d9ae` | 11-15 | NCA banner/logo condition | **PORT** (item 10, rewritten for the pin) |
| 98 | `5274828c9` | 11-16 | Multiplayer JWT/auth removal and bug fixes | HAND — see the table above |
| 99 | `d85bad892` | 11-16 | Translations | NO |

The tally: 10 ready to port, 11 needing a hand-merge, and the rest either another target's
problem (Android, Qt, macOS, the arm64 host path, Qualcomm) or only worth taking with a version
bump.

## Eden's other branches

156 branches, 153 of them not merged into `master`. The port tracks `master`; a branch is only
interesting when it holds a fix that `master` does not, and it is worth re-reading these before a
pin bump, since some of them land in the meantime:

| Branch | Commit | Date | What |
|---|---|---|---|
| `xbzk/occlusion-query-publication-order` | `d3afbfd29` | 11-15 | Occlusion query publication order — item 9 above. |
| `xbzk/vk-depth-range-emulation` | `a25e0ca8a` | 11-13 | Emulate clamped viewport depth ranges in SPIR-V. Conflicts with the pin; relevant only if RADV's native depth clip turns out not to cover the games that need it. |
| `blit-fixes` | 26 commits | 10-23 | An author's experiment with scissor offsets in the blit path, not a finished fix. Watch, do not take. |
| `descriptor_set` | `0b4102c4b` | — | Descriptor-set caching, "phase 1". A performance project, not a fix. |

Everything else is either merged, an author's scratch branch, or a revert branch.

## The PS5 stack

### PS5_Mesa (RADV) — the biggest set of real fixes after Eden's

Thirteen PS5 commits since the pin. These are driver bugs, so they show up as corrupted or
missing geometry rather than as a wrong emulator decision, and they hit every game:

| Commit | Date | What it fixes |
|---|---|---|
| `f5610fe27` | 11-04 | A freed buffer keeps its memory until the GPU has run what was submitted before it — use-after-free of direct memory while the GPU was still reading it. |
| `249fe49d2` | 11-03 | A buffer piece is mapped only where nothing else is — overlapping mappings. |
| `53cc83ff8` | 10-31 | A large buffer is backed by several direct-memory ranges when no single one is free — allocation failures in games that ask for a big block. |
| `7bd4aac55` | 11-09 | A cached graphics pipeline that lost a stage is a miss — matters because the port keeps its pipeline cache between starts. |
| `0f86253f6` | 11-10 | Mesh-shader scratch ring is 128 MiB instead of 320 — memory given back. |
| `5f77400dc`, `28dd42215`, `c8ad1b108`, `75238ae4d` | 11-17 | How much memory the pool holds and how much is available is answered correctly (every 2 MiB free piece, counted once, seen as a whole process). Games that ask for a memory budget get a true answer. |
| `47e9eb61e` | 10-10 | 119.88 Hz is counted only when the output offers and takes it — the port's 120 Hz output. |
| `1ba9874f4` | 10-13 | Per-vertex fragment inputs in the primitive's own order, and `VK_KHR_fragment_shader_barycentric`. A feature, useful for games that read barycentrics. |
| `b3588f78d`, `f7ce91ac4`, `08916529c`, `e7c317df9`, `a8800d913` | 10-06…10-27 | Zink/WGL work for the Wine broker. Not used by the port. |
| the 11-01 gpu-broker batch | 11-01 | The Wine/Proton GPU broker. Not used by the port. |

Taking these means moving the `ps5-mesa` pin, which is a project: `tools/patch-radv-*.py` and
`tools/radv-*.inc` rewrite specific lines of that tree, and each one has to be re-read against the
new source. It is also the highest-value work on this list for picture correctness, so it deserves
its own branch and its own console test round.

### PS5_Vulkan

The pin is behind by a month, but the month is almost entirely the Wine GPU broker: presenting,
capture, panels, sparse ranges for Direct3D 12. The port uses this repository for its RADV build
and link recipes, and those changed in one commit — `e71d11513` moves the client's Mesa patches to
PS5_Mesa's broker overlay. Nothing to take now; re-read the recipes when the Mesa pin moves.

### PS5_PayloadSDK

Our pin is from 2026-09-28; the fork has 24 commits since, and several of them are the kind of
platform bug the port can hit without knowing why:

| Commit | Date | Why it matters here |
|---|---|---|
| `e879f15e0` | 10-03 | Open files past the console's per-process limit — the port holds game files, saves, logs and shader caches open at once. |
| `e105cf6f2` | 11-01 | The file-descriptor table tracks as many files as it has slots. |
| `c32d2be70` | 10-24 | A payload takes its direct memory from the application's pool. |
| `9d0487845`, `55a2de04e` | 10-24, 11-10 | The title heap grows in 2 MiB segments and gives back what a burst leaves. |
| `3752be7e7` | 10-02 | Blocked heap waits and shared memory availability are exposed. |
| `1a04f7540` | 10-10 | `sce_stubs`: `libSceAgc` and `libSceAgcDriver` — the port builds its own AGC stub (`tools/build-agc-driver-stub.sh`). |
| `b5efad528`, `6b63a2a19` | 10-01…10-05 | `iswctype_l` class masks, `localeconv` in the C locale — anything that formats numbers or sorts text. |
| `f5d40f027` | 10-10 | Meson `host_machine` set to freebsd/x86_64 — a build fix for the RADV build. |
| `10b539de8` | 10-09 | Replace the `include_common` link when installing over an SDK. |
| `3345cde74` | 11-10 | `setup-sdk.sh` installs upstream's v0.45 release (the boilerplate pins v0.42). |

Unmerged branches worth knowing: `fix-ps5-signal-context`, `fix-posix-clock-visibility`,
`fix-ieee-denormal-assumptions`, `add-agc-stubs`, `add-videoout-header`.

The SDK is what RADV and the app are both compiled against, so moving this pin touches the
boilerplate's SDK setup too. Treat it as its own task, after the Mesa pin.

### ShadowMountPlus

The port now reads its app folder, `/data/prosperoeden` and the game files through the volumes
ShadowMountPlus mounts, and requires 1.7beta12. That tag is `cef1579a4` (2026-11-04) and contains
the mount fixes below; everything after it on branch `1.7` is a README and two translation merges.
So there is nothing to require beyond 1.7beta12 today — but watch branch `1.7` for the next
release, because the port now depends on its mount behaviour:

- `9eb76d282` unreachable sandbox layers are recovered by their recorded mount identity
- `e1d3b377a` an inaccessible scan root no longer stops the payload
- `3f3ff041e` generated image mount paths fit in the mount table
- `cef1579a4` dynamic library filename case is restored when directory sources change
- `01a8868bc` `sce_sys` names are lower-cased when copying install metadata
- `6020dde27` M.2 games and mounts are kept out of USB suspend cleanup
- `48e0f93ac` a new config format

### The rest of the inputs

- **ps5-homebrew-ui**: one commit since the pin (`a936bab2`, "Let the controller used last drive
  the app"). The port fetches only `src/ui/theme.cpp`, `src/ui/theme.hpp` and
  `src/gfx/draw_list.hpp` from it, so that commit does not reach us.
- **ps5-native-app-boilerplate**: the pin is newer than the fork's last push. Nothing to take.
- **ps5-opengl**: pin is the head of `main` and the v1.0.2 tag. Nothing to take.
- **PS5_MihawkGen**: pin is the head of `main`. Nothing to take.

## PE platform compatibility patches

These are not upstream defects and not fixes to take. They keep the pinned Eden source on the
PS5 base the port actually has, and they go away when that base catches up.

| Patch | Why it exists | PS5 base | Remove when |
|---|---|---|---|
| `08-openssl-3-5-host-name.diff` | Eden `8caacfe` includes #4855 (`7a14df1abc`), which replaces `SSL_set1_host` with `SSL_set1_dnsname` / `SSL_set1_ipaddr`. Those are OpenSSL 4.0 APIs; the patch keeps `SSL_set1_host` on OpenSSL below 4.0 and uses the upstream calls from 4.0 on. It is PE's platform adaptation, not an Eden fix. | pacbrew v0.41.1 / OpenSSL 3.5.2 | pacbrew provides OpenSSL 4.0: delete the patch and let the upstream calls compile. |

Recorded 2026-12-08 from issue #15.

## Carried upstream defects (no fix to take)

Defects the port meets in the pinned Eden that upstream has not fixed, so there is nothing to
port. Per `AGENTS.md` a generic Eden defect is Eden's to fix; this table records the pin, the
trigger and the effect on the console so a later bump can check whether it is gone.

| Eden | Trigger | What happens | Effect on the console |
|---|---|---|---|
| `4089cfc`–`8caacfe` | A speed change while a game runs: the port's Touchpad + D-pad Turbo/Slow/standard chord, and Eden's own desktop **Toggle Turbo/Slow Speed** shortcuts and Android speed toggles | `current_speed_mode`, `use_speed_limit`, `speed_limit`, `turbo_speed_limit` and `slow_speed_limit` are plain fields (`Setting::value` in `common/settings_setting.h`). The front end writes them while `Conductor::GetNextTicks`/`GetFramePeriodNs` (the VSync thread), `SpeedLimiter::DoSpeedLimiting` (`perf_stats.cpp`), `CoreTiming::GetClockTicks` (guest threads, when `sync_core_speed` is on) and `VkScheduler::Wait` (the GPU thread) read them, and `vk_swapchain.cpp` reads two of them when it chooses the present mode. No lock or atomic is involved, so the pairs are unsynchronized reads and writes — undefined behaviour, not a stale value by design. | A frame can be paced with a stale or half-applied limit (one frame at the previous or a mixed speed) right after a chord. No crash or data loss seen; the race comes from static review and the console has not shown a symptom yet. Checked again at `8caacfe` (2026-12-05): `settings_setting.h` still has plain fields, so upstream has not fixed it; until it does, the port keeps the accepted pin and does not patch Eden for it. |
| `8caacfe` | Eden upstream on OpenSSL 4.0, in `src/core/hle/service/ssl/ssl_backend_openssl.cpp` (`SetHostName`) | The code calls `SSL_set1_dnsname`, but the failure log still says `LOG_ERROR(Service_SSL, "SSL_set1_host({}) failed", hostname)`; the named API is the one #4855 removed. | Not visible on the current 3.5.2 build, where `08` selects `SSL_set1_host`; once pacbrew reaches 4.0 and `08` is removed, a PS5 TLS failure log would point at the removed API. Upstream owns the fix; the port only records it. |

Recorded 2026-11-22 from the P2 finding on the v1.005.002 Beta 1 candidate (`7a07c9a`).

## Patch or bump?

Both ways of taking an upstream fix are legitimate; they cost in different places.

| | Patch (`tools/eden-patches/*.diff`) | Bump (a new pin) |
|---|---|---|
| What moves | A few lines in a few files | The whole emulator core |
| Cost up front | Minutes: regenerate, `git apply --check`, review | Days: new archive digest, the port's own injections re-checked, a cloud build, a console round |
| Cost later | The port drifts further from upstream, and a fix that depends on another one cannot be taken alone | Everything upstream has, including the fixes nobody filed as a bug |
| Risk | Low and local: a patch that does not compile fails loudly in the one file it touches | Wide: a refactor like `std::format` can break every file the port patches, at once |
| When it stops working | When the fix has grown roots in code the pin does not have — `3d3ed4b7d` and `cf654052c` are already there | Never; it is the only way back in step |

The rule used for this queue:

- A fix that is **three files or fewer and still applies** is a patch. That is most of the ten
  above, and each one is cheap enough to be its own decision.
- **Several fixes in the same subsystem**, or a fix that touches a file the port already rewrites,
  is a bump: patching them one by one reproduces the bump badly.
- **A backlog past about thirty commits** is a bump, taken at the nearest point before an upstream
  refactor, not at the tip. Eden is at 99 now, and `8e81d8478` is that point for this range.

## The queue

1. **The ten verified patches** above, as `tools/eden-patches/05…13`. No pin moves, so the blast
   radius is the files they touch. This is the next branch.
2. **The x64 dynarmic defects** (`35f0dd7c1`) — the only unmerged item that fixes the backend the
   port actually runs. Needs a careful look at `headless/dynarmic/` first.
3. **The Mesa pin**, with `f5610fe27`, `53cc83ff8`, `7bd4aac55` and `47e9eb61e` first among the
   reasons: a use-after-free, an allocation failure, a pipeline-cache bug and the 120 Hz path.
4. **The game-specific Vulkan fixes** (`3d3ed4b7d`, `cf654052c`, `6a767ac43`), hand-merged after
   item 1, because they build on the same texture-handle and rasterizer code.
5. **The SDK pin**, which also means the boilerplate's SDK setup.
6. **The Eden pin itself.** Not worth doing before item 1, and not as one jump either. Two
   commits in that range are dependency swaps rather than emulator changes, and both land on two
   consecutive days: `nlohmann`→`jacinth` with `httplib`→`hydrocarbon` (`83fde0738`, 11-08,
   62 files, none of them ours) and `fmt`→`std::format` (`d3ee883e5`, 11-09, 309 files). The
   second is the one that costs us: it drops `fmt` as a dependency altogether, it rewrites two
   files the port patches (`src/common/fs/file.cpp`, `src/core/file_sys/savedata_factory.cpp`),
   and three of the port's own files use `fmt` (`headless/main.cpp`, `crash_site.h`, `watch.h`)
   as does the pinned `fmt` input that `tools/deps.json` fetches for the startup checks. Whether
   the SDK's standard library gives the console build `std::format` at all is an open question
   that has to be answered before a bump past 11-09, not after.
   The snapshot just before both is `8e81d8478` (11-08), 72 commits after the pin: a bump to it
   carries items 1, 3, 4, 5, 6, 8 and 9 of the table above, and leaves 2, 7, 10 and the
   contributed item as patches. A bump also means re-checking, not just re-applying: the four
   files in `tools/eden-patches`, the 30 `headless/*.inc` files that are included into Eden's
   sources, the seven `headless/*.cmake` files that rewrite source text, and the driver's own
   `tools/patch-radv-*.py` and `tools/radv-*.inc`. That is a branch with its own cloud build and
   its own console round, so small and often beats one large jump:
   [UPSTREAM_BUMP_PLAN.md](UPSTREAM_BUMP_PLAN.md) is that bump, layer by layer.

## How a ported fix is checked

1. `git apply --check` against the unpacked pinned archive — done for the ten above.
2. A cloud build (the Release build workflow, run by hand on the branch): the console build is
   cross-compiled, so a host test suite is not the gate; compiling the whole app is.
3. On the console, per fix, the thing it came from:
   - viewport Y flip: 2D games, and a game that splits the screen or runs handheld/docked
   - F2I: Disco Elysium
   - VP9: a game whose cutscenes are VP9
   - DrawTexture state: a 2D title with lots of blits, and the library's own covers
   - bindless Phi: a game with many textures per draw (TOTK-class)
   - TIR mixed samples: Civilization VII
   - occlusion query order: a 3D game with objects that pop in and out
   - NCA banner/logo: a game whose NCA has no logo partition (details screen must not crash)
   - `sockaddr_in` length: local wireless and a room, on two consoles if possible
4. Where a fix cannot be shown to do something on the console for lack of a game that hits it,
   say so in the changelog line rather than claiming a fix.

## Re-running the survey

```bash
# Eden's commit graph without blobs (about 35 MiB), then the commits since the pin
git clone --bare --filter=blob:none https://github.com/eden-emulator/mirror eden.git
cd eden.git && git log --no-merges --reverse --format='%h %ad %s' --date=short 67bada77..master

# The pinned tree to test a patch against (digest must match tools/deps.json)
curl -sSLO https://codeload.github.com/eden-emulator/mirror/tar.gz/67bada77
sha256sum eden-67bada77.tar.gz   # d42b6fb492c65eb5e98ab72a786dff01fd64384d073a739b9c9ff475414366ee
mkdir src && tar xzf eden-67bada77.tar.gz -C src --strip-components=1

# A candidate fix, and whether it still matches
git -C eden.git format-patch -1 --stdout <commit> > candidate.patch
git apply --check candidate.patch     # in a copy of src/
```

`git show --stat` on a blobless clone fetches blobs one at a time, so it is slow over the network:
prefer `git log --format` for the list and fetch the diff of the few commits being considered.

The survey on 2026-11-18 left its scratch tree in `.local/recon/` (untracked): the bare clone,
the unpacked pin, and the candidate patches as `patches-<commit>-<slug>.patch`, which is where the
ten above came from.
