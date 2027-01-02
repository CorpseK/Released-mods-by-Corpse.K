# Dynamic Static Long Hair Over Breast

SKSE plugin, no ESP. Long non-SMP hair is a fixed shape made for the vanilla chest: on a bigger body preset it sinks
into the chest, on a smaller one it floats in front of it. This plugin lays that hair on the body and outfit each
character really has on screen, and keeps the hairstyle.

## Features

- **Fits the real body**: reads the meshes in the game after OBody, RaceMenu or BodySlide morphs, plus the outfit worn.
- **Automatic**: every loaded woman with long hair is fitted (men too, if you want), and again when the outfit, the
  body preset or the cell changes. Dressed and undressed each get their own fit.
- **Hotkey** (F10 by default): switch the character under the crosshair between fitted and original hair. Restored
  characters are left alone, also after saving and loading.
- **Menu** (optional, SKSE Menu Framework): automatic mode, hotkey and every fit setting, with live preview.
- **Skipped**: short hair, SMP hair and wigs worn as items.

## How it works

- `src/HairFit.h` (no game code): body and outfit become a front surface on a half-unit grid. Hair in front of the
  chest is laid on that surface, falls down from there, then is pressed closer along the real 3D distance. The pull is
  averaged between neighbouring hair, so locks keep their shape and glide over outfit folds.
- `src/main.cpp`: meshes are copied on the main thread, the maths runs on a low-priority worker thread, the result is
  written to the dynamic vertices of the loaded hair (and to its expression data). Each actor is checked about twice a
  second through the `PlayerCharacter::Update` vtable slot (0xAD on SE/AE, 0xAF on VR).
- No files, records or outfits are changed. The SKSE co-save only lists actors fitted or restored by hand.

## Requirements

- Skyrim SE 1.5.97, AE 1.6.x, AE 1.7.x or Skyrim VR 1.4.15 (tested on 1.6.1170 only)
- SKSE and Address Library for SKSE Plugins for your game version (on VR: SKSEVR and
  [VR Address Library for SKSEVR](https://www.nexusmods.com/skyrimspecialedition/mods/58101))
- Optional: [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352) 3

## Limits

- The fit is made for the standing pose. Kneeling, bending or lying down can still show small gaps or clipping.
- A few hairstyles are bound to the head bone down to the chest and clip when the head bends.
- Breast physics is not followed: static hair stays static.

## License and source

GPL-3.0 (see `LICENSE` in the repository root), because the plugin is built with CommonLibSSE-NG, which is GPL-3.
`src/SKSEMenuFramework.h` is MIT licensed, see `THIRD-PARTY.txt`. The release zip contains both texts in `SKSE/Plugins`.
