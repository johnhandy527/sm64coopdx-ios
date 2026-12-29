# Why the IPA is built on macOS

An iOS app cannot be produced on Linux. That is not a policy choice in this
repository, it is a property of the platform: iOS binaries link against Apple's
SDK, and Apple's SDK ships only inside Xcode. This document records the
experiment that establishes exactly where a Linux cross-build stops, so nobody
has to repeat it.

## The experiment

Host: Debian 12, x86_64, 2 cores, 3 GB RAM, no root, no `clang`, no `cmake`, no
Apple software. Toolchain under test: the compiler bundled with the `ziglang`
PyPI wheel (Zig 0.17.1, which is clang under the hood and knows every Apple
target).

```sh
pip install ziglang
ZIG=$(dirname $(find ~/.venv -name zig -type f | head -n1))/zig
```

| Target | Command | Result |
| --- | --- | --- |
| Linux (control) | `zig cc hello.c -o hello` | works, runs |
| `aarch64-macos` | `zig cc -target aarch64-macos hello.c` | **links**, 49 960-byte Mach-O |
| `aarch64-ios` | `zig cc -target aarch64-ios hello.c` | `fatal error: 'stdio.h' file not found` |
| `aarch64-ios` | same file, no `#include` at all | `error: undefined symbol: _printf` |
| `aarch64-ios` | `zig cc -target aarch64-ios ui.c -framework UIKit` | `error: unable to find system framework "UIKit". searched paths: none` |
| `aarch64-ios` | game source, `-fsyntax-only` | `include/ultra64.h:4:10: fatal error: 'math.h' file not found` |

The first failure on the iOS target arrives 18 seconds in, and it is a missing
header, not a missing compiler: the target is recognised, the frontend starts,
and then there is nothing to include from. Zig ships exactly one Darwin stub
library, `lib/libc/darwin/libSystem.tbd`, and its `libc/darwin` directory
contains no headers at all — only that stub and an `SDKSettings.json`. The stub
is the macOS one, which is why `aarch64-macos` links and `aarch64-ios` reports
`undefined symbol: _printf` even for a hand-declared `printf`.

A search of the whole filesystem for `UIKit.framework`, `iPhoneOS*.sdk` or
`MacOSX*.sdk` returns nothing.

## What the app needs that no Linux box has

`CMakeLists.txt` links thirteen frameworks for the iOS build:

```
OpenGLES  Foundation  UIKit  AudioToolbox  CoreAudio  GameController
CoreMotion  CoreHaptics  Metal  QuartzCore  AVFoundation  CoreGraphics
CoreBluetooth
```

Each is a `.framework` inside the iPhoneOS SDK. None of them is open source, none
is redistributable, and none is available from a package index. Even a
hand-built clang + `ld64.lld` + `ldid` pipeline, which is entirely feasible to
compile, would reach `unable to find system framework "UIKit"` and stop — the
same wall, reached later.

## The from-source alternative, priced

`codeload.github.com` is reachable, so `llvm-project` sources can be fetched and
clang + lld built locally. On 2 cores with 3 GB RAM that is a multi-hour compile
(the LLVM link alone typically exceeds 3 GB), and the result still fails at the
framework check above, because the missing piece was never the compiler. It is
not attempted here for that reason.

## When the job is cancelled without ever starting

GitHub-hosted macOS arm64 runners have been capacity constrained since November
2026. The signature is unmistakable and is not a fault in this repository:

- the job sits `queued` with no runner assigned (`runner_id: 0`, empty step list)
- roughly **15 minutes later it is cancelled**, zero steps executed
- the run shows `failure`, the job shows `cancelled`
- annotations: *"The job was not acquired by Runner of type hosted even after
  multiple attempts"* and *"Due to capacity constraints, jobs targeting macOS
  arm64 runners may experience longer queue times"*

`timeout-minutes` is not the cause and raising it does not help: a job waiting for
a runner has not started, and GitHub cancels it regardless. Linux jobs in the same
run start in seconds, which makes it look like the workflow when it is the pool.

