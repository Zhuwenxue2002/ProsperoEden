# Building ProsperoEden

The project owner batches reviewed changes from `develop` into `beta` and starts
[Release build](../.github/workflows/release.yml) manually on that branch. Record the build
commit and use its ZIP for console checks. The commands below describe the build steps on
Linux. See [the collaboration guide](../AGENTS.md) for the project's validation process.

The workflow runs `make release`, which fetches the pinned dependencies, builds the RADV
driver and Eden for the PS5, and writes these files to `dist/`:

- `ProsperoEden-vX.Y.Z.zip`: the `PPSA99008` folder to copy to `/data/homebrew/PPSA99008`;
- `SHA256SUMS` (the ZIP's checksum) and `release-notes.md`.

The package uses the storage mounts provided by ShadowMountPlus 1.7beta12 or newer.

The first build takes a while (RADV and Eden are large). Later builds reuse everything that
already exists: the dependencies, this checkout's build cache in
`~/.cache/ps5-eden-headless.<hash>`, and ccache.

## Make targets

| Target | What it does |
|---|---|
| `make` / `make release` | Release files in `dist/` |
| `make package` | Only the app folder, `build/release/PPSA99008` |
| `make install PS5_HOST=<address>` | Copy `build/release/PPSA99008` to a console over FTP (close ProsperoEden first) |
| `make dev DEV_TITLE=<title ID>` | Development build, `build/dev/PPSA99008` (or `EDEN_DEV_PACKAGE_DIR` under `build/<profile>/PPSA99008`, cleared before packaging): profiling counters, `dev-settings.txt` switches, boots the given title |
| `make deps` | Fetch missing dependencies at their pinned revisions |
| `make deps-status` | List the dependencies, where they live and whether they match their pins |
| `make prepare` | Everything besides Eden itself: build cache, FFmpeg, packaging tool, driver stub, RADV |
| `make toolchain` | Check the host tools |
| `make clean` | Remove `build/` and `dist/` |
| `make distclean` | Also remove the fetched `.deps` and this checkout's build cache |

`JOBS=<n>` sets the number of parallel compile jobs (default: all cores).

`make prepare` unpacks Eden and then calls `tools/apply-eden-patches.sh`, so a clean build uses the
same `tools/eden-patches/` inputs. The console file-read adaptation is compiled only for the PS5
target. The helper skips patches that are already applied.

## Dependencies

Every input is pinned in `tools/deps.json` and fetched by `make deps` (`tools/deps.py`) only when
it is missing: archives are checked against their SHA-256/SHA-512 before use and git
repositories are fetched at their pinned commit. Nothing that already exists is modified, so a
checkout you work in stays at whatever revision it has (`make deps-status` shows it).
Downloads are cached in `~/.cache/prosperoeden-deps` (`PROSPEROEDEN_DEPS_CACHE`).

Inside this repository, in `.deps/`:

- **Eden** at commit `db6678994b3e10eba37c7d7b39601c7224f966c1` (GitHub mirror archive), with
  Eden's own hash-pinned packages, which its configure step downloads. `tools/deps.py` checks the
  commit, archive name and digest against `UPSTREAM.json`. Only `make prepare` unpacks Eden. See the
  [glue maintenance guide](GLUE_MODERNIZATION.md) for the upgrade checklist. The PS5 frontend in
  `headless/` replaces and derives sources at configure time (`headless/inject.cmake`). This
  fork also patches a few of Eden's files when `make prepare` extracts them
  (`tools/eden-patches/*.diff`, in name order, each applied once): per-game cache storage,
  bounds-checked shader local memory, CPU reads of GPU-cached pages without reactive
  flushing, the PS5 file-read path, one `VideoCore::Host` entry the deferred-write replay
  marks dirty ranges through, and the SSL host-name setters kept on the API the console's
  OpenSSL 3.5.2 has. Upstream's mmap() prefaults whole files (the
  launcher's game scan exhausted the console's finite memory), so read-only files use the
  port's 1 MiB block cache and pread() instead.
- **FFmpeg** at the commit Eden pins, built with only the decoders games use.
- **PS5 OpenGL 4.6 SDK 1.0.2** (release archive), for the launcher and the OpenGL renderer.
- **HarfBuzz 15.2.0** source release, compiled into the launcher for the console fonts that Montserrat does not cover.
- **OpenSSL, zlib, libcurl and libpsl** from pacbrew v0.41.1.
- **LLVM 18.1.8 compiler-rt** emulated-TLS sources and **nlohmann/json 3.12.0**, the
  port frontend's JSON (upstream moved to jacinth).
