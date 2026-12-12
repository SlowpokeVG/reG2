# A PS Vita port

Status: builds to a VPK (`port/vita`) and plays on a Vita at 60 frames per second.

## What it is

- The Linux build's sources (the game, `port/src`, `port/compat`, the gbh layer) with a renderer of its own,
  `port/vita/vgl_renderer.cpp`, on [vitaGL](https://github.com/Rinnegatamante/vitaGL): OpenGL ES 2 calls and
  GLSL 1.00 shaders, which vitaGL turns into GXM ones (the shaders compiled at run time by vitaShaRK).
- GLRenderer's faithful path for the original's look, and enhancements in what the Vita's GPU and vitaGL have (no
  multiple render targets, no 3D textures), each draw with the lightest program for it:
  - No PER PIXEL LIGHTING: GLRenderer's lighting with 16 lights a pixel ran at 5 frames a second at night, and a scene
    drawn wholly with one program of every effect at 27. The lights are the game's, per vertex. Each tile and quad
    looks at the lights of the map's cells it is in (`NearLights`' grid in `gbh_api.cpp`) and not at all of them: at
    night a hundred, zoomed out for a thousand tiles and more a frame, took 20 ms of a frame on the Vita's CPU. A
    corner's colour takes its divisions from tables (`gShadeNorm`, `gAmbientTab`): ~9 a corner at ~15 cycles each, for
    the tiles no light reaches as well, the same colours to the bit.
  - CAR HEADLIGHTS and brake lights (LIGHT EFFECTS' other lights per vertex) are pools of light
    (`port_DrawLampPool`): a texture of gbh_api.cpp's Beam on a quad on the ground ahead of each lamp, drawn with the
    sprites of its car's layer (`PortLights::DrawLamps`, from `MapRenderer::Draw`) as what is drawn times 1 + its light
    over the ambient light, in one pass or two. The blocks drawn after them, above the car, keep their light off.
  - BLOOM: its mask in the scene's alpha, the blend keeping it (additive draws add their brightness, the others take
    it away where they cover), then GLRenderer's downsample, blur and compose, the blur's 9 taps as 5 bilinear ones and
    every tap's coordinates from the vertex shader (the SGX fetches those ahead). Each pass draws into a target of its
    own: vitaGL gives a framebuffer one scene a frame, and a second one waits there for the GPU to finish the first.
  - FIRE EFFECTS: half the smoke's wisps, each as opaque as two over each other, and each quad cut to its frame's
    texels, for half the overdraw or less; no heat haze.
  - BLOOD EFFECTS: as everywhere, a footprint or a stain one quad (README's BLOOD EFFECTS). Measured in the Linux build,
    running a crowd over on the pavement: at most 271 quads of blood a frame (reG2's way: 977), 96 of them the
    player's car, and 0.1 to 0.23 ms of the frame. Not measured on the Vita yet: at its main thread's ~4.2
    microseconds a quad (PROFILER, 609 quads a frame in 2.58 ms of their own) that most would be about 1.1 ms a frame;
    PROFILER's `blood` part and `quads of blood` give it. With no blood born in the last 28 seconds nothing is looked at.
  - GUN EFFECTS: the smoke's puffs go through the draw queue as the sprites do (lit on the other cores, batched with
    them), the casings through the particles' path, as FIRE EFFECTS' smoke (lit on the main thread, the queue emptied
    first). Measured in the Linux build, a machine gun fired for 25 seconds: 25 to 45 puffs and up to 53 casing quads
    a frame, the whole part 0.07 to 0.09 ms of a frame, the puffs 0.7 to 0.9 microseconds each (reG2's way 0.9 to 1.1).
    Not measured on the Vita yet: at ~4.2 microseconds a quad, about 0.4 ms a frame at the most; PROFILER's
    `gun effects` part and its quads give it. Nothing is looked at with no gun fired for a while and no casing left.
  - SOFT SHADOWS: the shadow's alpha blurred over 3 x 3 bilinear taps and drawn straight into the scene (overlaps
    darken twice, as the original's).
  - TRUE COLOUR, and TRILINEAR filtering in place of anisotropic: vitaGL makes the mip levels (`glGenerateMipmap`).
  - No ambient occlusion, anti-aliasing, sharp bilinear or heat haze: the Vita's menus leave them out.
  If a shader does not compile, the log says why and the game goes without that effect.
- The batch is sent with only what the programs read of a vertex (24 bytes, not RVertex's 52): vitaGL copies a draw's
  whole stride. The frame goes to the screen without `pow` while the gamma is 1.
- The scene's shaders have no alpha test (the game asks for none) and no branch for untextured draws (a white texel
  instead): a `discard` in a program turns off the PowerVR's hidden surface removal for all its draws.
- The GPU's command rings (VDM, vertex, fragment) are twice sceGxm's defaults: when one is full the CPU waits inside
  a draw call.
- SHOW FPS adds the frame's time under the rate, in milliseconds a frame over the same half second, a short line each
  (the pause menu covers the screen's middle):
  - LOGIC: the game's steps.
  - DRAW: the rest of the CPU's work on the frame, all of the following but WAIT included.
  - GL: in the calls into vitaGL. GLMAX: the scene's longest single call over the half second (a draw call that
    waited for the GPU). POST: the bloom and the frame's last copy, in GL.
  - FIRE: fire, smoke and shot flashes (`PortFireSmoke::DrawLayer`); LAMP: the car lights (`PortLights::Submit` and
    `DrawLamps`). Their own calls into vitaGL are in GL as well.
  - WAIT: in the swap, for the GPU and the screen.
  - CALLS and BLENDS: draw calls, and changes of blending between them (vitaGL patches the fragment program again for
    each).
  The timers read the clock only while SHOW FPS is on. The column is anchored at the top as one: its lower lines
  would otherwise move with the middle of the layout and over the ones above (`PortUiTop`).
- GRAPHICS' PROFILER (`port/src/profiler.hpp`) writes to `reG2.log` every 5 seconds: each part of the step and of the
  frame (its whole time, its own, vitaGL's inside it, in ms a frame drawn), the draw calls by kind (tiles, sprites,
  soft shadows, the HUD's, the port's own) and by why each batch ended (another texture, a soft shadow after a sprite or the other way, other state, a clip), the draw calls there
  would be with the game's sprites and tiles in one texture and with the shadows in the sprites' program as well,
  vitaGL's time by kind (draws, uploads, post, the swap), the textures (all, the game's sprites and tiles) and vitaGL's
  memory left. The report is one write to the log (a line each was ~1 s of the game's every 5 seconds, below). The
  renderer's side of a tile is timed in one tile of 8 (`SampleScope`: a probe costs 1.5 microseconds, a tile's work a
  few), which splits the map's blocks and tiles into the game's walk (~1 ms zoomed out) and the renderer's work (~10
  microseconds a tile); another tile of 8 is timed in parts (`SampleSplit`): drawn at once, set up, lights, batched;
  through the draw queue (below), set up, handed to the cores and batched once lit (`SubmitPrim` timed for that tile
  when its turn comes). Its own cost was
  2 to 6 ms a frame (1300 to 3500 probes of 1.6 microseconds): the probe reads the Vita's clock directly
  (`sceKernelGetProcessTimeWide`, without SDL's 64-bit division and the double's scaling), the quads and the soft
  shadows (hundreds a frame) count their calls and what is inside them each time but read the clock once in 8
  (`PORT_PROFILE_SAMPLED`, scaled up), and vitaGL's part comes from the two clock reads the renderer makes for SHOW
  FPS's GL anyway (`PortProfile::AddGl`). The report's own time (13 to 25 ms, its write to the memory card) is left
  out of the next frame and period, and a line gives the slowest frame's parts of a millisecond or more (but the quads
  and the shadows: timed 1 in 8, one slow call would count 8 times in a single frame). The cars' update is split into
  their AI, their physics and the collision grid's buckets (`Car::PoolUpdate`, timed 1 in 8), and a line counts the
  grid's queries, the sprites looked at in them and the cells stepped over (`SpriteGrid.cpp`): with TRAFFIC at X8 the
  cars' update grew from 0.6 ms a frame with 75 cars to 5 to 7 ms with 175 (1.2's log). 1.3's log splits it: a call
  costs the same at any count (the AI 16 to 20 microseconds, the physics 19 to 23, a grid call 2.3 to 2.5, two a car a
  step), and what grows is how many cars have a physics object, the only ones whose AI and physics run: 21 of 92 a
  step, then 49 of 120, then 68 of 135. The grid looks at 0.9 sprites a query.
  For the GPU, which has no clock of its own here: a line counts the frames past 17.5 ms, and of them those whose own
  work was 15 ms or less, held in the flip by the GPU or the screen (`kLateNs`, `kHeldNs`); another the pixels a frame
  the draws cover by kind (the batch's triangles clipped to the screen, `CoveredPixels`, overdraw counted each time; the
  lamp pools and FIRE EFFECTS' smoke are kinds of their own) and the bloom's passes with the last copy. The count ran
  for every triangle inside vitaGL's draw timer until log17, with newlib's `fminf`/`fmaxf` calls (two `__fpclassifyf`
  each) and a software divide for clipped corners: vitaGL's draws there were 0.47 microseconds a vertex plus 6 a draw
  call, to 0.06 ms over every 5 s period, where vitaGL's own work on our interleaved vertices is one copy of 24 bytes a
  vertex. It is now plain compares, 1 frame in 8 scaled up, timed on its own in that line. In 1.3's log the
  enhanced graphics, zoomed in and with the electro gun on a crowd at night, gave 45.6 to 60 fps in a 5 s period, and
  the slowest frames had 5.6 to 9 ms of drawing and 17 to 21 ms in the flip: the classic graphics' slowest frames had
  none in the flip. The next log (x8 people, the electro gun at night, the pixels not yet clipped to the screen) went
  from 60 fps at 1.9 million pixels a frame to 34 to 36 fps at 4.1 to 4.9 million, the lamp pools 1.7 to 2 million of
  them (counted with the parts off the screen), with 14 to 18.6 ms of the main thread's own work a frame. FIRE EFFECTS'
  part is split into the shots' flashes, the smoke's update and its draws (each corner lit on the CPU).
- **Uploads.** A texture with mips first has its transparent texels filled from their visible neighbours (`Dilate`),
  which skips the ones with none near (most of a sprite's slot): the cars' sprites with their damage or lights are
  uploaded each time one is made again. The original keeps 48 of them, 16 for sprites taller than 64 texels (the
  cars): with more such cars in view than that, some were made again each frame, ~2 ms an upload, a hundred ms a frame
  zoomed out in a fight. The port keeps 256 (`Source/Pool.hpp`), up to ~8 MB of textures.
- **Rolling digits.** The HUD's counters (the score, the clock) point a digit's texture at another row of the digits'
  strip at each step of a roll, and each step was a conversion and an upload with mips; vitaGL copies a texture the
  frames in flight draw to new memory before writing it: 1 to 1.5 uploads a frame with the score rolling, 0.6 to 1 ms.
  A texture pointed at other pixels than at its last conversion is converted once per place, size, palette and variant
  and kept (`MOVED TEXTURES` in `gbh_api.cpp`, at most 512, all given up when the textures are converted again or a
  palette is freed); PROFILER counts those converted and those taken as converted before. On Linux the clock's and the
  score's digits are converted 78 times in the first 5 s and none after.
- **Lamp pools.** A pool is drawn as the octagon round its texture's lit texels and the ones filtering reaches (8 lines
  45 degrees apart touching them, `MakeLampTexture`): 75.6% of its quad, no lit pixel left out. Lamps are kept within 2
  blocks of the map's view (a pool reaches 1.8 from its lamp), not the lights' 6, and a pool with none of it on the
  screen is not drawn. 1.3's log at x8 people had the enhanced look held by the GPU on 11.5% of its frames zoomed in,
  the pools 229 thousand pixels a frame on average and 518 at most. A car's two headlights are one pool at their middle
  (`port_LampShape`): both beams summed and capped at `kSpotCap` as the per pixel lighting adds them (two pools
  multiplied where they overlapped), over a quad as much wider as half their distance apart. The traffic's headlights
  are 10 to 30 of a sprite's 64 pixels a block apart, side by side: 4 shapes 6 pixels apart from 12, each its own
  texture and octagon. A pair fills 56% to 64% of two pools; on Linux, with the lamp blend put in for the test, the
  pools' parts of a night frame came out 34.4 and 31.3 bright with pairs, 34.5 and 31.4 with two pools. The brake
  lights stay a pool each: 0.4 blocks apart at 0.8 wide, they hardly overlap.
- **Camera zoom.** The Vita's CAMERA ZOOM goes out to -6 (twice as wide), not -12: in 1.3's log with x8 people the
  original's look held 58 fps at -6 (the map 6.3 ms a frame, 450 tiles of 1660 places looked at), and the enhanced one
  52, held by the CPU there (16.5 ms of its own a frame) and by the GPU zoomed in. Each step shows 1.27 times as much:
  -8 would be some 2650 places and another 1.8 ms of tiles alone.
- **Texture memory.** The game registers every sprite in every remap (~20 thousand) and each is uploaded at its first
  draw: 35 MB after six minutes of a fight zoomed out, and growing. Under 16 MB of vitaGL's video memory left, the
  oldest half of those not drawn for 600 frames are freed every 64 frames and converted again if drawn again
  (`EvictTextures` in `gbh_api.cpp`; PROFILER counts them).
- **Tile atlas.** The game's tiles (64 texels square, 1024 of them, each its own texture) were a draw call each: zoomed
  out 800 to 1000 a frame, 6 to 8 ms of vitaGL's draws. VGLRenderer puts them in one 2048 texture, 784 cells of a tile
  with its edge texels repeated 4 times around it (as CLAMP_TO_EDGE), and a tile's UVs move to its cell as it is
  batched, so a layer's tiles break their batch only where the state changes or a sprite comes between. The texels and
  the mip levels (2x2 averages, a tile's own to the texel down to level 2, past the furthest zoom's) are written into
  the texture's memory directly: vitaGL's `glTexSubImage2D` copies a whole texture the frames in flight may still read,
  16 MB here. A tile freed waits 8 frames before its cell is taken again; with the atlas full a tile gets a texture of
  its own as before. A tile is one by `RenderVerts`' draw kind at its first upload (`SetDrawKind` before `Resolve`).
  PROFILER's textures line counts the tiles in it.
- **HUD copies.** The HUD's text is a sprite a glyph, each its own texture, so each glyph was a draw call of its own,
  and so were the icons: 100 and more a frame with SHOW FPS's lines. While the HUD draws (`PortHudScope` around
  `Hud::DrawGui`, `port/src/draw_queue.hpp`) its quads are their own kind (`kDrawHud`), and a square sprite of 8 to
  64 texels it uploads first is copied into the tile atlas as well (`UpdateHudCopy` in `vgl_renderer.cpp`): its
  texture's level 0 with its edge texels once around it, in a cell shared by sprites of its size (49 of 8 texels, 16 of
  16, 4 of 32, one of 64), up to 64 of the atlas's cells. A HUD sprite drawn without filtering (the game's text, its
  icons, and all with PIXELATED) is drawn from its copy, into the atlas's batch: a string, often the whole HUD, one
  draw call. Drawn filtered, as a shadow or with UVs more than half a texel past its edges, it is its texture as
  before. With the nearest texel the copy gives the texture's own texel (a host test of the renderer over a vitaGL of
  host memory read thousands of points both ways). An upload with other texels (the score's rolling digits, a few
  times a frame) puts the copy at a new place; the old one is taken again after 8 frames, as a tile's cell. PROFILER's
  draw calls line has `the HUD's`, its textures line the HUD's sprites in the atlas and their cells.
