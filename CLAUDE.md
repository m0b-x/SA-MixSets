# SA MixSets

ASI plugin for GTA San Andreas 1.0 US (x86, C++ with MSVC inline asm). Reads `MixSets.ini` and patches or hooks the game in memory. This fork adds the 3D gunflash system in `MixSets/IMFX/`.

## Paths

| What | Where |
|---|---|
| Game (build output goes here) | `%GTA_SA_DIR%` = `D:\Alex\Jocuri\GTA SA\GTA San Andreas - Shader` |
| Installed mod, its ini and log | `%GTA_SA_DIR%\modloader\_Essentials MixSets\` |
| plugin-sdk | `%PLUGIN_SDK_DIR%` = `D:\Alex\Jocuri\GTA SA\plugin-sdk-master` |
| Reversed game source (reference only, not compiled in) | `D:\Alex\Jocuri\GTA SA\gta-reversed-master\source\game_sa` |
| Ghidra 12.2 | `D:\Alex\Programare\ghidra_12.2_PUBLIC` |
| Ghidra projects, scripts and text exports | `D:\Alex\Jocuri\GTA SA\MixSets research\ghidra` |

`gta-reversed-master\SA-MixSets-master` is an older copy of this project. Do not edit it.

## Build

Visual Studio 18 Insiders, toolset v145. Configurations: `GTASA Release` and `GTASA zDebug`; solution platform `x86`.

The default `OutDir` is the installed mod folder, so a normal build **replaces the installed `MixSets.asi`**, and fails to link while the game is running. For a compile check, override `OutDir` (PowerShell; keep the trailing slash):

```powershell
$env:CL = '-MP'   # parallel compile
& 'C:\Program Files\Microsoft Visual Studio\18\Insiders\MSBuild\Current\Bin\MSBuild.exe' MixSets.sln `
  '/p:Configuration=GTASA Release' /p:Platform=x86 '/p:OutDir=<some dir>/' /m /nologo /v:m
```

To build both configurations at once, give each its own `IntDir` and `OutDir`. From Git Bash, set `MSYS2_ARG_CONV_EXCL='*'` or the `/p:` switches get rewritten as paths.

Release links `plugin.lib` and Debug links `plugin_d.lib`, both from `%PLUGIN_SDK_DIR%\output\lib`. After updating plugin-sdk, rebuild its `Plugin_SA` project and read its `README_breaking_changes.md`.

## Tests

- `tests\unit.bat` builds and runs the tests in `tests/unit/`, for the parts without game dependencies. Each `*Test.cpp` is a program of its own.
- `tests\run.ps1 <scenario> -Ini KEY=VALUE,KEY=VALUE` starts the game without the intro, runs a text file with commands in it (places, settings, savegames, pictures, frame times, comparisons of all procedural objects) and closes it, also after a crash. Everything it changes is restored afterwards. The commands are at the top of `tests/runner/TestRunner.cpp`, the scenarios in `tests/scenarios/`.
  - `-Asi <file>` tests another build than the installed one. With its `.pdb` next to it, scenarios can also read and change variables of MixSets. Set `LINK=/DEBUG:FULL` for that and delete the `IntDir` first, after a partial build the `.pdb` is incomplete.
  - `-Without` and `-Only` leave out folders of modloader, without changing its settings.
  - `-Server 127.0.0.1:7775` plays on a local open.mp server, for example `tests\scenarios\procobj-online.txt`. It needs the launcher of open.mp, and doesn't log in. Only use it with your own server.
  - `tests\scenarios\everything.txt` uses all modules together, with a reload, another window, a savegame and a new game. Start it with all new options in `-Ini` after larger changes. `memory.txt` shows if the game needs more and more memory.
  - For crashes inside of `ntdll.dll`, or in a different place each time, write `guard` into the scenario. `memory` then names the mod that frees memory twice or writes to freed memory.
- `tests\frametimes.py` summarizes the `measure` commands of one or more runs, `tests\scenarios\baseline*.txt` are the places for that. Nothing else may use the CPU meanwhile.
- `tests\profile.py` shows which functions of the game, the mods and the driver take the time, from the file of a `profile` command.

