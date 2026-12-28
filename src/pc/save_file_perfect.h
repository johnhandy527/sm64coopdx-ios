#ifndef SAVE_FILE_PERFECT_H
#define SAVE_FILE_PERFECT_H

#include <PR/ultratypes.h>
#include <stdbool.h>

// Writes a completed (120 star) save file.
//
// Everything a 100% file carries:
//   120 stars  = 15 courses x 7 (six + 100 coin), 2 for the secret slide,
//                1 for each cap course / aquarium, 1 for each Bowser stage,
//                and the 5 castle secret stars (3 Toads + 2 MIPS)
//   every door unlocked, both keys, the moat drained, DDD moved back,
//   all three caps owned, 100 coin scores everywhere, cannons open.
//
// Returns false when the file index is out of range or when a network session is
// running: a save file is only authoritative when there is no session to fight
// with.

bool save_file_perfect(u8 fileIndex);

// Same, for the file the player is currently in. False when no file is in use.
bool save_file_perfect_current(void);

// "120" for a completed file, used by the confirmation message.
u32 save_file_perfect_star_count(void);

#endif // SAVE_FILE_PERFECT_H