- **Sprite atlas.** With the tiles in one texture, the game's sprites were still a texture each, and each new one
  started a draw call (its soft shadow with it): 148 to 286 draw calls a frame in 1.2's busiest scenes, 130 to 270 of
  them ended by another texture, where PROFILER's forecast with one texture for the game's and the shadows with
  their sprites gave 16 to 20 (that forecast takes the tiles' atlas and this one as one texture: each change from
  one to the other is a draw call more). VGLRenderer puts them in a second 2048 texture of their own (`UploadSprite` in
  `vgl_renderer.cpp`), made at the first one with its mip levels (21 MB): 196 blocks of 144 texels, each block of one
  size, 81 sprites of 8 texels (each in 16, its edge texels repeated 4 times around it), 36 of 16 (in 24), 9 of 32
  (in 48), 4 of 64 (in 72) or one of 128 (in 144). Every place starts at a multiple of 8 texels, so its mip levels
  down to 3 are its own to the texel; below that, the level's texels wholly inside the place are averages of its
  level 3, the others transparent. A sprite with a place has no texture of its own; its UVs move to the place as it
  is batched, as a tile's. The game's sprites are gbh_api's own conversions (`SetGameTexture` around them), square,
  8 to 128 texels and with mips, first uploaded while sprites or soft shadows draw. An upload of the same texels keeps
  the place; of others, a new place, the old one taken again after 8 frames. The atlas full: a sprite not drawn for
  30 frames gives way (gbh_api converts and uploads it again at its next draw, `TextureLost`), else a block of
  another size none of whose sprites drew for that long changes size, else the sprite gets a texture of its own, and
  every 64 frames as many of those as there is room for move in. A sprite drawn with its UVs more than 3 texels past
  its edges gets a texture of its own from its next upload. A soft shadow of a sprite in the atlas carries where its
  copy starts in its UVs' whole part (in steps of 4 texels), its own UVs in the rest (1.5 along) and its size in the
  vertex green: `kShadowFS` takes its taps inside the copy as inside a texture of its own (`uTexSize.z` 1 for the
  atlas, 0 the same arithmetic as before). The renderer's host test read every copy under all four filters (0 texels
  differ), compared the shadows' taps with their own textures' (within 0.007 of the alpha) and drew 100 sprites with
  their shadows in one draw call. PROFILER's `the sprite atlas` line counts the sprites in it, the blocks by size,
  what a frame writes and evicts, and the sprites with a texture of their own for want of room or for UVs past
  their edges.