## Code layout

- `MixSets/MixSets.cpp`: startup, game-version check, event handlers, per-frame logic, naked asm hooks.
- `MixSets/ReadIni.cpp`: reads every ini option and applies its patches. `ReadIni_BeforeFirstFrame` runs at RenderWare init, `ReadIni` on the first script frame. Both run again on the ini's `ReloadCommand` cheat.
- `MixSets/MixSets.h`: all shared state, as `static inline` members (`G_*` are ini-driven settings).
- `MixSets/IMFX/`: gunflash hooks and effects (`Gunflashes`), particles that follow the weapon (`WeaponFx`), light of the shots and its settings (`MuzzleLight`), per-weapon particles (`WeaponData`), backfire flashes drawn by VehFuncs (`BackfireFx`).
  - `WeaponFx` keeps effects on a ped's hand at any frame rate. The comment in `WeaponFx.h` explains the frame order it depends on; read it before changing when effects are created or moved.
  - `RigidPose.h` is the matrix maths for it, without game dependencies.
  - Rocket launchers (35 and 36 in `[IMFX_Gunflashes]`) have their own way through `Gunflashes.cpp`: the player isn't drawn while aiming with one, so their effects are created after PreRender. Test them with the scenario `launcher`.
  - `BarrelSmoke` is the trail of smoke after a long burst. `BarrelHeat.h` (when it smokes) and `ShotLight.h` (how strong the light is) have no game dependencies.
  - `GunflashLimits.h` decides what `GunflashOptimize` skips, without game dependencies. Emitters often create a single particle, so lowering only the rate of an effect makes parts of it disappear; see `ReduceParticles` in `WeaponFx.cpp`.
- `MixSets/SurfaceLight.cpp`: draws soft light on walls and ceilings, for other modules (`MuzzleLight` uses it). `SurfacePatch.h` is its maths, without game dependencies.
- `MixSets/FrameEffects.cpp`: effects which the game counts in frames (drunk camera and steering, lightning).
- `MixSets/GamePatch.cpp`: replaces code of the game for an ini option, and undoes it on reload without touching the changes of other mods. Use it for new options instead of `WriteMemory` or `MakeNOP`; most old options don't use it yet.
- `MixSets/RendererHooks.cpp`: the two calls of the renderer that several modules need, with a slot for each of them. No features of its own.
- `MixSets/AlphaList.cpp`: faster sorting of transparent objects. The original takes four times as long for twice the objects.
- `MixSets/ProcObjects.cpp`: draw distance of the procedural objects (procobj.dat), the density of each group of them, and `ProcObjNaturalPlacement`. The comment in `ProcObjects.h` lists the limits of the game that are in the way.
  - `ProcObjPlacement.h` is the placement itself, without game dependencies. The same triangle must always get the same objects.
  - After changes, run `tests\unit.bat` and the scenarios `procobj-*`, for SA-MP also `procobj-online`.
- `MixSets/FarPlants.cpp`: joins procedural objects that are far away into a few meshes (`ProcObjMergeDist`). The objects stay, the renderer only skips them. The comment in `FarPlants.h` explains when a plant may be skipped.
  - `PlantMesh.h` joins the plants, without game dependencies.
  - Meshes are made while playing, with a time limit per frame. Measure the longest step after changes, not the average: some calls of RenderWare and Direct3D are slow only now and then.
  - After changes, run `tests\unit.bat` and the scenario `farplants`.
- `MixSets/FastGrass.cpp`: draws up to 32 tufts of grass (plants.dat) as one model. Its maths is in `GrassBatch.h`, without game dependencies. The comment in `FastGrass.h` explains when a model can't replace the tufts.
- `MixSets/Roadsigns.cpp`: text of the road signs (z-fighting with the board, mipmaps).
- `MixSets/WeaponAnims.cpp`: loads the animation blocks that `weapon.dat` needs but `default.ide` doesn't load with the weapon model.
- `MixSets/AnimNameViewer/`: on-screen animation name overlay.
- `MixSets/IniReader/`: third-party ini parser.

