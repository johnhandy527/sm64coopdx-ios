pipeline {
    agent { label 'macos && xcode' }

    options {
        disableConcurrentBuilds()
        skipDefaultCheckout(true)
        timeout(time: 120, unit: 'MINUTES')
    }

    environment {
        PATH = "/opt/homebrew/bin:/usr/local/bin:${env.PATH}"
    }

    stages {
        stage('Checkout') {
            steps {
                // This workspace belongs to this Jenkins job. Start clean so a
                // previous IPA or build output cannot be mistaken for this run.
                deleteDir()
                checkout scm
            }
        }

        stage('Check macOS build tools') {
            steps {
                sh '''#!/bin/bash
set -euo pipefail
if [ "$(uname -s)" != Darwin ]; then
    echo 'The Jenkins agent must run macOS with Xcode and the iOS SDK.' >&2
    exit 1
fi
for tool in xcodebuild xcrun brew cmake gmake gcp git pkg-config sdl2-config python3 curl shasum tar zip; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Missing $tool; see docs/jenkins-ios.md." >&2
        exit 1
    fi
done
xcodebuild -version
xcrun --sdk iphoneos --show-sdk-path >/dev/null
pkg-config --exists glew
'''
            }
        }

        stage('Prepare SDL2 source') {
            steps {
                sh '''#!/bin/bash
set -euo pipefail
archive="$(mktemp)"
trap 'rm -f "$archive"' EXIT
curl --fail --location --silent --show-error \\
    https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz -o "$archive"
echo "5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165  $archive" | shasum -a 256 -c -
rm -rf lib/SDL2-source
mkdir -p lib/SDL2-source
tar -xzf "$archive" -C lib/SDL2-source --strip-components=1
'''
            }
        }

        stage('Build unsigned iPhone IPA') {
            steps {
                sh '''#!/bin/bash
set -euo pipefail
IOS_BUILD_WITHOUT_ROM=1 ./build_ios.sh all
test -f sm64coopdx.ipa
'''
            }
        }

        stage('Archive IPA') {
            steps {
                archiveArtifacts artifacts: 'sm64coopdx.ipa', fingerprint: true, allowEmptyArchive: false
            }
        }
    }
}