- **Minimap.** `fmaxf` and `fminf` are calls into newlib on the Cortex-A9 (no single instruction for them without
  finite math), and the minimap's pictures met them millions of times: the scanner's lit map (`BuildScreen`, a
  million texels) took 7.8 s of every level's load. `minimap_internal.hpp` has `MaxF`, `MinF`, `Clamp01` and `Rgba`
  inline; `BuildScreen` raises to the 28th by squaring and shades its rows on the three cores (`PortWorkers`,
  below), each texel the same as on one. Each frame the lens's mesh is kept while the hole and the lens stay, the pulse and the scanlines are one
  draw each, the threats' lamps draw a layer at a time (glows, trails, then the beads' rims, bodies and shines) and
  `DrawXyuv` clears only the vertices it fills. PROFILER's `minimap` part is under `hud`.
- **Light cache.** Lit on the CPU, each tile's corner summed the lights near it: a corner of the ground is that of four
  tiles, the walls and roofs share their edges, so most sums were made several times. `CachedLightSum`
  (`gbh_api.cpp`) keeps them by the corner's world position for the lights' list they were made with (`gLightsGen`),
  4096 entries, two places for each position. Exact: the lights `NearLights` leaves out of a tile reach none of its
  corners, so a corner's sum is of the same lights in the same order whichever tile asks, to the bit (a host test of
  half a million corners: none differ). PROFILER's lights line counts the corners lit and those from the cache. The
  headlights' `Beam` had three `expf` calls: the cone's two are one, and `ExpNeg` is a polynomial with the power of
  2 put in the exponent's bits (within a part in a hundred thousand), none behind the lamp.
