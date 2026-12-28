# Developer ghosts and time trial

Time trial mode races you against a **developer ghost** for the course, then
stores your best time and lets you keep the run as a ghost of your own.

Start it from **Time Control → Start Time Trial** (hotkey F3 by default), or with
the `key_time_trial` binding.

## How a run works

1. **Start Time Trial** loads the developer ghost for the current level and area,
   remembers your star count and starts recording you.
2. The clock is armed but does not run yet: it starts on your **first input**, so
   the run does not include you sitting at the spawn.
3. While you run, the ghost replays alongside you and the HUD shows your time and
   your pace against the ghost: `TT 0:42.13 -0:01.20` means you are 1.20 s ahead.
   The pace delta is computed by finding the point of the ghost's track closest to
   you, so it is a real "where was the ghost when it was here" comparison rather
   than a raw clock difference.
4. The run ends when you **collect a star** (`numStars` goes up). Leaving the
   level/area or dying cancels it.
5. On a finish the time is compared with the best stored time for that level and
   area. A new best is announced and saved; either way the recording becomes your
   local ghost, so **Ghost On / Off** can replay the run you just did.

Best times live in `<user path>/timetrial/best.txt`, one `level area frames` line
per course, so they survive restarts and are easy to inspect.

## Ghost files

A ghost is a position track at 30 Hz:

| Part | Size | Contents |
|------|------|----------|
| header | 64 B | `"SGHO"`, version, level/area/act, fps, frame count, run length, origin, checksum, author |
| frame | 16 B | position as `s16` at 1/4 unit precision around the header origin, yaw, animation id, animation frame, flags |

A 3 minute ghost is about 86 KB, which is small enough to ship several inside the
binary. Positions are stored relative to the first frame's position, so a level
far from the world origin still fits in 16 bits.

Loading resolves the animation id against Mario's animation table, so the ghost
animates with the right walk/run pose. What the file does **not** carry is the
full body state (cap, eyes, hands, shading) — a file ghost uses a neutral body
state, and only ghosts recorded in memory (`Record Ghost`) reproduce that.

## Where ghosts come from

Two sources, checked in this order by `emu_dev_ghost_load()`:

1. **Disk** — `<user path>/ghosts/dev_<level>_<area>.ghost`. This is where the
   in-game **Save Dev Ghost** button writes the run you just recorded, and where
   a mod or a maintainer can drop files. On iOS this is the app's Documents
   folder, reachable from Files.app.
2. **Built in** — a table compiled into the binary at
   `src/pc/emulator/emu_dev_ghosts.c`, between the GENERATED markers. An iOS app
   cannot rely on a writable asset folder, so any ghost that must ship with the
   game is embedded here.

### Recording a real developer ghost

1. Play the course, then **Save Dev Ghost** in the time control panel (or finish a
   time trial). That writes `ghosts/dev_<level>_<area>.ghost` with your run.
2. Copy the files out of the app's Documents folder.
3. Bake them into the app so everyone gets them:

```
python3 tools/ghost_pack.py pack ghosts/*.ghost
```

The packer rewrites only the generated block, and one ghost per level/area wins
(later files replace earlier ones). `python3 tools/ghost_pack.py inspect
ghosts/*.ghost` prints the header of each file.

### The sample ghost

The repo ships `ghosts/sample_1_1.ghost`, a five second hover loop at the world
origin in Bob-omb Battlefield (level 1, area 1), baked into the binary. It is a
**placeholder that exists to prove the pipeline end to end** — format, embedding,
loading, playback, pacing — without needing a recorded run. It is not gameplay
content: walk into a time trial in BFB and you will see a Mario-shaped ghost
drifting in a slow circle. Replace it:

```
python3 tools/ghost_pack.py pack ghosts/dev_*.ghost   # your real ghosts
```

and delete `ghosts/sample_1_1.ghost`, or regenerate a track of your own with
`python3 tools/ghost_pack.py demo out.ghost --level 9 --area 1`.

## Files

| File | Purpose |
|------|---------|
| `src/pc/emulator/emu_timetrial.c` | run state machine, timer, best times, pace delta |
| `src/pc/emulator/emu_ghost.c` | the two ghost instances (local + developer) and their objects |
| `src/pc/emulator/emu_ghost_file.c` | `.ghost` read/write and animation resolution |
| `src/pc/emulator/emu_dev_ghosts.c` | disk/binary lookup, generated table, saving a run |
| `tools/ghost_pack.py` | pack, inspect and demo ghosts |
| `ghosts/` | ghost files kept in the repo |

## Limitations

* **Ghosts are visual only.** They have no collision, hitboxes or interactions,
  by design (see `emu_ghost.c`), so a ghost can never push you or collect items.
* **Time trial is single player.** It refuses to start while a network session is
  active, the same rule the rest of the time controls use.
* **The run ends on a star, not on a level exit.** Course exit / castle star
  doors are not timed.
* **File ghosts are approximated.** They reproduce position, heading and
  animation, not the full pose (cap on/off, eye states, hand states). A ghost you
  just recorded will look slightly different once it has been through a file.
* **Nothing here has been run on a device yet.** It compiles clean; the state and
  ghost machinery underneath is the same code that drives savestates, rewind and
  ghost recording.
