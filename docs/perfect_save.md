# 100% save file

**Pause menu → `100% Save File`** replaces the save file you are currently in with
a completed one, after a confirmation. Single player only.

## What it writes

A finished file is 120 stars:

| Source | Stars |
|--------|-------|
| 15 main courses, six stars each | 90 |
| 15 main courses, 100 coin star | 15 |
| Princess's Secret Slide (two stars) | 2 |
| Bowser in the Dark World / Fire Sea / Sky | 3 |
| Wing Cap, Metal Cap, Vanish Cap, Winged Mario over the Rainbow, Secret Aquarium | 5 |
| 3 Toad stars + 2 MIPS stars (castle secret stars) | 5 |
| **Total** | **120** |

Beyond the stars, the file gets every progress flag a finished run has:

* all three caps owned (`HAVE_WING_CAP`, `HAVE_METAL_CAP`, `HAVE_VANISH_CAP`)
* both keys, the basement and upstairs doors unlocked
* the moat drained, Dire Dire Docks moved back
* the PSS, Whomp's Fortress, Cool Cool Mountain, Jolly Roger Bay, BitDW and BitFS
  course doors unlocked
* the 50 star door unlocked (which covers the 70 star door path)
* all three Toad stars and both MIPS stars
* a 100 coin score on every course, and the cannon open on every main course

The star count is not hardcoded: `save_file_perfect_star_count()` walks the same
tables the file writer uses, so the number in the confirmation message and the
number in the file cannot drift apart. A host build of it prints `120`.

## What it does not do

* **It only touches the file you are in.** Other files are left alone, and it is
  not available from the title screen because no file is loaded there.
* **It does not fake the rest of your session.** Coins, lives, health and where
  you are in the castle are gameplay state, not save state, so they are
  untouched. The star counters and the HUD update immediately.
* **It is refused while a network session is running.** A save file is only
  authoritative when there is no session to fight with, and otherwise the host
  would have to replicate the write to every client.

## Where it lands

The file is written through the normal save path
(`save_file_do_save()` → `osEepromLongWrite()`), so it is the same
`sm64_save_file.bin` the game already uses, both copy slots included, and it shows
up as 120 stars on the file select screen. Nothing else needs to be done to keep
it: the next in-game save writes the same data again.

## Files

| File | Purpose |
|------|---------|
| `src/pc/save_file_perfect.c` | the star table, the progress flags, the write |
| `src/pc/djui/djui_panel_pause.c` | the pause menu entry and its confirmation |
