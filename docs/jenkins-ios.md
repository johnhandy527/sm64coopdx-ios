<!-- coderabbit-ai-generated:v1 -->

# Build the iPhone IPA with Jenkins

Use a Jenkins Pipeline job configured as **Pipeline script from SCM** (or a Multibranch Pipeline) for this repository and the intended branch. Set its script path to `Jenkinsfile`. The job uses the `macos && xcode` agent label, so assign both labels to a dedicated macOS agent.

The agent needs a full Xcode installation with the iOS SDK, command line tools selected with `xcode-select`, and the Xcode license accepted. Install Homebrew and the build tools on that Mac before running the job:

```sh
brew install cmake make pkg-config sdl2 glew glfw coreutils
```

The job checks its tools, downloads and verifies SDL 2.32.10, then runs `IOS_BUILD_WITHOUT_ROM=1 ./build_ios.sh all`. It deletes the Jenkins job's workspace before checkout to prevent stale build outputs. Use a workspace reserved for this job; do not store personal files there.

On success, download `sm64coopdx.ipa` from the Jenkins build's **Build Artifacts**. The IPA is unsigned; sign it with a sideloading tool before installation and supply your own ROM on the device at first launch. The build does not require uploading a ROM to Jenkins.

A Jenkins controller can run on another system, but this job requires an available macOS agent. The pipeline does not install Xcode or create a Jenkins server or agent.
