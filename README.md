# SA MixSets v4.3.8 Release

As you may know, GTA: San Andreas has a default 2D gunflash system. This mod replaces the 2D object with a 3D effect and adds drive-by(shooting while in a vehicle) support.

This release includes improvements and fixes for the gunflash system, in addition to the features found in the regular MixSets version. You can choose the particle of every weapon and adjust the light of the shots, see [Settings](#settings).

The currently changed game features are:
* Muzzle flashes when onfoot
* Muzzle flashes when drive-by shooting as a driver 
* Muzzle flashes when drive-by shooting as a passenger
* Light around the muzzle and on the ground when shooting

## Before: 2D Gunflashes
![sa-mp-037](https://github.com/m0b-x/SA-MixSets/assets/72597190/5679d15f-4173-477a-9e8e-6a6989f2b89c)
## After: 3D Gunflash Particle Effects
![sa-mp-030](https://github.com/m0b-x/SA-MixSets/assets/72597190/79891959-0329-4453-9b41-4bb0c99514aa)

## Features Examples - Videos

[Introduction Video - long](https://www.youtube.com/watch?v=cP7IlqUQ1bU)

[Changing Weapon Particle - short](https://www.youtube.com/watch?v=f3LBxqJXteI)

## For SA-MP Users

Also, the version has been adapted to **SA-MP**. There is no need to reload Mixsets for the gunflashes to appear.

## **Warning:**
**Always backup your files before replacing anything! For this case, make a zip out of your MixSets.asi and MixSets.ini.**

## Installation Instructions:

These instructions are for versions newer than v4.3.8.2. If you have v4.3.8.2, follow the ones on [its release page](https://github.com/m0b-x/SA-MixSets/releases/tag/v4.3.8.2), it uses other settings.

1. If you are using IMFX, open `imfx.dat`, then set `ENABLE_GUNFLASHES` to `NO`.

2. Replace your existing `MixSets.asi` with the one provided in this release.

3. Copy the [settings](#settings) below to the end of your `MixSets.ini`. If it already has one of these sections, replace that section.

4. If you had an older version, you can delete the gunflash settings under `# Special effects`, like `ExperimentalGunFlash`, `OnFootOffset` or `SurfingSpeed`. They aren't used anymore. `No3DGunflash` and `Fix2DGunflash` only work in the new section.

## Settings

The same settings work at any FPS.

You can change them while the game is running: save `MixSets.ini`, then type `sets` in game (the `ReloadCommand` of your ini). Only `No3DGunflash`, `Fix2DGunflash` and `GunflashFixSAMP` need a restart of the game.

```ini
[New_Gunflash_System]
No3DGunflash          = 1     # (0|1) Disables the original flash, which is a part of the weapon model
Fix2DGunflash         = 1     # (0|1) Enables the new gunflashes. Ignored if IMFX has "ENABLE_GUNFLASHES YES"
GunflashFixSAMP       = 1     # (0|1) In SA-MP, also shows the flash of players with another weapon skill than yours
LocalParticleFix      = 0     # (0|1) Draws the particles in local space. Works well with new particles, but not with "legacy particles"
GunflashEmissionMult  = -1    # (1.0) Multiplier for the number of particles. "-1" = original
GunflashOptimize      = 1     # (0|1|2) Skips some gun smoke when a weapon fires very fast, and some flash particles of shooters over 25 meters away. 0 = never, 1 = always, 2 = only while your FPS is low (see GunflashOptimizeFPS)
GunflashSmokeInterval = 100   # (100) For GunflashOptimize: each hand makes new smoke at most once in this many milliseconds. Higher = less smoke. 100 only affects the minigun, 200 also most automatic weapons
# Choose GunflashOptimizeFPS by your FPS limit, about 15-20% below it. Too close to the limit, and the particles stay reduced
#   Singleplayer: limit 30 = 25, limit 60 = 50
#   SA-MP (the limit is "fpslimit" in sa-mp.cfg, or /fpslimit in game): limit 50 = 40, limit 60 = 50, limit 90 = 75
GunflashOptimizeFPS   = 50    # Only for GunflashOptimize = 2. Below this FPS the particles are reduced, until you have 10% more than this for 3 seconds
ReloadWeaponDat       = 1     # (0|1) Also reloads weapon.dat when you reload MixSets
BackfireFollowVehicle = 1     # (0|1) Keeps the exhaust flash of backfires on the vehicle. Only if you use Soundize and VehFuncs

[UnderFlash]
EnableUnderflash        = 1     # (0|1) Adds light around the muzzle and on the ground when shooting (Credits go to DK22Pac's GTA IV Lights)
UnderflashForwardOffset = 0.3   # (0.3) Meters past the muzzle, along the barrel
UnderflashDuration      = 60    # (60) Milliseconds, the light fades out during this time
UnderflashR             = 70    # (70) Color, 0-255
UnderflashG             = 55    # (55)
UnderflashB             = 22    # (22)
UndeflashLightRange     = 3.5   # (3.5) Meters, light on peds, vehicles and objects. The name has to be written like this, without the first "r"
UnderflashShadowType    = 3     # (3|5) Light on the ground. 3 = round, 5 = headlight
UnderflashShadowRadius  = 2.5   # (2.5) Meters, light on the ground
UnderflashShadowAngle   = 0.0   # (0.0) Degrees, light on the ground, relative to where the weapon points
UnderflashVehicleGroundCheck = 1   # (0|1) Shooting from a vehicle: no light when the vehicle is too far above the ground, like a bike in a jump or a helicopter
UnderflashVehicleMaxHeight   = 1.0 # (1.0) Meters between the lowest point of the vehicle and the ground or water, for UnderflashVehicleGroundCheck

[IMFX_Gunflashes]
# Weapon ID, particle of effects.fxp, then 1 or 0 for rotation, smoke and light
22 = gunflash 1 1 1   # Pistol
23 = gunflash 1 1 1   # Silenced pistol
24 = gunflash 1 1 1   # Desert Eagle
25 = gunflash 1 1 1   # Shotgun
26 = gunflash 1 1 1   # Sawn-off shotgun
27 = gunflash 1 1 1   # SPAS-12
28 = gunflash 1 1 1   # Micro Uzi
29 = gunflash 1 1 1   # MP5
30 = gunflash 1 1 1   # AK-47
31 = gunflash 1 1 1   # M4
32 = gunflash 1 1 1   # TEC-9
33 = gunflash 1 1 1   # Country rifle
34 = gunflash 1 1 1   # Sniper rifle
38 = gunflash 1 1 1   # Minigun
```