- **One state for the tiles.** The map mixes opaque tiles (no blending) and see-through ones (alpha blended), and
  each change of blending ended the atlas's batch: 250 draw calls a frame zoomed out. On the Vita an opaque tile is
  drawn alpha blended with its texture's alpha and its corners' all 1 (`kOneTileState`: the opaque palettes' index 0
  gets alpha 255 too): the texel times 1 plus what was under times 0, the same colours, and the bloom's mask taken away
  where it covers as an opaque draw does.
- **The quads into the batch.** `IRenderer::DrawPolygon` takes a tile's or a quad's three or four corners; the Vita's
  writes them into the batch as two triangles, where `RenderVerts` made six 52-byte vertices for `DrawTriangles` to
  copy again. `AddHeat` still gets the triangles, when a flame is hot.
- **Shadows with their sprites.** A soft shadow is drawn from its sprite's texture right before it, with the shadow's
  program: two batch breaks for each. The shadow's program (`kShadowFS`) now also draws the sprite as `kSceneFS` does,
  telling the two apart by the shadow's UVs moved 4 along (`kShadowU`), so a shadow joins the batch of its alpha
  blended sprite: one draw call where there were three. The same order, the same pixels. A shadow of a sprite in the
  SPRITE ATLAS (above) is drawn from the atlas, in the batch of every sprite there.
