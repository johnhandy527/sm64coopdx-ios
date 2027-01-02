# Developer ghosts and time trial

Time trial mode races you against a **developer ghost** for the course, then
stores your best time and lets you keep the run as a ghost of your own.

Start it from **Time Control → Settings → Start Time Trial** (hotkey F3 by
default), or with the `key_time_trial` binding.

## Casual Race Dev Ghost

**Time Control → Settings → Race Dev Ghost** (F13 by default, or the
`key_time_race` binding) starts a separate, casual race against the same disk or
built-in developer ghost. It loads and plays the ghost
immediately, draws it translucent gold, and loops it until you press **Stop Race
Dev Ghost** or leave the course. It does not arm a timer, record your run, submit
a best time, or finish when you collect a star. The HUD shows the ghost playback
position as `RACE frame/count`, not a time-trial clock.

Races are single-player like the other time controls. Time trial and a casual
race share the single developer-ghost slot: starting time trial hides the casual
race, and starting a casual race while a time trial is active asks you to cancel
the time trial first. If the course has no ghost yet, the button reports that;
use **Save Dev Ghost** after recording a run or bake a real `.ghost` file as
described below.

## How a time trial works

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
state, and only ghosts recorded in memory (`Record Ghost Clone` / time trial) reproduce
that. A Blinx-style `Record Ghost Clone` take is shown as a green clone after its
automatic rewind; time trial keeps its direct recording API and does not rewind
or recolor the local run.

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

### No ghosts ship with the repo

The generated table is empty on purpose: a developer ghost is a real recorded
run, and inventing one would just put fake content in the game. Until you bake
one in, a course has no developer ghost, the panel says so, and a time trial
still works — it times you, stores your best and records your run.

## Files

| File | Purpose |
|------|---------|
| `src/pc/emulator/emu_timetrial.c` | run state machine, timer, best times, pace delta |
| `src/pc/emulator/emu_dev_race.c` | standalone casual race lifecycle and HUD status |
| `src/pc/emulator/emu_ghost.c` | the two ghost instances (local + developer), objects, and the developer ghost's gold palette |
| `src/pc/emulator/emu_ghost_file.c` | `.ghost` read/write and animation resolution |
| `src/pc/emulator/emu_dev_ghosts.c` | disk/binary lookup, generated table, saving a run |
| `tools/ghost_pack.py` | pack and inspect ghost files |


## Limitations

* **Developer and direct/time-trial ghosts are visual only.** They have no
  collision, hitboxes or interactions (see `emu_ghost.c`), so they cannot push
  you or collect items. The green **Record Ghost Clone** replay is the exception:
  it is a local gameplay participant with a player hitbox and local
  collisions/interactions. Its pickups, heart healing, and progression are
  private; it does not own network synchronization or the real player's save
  state. Shared doors, warps, cannons, hoots, and dialog/cutscene transitions
  remain real-player-owned, with physical separation for clone contact. Clone-
  local combat and environmental handlers use private reactions, including
  pole/tornado/whirlpool/wind motion and knockback; ride/grab ownership is not
  borrowed from the shared object pool, and unloaded collision entries are
  removed immediately.
* **Time trial and casual races are single player.** They refuse to start while
  a network session is active, the same rule the rest of the time controls use.
* **The run ends on a star, not on a level exit.** Course exit / castle star
  doors are not timed.
* **File ghosts are approximated.** They reproduce position, heading and
  animation, not the full pose (cap on/off, eye states, hand states). A ghost you
  just recorded will look slightly different once it has been through a file.
* **Full application and device runtime testing is still needed.** The state and
  ghost machinery underneath is the same code that drives savestates, rewind and
  ghost recording; syntax and isolated fixture checks do not replace an in-game
  replay/rollback test.
