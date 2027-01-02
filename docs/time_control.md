# Time Control (save states, rewind, fast forward, slow, pause, record)

Emulator style time controls for sm64coopdx-ios, in the spirit of Blinx the Time
Sweeper: you can pause the world, scrub backwards through the last few seconds,
speed time up, slow it down, freeze a state to a slot and jump back to it, and
record a run so you can replay it.

Everything here is single player only. With more than one player connected the
simulation is shared, so freezing or accelerating it locally would desync (and
eventually disconnect) everyone. The actions refuse and show
`TIME CONTROL IS SINGLE PLAYER ONLY` in that case.

## Where it lives

| File | Purpose |
| --- | --- |
| `src/pc/emulator/emu_state.c` | captures and restores a full game state, plus slot files |
| `src/pc/emulator/emu_time.c` | pause / fast forward / slow / frame step / rewind ring |
| `src/pc/emulator/emu_ghost.c` | ghost recording and ghost replay |
| `src/pc/djui/djui_panel_time_control.c` | menu panel, settings, hotkey bindings, HUD indicator |

## How to use it on iOS

There is no keyboard on a phone, so the touch path is the primary one:

1. Tap the on screen **Start** button to open the pause menu.
2. Tap **Time Control** (it is the default focus there).

The panel gives you one button per action:

| Button | What it does |
| --- | --- |
| Save State | writes the current state to the selected slot |
| Load State | restores the selected slot |
| Rewind | scrubs backwards until you tap it again |
| Fast Forward | runs 2x-16x game iterations per rendered frame until disabled |
| Slow Motion | runs one game iteration every 1/2 - 1/8 ticks |
| Pause Time | freezes the world; input, menus and rendering stay alive |
| Step One Frame | freezes the world and advances exactly one frame |
| Record Ghost Clone | records for the configured Ghost Length, then automatically rewinds to the start and plays a green ghost clone |
| Ghost On / Off | shows or hides the ghost |
| Settings → Race Dev Ghost | starts or stops a casual race against the course's gold developer ghost, without a timer or best-time submission |
| Settings | slot, speeds, rewind budget, snapshot rate, ghost length, HUD indicator, hotkeys |

`Settings -> Hotkeys` lets you bind each action to a keyboard key or a controller
button (any button that the gamepad backend reports, including L3/R3 and the
extra buttons).

While a time control is active a small indicator appears under the FPS counter:
`PAUSED`, `FF x4`, `SLOW 1/3`, `REWIND 42`, `REC 120/300`, `GREEN GHOST 45/300`.
It can be turned off with `Settings -> Show Time Indicator`.

## Default hotkeys

| Action | Key |
| --- | --- |
| Save State | F5 |
| Load State | F9 |
| Rewind (hold) | F6 |
| Fast Forward | F7 |
| Slow Motion | F8 |
| Pause Time | F10 |
| Step One Frame | F11 |
| Record Ghost Clone | F12 |
| Ghost On / Off | F4 |
| Race Dev Ghost | F13 |

Hotkeys work over the game, the pause menu and chat (chat is excluded so typing
does not trigger them). They are matched on the raw scancode, so they do not steal
game buttons and can be rebound without touching `controller_keyboard`.

## How pause works without touching the level code

`pc_main.c` asks `emu_time_begin_frame()` how many game iterations the current
rendered tick should run:

* `0` -> the world is frozen. `read_controller_inputs()` is still called, so the
  DJUI, touch controls and the Start button keep working, and the frame is still
  rendered.
* `1` -> normal play (also used for slow motion on the ticks that "land").
* `n` -> fast forward, `n` game iterations per tick.

Because the Start button is normally handled inside the level code, a frozen
world would otherwise make the pause menu unreachable, so `emu_time_begin_frame`
opens it itself when the world is frozen and Start is pressed.

Audio is muted while frozen, fast forwarding or rewinding: the sequencer would
otherwise run at a different rate than the mixer.

## Save states

A state is a verbatim copy of everything that lives in static storage:

* `gMarioStates[MAX_PLAYERS]` and `gBodyStates[MAX_PLAYERS]`
* `gPlayerCameraState[MAX_PLAYERS]`, `gLakituState` and the active `struct Camera`
* `gHudDisplay`, the course/act/save file counters, `gGlobalTimer`, `gAreaUpdateCounter`
* the object RNG seed (`random_get_seed` / `random_set_seed`, added for this)
* the entire `gObjectPool[OBJECT_POOL_CAPACITY]`
* the list roots that point into the pool from outside it: the object list
  sentinels (`gObjectListArray`), the free list head (`gFreeObjectList`), the
  render graph's object list head (`gObjParentGraphNode.children`) and the
  `gMarioObject` / `gMarioObjects[]` aliases

