<!-- coderabbit-ai-generated:v1 -->

# Windows build

The **Build Windows** GitHub Actions workflow builds the 64-bit Windows game with MSYS2 and uploads `sm64coopdx-windows-x64` as an artifact. Download the artifact, extract the contained ZIP, and keep its files and folders together.

The build does not need a ROM. To play, supply your own vanilla US `.z64` ROM: place it beside `sm64coopdx.exe` before launch, or drop it onto the game window when prompted. The ROM is not included in the artifact.

To use Time Trial, enable it in the host's Mods menu before starting a game. See [ghost import](ghost-import.md) for importing recordings in the supplied MIPS format.
