# Rollback netcode

Rollback for coopdx netplay. Off by default, enable it with **Rollback Netcode**
in the time control settings (`net_rollback` in `sm64config.txt`).

## Why it works differently here

Classic rollback netcode predicts remote *inputs*: every peer runs the same
deterministic simulation, so when an input arrives late you rewind, drop the real
input in and re-simulate faster than the player can notice.

sm64coopdx does not exchange inputs. Each peer simulates its own Mario and
streams authoritative *state* — position, velocity, action, animation, held
object, and so on, as a `PacketPlayerData` blob about 30 times a second. Everyone
else renders that stream. So a remote player is always on screen wherever their
last packet put them, which is half a round trip in the past, and interactions
(stomps, coin pickups, enemy collisions, held objects) resolve against that stale
position. The correction arrives afterwards, as a pop.

The rollback implemented here keeps the same idea and swaps the roles: instead of
predicting remote inputs, it keeps a ring of **local world states and local
inputs**, and when a remote state packet finally lands it rewinds to the frame
the packet belongs to, applies the authoritative state, and re-simulates the
frames in between with the pads that were actually used. The world then resolves
the interaction where the remote player really was, and the local player stops
seeing stomps that "should" have landed miss.

The re-simulation still uses the remote player's *streamed* motion rather than
predicted inputs for the frames being replayed, because that is the only thing
the protocol gives us. That means rollback removes the "wrong place, resolved
late" artifact, but it does not remove the inherent display latency of a remote
player — that would need an input exchange protocol.

## What is stored

One frame is a full save state plus the pad that drove it:

* `gMarioStates[16]`, `gBodyStates[16]`, `gPlayerCameraState[16]`
* `LakituState`, `Camera`, `HudDisplay`
* the whole object pool (`gObjectPool`, `OBJECT_POOL_CAPACITY` objects)
* the object RNG seed and the level timers

The object pool dominates the size: `struct Object` is 2432 bytes, so a state is
about **2.8 MB**. Memory is therefore `depth × 2.8 MB`:

| Depth | Frames of history | Memory |
|-------|-------------------|--------|
| 1 | 33 ms | 2.8 MB |
| 3 (default) | 100 ms | 8.6 MB |
| 4 | 133 ms | 11.2 MB |
| 8 (max) | 266 ms | 22.4 MB |

Each frame also costs one 2.8 MB capture, so rollback is a real per-frame budget
item. It is off by default, and it is the reason the depth is capped at 8.

## The loop

```
read_controller_inputs()      // live pad
emu_rollback_frame_begin()    // if a correction is pending: rewind + re-simulate
level_script_execute(...)     // the normal world update
emu_rollback_frame_end()      // store world state + pad for this frame
```

A correction is triggered from the packet handler, right after a remote
`PacketPlayerData` has been applied to `gMarioStates[i]`:

```c
emu_rollback_note_remote_state(np->localIndex);
```

That copies the authoritative `MarioState` and `MarioObj` aside and sets a
pending bit. On the next `emu_rollback_frame_begin()`:

1. restore the state from `depth` frames ago (`emu_state_apply_fast`, no checksum
   pass because we captured it ourselves);
2. write the corrected remote state back on top of the rewound world, so the
   correction is not undone by step 1;
3. re-run `play_mode_normal()` once per rewound frame, feeding the recorded pad
   through `apply_controller_inputs()` — the same path live input takes;
4. snapshot each re-simulated frame back into the ring, so the next correction
   can chain immediately;
5. restore the live pad and let the current frame run normally.

Audio is muted for the re-simulated frames: they already made their noise the
first time around. `emu_rollback_is_simulating()` guards `play_sound()` and
`play_sound_with_freq_scale()`.

## Settings

| Setting | Key | Default | Notes |
|---------|-----|---------|-------|
| Rollback Netcode | `net_rollback` | off | toggle |
| Rollback Depth | `net_rollback_frames` | 3 | 1–8 frames |

The settings page also shows counters: rollbacks performed, frames re-simulated,
and the deepest rollback seen.

A reasonable depth is roughly `ping / 2` in frames at 30 Hz: 100 ms ping ≈ 1.5
frames, 250 ms ≈ 4 frames, 500 ms ≈ 8 frames (the cap).

## Limitations

* **Rollback only helps against a stale remote player, not against your own
  input latency.** See above.
* **Lua hooks fire again for re-simulated frames.** `HOOK_BEFORE_MARIO_UPDATE`,
  `HOOK_MARIO_UPDATE`, object `HOOK_UPDATE` and friends all run during the
  replay. A mod that counts frames or keeps its own side effects will see those
  extra calls. There is no suppression for this yet.
* **Play mode transitions during a replay are dropped.** `play_mode_normal()`'s
  return value (a level change request) is ignored; in practice a warp cannot
  happen inside a 100 ms window, but it is not handled.
* **Not rolled back:** the audio sequencer (music keeps playing) and heap
  allocations made during the rolled back frames (they are never freed). Same
  caveats as rewind, see `docs/time_control.md`.
* **It is a per-frame cost on the main thread.** At depth 3 with rollback active
  every correction costs about 3 world updates in one frame.
* **It has not been tested across two devices.** It compiles clean and the state
  machinery underneath it is exercised by savestates, loadstates and rewind, but
  two peer behaviour needs a real network before it should be enabled by default.

## Files

| File | Purpose |
|------|---------|
| `src/pc/emulator/emu_rollback.c` | the ring, the rewind, the re-simulation |
| `src/pc/emulator/emu_state.c` | state capture/restore, now with allocation free capture |
| `src/game/game_init.c` | frame begin/end hooks, `apply_controller_inputs()` |
| `src/pc/network/packets/packet_player.c` | correction trigger |
| `src/audio/external.c` | sound suppression while re-simulating |