- **Interpolation.** Each frame moved the sprites to their drawn places by a walk of the sprite pool's 6144 slots
  (twice, and once a step for their places), of which 1500 or so are in use, and cleared two tables of the slots.
  `PortInterp` keeps the sprites in use as bits, each set as a sprite is taken from the pool
  (`gPortSpriteAllocatedHook` in `Sprite::PoolAllocate`), cleared once it is seen free; after the network's rollback
  and every 128 steps it looks at them all again. Only the slots it marked are cleared.
- **Map columns.** The map is drawn in 7 layers, and each looked at every place of its range: 6320 to 6396 places a
  frame at CAMERA ZOOM -12, a block in at most 1907 of them (1.3's log), each through `GetBlockClamped`'s three
  dependent reads (the base, the column, the block). `MapRenderer::Draw` now reads the view's columns once a frame, at
  the lowest layer, the widest (`PortColumns` in `MapRenderer.cpp`), and puts only the places with a block at a layer
  in its draw list: `RenderBlockAt` did nothing for the others but set `spBlock`, which only the block being drawn
  reads, and the blocks left keep their order. Checked against the old walk in the Linux build (every layer of every
  frame, the blocks in order and their pointers) over 14 thousand layers at zooms -12, 0 and 5: no difference. On x86
  the walk took 18% fewer samples a frame (perf, 0.58 to 0.47); the Vita's own gain is for its log to say. PROFILER's
  tiles line ends with the game's own time in them: blocks and tiles' own less the renderer's side and the clock reads
  made inside them (the renderer's 1 in 8 and vitaGL's), which the figure taken by subtraction before held.
- **Fire and smoke.** Each wisp looked at every fire for the glow from below, a square root and a division each: now
  only those within reach and brighter than what it has. The wisps' four `powf` calls are a polynomial `Pow01` (a few
  parts in a hundred thousand), the noise's `floorf` a cast.
