// The settings both option menus show (frontend pages and in-game pause menu): their names, the
// text of their values, and changing them (stored in the registry, applied at once where possible).
#pragma once

#include "types.hpp"

namespace PortSettings
{
enum Id
{
    kSfxVolume,
    kMusicVolume,
    k3dSound,
    kTextSpeed,
    kLanguage,
    kFullScreen,
    kBrightness,
    kLighting,
    kExplodingScores,
    kFrameLimit,
    kTrueColour,
    kBloom,
    kPerPixelLighting,
    kHeadlights,
    kVsync,
    kDisplayMode,
    kZoom,
    kHudScale,
    kSafeArea,
    kLightEffects,
    kTextureFilter,
    kAntiAliasing,
    kShadows,
    kPreset,
    kDayLength,
    kStartTime,
    kClock,
    kControls,
    kAimCamera,
    kStrafeAnimation,
    kVibration,
    kBlood,
    kUpdateCheck,
    kShowFps,
    kAutosave,
    kRetry,
    kKfRespawn,
    kInfiniteLives,
    kAmbientOcclusion,
    kFireEffects,
    kCrosshair,
    kMinimap,
    kMinimapOnly,
    kMinimapSkin,
    kCarCamera,
    kCarZoom,
    kTouchControls,
    kTouchSize,
    kTouchOpacity,
    kAspectRatio,
    kDriving,
    kGodMode,
    kAllWeapons,
    kPedDensity,
    kTrafficDensity,
    kProfiler,
    kMulticore,
    kFrenzyTime,
    kFrenzyTargets,
    kBloodEffects,
    kGunEffects,
    // CHEATS: the original's cheat codes (Frontend::HandleCheatCode) as settings, for a single player game but a replay
    // (cheats.hpp).
    kKeepWeapons,
    kEndlessAmmo,
    kDoubleDamage,
    kInvisibility,
    kJailCard,
    kFreeShopping,
    kOpenCities,
    kOnlyElvis,
    kMuggers,
    kNakedPeds,
    kMiniCars,
    // MONEY AND RESPECT: the player's in game, changed at once.
    kMoney,
    kLives,
    kMultiplier,
    kWanted,
    kRespect1,
    kRespect2,
    kRespect3,
    // DISPLAY's MAIN MENU: the frontend's screens across the whole frame with the port's pictures (frontend_art.cpp), or the
    // original's 4:3.
    kMainMenu,
    // DISPLAY's PAUSE MENU: over the game with the map, PROGRESS and tabs (pause_modern.cpp), or the list of before.
    kPauseMenu,
    kCount,
    // Group titles in the pages' lists: the settings after one, up to the next, are under it.
    kSavesGroup,
    kDifficultyGroup,
    kTimeOfDayGroup,
    kLightingGroup,
    kImageGroup,
    kScreenGroup,
    kViewGroup,
    kHudGroup,
    kTouchGroup,
    kPerformanceGroup,
    kPlayerGroup,
    kStreetsGroup,
    kFrenziesGroup,
    kRespectGroup,
    kGroupsEnd,
};

// The settings of each options page, in their order, with their group titles.
extern const Id kGameSettings[];
extern const s32 kNumGameSettings;
extern const Id kGraphicsSettings[];
extern const s32 kNumGraphicsSettings;
extern const Id kDisplaySettings[];
extern const s32 kNumDisplaySettings;
extern const Id kSoundSettings[];
extern const s32 kNumSoundSettings;
extern const Id kCheatsSettings[];
extern const s32 kNumCheatsSettings;
extern const Id kMoneySettings[];
extern const s32 kNumMoneySettings;

// The page lists it: CHECK FOR UPDATES and MAIN MENU only out of a game, OPEN ALL CITIES only in the main menu, MONEY AND RESPECT's
// only in a game but a replay, a gang's RESPECT for the level's gangs.
bool Shown(Id id);
// A gang's RESPECT is named after the gang, as the game's job briefs write it: false for the others.
bool GangName(Id id, wchar_t* pOut, s32 size);

// The port's menu texts in the language of the loaded text table, from their English text.
const wchar_t* Translate(const wchar_t* pEnglish);

// data\<code>.gxt is there: the 2004 freeware has only English and Spanish. Russian also needs Buka's styles with its fonts.
bool LanguageInstalled(char code);
// The style file to load for a style's path: in Russian, Buka's of the same name in data\ru\ if it is there.
const char* StylePath(const char* pPath);
// The frontend's small red and white font for the menus' group titles, or the white one where it lacks the Russian letters.
s16 TitleFont();

bool IsGroup(Id id);
// In English, as the key to Translate; a group's title.
const wchar_t* Name(Id id);
void Value(Id id, wchar_t* pOut);
// The numeric settings, shown as sliders: false for the others.
bool Range(Id id, s32* pMin, s32* pMax, s32* pValue);
// The setting another one only works with, kCount if none.
Id Requirement(Id id);
// False while the setting's requirement is off: the menu shows it greyed and doesn't change it, and its
// stored value is kept.
bool Enabled(Id id);
// Changing the language reloads the text table and lays the frontend's or the HUD's texts out again.
void Change(Id id, s32 delta);

// Car headlight beams, and the other added lights (lights.hpp), with the dusk and pixel lighting.
bool Headlights();
bool LightEffects();
// AMBIENT OCCLUSION (ambient_occlusion.hpp).
bool AmbientOcclusion();
// FIRE EFFECTS: HEAT HAZE (heat_haze.hpp), smoke and embers (fire_smoke.hpp).
bool FireEffects();
// BLOOD EFFECTS: blood on cars, bloody tyre tracks and footprints, bullet stains (blood_effects.hpp).
bool BloodEffects();
// GUN EFFECTS: spent casings and the smoke of a gun after a long burst (gun_fx.hpp).
bool GunEffects();

// LIGHTING's DAY-NIGHT CYCLE (day_night.hpp), its CYCLE LENGTH in minutes and its START TIME, the hour a
// level starts at.
bool DayNightCycle();
s32 DayLength();
s32 StartTime();
// CLOCK: the cycle's hour on the HUD.
bool Clock();

// HUD SCALE: 1 for the original's size.
f32 HudScale();

// MINIMAP: a map of the streets around the player in a corner of the HUD (minimap.hpp).
bool Minimap();
// MINIMAP ONLY: with MINIMAP, the game's arrows round the player hidden, phones and targets on the minimap alone.
bool MinimapOnly();
// MINIMAP STYLE: the minimap's skin, an index of PortMinimap's kSkins (0 the police scanner, 1 the round radar).
s32 MinimapSkin();

// CONTROLS: TWIN STICK moves and aims apart on foot (twin_stick.hpp).
bool TwinStick();
// AIM CAMERA: with TWIN STICK, the view leads along the aim.
bool AimCamera();
// STRAFE ANIMATION: with TWIN STICK, the legs follow the walk rather than the aim.
bool StrafeAnimation();
// DRIVING (the Vita, which has no triggers): a vehicle's accelerator and brake on 0 the left stick's up and down, 1 R and
// L, 2 Cross and Square (compat/src/pad.cpp).
s32 Driving();
bool Crosshair();
// VIBRATION: the gamepad shakes as the player is hit, in explosions and in crashes (rumble.hpp).
bool Vibration();

// CHECK FOR UPDATES: the start menu shows a newer release (options_menu.hpp).
bool UpdateCheck();

// SHOW FPS: the frames drawn per second in a corner of the HUD (frame_loop.hpp).
bool ShowFps();
// MAIN MENU on NEW: the frontend across the whole frame with the port's pictures (frontend_art.cpp).
bool NewMainMenu();
// PAUSE MENU on MODERN: the pause menu over the game with the map, PROGRESS and tabs (pause_modern.cpp).
bool ModernPauseMenu();

// AUTOSAVE: a save after each job and on quitting, beside the church's (autosave.hpp).
bool Autosave();

// RETRY JOBS: a checkpoint before each job and kill frenzy, to go back to after a failure (retry.hpp).
bool Retry();

// FRENZY RESPAWN: a failed kill frenzy comes back on the map (retry.hpp).
bool KfRespawn();

// INFINITE LIVES: dying costs no life, so no GAME OVER, through the game's do_infinite_lives debug flag.
bool InfiniteLives();
// The flag from the setting or the registry's debug setting, from the latter alone for an attract demo.
void ApplyInfiniteLives(bool demo);

// CHEATS (cheats.hpp), for a single player game but a replay: GOD MODE, the player hurt by nothing; ALL WEAPONS, every
// weapon with its ammo kept full; PEDESTRIANS and TRAFFIC, how many times the original's walk and drive about for as much
// of the streets (net_hooks.hpp: PortPedScale, PortTrafficLimit), in quarters: kMinDensity X1 to kMaxDensity X2. A value
// of the X1 to X8 these were before reads as X1 to X2.
const s32 kMinDensity = 4;
const s32 kMaxDensity = 8;
bool GodMode();
bool AllWeapons();
// The original's cheats (Frontend::HandleCheatCode): KEEP WEAPONS ARSESTAR, ENDLESS AMMO VOLTFEST and FLAMEON (1 the
// electrogun, 2 the flamethrower, 3 both), DOUBLE DAMAGE SCHURULZ, INVISIBILITY HUNSRUS, NO LOSS IF BUSTED the unlimited jail
// card, FREE CAR SHOPS EATSOUP, ONLY ELVISES LASVEGAS, MUGGERS EVERYWHERE BUCKFAST, NAKED PEDS NEKKID, MINI CARS FISHFLAP.
bool KeepWeapons();
s32 EndlessAmmo();
bool DoubleDamage();
bool Invisibility();
bool JailCard();
bool FreeShopping();
bool OnlyElvis();
bool Muggers();
bool NakedPeds();
bool MiniCars();
// FRENZY TIME and FRENZY TARGETS: a kill frenzy's time, in percent of the script's (100, 150, 200, 300), and how many it
// asks for (100, 75, 50, 25), its timer and counter with them (ScriptThread.cpp: START_BASIC_KF). 100 in a network game
// or a replay.
s32 FrenzyTimePercent();
s32 FrenzyTargetPercent();
s32 PedDensity();
s32 TrafficDensity();
// PROFILER (profiler.hpp): where the frame's time goes, in the log every 5 seconds.
bool Profiler();
// MULTICORE: the map's lighting on the other cores as well (the renderer's DRAW QUEUE, gbh_api.cpp); on by default on the
// Vita, off elsewhere. Off draws as before, on the main thread alone.
bool Multicore();

// What the setting does, or its value where that is not plain, on two lines at most under the page; NULL if
// nothing. A setting with help has it for every value.
const wchar_t* Help(Id id);

// TOUCH CONTROLS (touch_controls.hpp): 0 AUTO, shown while the touch screen is the input in use, 1 ON, 2 OFF; their
// SIZE (1 the usual) and OPACITY (0 to 1).
s32 TouchControls();
f32 TouchSize();
f32 TouchOpacity();

// SAFE AREA: the part of the screen's width or height kept clear at each edge, 0 to 0.1.
f32 SafeArea();

// FRAME LIMIT: frames drawn per second, 30 the original's pacing, 0 no limit.
s32 MaxFps();

// The renderer's options from the registry, at start-up.
void ApplyRenderOptions();

// The first start's styles (welcome.hpp), both drawing a frame per screen refresh. CLASSIC: its preset, original
// lighting and controls, church saves only; ENHANCED: its preset, day-night cycle, twin stick, AUTOSAVE, RETRY JOBS,
// FRENZY RESPAWN. INFINITE LIVES off in both.
enum Style
{
    kClassicStyle,
    kEnhancedStyle,
};
void ApplyStyle(Style style);
} // namespace PortSettings
