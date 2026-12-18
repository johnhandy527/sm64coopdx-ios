<!-- coderabbit-ai-generated:v1 -->

# Import a ghost from the supplied replay code

The [MIPS source](https://pastebin.com/E5xsvHE9) describes recordings in N64 RAM; it does not contain a recording. Obtain a **big-endian** RAM dump from a session where that code recorded a ghost. Byte-swapped emulator memory and `.m64` controller recordings are not supported. A recording must fit within the 10-minute limit.

Close SM64CoopDX before copying or updating its files. In the iOS Files app, copy the existing `On My iPhone/SM64CoopDX/sav/time-trial.modfs` to a computer if it exists. Run this repository's import tool with Python 3, using the existing copy as the output path to preserve local recordings:

```sh
python3 tools/import_time_trial_ghosts.py ram.bin time-trial.modfs --base 0x80000000
```

Use `--base 0x80400000` instead when the first byte of `ram.bin` represents address `0x80400000`. The tool validates the table and updates the archive atomically. Return `time-trial.modfs` to the app's `sav` folder with Files, replacing the old copy. Keep a backup of the original archive; do not import while the game is open.

<!-- coderabbit-ai-generated:v1 -->

<!-- coderabbit-ai-generated-section:v1:06e2ef899b2361101e05d2fd70303c7eee75da4c88d9e47bbdf7ddc62621caca -->

Enable Time Trial, then enter the level and select the act in the recording. The default `auto` source shows saved local course ghosts and uses the matching imported recording if there is no local ghost for the selected star. In chat, use `/ghost imported` to select the imported recording, `/ghost local` for local recordings, or `/ghost auto` to restore automatic selection. This controls your local ghosts on the next course entry; connected players' saved course ghosts can also appear. Received ghosts are temporary and do not change local bests. The imported format has no area field; its ghost is visible in the area where the course was entered.

<!-- /coderabbit-ai-generated:v1 -->

The old format stores position, yaw and animation frames. It does not store pitch, roll, or per-frame area; playback cannot reconstruct those details. Imported times do not replace locally saved personal bests.