- **Cores.** `PortWorkers` (`port/src/workers.cpp`) is the work split over the Vita's three cores for the game: two
  worker threads kept for the whole run, each pinned to its core (1 and 2) with
  `sceKernelChangeThreadCpuAffinityMask`, and the main thread pinned to core 0 as they start, so that it never shares
  a worker's core. A job (`Run`) is split in parts, the caller doing the first. Or the workers pull
  (`StartPulling`): each takes what there is in a loop, spins on for 1 ms once there is none, then sleeps on its
  semaphore until `Wake`. SDL's threads start with the creating thread's cores (affinity 0), which may well be one.
  The log says what the workers got (`workers:` with each one's cores and the main thread's), and the minimap's lit
  map (`BuildScreen`, its first user) logs each part's time and the core it ran on (`minimap screen:`).
- **Draw queue (MULTICORE).** Lighting the tiles' and sprites' corners on the CPU was most of the map's draw at night
  and zoomed out, all of it on core 0. Between `port_DrawQueueOpen` and `port_DrawQueueClose`
  (`port/src/draw_queue.hpp`, around `MapRenderer::Draw`'s layers) `RenderVerts` splits a tile, a quad or a soft
  shadow in three: its setup on the main thread as before (the culling, the texture's upload, the state, the tables
  the lighting reads), its lighting and the renderer's corners (`LightCorners`, `MakeCorners`) on any of the three
  cores, and its draw (`SubmitPrim`) back on the main thread, in the game's order. A ring of 128: the main thread
  fills a place and goes on with the game's next draw, the workers take the waiting ones in turn (and the main thread
  too when the ring is full or it would wait), and the lit ones go to the renderer as they come, two places behind
  the newest (`kSubmitLag`: one handed over just before is seldom lit yet, and a look at it takes its cache line from
  the core lighting it). A place's cache lines are each written by one core: the primitive by the main thread (4
  lines with its corners' world positions, 12 bytes each, 3 without), read by the core that lights it; then the lit
  output and its `mDone` by that core (3 lines for a packed polygon), read by the main thread. In 1.2 the core wrote
  the lit colours into the corners and the output shared a line with the primitive's fields, and the ring of 1024
  (~590 KB, about a frame's primitives) came round to a place after its lines had left the caches; 1.2's log gave
  0.8 to 0.9 microseconds a tile to hand it over and 0.7 to 0.8 to batch it, on the main thread. The queue is emptied
  (`SyncDeferred`) before anything the waiting ones would come after or that changes what they read: a draw that
  isn't queued (the port's own, the blits, per pixel lighting), an upload, a texture freed, the lights' list, the
  ambient light, the occlusion, the scene's end. Each core lights with its own copy of what the lighting writes
  (`LightCtx`: the near lights, a LIGHT CACHE of its own, the counts); the lit colours go to its output alone
  (`CornerLight`), not to the game's corners (the game reads none back; drawn at once, they still do). The same colours, order and draw calls as on one core: a host test drew scenes
  of thousands of tiles, sprites, shadows and lights both ways and compared every call into the renderer to the byte,
  under ThreadSanitizer and AddressSanitizer as well. GRAPHICS' MULTICORE (on by default) turns it off from the next
  frame, to compare. PROFILER's `the draw queue` line gives the primitives lit a frame, each core's share, their time
  each (timed 1 in 8) and the main thread's wait for the cores; the tiles' line splits the main thread's part of a
  queued tile (set up, handed to the cores, batched once lit).
