# ![sm64coopdx-ios - SM64 Coop Deluxe for iPhone and iPad](textures/segment2/custom_coopdx_logo.rgba32.png)

sm64coopdx-ios is a native iOS and iPadOS port of [SM64CoopDeluxe](https://github.com/coop-deluxe/sm64coopdx), supporting touch controls, gamepad controllers, ProMotion, and CoopNet online multiplayer.

sm64coopdx itself is maintained by the Coop Deluxe Team, continuing sm64ex-coop by djoslin0.

## Documentation

sm64coopdx is moddable via Lua, similar to Roblox and Garry's Mod's Lua APIs. To get started, click [here](docs/lua/lua.md) to see the Lua documentation. If you want to contribute to the repo, you can view the C documentation [here](docs/c/c.md).

## Time control

Emulator style time controls are built in, in the spirit of Blinx the Time
Sweeper: **save states**, **load states**, **rewind**, **fast forward**, **slow
motion**, **pause with frame step**, and **ghost recording** (record yourself
for 3 minutes, then race the playback). On iOS open the pause menu and tap
**Time Control**; on a keyboard or controller every action has a rebindable
hotkey (F4-F12 by default). The time controls themselves are single player only.

A **100% save file** is one tap away in the pause menu (120 stars, every door
open, every cap) — see [docs/perfect_save.md](docs/perfect_save.md).

**Time trial** races you against a developer ghost, keeps your best time per
course and can turn any run into the course ghost
([docs/dev_ghosts.md](docs/dev_ghosts.md)).

Networking has optional **rollback netcode**: the local world is rewound and
re-simulated when a remote player's authoritative state lands, so interactions
resolve where that player actually was. See
[docs/rollback_netcode.md](docs/rollback_netcode.md).

See [docs/time_control.md](docs/time_control.md) for the implementation and the
limitations.

## Community

The official sm64coopdx Discord server open to the public [here](https://discord.gg/TJVKHS4).

## Installation

Download the latest `.ipa` from [Releases](https://github.com/LeoManrique/sm64coopdx-ios/releases) and sideload using [AltStore](https://altstore.io/), [Sideloadly](https://sideloadly.io/), [SideStore](https://sidestore.io/), or similar tools. See [SIDELOAD.md](SIDELOAD.md) for more details.

**Requirements:** iOS 15.0+ running on an iPhone/iPad, a base ROM for first launch.

## Questions or issues

Feel free to directly post them at the [Discord Channel](https://discord.com/channels/752682015614173235/1482938391099215924) or open a [GitHub Issue](https://github.com/LeoManrique/sm64coopdx-ios/issues).
