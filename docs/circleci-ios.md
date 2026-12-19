<!-- coderabbit-ai-generated:v1 -->

# Build the iPhone IPA with CircleCI

Connect this repository to CircleCI and configure the project to use `.circleci/config.yml` from the intended branch. The job uses CircleCI's macOS `m4pro.medium` resource with Xcode 16.4, installs the build dependencies, verifies SDL 2.32.10, and runs `fastlane ios unsigned_ipa`.

The macOS workflow is disabled by default so ordinary pushes do not start a credit-consuming build. When you want to build, trigger a pipeline for the task branch with the boolean pipeline parameter `run_ios` set to `true`. CircleCI documents [triggering workflows with pipeline parameters](https://circleci.com/docs/guides/orchestrate/selecting-a-workflow-to-run-using-pipeline-parameters/). Check your CircleCI plan and available macOS credits before triggering it.

After the job succeeds, download `sm64coopdx-ios-unsigned.ipa` from the job's artifacts. Sign the IPA with a sideloading tool before installing it and provide your own ROM on the device at first launch. The build does not upload or bundle a ROM.

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:414c0aafc1e80a7d358fcf89f412e77450aaf7cb5d572bd1922128a140da9dec -->

CircleCI needs access to the repository and an account with macOS executor access. The project must be connected separately. Pushes may create pipelines, but they do not start this macOS job with the default parameter.

<!-- /coderabbit-ai-generated:v1 -->