The object pool is a fixed array, so copying it verbatim keeps every internal
pointer valid: held objects, parents, collision lists, `marioObj` and the custom
`ptrData` pointers all still refer to the same slots after a restore. Nothing has
to be remapped.

States carry a header with a version, a size and an FNV-1a checksum, and the
level and area they were taken in. Loading is refused when the checksum is wrong
(`STATE IS CORRUPT`) or when the level/area differs (`WRONG LEVEL OR AREA`),
because collision and spawn data are owned by the area.

Matching the level and area is not enough on its own: the state holds raw
pointers, which only stay valid in the same launch and the same build of that
area. Each state also records a per-launch session id and an area generation
that `load_area()` advances every time an area is built (entering it, warping
back in, dying and respawning). A state from another launch or an earlier build
of the area is refused (`STATE IS FROM AN EARLIER VISIT`). In practice this means
slot files only load in the run that wrote them, and only until you leave the
area or respawn.

Files are written to `<user path>/savestates/slotN.st` (8 slots).

### What is intentionally not restored

* **Audio sequencer state.** Music keeps playing; it is not rewound.
* **Allocations made after the state was taken.** Dynamic surfaces and respawn
  info live on the heap. Restoring an older state does not free them, so their
  pointers stay readable, at the cost of a small leak per rewind. This is the
  price of a verbatim snapshot without a real memory manager.

## Rewind

Rewind keeps a ring of snapshots plus a chain of backwards "undo" patches:

* one full state, plus
* per snapshot, a word level delta (unchanged runs are skipped, changed runs are
  stored as literals) describing how to get from the newer state back to the
  older one.

Rewind only ever moves backwards, so a chain of backwards patches is enough and
forward data is never kept. Patches are delta encoded against the state that was
newest at capture time; when a delta is not smaller than the raw state it is
stored verbatim instead.

Ring size is bounded by `time_rewind_memory_mb` (default 64 MB) and snapshots are
taken every `time_rewind_interval` game frames (default 3). With the object pool
being the bulk of a state, the delta keeps each entry far below the ~2.5 MB of a
raw snapshot, which is what makes a multi second `Rewind` buffer affordable on a
phone. The settings panel shows the resulting history length.

When the level or area changes, or when the state cannot be applied any more, the
history is dropped instead of being applied to the wrong geometry.

## Record / ghost

`Record Ghost Clone` is the Blinx-style take. It uses `time_ghost_length`
(default 180 s = 3 minutes at 30 frames per second; the Settings menu offers
30 seconds through 10 minutes):

1. **Record:** save an exact snapshot of the current game state, then record the
   local Mario. The player is temporarily invulnerable during this take.
2. **Rewind:** when the configured length is reached, or when **Record Ghost
   Clone** is pressed again, restore that exact start snapshot. This is a dedicated snapshot,
   not a guess based on the interval-based rewind ring, so the start is restored
   even when that ring has no entry for it. The object pool and its list roots
   are restored together, and the old local ghost is removed from the restored
   pool.
3. **Clone:** play the recorded route as an opaque **green ghost clone**.
   It loops, so you can race the route you just took. The clone uses the active
   character's voice for common recorded jumps, attacks, and ground pounds, as
   well as its interaction reactions. `Ghost On / Off` shows or hides the clone;
   starting another take replaces it.

The temporary invulnerability ends with the rewind. Time trial uses its separate
limited-frame recording API and does not perform this rewind or green recoloring;
the developer ghost used by time trial and casual races remains gold.

### What a frame holds

```
struct EmuGhostFrame {
    Vec3f pos; Vec3s angle; Vec3f scale;   // Mario's object node transform
    struct AnimInfo animInfo;              // animation id, frame, accelerator
    struct MarioBodyState body;            // cap, eyes, hands, wings, shading
    Vec3f vel; f32 forwardVel;             // interaction motion (memory only)
    u32 action; u32 flags; u32 cap;
    s16 capTimer; s16 invincTimer;
};
```

Frames are captured once per game iteration, right after the world update, so a
frame always matches what was just drawn. The in-memory frame is 584 bytes,
including the velocity needed by interaction handlers, so a 3 minute ghost costs
about 3.2 MB of RAM (10 minutes, the maximum, is about 10.5 MB); the whole buffer
is allocated when recording starts so a long take never hitches on a realloc.
The compact `.ghost` file format is unchanged and remains a visual-only track.

