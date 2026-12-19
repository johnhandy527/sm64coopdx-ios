<!-- coderabbit-ai-generated:v1 -->

# Build the iOS IPA

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:fe85fdeea45a7e7d174dd590db733a5da2d1dcc05a7f80308709c05abe28b01b -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:eaa6b52bfb2cb4c4e958a7a04c44112872743599bacf637ec9eb4fb9f5e296c7 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:e0e7176c41b729636e80113755f5ab86a837259d6b0d9175fb37f1a3afbb4c5c -->

The **Build iOS IPA** GitHub Actions workflow runs `fastlane ios unsigned_ipa` on macOS with Xcode. Fastlane runs the existing build script, which targets arm64 iPhone devices; the workflow installs the required desktop build tools, downloads and verifies SDL 2.32.10, applies the included iOS patches, and uploads `sm64coopdx-ios-unsigned` as an Actions artifact. The unsigned IPA must be signed with a sideloading tool before installation; supply your own ROM on the device at first launch.

On the task branch, a commit containing `[build-ios]` uses GitHub-hosted Intel macOS. A commit containing `[warpbuild-ios]` uses `warp-macos-26-arm64-6x`, which requires the WarpBuild GitHub app to be connected to this repository and can incur WarpBuild charges. After this workflow exists on the default branch, manual runs can choose either provider.

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:92abaef9f6e03c8bd1569106fe4059049e76d05bb1a4243a5bc0893d884b738f -->

The hosted build generates its source assets without a ROM, so no ROM upload is required. For a local build, place the US ROM at `baserom.us.z64` and extract the verified SDL 2.32.10 release source into `lib/SDL2-source`, then run `./build_ios.sh all` on macOS. To build without a ROM locally, run `IOS_BUILD_WITHOUT_ROM=1 ./build_ios.sh all`. The expected SDL archive SHA-256 is `5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165`.

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:e5aaf86b08baf8079a8a2f9ed55a9ed40e52d65a3e3056c4cb853a469ea198b5 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:fd2d5388c9662303486a44c4c6a78661151e612be090d30c8a1b7ed690a427e2 -->

For a Jenkins build on a macOS agent, see [Jenkins iOS build](jenkins-ios.md).

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->


<!-- /coderabbit-ai-generated:v1 -->
## Time Trial

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:db2e45c8d2199ca7f2fb12af581251eaddcf264fe5814cac7ac43ded1c4a541d -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:04e2e417123f90bf3bf025189123f5348b7106131e3a16b00689ea864cb1f249 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:cd1168883efc227a452bbfafc119de3ef4595396c47b34d99f593962889703db -->

In the host's Mods menu, enable **Time Trial** before starting a game. Enter a course to start the timer; collecting the first star stops it and plays the Koopa the Quick race fanfare. The HUD shows the result and the personal best for that course and star, stored locally on each player's device. Death cancels the attempt. To start a new attempt, choose **Restart Course** in the pause menu and confirm. Restarting affects your local player and preserves saved bests. Time is measured in game frames at 30 frames per second; pausing a single-player game pauses the timer.

<!-- /coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:5f60a28b30ef38ca7e62c7e64efa10d5e3da3239aad347d4313359ca8f1c3041 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:c5937cffa8c8a64fbf881c4be55d486a3898b914f3307c738e93b9682e746747 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:4df31b0ddce52ec51143549a369ea26097135045a08a62906ed864696f6992d4 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:def4ce8d3d0d97d426ec34b513b56a5736b50146beab8ce4bf8b8c38ed84b4bc -->

The mod records the fastest completed attempt for each course and star, up to 10 minutes, as a local ghost. By default, course entry displays all saved local ghosts for that course. The mod also shares saved course ghosts with connected players using the same Time Trial mod; received ghosts stay in memory for the attempt. Large recordings can take time to arrive. The HUD shows the number of ghosts. Ghost ownership is reported by session peers and is not independently verified; shared ghosts do not change local personal bests.

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:766886c60169461a92357c4c64adf0318392d7e30a6a5fa6c12ebde267978a0f -->

A translucent Mario follows the recorded route and is visible only in the matching level and area.

<!-- /coderabbit-ai-generated:v1 -->

Times continue to save for longer attempts.

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:ee6de8050cdf990df9f165a046141c3a834f6f7503e5bdddb46a5abee036ef73 -->

These local recordings use a separate format from `.m64` controller recordings. See [ghost import](ghost-import.md) for recordings made by the supplied MIPS code.

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->

<!-- /coderabbit-ai-generated:v1 -->