Next to this repository (`../`), as git checkouts:

- **ps5-native-app-boilerplate**: the PS5 Payload SDK v0.42, the runtime `libc.prx` and the
  native packaging tool;
- **Mihawk's PS5_Vulkan, PS5_Mesa and PS5_PayloadSDK** (`../mihawk-*-review`): RADV and its
  build recipe. `make prepare` builds RADV once and isolates it beside the OpenGL Mesa
  (`tools/isolate-radv.py`). [radv_patches.py](../tools/radv_patches.py) applies the WSI,
  GS, disk cache and transfer patches in order and records their inputs. A change to those
  inputs or the pinned Mesa revision causes `make prepare` to rebuild RADV. Keep all three
  checkouts at the commits in `tools/deps.json`.

The `libSceAgcDriver` import facade both drivers link against is built from
`tools/stubs/libSceAgcDriver.c`. Small contracts from our research repositories are in
`third_party/`.

## Launcher

The launcher (`headless/prosperoeden`) draws with OpenGL through the PS5 OpenGL SDK and plays its
sounds through the console's audio output; it needs no other library. Its font atlas, artwork
and sounds are committed in `headless/prosperoeden/ui`, so a build does not regenerate them.
The tools that made them are in `tools/launcher`:

- `assets.sh` bakes the font (`third_party/fonts/Montserrat-Medium.ttf`) and renders the art from
  the source pictures in `sce_sys/`; it needs a host C++ compiler and Python with Pillow.
- `process-sfx.py` trims and levels the raw sound effects (needs `ffmpeg` and `numpy`).
- `bake-loading-text.py` writes the lettering of the loading screen
  (`headless/loading_text.glsl`).
- `strings.py` keeps the translations: `extract` writes the template (`launcher.pot`) from the
  text in the code, `new <tag>` starts a catalog in `headless/prosperoeden/ui/lang`, and `check`
  fails on missing or stale text, changed placeholders and characters the font does not have.

What the PS5's home screen shows for the app is in `sce_sys/`, as it goes into the package:
`param.json` (title, ID, version, and the 120 Hz output declaration), `icon0.png`, `pic0.dds`,
`pic1.dds` and `snd0.at9`. The pictures' sources are beside them.

## Host tools

`make toolchain` checks the LLVM 18 and 21 tools, the `cc`, `c++` and `g++` drivers
used by the runner checks, and the build and download tools listed in
[`tools/check-toolchain.sh`](../tools/check-toolchain.sh). The launcher fixtures use
C++20. The release workflow installs host OpenSSL headers for the save archive checks.

**Nix shell.** [`shell.nix`](../shell.nix) provides both LLVM versions, Meson,
CMake, Ninja and the other tools. It keeps the wrapped Clang 21 compiler for native
dependencies and launcher asset tools.

The PS5 target compiles its C++ against the libc++ headers shipped by the Payload SDK
(`tools/ps5.cmake`: `-isystem $PS5_PAYLOAD_SDK/target/include/c++/v1`); it does not pass
`-stdlib=libc++`, so the host's libc++ is never mixed into the console build.

RADV's host tools (`mesa_clc`, `vtn_bindgen2`) are built against the host's LLVM 21: its
development files, Clang 21 libraries, libclc and the SPIR-V LLVM translator. The Payload SDK's
`prospero-*` wrappers (the RADV build and the final link) use `$LLVM_CONFIG`, else the newest of
LLVM 21 to 15 that is installed: the releases are linked with LLD 21. On Ubuntu 26.04 every
package the release build needs is listed in `tools/ci/ubuntu-packages.txt`:

```bash
sudo apt install --no-install-recommends $(grep -v '^#' tools/ci/ubuntu-packages.txt)
```

## Crash reports

When the app crashes it writes `crash-YYYYMMDD-HHMMSS.txt` to its logs folder
(`/data/prosperoeden/logs`), starts again and says on the home screen where the report is
(`headless/crash_report.h`). At the next start that run's logs are moved beside the report
(`-stderr.log`, `-heap.log`, `-eden_log.txt`); the five newest reports are kept.

The report lists addresses as `eboot+0x...`. To get function names, files and lines:

```bash
python3 tools/symbolize-crash.py crash-20261001-121314.txt build/symbols/ProsperoEden-v1.000.040.elf
```

The second argument is the unstripped executable of the build that wrote the report:
`build/headless-native/llvm-pie.elf` right after a build. `make release` copies it to
`build/symbols/ProsperoEden-vX.Y.Z.elf`; keep that file with the release, it is not published.

