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
| `src/pc/emulator/emu_record.c` | input recording and replay |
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
| Record Run | starts / stops input recording |
| Play Recording | restores the recorded start state and replays the input |
| Settings | slot, speeds, rewind budget, snapshot rate, HUD indicator, hotkeys |

`Settings -> Hotkeys` lets you bind each action to a keyboard key or a controller
button (any button that the gamepad backend reports, including L3/R3 and the
extra buttons).

While a time control is active a small indicator appears under the FPS counter:
`PAUSED`, `FF x4`, `SLOW 1/3`, `REWIND 42`, `REC 813`, `PLAY 12/400`.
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
| Record | F12 |
| Play Recording | F4 |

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

The object pool is a fixed array, so copying it verbatim keeps every internal
pointer valid: held objects, parents, collision lists, `marioObj` and the custom
`ptrData` pointers all still refer to the same slots after a restore. Nothing has
to be remapped.

States carry a header with a version, a size and an FNV-1a checksum, and the
level and area they were taken in. Loading is refused when the checksum is wrong
(`STATE IS CORRUPT`) or when the level/area differs (`WRONG LEVEL OR AREA`),
because collision and spawn data are owned by the area.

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

## Record / replay

`Record Run` stores player 1's pad (buttons plus both sticks) once per game
iteration, along with the save state the run started from, in
`<user path>/recordings/last.rec`:

```
struct EmuRecordHeader { u32 magic; u32 version; u32 frameCount; u32 stateSize;
                         s16 levelNum; s16 areaIndex; u32 reserved; }
<stateSize bytes of save state>
struct EmuRecordFrame[frameCount] { u16 button; s8 stickX, stickY, extX, extY; }
```

Playback restores the embedded state and then overrides the pad inside
`read_controller_inputs()`, after the real backends have filled it. That means a
replay works for keyboard, controller and touch alike, and rewinding is not
required for it to start from the right situation.

Replay is a faithful input replay rather than a guaranteed frame perfect
TAS: float and RNG behaviour is identical only if the state it starts from is
identical, which is what the embedded state is for.

## Configuration keys (`sm64config.txt`)

```
key_time_save / key_time_load / key_time_rewind / key_time_fast_forward
key_time_slow / key_time_pause / key_time_step / key_time_record / key_time_play
time_fast_forward_speed   2..16   (game iterations per tick)
time_slow_speed           2..16   (1/N game speed)
time_rewind_memory_mb     8..512  (rewind ring budget)
time_rewind_interval      1..60   (game frames between snapshots)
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
