<!-- coderabbit-ai-generated:v1 -->

# Build the iPhone IPA with Jenkins

Use a Jenkins Pipeline job configured as **Pipeline script from SCM** (or a Multibranch Pipeline) for this repository and the intended branch. Set its script path to `Jenkinsfile`. The job uses the `macos && xcode` agent label, so assign both labels to a dedicated macOS agent.

The agent needs a full Xcode installation with the iOS SDK, command line tools selected with `xcode-select`, and the Xcode license accepted. Install Homebrew and the build tools on that Mac before running the job:

```sh
brew install cmake make pkg-config sdl2 glew glfw coreutils
```

The job checks its tools, downloads and verifies SDL 2.32.10, then runs `IOS_BUILD_WITHOUT_ROM=1 ./build_ios.sh all`. It deletes the Jenkins job's workspace before checkout to prevent stale build outputs. Use a workspace reserved for this job; do not store personal files there.

On success, download `sm64coopdx.ipa` from the Jenkins build's **Build Artifacts**. The IPA is unsigned; sign it with a sideloading tool before installation and supply your own ROM on the device at first launch. The build does not require uploading a ROM to Jenkins.

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:90e09d24bbaf236c36e79c3cb526dc923664e8a3ff3627cc3bb8cce72c6a1d31 -->

A Jenkins controller can run on another system, but this job requires an available macOS agent. The pipeline does not install Xcode or create a Jenkins server or agent.

## Connect a macOS agent

1. On a physical or hosted Mac, install full Xcode and its iOS platform, select it with `sudo xcode-select -s /Applications/Xcode.app/Contents/Developer`, and accept the Xcode license. Verify `xcodebuild -version` and `xcrun --sdk iphoneos --show-sdk-path` succeed.
2. Install a Java version supported by your Jenkins controller and the Homebrew packages above. See [Jenkins Java support](https://www.jenkins.io/doc/book/platform-information/support-policy-java/) for your controller's version.
3. In Jenkins, open **Manage Jenkins → Nodes → New Node**, create a permanent agent, choose a dedicated remote root directory on the Mac, and add both labels `macos` and `xcode`. Allocate at least one executor.
4. Configure the agent to connect to the controller, then follow the instructions on that node's Jenkins page on the Mac. The Mac must be able to reach the controller. WebSocket uses the controller's HTTP(S) endpoint and avoids requiring a separate inbound agent port.
5. Check that the agent is online. Create a Pipeline job pointing to this repository and task branch, with script path `Jenkinsfile`, then run it. Download the unsigned IPA from the successful build's artifacts.

The agent connection command may contain a secret. Keep it private and do not paste it into chat or repository files. For other connection methods, see [Jenkins agent setup](https://www.jenkins.io/doc/book/using/using-agents/).

<!-- /coderabbit-ai-generated:v1 -->
