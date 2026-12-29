#ifndef EMU_STATE_H
#define EMU_STATE_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Emulator style save states.
//
// A state is a verbatim copy of the parts of the game that live in static
// storage: Mario, the object pool, the camera, the HUD, the level counters and
// the object RNG. Because the object pool is a fixed array, every pointer that
// points inside it (held objects, collision lists, custom object pointers) stays
// valid after a restore, which is what makes verbatim copies safe here.
//
// Two things are intentionally *not* serialized because they cannot be restored
// into a live process:
//   - audio sequencer state (music simply keeps playing)
//   - allocations made after the state was taken (dynamic surfaces, respawn
//     info). Those blocks are never freed, so old pointers stay readable; the
//     trade off is a small leak while rewinding. See docs/time_control.md.

#define EMU_STATE_SLOT_COUNT 8

// bump when the layout of the blob changes so old files are rejected
#define EMU_STATE_VERSION 3u
#define EMU_STATE_MAGIC   0x53545453u // "STTS"

enum EmuStateResult {
    EMU_STATE_OK = 0,
    EMU_STATE_ERR_NOT_IN_GAME,
    EMU_STATE_ERR_BAD_STATE,
    EMU_STATE_ERR_WRONG_PLACE,
    EMU_STATE_ERR_EMPTY_SLOT,
    EMU_STATE_ERR_IO,
    EMU_STATE_ERR_BUSY,
    EMU_STATE_ERR_STALE,       // taken in an earlier launch or an earlier build of this area
};

// Call whenever an area's objects are (re)built. States captured before the
// call hold pointers into the old build and are refused afterwards. States are
// also refused across launches, so a slot file only loads in the run that
// wrote it.
void emu_state_note_area_built(void);

// Which build of the current area this is. Changes on every area (re)build, so
// anything holding pointers into the area, such as the rewind ring, can tell
// that its entries went stale.
u32 emu_state_area_generation(void);

// Size in bytes of a captured state. Constant for a given build.
u32 emu_state_get_size(void);

// True when the player is in a level and a state can be meaningfully captured.
bool emu_state_in_game(void);

// Allocates a fresh blob (caller owns it, free with emu_state_free).
// Returns NULL when a state cannot be taken right now.
u8 *emu_state_capture(u32 *outSize);

// Captures into a caller owned buffer (no allocation, no checksum). Used by the
// rollback ring, which takes one state per frame and must stay cheap.
// Returns the number of bytes written, or 0 when a state cannot be taken.
u32 emu_state_capture_into(u8 *buffer, u32 bufferSize);

// Restores a blob. Refuses states taken in another level/area.
enum EmuStateResult emu_state_apply(const u8 *blob, u32 size);

// Same as emu_state_apply but skips the checksum pass, for states this process
// captured itself. Still validates magic, version and size, and still refuses
// states taken in another level/area.
enum EmuStateResult emu_state_apply_fast(const u8 *blob, u32 size);

void emu_state_free(u8 *blob);

// Slot files live in "<user path>/savestates/slotN.st"
enum EmuStateResult emu_state_save_slot(s32 slot);
enum EmuStateResult emu_state_load_slot(s32 slot);
bool emu_state_slot_exists(s32 slot);
void emu_state_delete_slot(s32 slot);
void emu_state_slot_name(s32 slot, char *out, u32 outSize);

const char *emu_state_result_string(enum EmuStateResult result);

#endif // EMU_STATE_H
