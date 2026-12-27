# Full upgrade, layer by layer

How to take ProsperoEden from its 2026-10-08 inputs to the newest of everything: the plan, the
order, what each layer breaks, and what "done" means for each. Written to be executed, on a
branch, one layer at a time — not read as a wish list. The bugs worth taking without a bump are in
[UPSTREAM_FIX_QUEUE.md](UPSTREAM_FIX_QUEUE.md); this file is about moving the pins.

## What is actually being upgraded

Layers 0–3 move four inputs; Layer 4 then sweeps the remaining upstream lag (Eden's seven newer
commits, HarfBuzz and pacbrew). The rest are already at their newest, and saying so up front keeps
the job from looking bigger than it is.

| Input | Now | Newest | Note |
|---|---|---|---|
| Eden (the emulator core) | `67bada77` 2026-10-08 | `d85bad892` 2026-11-16 | 99 commits, two of them dependency swaps |
| PS5_Mesa (RADV) | `7b59ef27` 2026-10-04 | `75238ae4` 2026-11-17 | 13 PS5 fixes |
| PS5_Vulkan (build recipe) | `5b5e4fc2` 2026-10-06 | `7f492b4c` 2026-11-10 | recipe changes, mostly Wine work |
| PS5_PayloadSDK | `b83202be` 2026-09-28 | `88d6e41e` 2026-11-17 | 24 commits, incl. upstream v0.45 |

