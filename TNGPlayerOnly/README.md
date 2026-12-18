# TNG Player Only (NSFW)

SKSE plugin, no ESP, add-on for **The New Gentleman (TNG)**: only the **player** gets the addon. Every NPC keeps its
original skin, like the old "don't distribute to NPCs" option of SOS. No TNG file is edited.

## How TNG distributes (from TNG's MIT source)

- At data load, TNG copies **each race's skin**, adds the addon ARMA (slot 52), tags the copy with keyword
  `TNG_TngSkin` (`TheNewGentleman.esp` `0xFF6`) and sets `race->skin` to the copy. Every NPC that uses its race's
  default skin gets the addon. NPCs with their own skin are patched the same way.
- During play, TNG runs again on actors (`Character::Load3D` hook, equip/load/race-switch events) and can give NPCs an
  addon again: saved choices, the random "Gentlewoman" chance, or MCM changes.
- TNG's MCM can set "None" per race group, but only one group at a time, small groups are hidden from the MCM, and
  the player shares the race skin, so the player loses the addon too.

## What this plugin does

1. One frame after `kDataLoaded` (TNG is done by then):
   - Remembers the TNG skin of each race. If the player base has no skin of its own, it gets the TNG skin of its race,
     so the player **keeps** the addon.
   - Puts **every race** and **every NPC except the player** back on the original skin. The original is found by
     matching: same race, same ARMA list minus the slot 52 ARMA. TNG only copies the original and adds the addon.
2. Wraps TNG's `Load3D` hook and listens to the same events. Whenever TNG gives an NPC an addon again, it is removed
   right away and the NPC's 3D is refreshed.
- TNG skins are never changed (the player uses them). The player is not touched: MCM, size and addon choice for the
  player work as usual.
- Nothing is saved. Remove the DLL and TNG is back to normal on the next load.

### Vanilla body for NPCs (`bVanillaBodyForNPCs=1`)

TNG replaces `MaleBody_0/1.nif` and `MaleFeet_0/1.nif` with a body that has an **opening at the groin**, which the
addon fills. Removing only the addon leaves a hole (TNG's own "None" option does the same). So the plugin gives NPC
skins copies of the body/feet ARMAs that point at the **vanilla** meshes (with the vanilla underwear) in
`meshes/actors/character/character assets/TNGPlayerOnly/`. The player keeps TNG's body. Body textures stay TNG's
(same UVs as vanilla).

The 4 meshes are the unchanged vanilla files from `Skyrim - Meshes0.bsa`
(`meshes\actors\character\character assets\malebody_0.nif`, `malebody_1.nif`, `malefeet_0.nif`, `malefeet_1.nif`).
They are not in this repository. To build the package yourself, extract them (e.g. with BAE) into
`meshes/actors/character/character assets/TNGPlayerOnly/`. If they are missing the plugin turns the option off by
itself and logs `Missing ... -> bVanillaBodyForNPCs disabled`.

## Limits

- Depends on how TNG works now (tested with TNG 4.0.6, source commit `db688f2`). If TNG changes how it distributes,
  or the keyword's FormID, this plugin needs an update. The log says so if the keyword is not found.
- TNG still **runs** for NPCs, only its result is removed. Rendering cost of addons on NPCs is gone, TNG's own work
  on every NPC 3D load is not.
- When TNG gives an NPC an addon again (e.g. while changing clothes), it may show for one frame before it is removed.
- Skins whose original cannot be found keep the TNG skin and are logged as `No original skin found`.
- Female player: gets the same race skin TNG would give by default. Set `bKeepPlayer=0` to let TNG handle the player
  completely.

## Requirements

SKSE64, Address Library for SKSE Plugins, The New Gentleman (4.0.6 tested). Skyrim SE 1.5.97 and AE 1.6.x
(tested on 1.6.1170; SE 1.5.97 untested). Load order does not matter (no ESP).

## Install

Install the zip with a mod manager, keep TNG installed.

## Log

`Documents/My Games/Skyrim Special Edition/SKSE/TNGPlayerOnly.log` (set `bVerboseLog=1` for details):
- `Initial pass: reverted X race skins and Y NPC skins` (X > 0) and `TNGPlayerOnly ready`: the plugin works.
- `Vanilla body for NPCs: N body/feet ARMAs copied` (N > 0): vanilla body applied.
- `No original skin found`: that skin keeps TNG's addon.
- `Reverted TNG skin on ...`: TNG gave an NPC an addon again and it was removed.

## Credits

ModiLogist for The New Gentleman (its MIT source explained how distribution works). Bethesda for the vanilla meshes.

## License and source

GPL-3.0 (see `LICENSE` in the repository root), because the plugin is built with CommonLibSSE-NG.
The release zip contains the license as `SKSE/Plugins/TNGPlayerOnly-LICENSE.txt`.
Source: https://github.com/CorpseK/Released-mods-by-Corpse.K/tree/main/TNGPlayerOnly.
On Nexus, all permission options must be open (required by GPL-3). The vanilla meshes belong to Bethesda.

## History

- Nexus 1.0.0: public release of internal 0.2.0 (tested in-game on 1.6.1170). New: the vanilla body option turns
  itself off when the 4 meshes are missing, instead of leaving male NPC bodies invisible.
- Test 1.0.1 (not released): the player now follows TNG's race addon choice from the MCM. Before, the player kept
  the race skin seen at startup, so a new race addon never reached the player (also after loading a save).
- Test 1.0.2 (not released): the player keeps following the race addon after the first change too (1.0.1 only
  helped when TNG had cleared the player's skin). Checked again when the MCM (Journal Menu) closes. An addon the
  player picks with TNG's customization key is left alone.