### How the ghost is drawn

The ghost is a normal object holding `bhvStaticObject` (a behavior that does
nothing but sync position) whose `header.gfx.sharedChild` is set to Mario's own
geo graph. That is the same trick the castle mirror room uses: a second
`GraphNodeObject` sharing the first one's geometry, drawn with a different
transform:

* the node's `animInfo` comes from the recording, so the limbs, jump poses and
  walk cycles are the recorded ones;
* `geo_get_body_state()` and `geo_get_mario_state()` in `mario_misc.c` are
  redirected to the ghost's own body/mario state while the ghost is being drawn,
  which is what drives the cap, eyes, hands, wings, punch scaling and shading;
* Visual-only ghosts have `modelState` forced to `0x100 | 0x98`, which puts the
  model on the transparent layer at ~60% alpha. The gameplay clone clears only
  the transparency bit, making it opaque while retaining its green palette and
  other body effects.
* A Blinx-recorded local clone uses an object-scoped green palette in the Mario
  colour callbacks. The developer ghost uses an object-scoped gold palette. The
  live player and an ordinary time-trial/local ghost keep their normal palettes,
  even when multiple ghosts are visible together.

The ghost is a real object, so ordinary save-state and rewind snapshots can
include it. The Blinx start snapshot is handled separately: any previous local
ghost in that restored pool is deactivated before the new clone spawns.

Developer ghosts and direct/time-trial ghosts remain visual-only: no hitbox, no
collision, no interactions and no network sync. The green **Record Ghost Clone**
is deliberately different. It has a player hitbox and participates in local
collision and interaction processing, including enemy targeting and physical
interactions. Its coin/star/cap/extra-life pickups and gameplay counters are
private to the clone; shared pickup status is restored so the real player can
still collect the object. Recovery-heart healing is also private: the clone has
its own spin accumulator and does not drive the shared heart's sound or rotation.
Doors, warps, cannons, hoots, and dialog/cutscene entrances retain real-player
ownership; clone contact with those objects provides physical separation rather
than starting a shared transition. Only explicitly clone-local handlers run in
the direct dispatcher; shared transitions, progression, grabs/rides, and other
persistent object state use the physical fallback instead. The clone can attack
and damage enemies, collect private pickups, and use poles, tornadoes,
whirlpools, and strong wind. Their built-in action update supplies local motion
while the shared object's interaction status remains untouched. A hazard which
hurts the clone can produce a private combat/knockback reaction, but never
writes `WAS_ATTACKED`, loot, death, or shared interaction status. Collision
references are removed when an object unloads so a later replay frame cannot
dispatch through a stale slot.
The clone does not send network updates or advance the real player's save file,
time trial, camera, dialog or warp progression. In-memory playback also restores
recorded vertical and forward velocity so stomps, ground pounds, and fast attacks
use the recorded motion; an active interaction keeps its local knockback velocity.

Known cosmetic gap: the torso/head tilt nodes still look up the body state by
player index rather than through the accessor, so those details follow the live
player instead of the recording. The colour callbacks use the ghost body-state
accessor, and the cap, eyes, hands, wings and shading follow the recording.

The recording is dropped if the level or area changes, because the recorded
positions are only meaningful in the geometry they were taken in.

## Time trial

The panel can start a **time trial** with a developer ghost for the course, a
timer, best times and per-frame pacing against the ghost. That has its own
document: [dev_ghosts.md](dev_ghosts.md).

## Configuration keys (`sm64config.txt`)

```
key_time_save / key_time_load / key_time_rewind / key_time_fast_forward
key_time_slow / key_time_pause / key_time_step / key_time_record / key_time_play
key_time_trial / key_time_race
time_fast_forward_speed   2..16   (game iterations per tick)
time_slow_speed           2..16   (1/N game speed)
time_rewind_memory_mb     8..512  (rewind ring budget)
time_rewind_interval      1..60   (game frames between snapshots)
time_ghost_length         1..600  (seconds of ghost to record, default 180)
time_show_indicator       true/false
```

## Notes for future work

* The rewind delta encoder is word (4 byte) based; on 64 bit builds pointers are
  split into two words, which is harmless but slightly less efficient than an
  8 byte word encoder would be.
* `gCamera`'s cutscene function pointers are copied as data and are static, so
  they restore correctly. A `Camera` living in a heap allocated area would not.
* Multiplayer support would need the state exchange to happen through the network
  layer rather than locally.
* The ghost recording lives in RAM only. Writing it to disk (and sharing ghost
  files) would be the natural next step.