Already newest, nothing to do: ps5-opengl (v1.0.2), PS5_MihawkGen, ps5-native-app-boilerplate (our
pin is newer than the fork's head), ShadowMountPlus (we require its latest release, 1.7beta12).
ps5-homebrew-ui is one commit ahead and we only take three theme files from it.

## Ground rules

1. **One layer per commit.** A layer is one input (or one tightly bound pair) moving. If a layer
   cannot be made to work, it is dropped whole, not partly.
2. **Every layer ends green or it ends.** Green means: the cloud build produces a ZIP *and* the
   console starts it and plays the test game. A layer that does not reach both is rolled back,
   not carried into the next one.
3. **Tag each green layer and keep its accepted ZIP** (`bump/L0-probe`, `bump/L1-driver`, …). A
   tag is a source checkpoint, not a rollback package: on the console, rolling back means
   installing the ZIP that layer was accepted with. If that ZIP is gone and the layer has to be
   rebuilt, follow [Rolling back a layer](#rolling-back-a-layer); do not rebuild it in the
   worktree that built a later layer.
4. **Nothing on `main` moves.** Releases keep coming from the current pins until the whole chain is
   green, at which point the branch merges.
5. **The port's glue is the thing being protected, not the version number.** The 4 patches, 30
   `headless/*.inc` files, 7 `headless/*.cmake` files that rewrite source text and the driver's
   `tools/patch-radv-*.py` are what a bump endangers. A bump that costs a feature is worse than an
   old pin.
6. **Write down the failure, not just fix it.** Each layer's section below gets a line saying what
   actually broke, so the next bump is cheaper than this one.

## Pre-flight

Before the first layer:

- The branch builds today: run the Release build workflow once on it (Actions → Release build →
  Run workflow) so a red result later is known to be the bump and not the branch. Note the
  artifact name it produces.
- `gh auth status` works; the workflow is dispatched by hand.
- A console reachable over the network, and its FTP server running if you will use
  `make install PS5_HOST=<address>`.
- One game that exercises 3D, one 2D game, one with a video cutscene (VP9), and one whose details
  screen you can open. These are the smoke tests; the longer list is at the end.
- Roughly: each layer is a cloud build plus a console round. The first build after a pin moves is
  much slower than the ones before it, because ccache and the "Restore the RADV driver" cache are
  keyed on the pins and both start cold.

## Layer 0 — the probe (half a day, reversible)

**Question it answers:** can the newest Eden compile at all in this port's build, and if not, is
the wall a thin one (formatting) or a thick one (compiler and standard library)?

Only Eden moves here. No logic changes, no fixes, no cleanup: the aim is a build log.

1. Move the Eden pin (`Pin sweep` below, all six places) to `d85bad892`.
2. Leave `tools/eden-patches/*.diff` exactly as they are. `prepare-build.sh` will fail on the first
   one that no longer applies; that failure is data, not a problem to solve yet.
3. Dispatch the Release build on the branch.

Outcomes and what each one means:

| What the log says | Verdict |
|---|---|
| It compiles | The thick wall does not exist. Go to Layer 1, and come back to Layer 2/3 with a real budget. |
| A handful of patches do not apply, and after they are updated the errors are all `std::format`/`fmt` in the same shape | Thin wall: a compatibility header over the still-vendored `fmt` is viable (see `If std::format is not there`). |
| Errors all over the tree: C++26 syntax, concepts, newer library facilities | Thick wall: the console toolchain is the limit. Layer 3 is out of reach until the SDK moves; Layers 1 and 2 still are not. |
| The build never gets far enough to say | Record the first error and try the SDK (Layer 1) before judging. |

**Do not** spend Layer 0 fixing things. Its whole value is a cheap, honest answer to "is the top
of this ladder reachable".

## Layer 1 — the driver stack

Mesa, its build recipe and the SDK are one layer because they are built into each other: the SDK
compiles Mesa, PS5_Vulkan says how, and Eden links the result. Moving one without the others
leaves a driver nobody built from matching sources.

**They also pin each other by name, and the recipe wins.** `PS5_Vulkan`'s `tools/build-radv.sh`
names the Mesa revision it was tested against (`1ba9874f` at `7f492b4c`), and its
`tools/setup-native-dependencies.sh` names the SDK revision (`b83202be`) — both literally, not from
a manifest. Moving the checkouts without those names silently packages the recipe's Mesa, not the
one `tools/deps.json` pins. So `tools/build-radv-dependencies.sh` exports `PS5_MESA_REVISION` from
the pin, and the SDK stays at the recipe's revision until a PS5_Vulkan commit names a newer one.
What actually shipped is in the build log: `built RADV (release) at <revision>`.

1. Move the three pins in `tools/deps.json` (`ps5-mesa`, `ps5-vulkan-tools`,
   `ps5-payload-sdk-fork`). `deps.py` **never moves an existing checkout** — it only reports a
   mismatch — so move the sibling trees by hand:
   `git -C ../mihawk-mesa-review fetch && git -C ../mihawk-mesa-review checkout <new sha>`, and
   the same for `../mihawk-vulkan-review` and `../mihawk-sdk-review`. `make deps-status` is how you
   confirm all three agree with the file.
2. Expect the port's own driver patches to need work. These rewrite specific lines of Mesa's
   source, so every one has to be re-read against the new tree:
   `tools/patch-radv-wsi.py` (the display's lifetime and the 120 Hz output),
   `tools/patch-radv-gs-compute.py`, `tools/patch-radv-transfer-split.py`,
   `tools/patch-radv-disk-cache.py`, plus `tools/radv-host-memory.inc`,
   `tools/radv-videoout-lifecycle.inc` and `tools/radv-link-eden.sh`.
3. The SDK fork's newest commits (upstream v0.45, 11-17) are newer than the revision the Vulkan
   recipe names, so they are not part of this layer: moving them means editing that recipe, which
   is its own experiment. The boilerplate pins the SDK separately (`boilerplate`, `dd44bbdc`);
   moving it is allowed only if the build cannot work otherwise — note it in the commit.
4. `make prepare` rebuilds RADV from the new revision; the isolated driver and its cache go with
   it.

Green means: cloud build green, console starts, the test 3D game runs, and the driver reports the
same display behaviour as before (resolution change, 120 Hz when the game asks, exit back to the
library).

## Layer 2 — Eden to `8e81d8478` (2026-11-08)

72 of the 99 commits, and **none of the two dependency swaps**. This is where most of the value of
moving Eden lives, and it is the last rung that does not need the standard-library question
answered.

What moves: the six Eden pin places, and then whatever the glue needs.

**Decided 2026-11-19, then measured and revised the same day: patch 01 stays, in a PS5 form.**
The first green L2 build dropped 01 and followed upstream's mmap (`41b6807f1`). On the console the
launcher's game scan opened read-only game files with `MAP_PREFAULT_READ`, which prefaults whole
files; FMEM ran out before the launcher drew (`LOW FMEM` / `FMEM allocation timeout`, hard freeze).
The patch now disables mmap under `PS5_NATIVE` and keeps `IOFile::ReadAt` plus the 1 MiB
`RealVfsFile` block cache; hosts still use upstream's mmap.

1. Re-check the four patches in `tools/eden-patches/`, in name order. One that reverses cleanly or
   applies cleanly is fine; one that does neither is a patch to rewrite, and the files it touches
   have to be re-read, not guessed at.
2. Re-check the injection points, because they are included into Eden's own files:
   - 30 `headless/*.inc` files — the ones that include into a file this bump changed;
   - 7 `headless/*.cmake` files that rewrite source text: `checked-fastmem`, `jit-alias`,
     `jit-page-table`, `macro_recovery`, `multiplayer_packets`, `scalar-memory`,
     `slot_vector_recovery`;
   - `headless/multiplayer_packets.cmake` rewrites `bsd.cpp` as text and matches it by string: a
     bump that changes that file's shape breaks the multiplayer build, and the error looks like
     nothing to do with multiplayer.
3. Re-check the version-sensitive assumptions written into the frontend. There is at least one
   honest example: `headless/CMakeLists.txt:2267` notes that since `67bada77` the NPad registers
   its controller callbacks in its constructor. A bump is exactly when such a note stops being
   true.
4. Expect **feature collisions**, not just compile errors. Upstream moved on: cheat groups and
   runtime toggles (we ship our own Cheats list), the multiplayer room/auth rewrite (our
   multiplayer is its own layer), the auto-updater rework (ours has its own update notice),
   NSZ/XCZ and Ounce loading, and a revert of the asynchronous shader building the port builds on.
   Each one is a decision — *keep ours, take theirs, or take theirs and delete ours* — and the
   decision is cheaper to make before the build is green than after.

**Landed 2026-11-19 (build `c1ef7f8`).** Beyond the file-read reversal above, the bump moved three
JIT text anchors (A64::Translate now takes the JIT's UserConfig; ConstantPool writes
`pool[it->second]`; upstream removed `FixSmallVectorADL` with the GCC 12 workaround) and Vulkan's
draw body (`PrepareDraw`, plus `WindowAdaptPass::overlay_panels` and a second
`scheduler::Finish` in `vk_texture_cache`). All were followed in `headless/`. Cloud run
[44495175466](https://github.com/Zhuwenxue2002/ProsperoEden/actions/runs/44495175466) and the
console pass are green; see `REBUILD_BASELINE.md` for the measurements.

Green means: cloud build green, console starts, the four smoke games behave no worse than before,
saves and settings load from `/data/prosperoeden` (the ShadowMountPlus mounts still resolve), and
multiplayer still builds.

## Layer 3 — Eden to the newest

The last 27 commits, and the two dependency swaps. Only worth starting once Layer 0 answered the
`std::format` question and Layer 2 is green.

1. `nlohmann`→`jacinth`, `httplib`→`hydrocarbon` (`83fde0738`): 62 files, none of ours. Cheap
   unless the `web_service` code we build is affected.
2. `fmt`→`std::format` (`d3ee883e5`): 309 files, and the one that costs. It removes `fmt` as a
   dependency. Concretely, in this repository:
   - `src/common/fs/file.cpp` and `src/core/file_sys/savedata_factory.cpp` are rewritten by the
     commit *and* touched by `tools/eden-patches/01-fast-file-reads.diff` and
     `02-cache-storage-title-id.diff` — those two patches have to be rebuilt on the new text;
   - `headless/main.cpp`, `headless/crash_site.h` and `headless/watch.h` use `fmt`;
   - the `fmt` input in `tools/deps.json` (pinned for the startup checks) becomes unnecessary —
     unless the compatibility route below keeps it on purpose.
3. Re-do Layer 2's checks (patches, 30 includes, 7 cmake rewriting files), because this layer
   rewrites the files the glue lives next to.

Green means: everything Layer 2 required, plus the same frame rate within noise on the test game —
this layer is a build-system change, so a performance change is a red flag, not a bonus.

### If `std::format` is not there

Three routes, in the order worth trying:

1. **Stay below it.** Layer 2's pin is a perfectly good place to live; the queue's ten patches sit
   on top of it. Nothing is lost except the last three weeks of upstream commits.
2. **A compatibility header.** Keep the vendored `fmt` and give the console build `std::format`
   spelled in terms of it, behind one header the port includes. It works, it is a maintained
   liability, and it is the right answer only if upstream's newest features are needed soon.
3. **Move the SDK.** If the console toolchain's standard library has `std::format` behind a newer
   SDK, this is the clean fix — folded into Layer 1, not done here.

## Layer 4 — the latest stable sweep (2026-11-21)

Layer 3 leaves Eden at `d85bad892`. Eden's master has moved seven commits further, and two
secondary inputs are behind their latest release. This layer closes that gap; it does not move
`PS5_PayloadSDK` (the PS5_Vulkan recipe pins its revision) or the three theme files taken from
`ps5-homebrew-ui`.

| Input | Now | Newest | Note |
|---|---|---|---|
| Eden (the emulator core) | `d85bad892` 2026-11-16 | `4089cfc` 2026-11-20 | 7 commits; two touch code the port runs |
| HarfBuzz | 12.3.2 | 15.2.0 | launcher system-font shaping only |
| pacbrew | v0.40.2 | v0.41.1 | the four libraries the port links are unchanged |

- **Eden `d85bad892` → `4089cfc`.** The multicore fix (`CompileBegin`/`CompileEnd` callbacks in
  dynarmic and the stall gate in `ArmDynarmic64::RunThread`) is the one with port work: PE
  replaces dynarmic's `Jit::Impl` in `headless/dynarmic/jit_impl.inc`, so the callbacks have to
  be called around its runtime compile and in `headless/jit-compile-batch.inc`. The other core
  change folds Maxwell coarse quad derivatives in `constant_propagation_pass.cpp`; the remaining
  five commits are desktop, Android and gamescope only. The performance overlay's per-run CPU
  sampling has to follow the new gate loop; `tools/check-performance.py` and the generated
  `RunThread` keep one reading per run.
- **HarfBuzz 12.3.2 → 15.2.0.** Source release, same Old MIT licence, and the `hb_blob` /
  `hb_face` / `hb_font` / `hb_buffer` / `hb_shape` API the launcher uses is unchanged. Only
  `src/harfbuzz.cc` and `COPYING` are fetched; the launcher compiles it with `HB_LEAN`,
  `HB_MINI` and `HB_NO_MT`.
- **Cloud build inputs.** The CI runner may provide Vulkan headers while the matching utility
  libraries are bundled; `tools/build-headless-native.sh` and `tools/build-headless-host.sh` now
  force both bundled, so a runner image change cannot stop the configure step.
- **pacbrew v0.40.2 → v0.41.1.** The release adds SDL2, yaml-cpp, GLU and GLEW, which the port
  does not use. OpenSSL 3.5.2, zlib 1.3.2, libcurl 8.18.0 and libpsl are the same versions as
  v0.40.2; this is a pin refresh, not a behaviour change.

Green means everything Layer 3 required, plus the same smoke set on the console. Builds and host
checks run on GitHub Actions only; the local checkout is not a build environment.

## Layer 5 — Eden's December refactor (2026-12-05)

Layer 4 leaves Eden at `4089cfc`. Eden's master has moved 33 commits further, and one of them
reorganises the libraries the port's injections are written against. Nothing else in the pin
table moves: Mesa, PS5_Vulkan, MihawkGen, ps5-opengl, pacbrew, HarfBuzz and ShadowMountPlus are
at their newest release, PS5_PayloadSDK stays where the PS5_Vulkan recipe pins it, and the files
the port takes from ps5-homebrew-ui are unchanged at its newer HEAD. FFmpeg's own master has
moved, but Eden still pins `c7b5f1537d`, so the port's FFmpeg pin does not move either.

| Input | Now | Newest | Note |
|---|---|---|---|
| Eden (the emulator core) | `4089cfc` 2026-11-20 | `8caacfe` 2026-12-05 | 33 commits; one 495-file library refactor |

- **Three fixes reach code the port runs.** `58304586d` (#4752) removes the `scheduler.Finish()`
  that upstream called after every ASTC decode. The port had already replaced that wait with an
  asynchronous `scheduler.Flush()`, so on the console this bump removes the separate command
  submission itself, not a wait: `prepare-vulkan-port.py` now requires zero
  `scheduler.Wait`/`Finish` calls in `vk_compute_pass.cpp`, no longer rewrites `Finish()` to
  `Flush()`, and stops generating a copy of that file. `467ab6441` (#4546) fixes
  `ReinterpretImage`, `PendingDownload` and `MarkModification` in the Vulkan texture cache;
  `33bd5c78d` (#4804) makes an npad disconnect reach the application when more than one
  applet-resource is in use. The npad fix lands in `npad.cpp`, a file the port already derives,
  so it arrives with the bump rather than as a patch. The other thirty commits are build hygiene
  (clang-cl and macOS cross toolchains, CPMUtil, getopt, dependency metadata, GCC and
  third-party warning audits), Qt/Android/desktop work, translations and docs.
- **The library refactor is the cost.** `630fe6137` (#4746, "Remove cross-dependencies between
  libraries") touches 495 files and moves the headers the port names: `src/core/frontend/*` to
  `src/common/frontend/*`, `src/hid_core/resources/**` to `src/core/hle/service/hid/resources/**`,
  `src/frontend_common/play_time_manager.*` to `src/core/play_time_manager.*`, and
  `src/core/hle/result.h` / `src/core/guest_memory.h` to `src/common/`. `npad.cpp` and
  `resource_manager.cpp` also leave the `hid_core` target for `core`. Namespaces are unchanged,
  so this is include and target plumbing, not a rewrite.
- **What the port follows.** Five `#include` lines in `headless/main.cpp` and one each in
  `headless/graphics.cpp`, `headless/graphics.h` and `headless/vulkan_surface.cpp`; two
  `file(READ)` paths and their `REMOVE_ITEM` entries in `headless/CMakeLists.txt` (npad,
  resource_manager), which now rewrite `core` instead of `hid_core`; the `play_time_manager.cpp`
  line leaves that file because upstream compiles it in `core` itself; and two anchors in
  `tools/prepare-vulkan-port.py` (`src/common/frontend/emu_window.h` and the
  `common/frontend/framebuffer_layout.h` include). The generated window header is added to
  `common`'s own include path in `headless/vulkan.cmake`: `common` now compiles
  `emu_window.cpp`, and it has to see the same `WindowSystemType::PS5` enum as `core`,
  `video_core` and the frontend, or the program carries two definitions.
  The six existing patches apply unchanged, and the npad injection anchors still match in the
  moved file. Three more places follow the Host split: the PS5 audio sink takes
  `AudioCore::Host&` in `headless/devices.h` and `headless/audio.cpp` (the sink interface and
  `SinkStream` constructor changed), `headless/macro_recovery.cmake` matches
  `MacroJIT_SendThunk(VideoCore::Host*, ...)`, and a new patch
  `tools/eden-patches/07-video-host-dirty-memory.diff` adds
  `VideoCore::Host::MarkGPUDirtyMemory`, forwarded by `Core::System`, so the generated
  `memory_manager.cpp` no longer reaches for `GetGPUDirtyMemoryManager()`.
- **Nothing else moves.** `frozen` leaves Eden's dependency manifest (the port never used it),
  discord-rpc gets a commit bump for desktop builds, and `web_service` becomes a C++20 module
  set; the PS5 build does not compile `web_service`, so the module machinery does not reach it.
  Eden's own xbyak, Boost and FFmpeg pins are unchanged.
- **Still carried, not fixed.** The settings race recorded against `4089cfc` in
  `UPSTREAM_FIX_QUEUE.md` is still present: `settings_setting.h` has no atomic or lock in
  `8caacfe`. The bump neither fixes it nor makes it worse.

Green means everything Layer 4 required, plus the same smoke set on the console. Builds and host
checks run on GitHub Actions only; the local checkout is not a build environment.

## Layer 6 — Eden's Named Modules port (2026-12-18, Release build green)

Layer 5 leaves Eden at `8caacfe`. Eden's master is now `8aeb5cdd` (2026-12-06 ~ 12-17, 38
commits, 1818 files). Two of them are the C++20 Named Modules ports (#4883 common, #4955
network): 77+8 headers are renamed to `.ixx` (many also moved), and source includes become
imports. The change touches the paths and exact text the port's glue reads — the 8 Eden
patches, 24 `headless/*.inc`, 10 `headless/*.cmake` and `tools/prepare-vulkan-port.py` — so
this layer is L5-like library work, larger.

| Input | Now | Newest | Note |
|---|---|---|---|
| Eden (the emulator core) | `8caacfe` 2026-12-05 | `8aeb5cdd` 2026-12-17 | 38 commits; two Named Modules ports, 1818 files |

- **What the port follows.** `tools/eden-patches/01-fast-file-reads.diff` is rewritten
  (`file.h` → `file.ixx`, include blocks changed); `tools/prepare-vulkan-port.py` follows
  `emu_window.h` → `emu_window.ixx` and the `common/frontend` import; `headless/CMakeLists.txt`
  and its cmake helpers read the moved `common/memory`, `common/thread` and `network/*.ixx`
  files and their new text; `headless`'s own common/network includes become imports.
- **FFmpeg moves with Eden.** `cpmfile.json` changes the FFmpeg pin `c7b5f1537d` → `946fcce07b`
  (#4935), so `tools/deps.json`, `tools/prepare-build.sh` and
  `tools/build-headless-ffmpeg.sh` change too. The Qt version change is desktop-only.
- **Anchors and module interfaces.** The five broken text anchors were updated against the new
  text: `kernel.cpp`'s server-manager shutdown block, `gpu_thread.h`'s `CommandQueue`,
  `gpu.cpp`'s `NotifyShutdown`, the old `common/net/net.cpp` include, and the
  `network/network.h` include anchors. Upstream #4822 makes the old JIT patch-lookup workaround
  unnecessary and it is removed. `eden_module_override()` replaces the CXX_MODULES file-set
  entries for `common.frontend:emu_window`, `common.memory:sparse_large_vector`,
  `common.memory:page_table` and `common.container:slot_vector` with derived `.ixx` copies.
- Status: Release build green at `432a071` (run 50286359660). A module-native `memory_pages` cleanup after that awaits its build; PS5 console validation pending.
- After that green, master moved three more commits to `8aeb5cdd` (#4736 occlusion-query
  publication order, #4890 per-emulation VFS overlay for native ports, #4926 Android UI); the
  pin now follows `8aeb5cdd`, and the cleanup and this pin await their Release build.

## Layer 7 — Eden `8aeb5cdd` → `fee2923f` (2026-12-20)

Five upstream commits. The dependency audit raises the OpenSSL minimum to 4.0.
Patch 11 uses the existing pacbrew 3.5.2 paths on PS5 with patch 08's API fallback.
Other targets retain Eden's dependency selection. The new `<cstring>` include in
`room.cpp` shifts patch 10 by one line. PE uses its own Vulkan surface and does
not include the removed `frontend_common` headers.

Pending Release build and console checks for startup, library, details, game
launch, save loading, motion input, multiplayer, HTTPS update check and exit.

For PE module overrides and source transformations, see the [glue maintenance guide](GLUE_MODERNIZATION.md).

## Layer 8 — Eden `fee2923f` → `db667899` (2026-12-26)

The seven commits include lazy Vulkan readback, large storage buffer variants
and viewport depth scaling. Keep FFmpeg at `946fcce07b` per Eden's cpmfile.
The PS5 descriptor buffer preference stays enabled on supported devices.

- The PS5 software page table tracks outstanding readbacks without calling
  HostMemory::Protect on a missing arena. Patch 04 lets those reads through even
  with reactive flushing disabled. An image lookup miss still checks buffers.
- Eden now cancels readbacks for the exact bytes written. Retire the delayed
  write queue and patch 07 because coalescing two writes could discard untouched
  bytes between them. Follow Eden's texture, pipeline and buffer order.
  Stop write-ahead at GPU-modified pages under the buffer lock.
- Keep CRAM recovery and MihawkGen from develop. Compare guest frame times
  and GPU memory peaks with L7, especially when many CPU writes contend with draws.

The separate driver commit moves PS5_Mesa from `75238ae4` to `25771336`.
RADV now initializes all four GS fallback pointers itself. Keep the PS5 dropped
draw guard without allocating another sink. PS5_Vulkan, its PayloadSDK pin,
MihawkGen and pacbrew remain unchanged.

Pending console checks include Silver Pines with its original save, Switch Sports
intro and menus, MIO startup, A32 and A64 reads with reactive flushing on and off,
repeated game changes, save loading and exit. Check both Vulkan and OpenGL.

## The pin sweep, so nothing is missed

Update both Eden manifests together. `tools/deps.py` checks their agreement before fetching
Eden, reporting status or giving a build script the commit or either archive path.

| File | What to change |
|---|---|
| `tools/deps.json` | `url` (the archive for that commit), `sha256`, `save`, `extract`, `creates` |
| `UPSTREAM.json` | `eden_commit`, and the archive's name and digest under `archives` |

The prepare step, dev-checkout reuse and native queue probe use the same pins. Keep the current
version in `README.md` and `docs/BUILDING.md` in sync. Preserve historical rebase notes.

**Take the digest from the URL the manifest pins, byte for byte.** The same commit served as
`https://github.com/…/archive/<sha>.tar.gz` and as
`https://codeload.github.com/…/tar.gz/<sha>` is two different files — for `d85bad892`, 12,171,085
bytes and `7491f0d7…` against 12,163,439 bytes and `33187f12…`. Both unpack to the same tree, so
the mistake only shows up as `deps: sha256 … does not match the pinned …` in the first build.
The Release workflow checks the downloaded bytes during its dependency fetch.

For the driver inputs (Mesa, PS5_Vulkan, PS5_PayloadSDK) the pin is the `commit` field in
`tools/deps.json` plus the sibling checkout at `../mihawk-*-review`, which you move by hand; for
the boilerplate it is the `commit` field and `../ps5-native-app-boilerplate`.

## Console smoke test, per layer

The same short list every layer, so a regression is attributed to the layer that caused it:

1. Start the app: the launcher comes up, no crash report.
2. Settings, saves and the game folder are read (this is the ShadowMountPlus mount path).
3. The 3D test game boots, reaches gameplay, and holds its usual frame rate for five minutes.
4. The 2D test game draws correctly (this is what the viewport fixes touch).
5. A cutscene with video plays to its end.
6. Quit a game with Touchpad + L1 and return to the library.
7. A game's details screen opens (banner, cover, update version, DLC count).
8. One multiplayer room is created, or a local-wireless session starts.

Anything that fails here is a layer failure, not a detail to fix "later in the same layer".

## Rolling back a layer

**On the console, install the accepted ZIP.** For L1 that is `ProsperoEden-v1.005.000.zip`,
SHA-256 `37a418a64e0d81af…`, recorded in `REBUILD_BASELINE.md`. That is the package the console
accepted; rebuilding the tag does not reproduce the same artifact and is not a rollback. Every
layer currently uses the same ZIP name, so keep the accepted file with its build record and
identify it by its digest. Settings and saves under `/data/prosperoeden` stay in place, as with any
other update.

**Only rebuild from source when the accepted ZIP is unavailable, and then never in the worktree
that built a later layer.** `git reset --hard bump/<last-green>` resets tracked files but leaves
`build/`, `dist/` and the per-checkout build cache under `~/.cache/ps5-eden-headless.*` untouched.
The L1 tag's `tools/build-headless-native.sh` also predates the per-archive `native-local` guard,
so it reuses the `native-local` directory that L2 filled. The L1 source archive keeps its original
timestamps, which can be older than L2's object files, so Ninja can skip recompilation and link L2
objects into the L1 package. Use a separate worktree, created as a sibling of the main checkout so
the `../mihawk-*` and `../ps5-native-app-boilerplate` dependencies still resolve, and give it a
fresh cache:

```sh
git worktree add ../ProsperoEden-rollback-L1 bump/L1-driver
cd ../ProsperoEden-rollback-L1
cache=$(mktemp -d)
XDG_CACHE_HOME="$cache" make deps deps-status
```

Every dependency must report `ok` or `ok (pinned commit)` at the L1 pins (Eden `67bada77`).
`make deps-status` still exits 0 when a sibling checkout differs, so read its output rather than
its exit code: `missing`, `setup pending`, `present at …`, or the closing `checkout(s) differ from
their pin` line means the build would use another version. Fix the dependency, including moving a
mismatched sibling checkout to its pinned commit, and run the check again before packaging. Then,
in the same shell:

```sh
XDG_CACHE_HOME="$cache" make release
```

If the tag was never created, use the L1 commit from `REBUILD_BASELINE.md` (`8f07e7e`) instead of
the tag. Record the rebuilt ZIP's SHA-256, run the console smoke test, and only then use it; do not
overwrite the accepted L1 ZIP with the rebuild. `XDG_CACHE_HOME` keeps the rebuild out of both the
L2 worktree's cache and the default cache; remove `$cache` when done.

This procedure covers PE's build and packaging. Eden's general defects stay recorded as upstream
version-selection risks under `AGENTS.md`; a rollback must not grow a local patch for them.

## When to stop

- Layer 0 shows the thick wall **and** Layer 1's SDK move does not remove it: stop at Layer 2, and
  put "track upstream's toolchain requirements" on the roadmap instead of forcing Layer 3.
- A layer needs more than its own commit's worth of feature decisions (Layer 2's collisions
  turning into redesigns): stop, land what is green, and split the rest into its own plan.
- Two console rounds in a row fail the same smoke test with no explanation: roll back to the last
  green layer's accepted ZIP (see [Rolling back a layer](#rolling-back-a-layer)). An old pin that
  works beats a new one that half works.

## Recording it

Each green layer: a commit that names the pins it moved, a line in this file under its layer
saying what actually broke and what the cost was, and the accepted Release ZIP's name and SHA-256
kept with the build record. The hash identifies the package; the ZIP is what a console rollback
installs. A release that ships the chain: one changelog section, written for players (what got
better), not as a list of commit hashes.
