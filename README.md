<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/reg2_logo_black.svg">
    <img src="docs/images/reg2_logo_light.svg" width="160" alt="reG2">
  </picture>
</p>

# reG2 for PS Vita

**An unofficial PS Vita port of [reG2](https://github.com/reG2-project/reG2)**, the rebuilt GTA2 (Grand Theft
Auto 2): the original 1999 game, rebuilt from its decompiled source, now running natively on the Vita.

This fork is about the Vita only. The game, its logic and reG2's extras are reG2's; what this fork adds is the
Vita build: a renderer on [vitaGL](https://github.com/Rinnegatamante/vitaGL), the Vita's controls and menus, and
the work to make it run well on the Vita's CPU and GPU.

> [!WARNING]
> **Beta, not tested yet.** The builds here are fresh and haven't been played through. Expect bugs, and expect it to
> run **below 60 fps** at times: with the camera zoomed out, at night with many lights, in big fights, and with
> PEDESTRIANS or TRAFFIC raised above X1. Performance work is ongoing.

You need your own copy of GTA2 for PC (the free 2004 release works) and a Vita that runs homebrew.

## Download

Get `reg2.vpk` from [Releases](../../releases).

## Versions

- **1.3**: fewer draw calls. The game's sprites go into a texture of their own, each in a place of its size, and
  their soft shadows are drawn from it in the same batch, where each sprite started a draw call; the draw queue's
  cache lines are each written by one core and its ring is 128 long; PROFILER splits the cars' update (AI, physics,
  the collision grid) for TRAFFIC at X8. The details are in [port/docs/vita.md](port/docs/vita.md).
- **1.2**: less for the main core. The HUD's text and icons, a draw call a glyph, share the tile atlas's draw calls;
  the cores that light the map also make its vertices ready for the batch, so the main one copies them in; PROFILER
  splits the main thread's part of a tile and counts the HUD's draw calls. The details are in
  [port/docs/vita.md](port/docs/vita.md).
- **1.1**: the map's lighting on all three cores. The tiles, sprites and shadows are lit on the Vita's other two
  cores while the main one goes on with the game, the same pixels in the same order; the main thread keeps a core of
  its own. CHEATS, MULTICORE switches it off to compare. The details are in [port/docs/vita.md](port/docs/vita.md).
- **1.0**: the first performance pass, on the main core: the lights' sums cached at the tiles' corners, the map's
  tiles in one batch state, soft shadows in their sprites' batches, smoother interpolation work, lighter fire and
  smoke, and a profiler that costs far less.

## What's in it

- **The whole game**, at the Vita's 960x544. The game logic is the original's code, at its original 30 steps a
  second, with smooth frames in between.
- **CLASSIC or ENHANCED graphics.** CLASSIC is the 1999 look. ENHANCED on the Vita has soft shadows, bloom, fire and
  smoke effects, true colour, trilinear filtering, car headlights and brake lights that light the road, new lighting
  and the day and night cycle. Each one can be switched on its own.
- **A 16:9 main menu.** The frontend across the whole screen, in new pictures drawn from the original's: the
  photo at the left, the logo in the middle, the bars out to the edge. DISPLAY, MAIN MENU: ORIGINAL brings back the
  1999 menu in 4:3.
