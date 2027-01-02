# Skyrim SKSE plugins by CorpseK

Source code of my SKSE plugins released on Nexus Mods. All are licensed under the
[GNU GPL v3](LICENSE), because they are built with [CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR/tree/ng)
(GPL-3).

| Folder | Nexus name | Version |
|---|---|---|
| [DynamicStaticLongHairOverBreast](DynamicStaticLongHairOverBreast/) | Dynamic Static Long Hair Over Breast | 0.7.0 |
| [FollowerOutfitUnlock](FollowerOutfitUnlock/) | Wear What I Gave You - Follower Outfit Unlock | 1.0.0 |
| [ImmersiveRecruit](ImmersiveRecruit/) | Immersive Recruit | 1.0.5 |
| [TNGPlayerOnly](TNGPlayerOnly/) | TNG Player Only (NSFW) | 1.0.0 |

## Building (Windows)

Needs Visual Studio 2022+ (Desktop development with C++), CMake 3.24+, Git and vcpkg.

```bash
cd <Mod>
cmake -S . -B build -A x64 -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static
cmake --build build --config Release
```

The DLL is in `build/Release/<Mod>.dll`. Mods with `package.ps1` build their FOMOD zip with
`powershell -File package.ps1`. GitHub Actions builds the ready-to-install zips (with the license text) on every push:
Actions tab, latest run of **Build release zips**, Artifacts.