What helps, in order of effort:

1. **Re-run the failed job** (the run page's "Re-run failed jobs", available for
   30 days). Allocation is intermittent, so a retry often lands on a Mac.
2. **Try the other image.** `macos-26` (the default) and `macos-15` are different
   pools, and the workflow's `run workflow` form has a `runner` input for exactly
   this: `runner: macos-15` switches image for one build without an edit.
3. **A self-hosted Mac** if the gate has to be reliable.

The workflow also sets `concurrency: ipa-<ref>` with `cancel-in-progress: true`, so
a second push cancels its own predecessor instead of leaving two jobs competing for
the same scarce runner.

## Running the build on your own Mac

A self-hosted runner removes the hosted-pool queue entirely: the job starts the
moment a tag is pushed, because nothing is competing for GitHub's Macs.

Register it against **this** repository (Settings → Actions → Runners → New
self-hosted runner → macOS / ARM64) and use the commands and token that page
shows. Give it one extra label so the workflow can name it explicitly:

```sh
./config.sh --url https://github.com/johnhandy527/sm64coopdx-ios \
            --token <token from that page> \
            --labels sm64coopdx-ipa \
            --name mac-ipa --work _work

./run.sh                      # foreground, or keep it alive across reboots:
./svc.sh install && ./svc.sh start
```

The Mac needs what `./build_ios.sh preflight` checks for: Xcode with the iOS SDK
(`xcode-select --install`, then Xcode from the App Store), and
`brew install cmake pkg-config glew sdl2 gh`. `gh` in particular is preinstalled
on GitHub's images but not on a plain macOS install, and the publishing steps need
it. Budget ~20 GB of disk for the desktop build plus the iOS build.

Then point the workflow at it — nothing else to edit:

```sh
gh variable set IPA_RUNNER --body "sm64coopdx-ipa"
```

`runs-on` resolves `github.event.inputs.runner` → `vars.IPA_RUNNER` → `macos-26`,
so deleting that variable sends builds back to GitHub's pool, and a manual run can
override the label for a single build. A runner that is offline does not fail the
job; it waits for that runner, so only set the variable while the Mac is up.

**Security.** This repository is public, and a self-hosted runner executes
whatever the workflow it is handed says. Keep it repository-scoped rather than
organization-wide, do not add it to an org runner group that allows public
repositories, and prefer a dedicated machine over a daily driver. The only
triggers here are a `v*` tag push and a manual dispatch, both of which require
write access to the repository.

## The two routes that do work

1. **A Mac.** `./build_ios.sh preflight` reports anything missing, then
   `./build_ios.sh all` produces `sm64coopdx.ipa` in the repository root and
   prints its byte size for the `"size"` field of `apps.json`.
2. **The macOS CI job.** `.github/workflows/build-ios.yaml` runs on `macos-26`
   with the base ROM downloaded from the URL in the `BASEROM_US_Z64_URL` secret
   (secrets cap at 48 KB, so the ROM is pointed to rather than stored), uploads
   the IPA as a build artifact, and attaches it to the GitHub release when a
   `v*` tag is pushed. That image (macOS 26.7, Xcode 26.6, iOS 26.0-26.5 SDKs,
   CMake preinstalled) gets `pkg-config`, `glew` and `sdl2` from Homebrew first,
   because the asset generation step is a whole desktop build. `macos-15` (Xcode
   16.4, iOS 18.x SDKs) is the fallback when the macOS 26 pool cannot place a job;
   the two images are separate pools. It refuses to build if the tag disagrees with
   the top entry of `apps.json`.

```
# host your own dump, then store only the pointer: secrets are capped at 48 KB
gh secret set BASEROM_US_Z64_URL --body "https://example.com/baserom.us.z64"
gh secret set BASEROM_US_Z64_SHA1 --body "<sha1 of that file>"   # optional
git tag v151.2.0 && git push origin v151.2.0
```
