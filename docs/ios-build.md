<!-- coderabbit-ai-generated:v1 -->

# Build the iOS IPA

The **Build iOS IPA** workflow is manually dispatched and requires a trusted, self-hosted Apple Silicon runner labeled `ios-build`, with Xcode selected and its iOS SDK installed. Install CMake, GNU make, pkg-config, SDL2, GLEW, and GLFW with Homebrew (`brew install cmake make pkg-config sdl2 glew glfw`). The runner must have access to GitHub and be configured so these tools and Homebrew are on its PATH.

Place a legally obtained US `.z64` ROM outside the checkout, readable by the runner, and set the repository variable `IOS_BASEROM_PATH` to its absolute path. The workflow checks its SHA-1 against `sm64.us.sha1`, copies it temporarily for the build, and removes that copy afterward. Use this runner only for trusted workflow revisions. The workflow downloads and verifies SDL 2.32.10, applies the included iOS patches, and uploads `sm64coopdx-ios-unsigned` as an Actions artifact. The IPA must be signed with a sideloading tool before installation; the device still needs its own ROM on first launch.

For a local build, place the US ROM at `baserom.us.z64` and extract the verified SDL 2.32.10 release source into `lib/SDL2-source`, then run `./build_ios.sh all` on macOS. The expected SDL archive SHA-256 is `5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165`.

## Time Trial

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:db2e45c8d2199ca7f2fb12af581251eaddcf264fe5814cac7ac43ded1c4a541d -->

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:04e2e417123f90bf3bf025189123f5348b7106131e3a16b00689ea864cb1f249 -->

In the host's Mods menu, enable **Time Trial** before starting a game. Enter a course to start the timer; collecting the first star stops it. The HUD shows the result and the personal best for that course and star, stored locally on each player's device. Death cancels the attempt. Time is measured in game frames at 30 frames per second; pausing a single-player game pauses the timer. Enter the course again for another attempt.

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:5f60a28b30ef38ca7e62c7e64efa10d5e3da3239aad347d4313359ca8f1c3041 -->

The mod records the fastest completed attempt for each course and star, up to 10 minutes, as a local ghost. On entry it loads the selected act's ghost, or the most recently recorded ghost for that course if none exists; the HUD identifies its star.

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