- **Packed on the cores.** The core that lights a primitive also makes its vertices as the batch takes them
  (`IRenderer::PackPolygon`: the texture and state it goes into the batch with, the atlas's UVs, the 24-byte vertices,
  the quad's six), and the main thread copies them into the batch (`DrawPacked`), where it made them from the 52-byte
  corners itself. Both go through the same `KeyOf` and `PackCorners` (`vgl_renderer.cpp`), which read only the
  textures' places and the options, never changed while the queue holds primitives. A hot flame's (`AddHeat` gets its
  corners) is drawn as before. The same draw calls to the byte: the renderer's host test drew thousands of polygons of
  every state, texture and filter both ways and compared every `glDrawArrays`.
- The game draws at the screen's 960x544; the frontend's 640x480 is letterboxed.
- **Loading.** newlib's stdio buffers 1 KB and reads a large `fread` through it, a call to the memory card for each
  1 KB: the files the game opens get 64 KB (`port_fopen`, `compat/src/crt.cpp`). RETRY and the pause menu's LOAD
  GAME start the level without the frontend in between (`PortOptionsMenu::BootWithoutFrontend`): its 25 pictures,
  its sounds, and its music's fade out (a step of volume a frame) took most of a retry. The log times each loading:
  a line `Loading, seconds:` with the time of each part, from `old game` to `start`, or `frontend` alone
  (`PortRetry::LoadLap`).
- The Vita's buttons are SDL's gamepad (the port's pad bindings). No touch: both panels are off
  (`SDL_HINT_VITA_ENABLE_FRONT_TOUCH` and `_BACK_TOUCH`), as the front screen would be the mouse, which aims and fires.
  It has no triggers for a vehicle's accelerator and brake: CONTROLS' DRIVING puts them on the left stick's up and
  down (the default), on R and L, or on Cross and Square (attack then on R, the horn on L).
- TWIN STICK on foot: with ATTACK on Cross (the default) R attacks and Cross takes R's control (NEXT WEAPON), so the
  right thumb stays on the aiming stick; R2, where there is one (a PS TV's pad), attacks as well. Attacking without
  the aiming stick keeps the player's facing. Out of a vehicle with DRIVING's R still held, R waits for its release.
- The menus show the Vita's buttons (`port/resources/prompts_atlas.py` draws L, R, SELECT and START from the
  PlayStation's pictures) and only the button bindings, without the PC's keyboard, window, VSYNC, SAFE AREA and 3D
  SOUND settings.
- No network play: the netcode builds without `GTA2_NET_PLAY`, as on the web, and the main menu has no MULTIPLAYER line
  (the original's three options) nor its page; the PEDESTRIANS and TRAFFIC help leaves out the network game.

## What the Vita needs

1. HENkaku or Ensō, and VitaShell to install `reg2.vpk`.
2. `libshacccg.suprx` in `ur0:data/` (extracted with ShaRKBR33D, as for other vitaGL ports). Without it reG2 says
   so at start and quits.
3. The PC version's `data` folder in `ux0:data/reG2/data/` (`ux0:data/gta2/data/` works too): `fstyle.sty`, the
   cities' `.gmp`, `.sty` and `.scr` files, the `.gxt` texts, `GTAudio/` for the music. A PC install has it, or the
   folder the desktop port's setup fills (`port/README.md`). Without it reG2 says where to copy it.
4. For Russian, Buka's `r.gxt` in that `data/` and its styles in `data/ru/` (`port/README.md`, the paragraph on
   Russian).

The settings (`gta2_registry.ini`), saves (`player/`) and logs go to the same folder: `reG2.log` (every log line
as it comes) and `stderr.txt`. SDL's own copy of the log, `ux0:data/SDL_Log.txt`, is written only when `reG2.log`
can't be: it opens the file, adds the line and closes it again, 10 to 30 ms a line on the memory card. A crash leaves a core dump in `ux0:data/` (`psp2core-*.psp2dmp`): `port/vita/parse_core.py <dump>
build_vita/gta2` shows the crashed thread's registers and the code addresses on its stack, by function and line
(the ELF of the same build).

## Building

Needs VitaSDK (built with 2026.08), clang 19 or later (the port uses `#embed`), CMake 3.20 and Ninja.

SDL3 (3.4) built with int-sized enums, once (see ABI below):

```bash
port/vita/build_sdl3.sh <SDL3 source folder> <prefix>
```

vitaGL from its source (commit `a226645` or later), once:

```bash
port/vita/build_vitagl.sh <vitaGL source folder> <prefix>
```

VitaSDK's vitaGL package (mid-November 2026) predates vitaGL's fixes of its garbage collector (25 and 26 November):
its thread moved the lists of what to free while the game's thread added to them, so some memory was freed twice and
the GPU heap broke. A retry, which frees every texture at once, crashed on it, often after a long load (the package's
allocator slept a second at a time waiting for memory). CMake refuses to build without it.
The script builds it without its splash screen (`NO_SPLASHSCREEN`) and with its shader cache (`HAVE_SHADER_CACHE`):
the renderer's shaders compiled at the first start, seconds of it, are kept in `ux0:data/shader_cache/REGG00002`
and read from there after. Delete that folder if a shader misbehaves after an update.

Then the game:

```bash
cmake -S port/vita -B build_vita -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/port/vita/toolchain-vita-clang.cmake -DSDL3_DIR=<prefix>/lib/cmake/SDL3 -DGTA2_VITAGL_PREFIX=<prefix> -DCMAKE_BUILD_TYPE=RelWithDebInfo
```

```bash
ninja -C build_vita
```

It makes `build_vita/eboot.bin` and `build_vita/reg2.vpk` (title id `REGG00002`). The toolchain file picks the
newest `clang++-<version>` it finds; `-DGTA2_VITA_CLANG_SUFFIX=-20` picks one. `port/vita/make_livearea.py` makes
the LiveArea images in `port/vita/sce_sys` from `port/resources/reg2_512.png`.

`port/vita/ci.sh <work folder>` does all of it from nothing: it downloads VitaSDK, SDL3 and vitaGL at pinned
versions (the archives checked against their SHA-256), builds them, then the game, into `<work folder>/build`.

## Releases

`.github/workflows/vita.yml` runs `ci.sh` on GitHub. A push to `main` or a `claude/` branch builds `reg2.vpk` and
keeps it, with the ELF, as the run's artifact (Actions, the run, Artifacts). A tag `vita-v<x.y.z>` builds that
version and makes its release with the VPK and the ELF zipped, its text `port/vita/release_notes.md`. A tag with a
suffix, such as `vita-v1.1.0-beta1`, makes a prerelease. The VPK's own version is the tag's first two numbers.

```bash
git tag -a vita-v1.1.0-beta1 -m "reG2 for PS Vita 1.1.0-beta1"
```

```bash
git push origin vita-v1.1.0-beta1
```

## Notes

- **Compilers.** clang compiles (the game needs its MSVC extensions, `-fms-extensions`), VitaSDK's GCC links
  (newlib, libstdc++, the system's stubs), with `-q` for `vita-elf-create`.
- **ABI.** VitaSDK's GCC makes enums as small as their values and `wchar_t` 4 bytes; the game needs int-sized enums
  (its structures keep the original's layout) and a 2-byte `wchar_t` (`-fshort-wchar`). SDL3 shares structures with
  the game, so it is rebuilt with `-fno-short-enums` (`build_sdl3.sh`; VitaSDK's toolchain file ignores `CFLAGS`).
  What stays built with small enums shares none: libstdc++'s enums in its structures are int-sized on purpose,
  vitaGL takes its arguments by value, and the system's structures have 4-byte enums either way (each enum has a
  `0xFFFFFFFF` value). The game's wide strings never reach newlib (`compat/src/wstr.cpp`). The linker's enum and
  `wchar_t` size warnings are off for that reason.
- **Alignment.** `-mno-unaligned-access`: the game reads packed structures through casts, and LDRD/STRD/LDM fault on
  unaligned addresses.
- **Memory.** newlib's heap is 192 MB (`platform_vita.cpp`); vitaGL's pools take what is left but 16 MB for the
  system (`vglInitExtended`, `vgl_context.cpp`). The free memory before and after is in the log.
- **Stack.** The main thread runs the game on 4 MB: WinMain's frame alone is 776 KB (clang inlines `test.cpp`'s test
  functions and their objects into it). `vita-elf-create` takes the size from the `sceUserMainThreadStackSize`
  symbol, which nothing references: the link keeps it with `--undefined`, else `--gc-sections` drops it and the
  thread gets the default 256 KB (the first run's crash, a stack overflow in WinMain).
- **Room for the SCE data.** `vita-elf-create` puts its module data (4.7 KB) right after the code, where the data
  segment starts at the next 64 KB: with the code ending 496 bytes short of it, it failed (`segment 1 overlaps`).
  `sce_room.ld` (`-T`, inserted after the code's notes) adds 8 KB there whatever the code's size; the data segment
  starts at a higher address and the file is no bigger.
- **Clocks.** 444 MHz CPU, 222 MHz bus and GPU, 166 MHz GPU crossbar, as most Vita ports.
- **Shaders.** vitaGL turns GLSL into Cg with macros: no names `s`, `t`, `st` or `ts` (the texture coordinates'
  letters), no global variables but uniforms and varyings (Cg makes them uniforms), no `out` parameters, no names of
  Cg's functions (`lit`). `glslangValidator` checks them as GLSL ES 1.00, not as Cg.
- **vitaGL.** `vglInitExtended` returns whether it fell back to a smaller screen size, not whether it started. It
  compiles GLSL in `glLinkProgram` (its default `VGL_MODE_POSTPONED`), where a shader that failed still "compiled"
  and its program "linked": the renderer asks again outside that mode, and logs the compiler's messages.
- **Message boxes.** SDL's Vita message box sets GXM up for the system's dialog and takes it down after: fine before
  vitaGL starts, a crash after it (its display buffers on vitaGL's display queue). The link wraps
  `SDL_ShowSimpleMessageBox` (`--wrap`): once vitaGL runs, `vgl_context.cpp` shows the dialog over vitaGL's swaps.
- **Frame pacing.** VSYNC on: `vglSwapBuffers` waits for the 59.94 Hz refresh, and the frame loop paces by it
  (`port_SwapRefreshNs`).
- **What newlib lacks.** `fnmatch` (Win32 masks: `*` and `?`) and `alarm` (no signal reaches an app) are in
  `posix_vita.cpp`; `uname`'s header has no C linkage (`log.cpp`). ENet stays unmodified: `SOMAXCONN` is defined
  and `enet_include/sys/ioctl.h` is empty (it is built with `fcntl`).
- **Shared code.** The seams are `#if defined(__vita__)`: the renderer (`BackendRenderer` in `vid_system.hpp`), no
  OpenGL window (SDL's Vita driver has no context without the PVR drivers), full screen, the crash report and
  backtraces off, and the saves' time stamps (`st_mtime`).
