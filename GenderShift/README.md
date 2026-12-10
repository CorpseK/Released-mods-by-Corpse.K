# GenderShift

SKSE plugin, no ESP. Changes the male/female ratio of NPCs that the game **spawns from leveled lists** (bandits,
Forsworn, Vigilants, Thalmor patrols, mercenaries, ...).

## Features

- Hooks `TESLeveledList::CalculateCurrentFormList` (Address Library ID SE 14579 / AE 14751), the function the game uses
  to pick an NPC from a leveled list (LVLN) when a leveled actor is created.
- After the game has picked, the plugin decides the wanted sex. If the pick has the other sex, it is replaced with an
  **opposite-sex NPC from the same leveled list** (sub-lists included):
  - same race (a Breton stays a Breton);
  - same class with `bSameClass=1` (a sword fighter stays a sword fighter, an archer stays an archer);
  - entry level <= the original pick's level, so a swap never spawns a stronger enemy.
- No opposite-sex entry: nothing changes. Example: **Briarheart** only has a male version, so it stays male.
- Unique NPCs and placed NPCs (not from a leveled list) are **never** touched.
- Two modes (`iMode`):
  - `0`: every NPC rolls on its own with `fFemaleChance`.
  - `1` (default): **per group**. NPCs that spawn at most `iGroupWindowMs` apart share one roll, so a camp that loads
    at once is **all male or all female**.
- `fFemaleChance=100`: female everywhere, `0`: male everywhere.
- Nothing is saved. Spawned NPCs stay as they are until the cell resets. After uninstalling, new spawns are vanilla
  again.

## Limits

- Group mode works on **spawn time**, not location. On fast travel the whole 5x5 cell grid loads at once, so two
  nearby camps can get the same sex. In interiors every cell load is one group.
- Actors that were already resolved (a camp you visited that has not reset) keep their sex. To see the effect, go
  to a camp you have **never entered**, wait for the cell reset (10 in-game days, 30 if cleared), or use
  `resetinterior` on an interior.
- It only works where the leveled list has both sexes. NPC overhauls with their own lists work the same way.
- NPCs whose "Use Traits" template points to another leveled list (sex only known at spawn) are skipped.

## Requirements

SKSE64 and Address Library for SKSE Plugins. Skyrim AE 1.6.x (tested on 1.6.1170). SE 1.5.97 should work through Address Library but is untested.

## Install

Install the zip with a mod manager, or copy `SKSE/Plugins/GenderShift.dll` and `GenderShift.ini` into `Data/`.

## Log

Set `bVerboseLog=1`, then check `Documents/My Games/Skyrim Special Edition/SKSE/GenderShift.log`:
- `Hooked CalculateCurrentFormList at 0x...`: the hook is installed.
- `New group: female/male`: a new group (camp) rolled.
- `xxxxxxxx '...' -> yyyyyyyy '...' (female)`: an NPC was swapped.
- `kept: no ... counterpart`: the list has no opposite-sex entry, kept as is (e.g. Briarheart).

## License and source

GPL-3.0 (see `LICENSE` in the repository root), because the plugin is built with CommonLibSSE-NG.
The release zip contains the license as `SKSE/Plugins/GenderShift-LICENSE.txt`.
Source: https://github.com/CorpseK/Released-mods-by-Corpse.K/tree/main/GenderShift.
On Nexus, all permission options must be open (required by GPL-3).

## History

- Nexus 1.0.0: public release of internal 0.1.0 (tested in-game on 1.6.1170).