- **A new pause menu.** Over the game behind a shade: PAUSED with the district's name, the menu in a column, and
  beside it the city map open at once (with the garages by what they sell: respray, car bombs, machine guns, oil,
  mines), PROGRESS (money, jobs, frenzies, tokens, each gang's jobs and respect, the crimes so far), the mission
  messages, and SETTINGS and CHEATS under tabs. DISPLAY, PAUSE MENU: CLASSIC keeps the old list.
- **Vita controls.** Twin stick on foot (aim with the right stick, attack on R or Cross). Driving on the left stick,
  on R and L, or on Cross and Square. Every button can be rebound in OPTIONS, CONTROLS, and the menus show the Vita's
  buttons.
- **reG2's comforts.** Autosave, job retry, frenzy respawn, infinite lives, a real options menu, HUD scale.
- **CHEATS page** (OPTIONS, CHEATS): every cheat code of the original, named by what it does and switched on or
  off at any time: GOD MODE, ALL WEAPONS, KEEP WEAPONS, ENDLESS AMMO (electro gun, flamethrower or both), DOUBLE
  DAMAGE, INVISIBILITY, NO LOSS IF BUSTED, FREE CAR SHOPS, OPEN ALL CITIES (from the main menu), ONLY ELVISES,
  MUGGERS EVERYWHERE, NAKED PEDS and MINI CARS; FRENZY TIME (a kill frenzy's time X1.5 to X3) and FRENZY TARGETS
  (how many it asks for, X0.75 to X0.25). In a game, MONEY AND RESPECT sets the money, lives, multiplier, wanted
  level and each of the city's gangs' respect.
- PEDESTRIANS and TRAFFIC (as dense as the original's in however much the view holds, up to twice that) are on
  GAME; PROFILER, which writes where each frame's time goes to the log, and MULTICORE (on), the map's lighting on all
  three cores, are on GRAPHICS; CAMERA ZOOM (up to twice as wide) and SHOW FPS on DISPLAY.
- Not on the Vita: multiplayer, touch controls, per pixel lighting, ambient occlusion, anti-aliasing, heat haze.

## Install

1. A Vita with HENkaku or Ensō, and [VitaShell](https://github.com/TheOfficialFloW/VitaShell).
2. `libshacccg.suprx` in `ur0:data/`, extracted with ShaRKBR33D, as for other vitaGL ports. Without it, reG2 says so
   at start and quits.
3. GTA2's `data` folder from your PC copy in `ux0:data/reG2/data/` (`ux0:data/gta2/data/` works too): `fstyle.sty`,
   the cities' `.gmp`, `.sty` and `.scr` files, the `.gxt` texts, and `GTAudio/` for the music. Without it, reG2
   says where to copy it.
4. Install `reg2.vpk` with VitaShell.

The first start compiles the shaders, which takes a few seconds; they are kept in
`ux0:data/shader_cache/REGG00002` after that. Delete that folder if the graphics look wrong after an update.

Settings (`gta2_registry.ini`), saves (`player/`) and the log (`reG2.log`) go to `ux0:data/reG2/`.

## Performance

At the default camera the game is meant to run at 60 fps, and most of the time it does. It drops below that when
there is much more to draw than the original ever had on screen at once: the camera zoomed all the way out, a city at
night full of lights, a fight with many explosions, or crowds and traffic raised on GAME.

To help, switch on OPTIONS, GRAPHICS, PROFILER, play the scene that slows down for a minute, and attach
`ux0:data/reG2/reG2.log` to an issue. Every 5 seconds it writes where the time of a frame goes.

## Reporting bugs

Open an [issue](../../issues) with what happened, which release, and `ux0:data/reG2/reG2.log`. After a crash, also
attach the newest `ux0:data/psp2core-*.psp2dmp`.

## Building

Needs VitaSDK, clang 19 or later, CMake 3.20 and Ninja, plus SDL3 and vitaGL built with the scripts in `port/vita/`.
The steps are in [`port/docs/vita.md`](port/docs/vita.md), with how the port works.

```bash
cmake -S port/vita -B build_vita -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/port/vita/toolchain-vita-clang.cmake -DSDL3_DIR=<prefix>/lib/cmake/SDL3 -DGTA2_VITAGL_PREFIX=<prefix> -DCMAKE_BUILD_TYPE=RelWithDebInfo
```

```bash
ninja -C build_vita
```

The rest of the repository is reG2's, with its desktop, Android and web ports; see
[reG2](https://github.com/reG2-project/reG2) for those.

## Credits

- Based on reG2, https://github.com/reG2-project/reG2, by the reG2 contributors.
- reG2 is built on [gta2_re](https://github.com/CriminalRETeam/gta2_re) by the CriminalRETeam, and the credit for
  the game code goes to them: they rebuilt GTA2 (PC, version 10.5) function by function.
- [vitaGL](https://github.com/Rinnegatamante/vitaGL) and vitaShaRK by Rinnegatamante, [VitaSDK](https://vitasdk.org),
  [SDL3](https://libsdl.org).
- The Vita port's code is written with AI coding tools (Claude), directed and played on a Vita by SlowpokeVG.

## License

As reG2's: the port's own code (`port/`) and the workflows (`.github/`) are under the
[GNU AGPL 3.0 or later](port/LICENSE). If you share or host a modified version, share its source too, and keep the
"Based on reG2" attribution ([`port/NOTICE`](port/NOTICE)). The game code in `Source/` comes from gta2_re, which has
no license, and is not ours to license.

Grand Theft Auto and GTA2 are trademarks of Take-Two Interactive. Not affiliated with Rockstar Games, Take-Two or the
reG2 project. No game data included.
