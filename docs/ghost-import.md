<!-- coderabbit-ai-generated:v1 -->

# Import a ghost from the supplied replay code

The [MIPS source](https://pastebin.com/E5xsvHE9) describes recordings in N64 RAM; it does not contain a recording. Obtain a **big-endian** RAM dump from a session where that code recorded a ghost. Byte-swapped emulator memory and `.m64` controller recordings are not supported. A recording must fit within the 10-minute limit.

Close SM64CoopDX before copying or updating its files. In the iOS Files app, copy the existing `On My iPhone/SM64CoopDX/sav/time-trial.modfs` to a computer if it exists. Run this repository's import tool with Python 3, using the existing copy as the output path to preserve local recordings:

```sh
python3 tools/import_time_trial_ghosts.py ram.bin time-trial.modfs --base 0x80000000
```

Use `--base 0x80400000` instead when the first byte of `ram.bin` represents address `0x80400000`. The tool validates the table and updates the archive atomically. Return `time-trial.modfs` to the app's `sav` folder with Files, replacing the old copy. Keep a backup of the original archive; do not import while the game is open.

Enable Time Trial, then enter the level and select the act in the recording. The default `auto` source uses the matching local star ghost first, then the imported recording. In chat, use `/ghost imported` to select the imported recording, `/ghost local` for local recordings, or `/ghost auto` to restore automatic selection. The change applies on the next course entry. The imported format has no area field; its ghost is visible in the area where the course was entered.

The old format stores position, yaw and animation frames. It does not store pitch, roll, or per-frame area; playback cannot reconstruct those details. Imported times do not replace locally saved personal bests.
