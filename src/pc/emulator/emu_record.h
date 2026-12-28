#ifndef EMU_RECORD_H
#define EMU_RECORD_H

#include <PR/ultratypes.h>
#include <PR/os_cont.h>
#include <stdbool.h>

// Input recording, in the spirit of Blinx's "Record" retry: the whole run
// (including the state it started from) is stored, so it can be replayed later.

#define EMU_RECORD_MAGIC   0x43455254u // "TREC"
#define EMU_RECORD_VERSION 1u
#define EMU_RECORD_MAX_FRAMES 200000

// Called from read_controller_inputs() once per game iteration, right after the
// pad has been filled but before it is copied into the Controller struct, so a
// replay can override it without touching the input backends.
void emu_record_pad_hook(OSContPad *pad);

bool emu_record_start(void);
void emu_record_stop(void);
bool emu_record_toggle(void);

bool emu_record_playback_start(void);
void emu_record_playback_stop(void);
bool emu_record_playback_toggle(void);

bool emu_record_is_recording(void);
bool emu_record_is_playing(void);
u32  emu_record_frame_count(void);
u32  emu_record_playback_frame(void);
bool emu_record_has_file(void);
void emu_record_delete(void);

#endif // EMU_RECORD_H