A new option normally needs a `G_*` member in `MixSets.h` and a `ReadIni*` call in `ReadIni.cpp`. `-1` means "not set" for int and float options.

## Working with addresses

- Addresses are for the 1.0 US exe (Hoodlum/Compact). To identify one, search for it in the reversed source: `RH_ScopedInstall(Name, 0xADDRESS)` maps addresses to functions.
- Look for the address in the export of `III.VC.SA.LimitAdjuster.asi` too (see Ghidra). It replaces whole loops of the game, and a hook inside of the original one is never reached: with the calls at 0x5DCD31 and 0x5DBF6B it skips `ProcObjectMan_c::ProcessTriangleAdded`.
- The installed exe (Hoodlum) has moved about 500 functions to 0x1556000-0x1577000. Their normal address only has a jump, so a patch further inside does nothing there. `query.py` shows `jumps to`. Such a patch needs both addresses, see `EnexEntries` in `ReadIni.cpp`.
- When a hook replaces a game call, call the original address (`plugin::CallMethod<0x...>`) instead of an SDK lookalike. For example, the SDK's `CVector::Normalize` treats zero vectors differently from the game's `0x59C910`.
- SA-MP is supported: check `inSAMP` before adding anything that changes gameplay.

## Ghidra

The installed `gta_sa.exe`, `skygfx.asi` and `III.VC.SA.LimitAdjuster.asi` are already analyzed and exported as text. Look things up with `scripts\query.py` in the Ghidra folder. It only reads the export, takes under a second, and any number can run at once:

```powershell
$q = 'D:\Alex\Jocuri\GTA SA\MixSets research\ghidra\scripts\query.py'
python $q DrawTriPlants       # callers and decompiled code, by name or by any address inside
python $q -a 0x5DAED2         # machine code with bytes around an address, to check a hook
python $q -A 0x5DAD00         # machine code of the whole function
python $q -x 0x8D132C         # everything that reads, writes or calls an address
python $q -e skygfx -a 0x1000E819   # another program: its folder name in export\
```

- To see if a mod patches an address, search its export for it in lower case without `0x`, for example `5ddb3e`. Addresses that a mod calculates or reads from a file are not found this way.
- `scripts\add-program.ps1 -File <asi> -Name <name>` adds another mod (about a minute). Different programs can be added at the same time.
- Names come from gta-reversed and plugin-sdk (`names.tsv`), `FUN_...` has no known name. Types and parameters are guessed by Ghidra: trust the machine code over the decompiled code, and both over the reversed source.
- It shows the files on disk, not what the mods have patched in the running game.
- The exports are code of the game and of other people's mods: never commit them.

## Gotchas

- The engine can't draw effects with `FX_INFO_TRAIL` or `FX_INFO_DIR` as local particles (it skips their transform). `WeaponFx::Spawn` detects them and moves world particles instead.
- `MixSets.cpp` is Latin-1, not UTF-8, and `MixSets.cpp`, `ReadIni.cpp` and the `.vcxproj` use CRLF. Edit them in a way that preserves the bytes.
- Only 150 dynamic objects of all kinds can exist (`CObject::nNoTempObjects`, 0xBB4A70). With more, the game silently creates no new ones: no trees that can be knocked over, no lost parts of vehicles.
  - So which trees exist depends on where the camera came from. Scenarios that compare objects use `approach` before, not only `place`.
- The game can delete the model of any building or procedural object that isn't in the area of the player (`CStreaming::RemoveBuildingsNotInArea`, script command 04BB), for example when a building is entered. Code that keeps pointers to them has to check them in each frame.
- Don't raise `m_fDrawDistance` of a model for good: map objects with more than 300 units (times the draw distance setting) are loaded as "big buildings", without collision.
- `injector::GetBranchDestination`, and `ReadMemory` with `true`, call `VirtualProtect`, which is slow. Reading doesn't need it: pass `false` in code that runs while playing.
- `CFont` reads past the end of a string that has a `~` without a second one. Replace `~` in any text that comes from files before printing it.
- `RpAnimBlendClumpGetNumAssociations` crashes on a clump without animation data. `RpAnimBlendClumpGetFirstAssociation` returns null for it.