The release build checks the report (`tools/check-crash-report.py`). A development build
crashes on request, to try it on a console: write `segv`, `thread`, `abort` or `throw` to
`crash-app.txt` in the app folder.

## Release workflow

`.github/workflows/release.yml` runs `make release` on a
GitHub-hosted runner (`ubuntu-24.04`), without a container. Ubuntu 24.04 lacks part of what the
build needs, so `tools/ci/setup-ubuntu-24.04.sh` installs the packages in
`tools/ci/ubuntu-24.04-packages.txt` with LLVM 21 from apt.llvm.org (the same LLVM versions as a
build on your own machine), Meson from PyPI, and builds the SPIR-V LLVM translator for LLVM 21
from source and caches it. CMake is the runner's own. If the workspace has less than
32 GiB free, the workflow removes unused SDKs (.NET, Android, GHC and parts of the tool
cache). It builds with as many jobs as the runner has cores (`JOBS` and `RADV_BUILD_JOBS`
for RADV, whose build otherwise runs 24).

The workflow caches downloads, ccache, the PS5 FFmpeg installation and RADV with its SDK.
It also retains Eden's verified time zone data across runners for the same upstream inputs and patches.
Before cross-compilation, [the runner checks](../tools/ci/check-pe.sh) exercise file
operations, saves, settings, remote services, multiplayer, artwork, menu audio, library
scans, updates and controllers with temporary data and simulated devices. Their objects
use a separate ccache namespace. The release step resets the statistics so the reported
hit rate covers only the release build.

Ninja runs [checks that read source and configured files](../headless/cmake/release_checks.cmake)
alongside compilation. Up to four checks can run at once within the build's overall job
limit. The standard release includes 20 such checks. Checks that need Ninja's recorded
dependencies or linked machine code run after the build.

The FFmpeg key includes the source and boilerplate pins, build script, compiler wrapper,
Clang and NASM versions. Preparation checks the completion marker, static libraries
and codec header. On a miss it builds directly from the pinned source in `.deps`.
The RADV key covers the PS5 Vulkan tools, Mesa, Payload SDK fork, native zlib, tool
versions, runner setup, driver build and isolation scripts, and PE patch inputs.
An update to an unrelated pin such as Eden leaves the driver key unchanged.
After restore, `make prepare` still checks Mesa and the patch receipts.

When the build step reaches its 315-minute limit, the workflow still tries to save
ccache for the next run. If no ccache is restored, it looks for `ccache-u24.tar` on the
`build-cache` release. A manual run on `main` with “snapshot” selected supplies the
artifact for [build-cache.yml](../.github/workflows/build-cache.yml).

Only a manual dispatch starts Release build. A push, pull request or new tag alone does
not start it. A newer run on the same branch cancels the previous run.

The release step sets `SOURCE_DATE_EPOCH` to the checked-out commit's timestamp.
The build date in the boot trace and Eden version metadata is therefore in UTC and
identifies the source revision's time. Use the Actions run for the actual build time.
When comparing runs of one commit, compare the inner ZIP digest in `SHA256SUMS` and
the ELF hashes in the build log. GitHub wraps each artifact in its own archive.

- The build checks ZIP integrity, the presence of `eboot.bin`, entry modes (0777), the
  version from `param.json` and the checksum. It keeps `dist/` as the `ProsperoEden`
  artifact for 7 days and `build/symbols/` as `ProsperoEden-symbols` for 7 days on a
  branch or 90 days on a tag. Public repository builds also attest the ZIP.
- A dispatch on a version tag checks that the tag agrees with the package version. The
  publish job creates a pre-release with the ZIP and `SHA256SUMS`, or uploads them to
  the existing release if it has no ZIP. It preserves a previously published ZIP and
  issues a warning in that case.

### Publishing an approved release

1. Bump `contentVersion` in `sce_sys/param.json` (the launcher is built with it, and the package
   carries the file).
2. Add the new version's section at the top of [the changelog](CHANGELOG.md). Update the current
   release version and its changelog link in both [README.md](../README.md) and
   [README.en.md](../README.en.md) to use the new tag. The rollback section in `README.md` tracks
   the stable baseline for the refactor.
3. Test the build on a console.
4. Push a `vX.Y.Z` tag, then dispatch Release build on that tag.
5. Keep `build/symbols/ProsperoEden-vX.Y.Z.elf` from the build that was published (crash reports
   are read with it): download the tag run's `ProsperoEden-symbols` artifact before it expires.
