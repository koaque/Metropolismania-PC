# The native renderer (plan N)

The game draws through the PS2's graphics hardware: the CPU code builds one DMA chain per frame, VIF1 unpacks it into
VU1 memory, 13 VU1 microcode programs turn model and terrain data into GS primitives, and the GS rasterizes them into two
640x224 field buffers. Today the runtime emulates all of that (the VU1 programs compiled ahead of time, the GS in
software) and shows the fields, woven, in a window. Plan N replaces the VU1 programs and the GS with native drawing: the
renderer reads the chain the game already builds and draws its geometry on the GPU, in model space with the game's own
camera, light and fog data, at any resolution, one progressive frame per game frame. The game code is not changed; the
emulated path stays available for the faithful build.

This is how the best ports of this kind work: OpenGOAL (the native Jak and Daxter ports, also PS2 games) gives each VU1
program of the game a native renderer fed from the DMA chain, and the N64 recompiled ports render through RT64, which does
the same for the N64's microcode. The render path itself is mapped in [RENDER_PIPELINE.md](RENDER_PIPELINE.md).

## Graphics API

SDL3's GPU API (SDL 3.4, linked statically): one renderer on Direct3D 12 or Vulkan on Windows (`PS2X_GPU=d3d12|vulkan`;
SDL's choice by default) and Metal on macOS, with shaders written in HLSL. The native renderer draws the same frames on
both (at the eleven camera views at most nine pixels a frame differ, by one level in 255) and paces them the same. It was chosen over Direct3D 11 or 12 alone
(Windows only, so Linux and macOS would need a second renderer), raw Vulkan (the same reach as SDL's Vulkan backend with far
more code), and OpenGL (simple to add, but deprecated on macOS). SDL3 also gives the window, keyboard and mouse, gamepads
and audio, so it replaced raylib as the runtime's desktop host (`patches/0155`).

## Phases

| Phase | What | State |
|---|---|---|
| N0 | Deterministic timer (`PS2X_TIMER0=frame`, `patches/0154`) and `tools/lockstep_compare.py`: the game takes timer 0's count as a random number, so this keeps a change in drawing cost from changing the simulation, and lets two runs be compared state for state | Done |
| N1 | SDL3 host instead of raylib (`patches/0155`) | Done |
| N2 | `tools/draw_inventory.py`: what the frames ask of the hardware (below) | Done for the city, new game and rain |
| N3 | Renderer core: chain walker, GS state, texture cache, 2D primitives, progressive output, resolution scale (`src/render/`, below) | Done: everything drawn without VU1 |
| N4 | The 13 VU1 programs as native code and shaders, compared image by image with the emulated output | All 13 native, checked against captured runs (below); the model programs' math on the GPU |
| N5 | Native-only mode (the emulated VU1 and GS drawing skipped), the game state checked unchanged with `PS2X_TIMER0=frame` | Done (below); the faithful build's default is still the emulated picture |
| N6 | 4K and MSAA, filtering, widescreen, frame pacing; then PC controls | Started: resolution from the window, MSAA, fullscreen, widescreen (below) |

## What the frames use (N2)

From 180 frames captured with the original code (a new game from the title, an explore run in a snowy city, and the rain
and placement script), walked by `tools/draw_inventory.py`:

* **Programs.** Eleven of the 13 VU1 programs run: the two model programs for buildings and objects and for people,
  the player and menus (most of the work: in a city frame about 80 building instances in about 1,100 batches and 160
  people or menu instances), the four terrain passes (ground, cliff sides, water bottom, lit roads), the water, and the
  rain, snow and their ground passes. Only the placement highlight and the unlit model program were not reached.
* **Render targets.** The frame lists never change the frame buffer, scissor or Z buffer: everything is drawn into the two
  field buffers. One case reads the frame back: while a talk overlay is up, the city draws the other field buffer over the
  frame at FIX 0x50 (62.5%), as 35 sprites of 128x32 that each read one tile of it (`mm_DmaList_QueueOtherOverlay`).
* **GS state.** A small set. Blending: the usual alpha blend, additive, and a constant-alpha fade (FIX 30, 80 or 100).
  Tests: alpha test "not 0" with the depth test "greater or equal", Z-only writes (the Z clear), and "always". Filtering:
  bilinear or nearest, no mipmaps. Texture wrap: repeat, clamp and region clamp.
* **Textures.** Almost all 4-bit and 8-bit indexed textures with 32-bit palettes, modulated by the vertex colour; a few
  32-bit ones. About 70 image uploads a frame: palettes, 12x22 font glyphs (text is uploaded glyph by glyph), and some
  larger images.
* **2D.** Drawn directly (no VU1 program): mostly sprites, textured and blended or not, a few strips and points.
* **VU1 data.** UNPACK formats V4-32, V4-16, V4-8 and masked V2-32.
* **Not in the frame lists.** Movies send their pictures by their own DMA transfers, from the player's vertical blank
  handler: each field uploads the decoded picture as a texture (1,120 macroblocks) and draws it as one sprite, then the
  fade and the subtitles.

The records and the inventory's output are game-derived and stay in `work/`.

## The renderer (N3)

`src/render/` (staged into the runner like `src/port/`; switched on with `MMPC_RENDERER`):

* `native`: the native picture only, with the emulated VU1 and GS drawing nothing (below; `MMPC_RENDER_EMULATED=1` keeps
  them drawing); `side`: either picture, F2 switches; `split`: the emulated picture on the left and the native one on the
  right. The internal resolution is a multiple of 640x448 chosen from the window (enough that the picture is drawn at
  least as tall as it is shown; 2x at least, 8x at most; made again when the window changes); `MMPC_RENDER_SCALE` (1 to
  8) fixes it. Anisotropic filtering (`MMPC_RENDER_ANISO`, below). `MMPC_RENDER_MSAA=2|4|8` draws with that many samples a pixel (the multisampled targets keep their
  contents like the others and are resolved into the ones shown and read back). F11 switches borderless fullscreen and
  `PS2X_FULLSCREEN=1` starts in it (`patches/0158`). `PS2X_WINDOW_FOCUS=1` lets a placed window (test runs) take the focus;
  in the background the game keeps its speed, since the host asks Windows for a 1 ms timer and opts out of power
  throttling (`patches/0159`; `PS2X_POWER_THROTTLING=1` keeps Windows' default).
  Frames go out right after the game's vertical blank, so on a variable refresh display (FreeSync, G-Sync) each is shown
  16.68 ms after the one before. The vertical blanks themselves are timed to about a quarter of a millisecond: the
  scheduler's timed waits end 1.5 ms early and yield the rest away (`patches/0160`; in the city the gaps between presents
  went from 14.5 to 18.9 ms, deviation 0.7 to 0.9, to 15.8 to 17.6 ms, deviation 0.16 to 0.28; `PS2X_PRECISE_WAIT=0` keeps
  the plain wait). `MMPC_FRAME_PACING=1` prints those gaps every 2 s, and each gap over 22.7 ms with the number of
  vertical blanks in it: one means the game's own vertical blank came late (a game frame took about 25 ms; about 3 in
  800 city frames under the explore autoplay), more means a present was missed. On a fixed refresh display at another rate than
  59.94 Hz (144 Hz, say) each frame stays up for a whole number of refreshes, 2 or 3 at 144 Hz.
  `MMPC_RENDER_FILTER_2D` picks how 2D drawn one texel to one frame pixel (text, the HUD, movies) is enlarged: `sharp`
  (the default: for each 1x pixel the texel under the GS's sample point, whole), `smooth` (the 2D the GS filters bilinear is read in between
  the GS's own sample points, so it blends without reading a texel the GS does not; what the GS reads nearest stays
  sharp), `ps2` (read where and as the GS reads it, once a 1x pixel: the GS's 1x picture enlarged, with the half-texel
  blend of the game's text).
  `MMPC_RENDER_STATS=1` prints what a frame held every 120 frames (batches, new textures, VU1 programs it ran, program runs
  without a native version, the time per frame on the game thread and on the render thread, frames drawn).
  `MMPC_SHOT_FEEDBACK=<folder>` writes the first 16 frames that read the frame before (below) there, to look at them.
  To check a change to the renderer exactly: `MMPC_FRAME_HASH=1` logs a hash of each frame's draw list (vertices, each
  batch's range and state; textures by their content keys), and with the deterministic timer (`PS2X_TIMER0=frame`) two
  runs of the same autoplay script give the same hash frame for frame, so a build can be compared with the one before it.
  An untextured batch's S, T and Q are left out of the hash: nothing reads them (the shader reads them only for a
  textured draw), and a model program sends whatever its memory holds there. `MMPC_FRAME_HASH_AT=<frame>` also logs that
  frame batch by batch (range, main state, a hash of each), to find where two runs part.
  `MMPC_GS_DIRECT=0` takes every VU1 packet vertex by vertex through the GS queue and drawing kick, which the renderer
  otherwise skips for plain triangle strips; `MMPC_STRIP_VERIFY=1` draws each plain strip both ways and compares them.
* A runtime hook (`PS2Memory::setDmaStartObserver`) hands the renderer every VIF1 and GIF DMA start. On the game thread the
  renderer only copies the transfer's data out of RDRAM (walking the chain) with the GS's drawing environment at that
  moment. What the copy has already it does not copy again: a model kept on the GPU, a microcode packet (only which program
  it loads matters here), a chain called before in the same list (each terrain pass calls the same quads) and the extras
  pass's own list are marks in it (`render_vif.h`). A render thread then takes the transfers in order, sends DIRECT payloads
  to its GS state machine (`render_gs.cpp`), image transfers to its own copy of GS memory (`render_vram.cpp`) and VU1 data to the native programs.
  The game thread waits only when two frames are still queued. A frame ends when the game starts its frame list
  (`kDmaLists`); while no frame list runs (movies), at the first transfer after a vertical blank. The window thread draws
  every finished frame, in order, and shows the newest: a frame drawn late still leaves the right picture in the targets
  for the frames after it (below). When it falls more than four frames behind (a minimized window, or a GPU busy with
  other work), the oldest waiting frames go undrawn, but never one a shot was asked for, so a scripted shot always
  pictures the frame it was asked at. Textures that only such frames used are let go once 64 MB of them wait (a
  movie brings a new picture every field: minimized for 45 seconds it filled 10 GB before).
* The render thread is split in two by default (`MMPC_GS_THREAD=0` or `off` keeps one thread): the render thread runs VIF1 and the native
  programs and hands what they produce on as one ordered stream (each transfer's drawing environment, GIF payloads, each
  program run's packets, span marks, frame ends, shots), and a GS thread applies it to the GS state machine and hands the
  frames to the window thread. The stream crosses in chunks of about 256 KB (and at each frame end), one lock a chunk; a
  chunk owns the transfer buffers and packet lists its events point into, which go back to be used again. The game
  thread's two-frame wait is released by the GS thread, once a frame is published, so the split adds no frame of latency.
  `MMPC_GS_THREAD=inline` runs the same stream on the render thread alone (a check that the stream carries everything),
  and `MMPC_GS_THREAD_STRESS=1` hands over a chunk for every event with random short waits on both sides.
  `MMPC_RENDER_STATS=1` then gives each thread's time a frame. Checked with the deterministic timer at view distance 4:
  the street-level bench and the explore autoplay give the same draw list frame for frame in all three modes as with
  one thread (6,302 to 7,108 frames a run, 0 differ) and the same five bench shots
  (`LOCAL-AI/tools/gs_thread_check.sh`). Timed in borderless fullscreen at 2560x1440, focused, view distance 4: the
  street-level bench zoomed in runs at 56.7 frames a second on average instead of 47.0 (lowest 54.1 instead of 46.2),
  holding there 59.5 instead of 55.2, walking 59.8 instead of 57.8; the explore autoplay's lowest two-second window is
  59.8 instead of 51.7. At view distance 3 both hold about 60. Still off by default.
* Textures are decoded from that memory into RGBA8 and kept by content: a texture whose pages were written but whose texels
  did not change keeps its GPU copy, so the city uploads no textures in a steady frame although the game uploads its
  glyphs and palettes again every frame. Telling that needs no decode: the bytes of each memory page are hashed once after
  a write, a texture whose pages hold bytes already seen at its place takes the content found then, and an 8-bit palette
  loaded from bytes already seen is taken from that load (the render thread's time per frame in the explore autoplay went
  from 7.0 to 5.2 ms; the frames are the same bit for bit at the eleven camera views, the menus and the town pages).
  Textures up to 256 x 256 live in cells of atlas pages (square cells of 16 to 256
  texels, a page per cell size, made once and kept; a texture unused for 600 frames gives its cell back), since creating a
  GPU texture costs about half a millisecond on D3D12 whatever its size: as the view moved, dozens of new small textures
  in one frame held the window thread up (40 made a 25 ms hitch, a few times a minute in the explore autoplay; at loads 100
  to 400 ms). With the atlas the city shows no late frame there, and the shader reads a texture through its cell's place
  and size. The frames are the same bit for bit at the eleven camera views. A larger texture has a GPU texture of its own;
  given back after 60 unused frames, it is kept (up to 8 a size) for the next one of its size: a movie brings a new 1024 x
  512 picture every field, and making each one moved its frames 7 to 26 ms apart (now 15 to 18, as in the city).
  A texture is let go in two steps, so that no frame draws with one the GPU no longer has: the window thread offers the
  textures unused for that long, the render thread's GS forgets them as it hands over its next frame (every frame after
  that one sends a texture's pixels again if it uses it), and the window thread lets them go once it has drawn that frame,
  unless a frame used them in between.
* Output is progressive: the field's half-line offset is dropped and the 224-line field coordinates are doubled, so both
  fields' lines come from one draw and nothing is woven.
* Sampling follows the GS: wrap modes including region clamp and region repeat, its bilinear filter (half a texel back,
  four texels), texture coordinates taken half a 1x pixel back (the GS samples a pixel at its integer position, the GPU at
  its centre; moved on S, T and Q before the divide, so exact under perspective too), and sprite corners rounded up to
  whole pixels as the GS fills them. One deliberate difference: a sprite drawn one texel to one frame pixel (the text, the
  HUD, the movie picture) takes, for each 1x pixel, the texel under the GS's sample point whole, so it upscales without its
  neighbours bleeding into its edges. On the GS the game's text, drawn bilinear from texel edges, comes out as half of one
  texel and half of the next; here it stays sharp (`MMPC_RENDER_FILTER_2D=ps2` keeps the GS's blend).
* Colours are computed as the GS computes them, in bytes: modulate as (texel x vertex) >> 7, fog as (colour x F + FOGCOL
  x (255 - F)) >> 8, each truncated and clamped; the alpha test compares the GS's byte. The targets keep the GS's alpha
  byte (the shader's alpha is the blend factor, 0x80 = 1.0, and the pipelines store it times 128/255), which a frame that
  reads the one before sees. Against the emulated GS at the eleven camera views the mean difference went from 6.83 to 6.23
  (0..255), in the menus from 5.83 to 5.42, and Direct3D 12 and Vulkan now give the same pixels there (1 pixel off by one
  step in two of the views).
* A draw whose texture lies in a field buffer drawn in an earlier frame (the talk overlay above, the fade into a talk)
  reads the previous native frame at the same place (clamped to it; its size is not a power of two, so it is never
  masked as the game's textures are). The two render targets keep their contents from one use to the next, as the GS's two field
  buffers do (the game counts on it: under a talk overlay it blends the other buffer over a frame it does not draw again),
  and share one Z buffer.

## The VU1 programs (N4)

The renderer keeps its own copy of VU1 data memory, filled from the VIF1 stream as the hardware fills it (`render_vif.cpp`:
UNPACK with the write cycle, mask and row modes, the double buffer's TOP and TOPS). The chain walker marks each DMA CALL of
a microcode upload packet, so the VIF knows which program the next MPG loads; MSCAL and MSCNT then run the native version
of that program, which hands its primitives to the renderer's GS as float vertices where the VU1 would have sent a
fixed-point GIF packet. The math runs on the CPU in the programs' own order, so the output can be checked against
the real programs; the model programs' part of it can run on the GPU, bit for bit the same (Geometry on the GPU, below).

Each program is written from the microcode and checked with `MMPC_RENDER_VU1TEST=<folder>`, which replays captured runs
(`.vu1r`, from `pipeline.py vu1-capture`) through the native program and compares its packets with the ones the real
program sent: the GIF tags whole (with their register lists), the vertex count and every ADC bit exactly, positions to
a 16th of a pixel, colours to one step, texture coordinates to float rounding. Its exit status is the number of runs
that differ or could not be read (1 for a folder without runs), so a script can tell.

| Program | Draws | Captured runs matching |
|---|---|---|
| 0x1A3C80 | people, the player, menus and windows, the title logo, the HUD's clock and phone, the talk scenes | 190 of 193 (165 bit for bit) |
| 0x1A4780 | buildings and objects, with its clipping mode (triangles that cross the clip volume clipped against five planes and sent as fans) | 103 of 103 (89 bit for bit) |
| 0x1A5EB0 | the base ground: per quad its TEX0, corners in strip order, two lit faces | 94 of 94 |
| 0x1AA340 | the water bottom: the ground pass with each height scaled and offset | 105 of 105 |
| 0x1A91C0 | the lit roads: the ground pass unlit, one colour | 60 of 60 |
| 0x1A76F0 | the cliff sides: triangles, texture t from the height, one lit face each | 83 of 83 |
| 0x1A6440 | the water: each corner's height a wave along z (the VU's ESIN), every quad drawn twice in two contexts | 48 of 48 |
| 0x1A8A00 | the rain: twelve streaks a quad, as lines, dropped by a hash of the quad's position | 8 of 8 |
| 0x1A8E20 | the rain's ground pass | 8 of 8 |
| 0x1A9A90 | the snow: flakes as sprites, turned and moved by tables a hash picks | 17 of 17 |
| 0x1A9F10 | the snowy ground: the ground pass untextured, lifted 0.01 | 14 of 14 |
| 0x1A7B30 | the placement highlight: each quad as a filled strip and a closed outline | 6 of 6 |
| 0x1A8330 | the unlit model program (the claim-met effect, the placement marker) | no captured run; written from the code |

The counts are over the six capture folders, in which some runs appear more than once; every match but the model
programs' is bit for bit, and theirs differ only within float rounding. The native programs round as the VU does
(toward zero, as the runtime's VU1); the rain and snow pick their tables from the low bits of a float's bit pattern, so
nothing less would do. The three runs that differ are one run of 0x1A3C80, a quirk of the game: that batch ran without
its own setup, on the VI registers another program had left (its ADC bits come out different through an IAND with 16
where the setup sets 1).

Things learned on the way: `ILW` reads only the low 16 bits of a word (the draw mode is stored as a float, whose low half
is 0, so those instances take the no-fog loop); in a captured batch the instance's matrix in data memory may already be
the next instance's (the VIF unpacks it while the last batch runs; the setup keeps what it needs at 0x30-0x32 for that
reason); the terrain passes leave a skipped quad's slots in their output buffer as they were (only its ADC bits are
written) and set ADC by storing 0x8000 over a vertex's whole w word, so its F goes to 0; and the rain's ground pass
multiplies its second and fourth corners' texture coordinates by the next corner's 1 / w, because its software pipelining
issues those multiplies after the next DIV has landed (kept, as the game draws it).

## Geometry on the GPU (GG)

The vertex math of the model programs (buildings, objects, people, menus) and of the terrain programs (ground, bottom, water,
roads, cliff sides, the rain's and snow's ground) runs in compute shaders, with every result the same bit for bit as the CPU's,
so the frame tests keep their exact hashes. The falling rain and snow, the placement highlight and the models that the game asks
to be clipped (0x1A4780's mode 1) are still worked out on the CPU.

**Exact arithmetic.** The CPU's math is plain 32-bit IEEE floating point rounded toward zero (the programs, `runVuProgram`)
or to nearest (the GS stage's conversions), each multiply and add a step of its own, tiny numbers kept. A GPU's own float
unit rounds to nearest, may flush tiny numbers and divides inexactly, so the shaders do the arithmetic through
`shaders/exact_float.hlsli`, in one of two ways:

* compatible: whole-number arithmetic only, each result rounded by hand (after Berkeley SoftFloat 3): exact on any GPU;
* fast: multiply, add and subtract on the card's float unit, then moved one step toward zero when the exact error term
  (Knuth's TwoSum, Dekker's TwoProduct) shows it was rounded away; only for operands where every step of that is exact. A
  vertex that meets any other (tiny and huge numbers) is worked out again the compatible way.

1 / w takes the card's quotient as a guess and finds the true one from it with whole numbers. NaN results follow SSE (a NaN
operand quieted, the first when both are; else 0xFFC00000).

**How a strip gets there.** Where the program would run its vertex loop, it puts the strip off instead (`StripJob`,
`render_vu1.h`): its matrices, lights, fog and colour, and its vertices as the game's data has them, 28 bytes each. The GS model
gives the strip its place in the frame (`FrameStrip`), its state and its batch, without knowing which of its triangles will
draw: a strip of n vertices has n places for triangles, and nothing has to come back from the GPU. When the frame is drawn, one
dispatch (`shaders/render_strips.hlsl`, `render_geometry.cpp`) works out all of its strips into a vertex buffer and an index
buffer; a triangle that faces away or fails the clip test gets three times the same vertex, which draws nothing. A strip the GS
shades flat has three vertices a triangle, with the last one's colour. What a strip leaves behind in the GS (its last two
vertices, its colour and Q) is worked out on the CPU in the rare case that something reads it. With a higher frame rate the same
dispatch makes the vertices as they were a frame before: the in-between run hands over its matrices only (and the water's faces).

**The models stay on the GPU** (`render_mesh.h`). A model is a DMA chain in its .A3D file (GS writes for its materials, then
strips) that every instance in a frame list calls again: at view distance 3 about 1,600 calls of 30 models a frame, 5 MB of data
that went through the copy of the list, two VIF1s and an upload each time. Each chain is now read once. The copy of the list
has a mark in its place, VIF1 hands the whole mesh to the model program as one run, and the frame draws it from the vertices
kept in a GPU buffer, so an instance costs its matrices. A mesh is read again only when the game writes to the memory pages it
lies in, which Windows' write watch tells (`patches/0179`; elsewhere the data goes through every frame as before).

**VU1 memory stays right.** The UNPACKs that would spread vertices over VU1 memory are kept aside (`render_vif_late.h`) and done
only when something is about to read that memory. Whole meshes stand in the same list with all their batches, and of those only
the ones no later batch writes over are laid out.

**The terrain** (`FaceRun`, `render_vu1.h`; `shaders/render_faces.hlsl`). A pass puts off the quads or triangles that have its
flags, with its constants and texture coordinates; the GS model takes the TEX0 and PRIM writes of each and places the faces in
the same buffers and batches as the strips. This shader does all its arithmetic the compatible way: there are a few thousand
faces a frame.

On an RX 6900 XT 100,000 strip vertices take 0.08 ms the fast way and 0.18 ms the compatible way, about twice that with the
in-between picture. In borderless fullscreen at 2560x1440 (street level, a snowy day, i7-9700K), v1.0 and now, 2026-12-22:

| Settings | Render thread | GS thread | Lowest frame rate |
|---|---|---|---|
| View distance 3, high refresh | 11.4 to 3.9 ms | 11.9 to 2.9 ms | 57.0 to 59.4 |
| View distance 4 | 11.9 to 4.7 ms | 7.7 to 3.0 ms | 56.1 to 59.4 |
| View distance 4, high refresh | 19.1 to 5.3 ms | 18.8 to 3.5 ms | 45.7 to 59.3 |
| The same with 16:9, MSAA 4 and SMAA | now 6.4 ms | now 4.3 ms | now 59.8 |

The times are means of the bench's heaviest phase, the frame rates its lowest two-second window. That is all the work since v1.0
together: the geometry, the game thread's (the extras pass, `patches/0180`, the list's copy) and the snow's flakes, which the GS model
takes in one go (`Gs::spriteRun`).

**Which way.** `geometry` in the settings (`MMPC_RENDER_GEOMETRY` = `auto`, `fast`, `compatible` or `cpu`; without either, as
in test runs, the CPU). `auto` takes the fast way when it passes a self-check: 2,000 made-up strips, with everyday numbers
and odd ones, worked out on the card and on the CPU, every vertex and triangle compared. If it does not match it tries the
compatible way, then stays on the CPU. The first time, the driver compiles the shader for a second or more, so that happens
on a thread of its own while the CPU does the work. If the card later has no memory for the buffers, the strips go back to
the CPU without a frame going wrong.

**Checks.**

* `MMPC_GEOMETRY_FUZZ=<cases>[:<seed>]` checks the operations on the GPU against SSE on the CPU: every operation, both ways,
  `cases` operand pairs of each of four kinds (any bits, everyday numbers, close pairs, tiny and huge ones) plus every pair
  of 42 special values; then the run ends, its exit status 0 when nothing differs. With 16,000,000 cases a kind,
  2,176,059,976 results each on Direct3D 12 and on Vulkan, none different (2026-12-21).
* `MMPC_FRAME_HASH` reads the strips back from the GPU, so a frame's hash has them; `MMPC_GEOMETRY_VERIFY=1` also compares
  each with the CPU's. 5,000 frames of the explore autoplay each, view distance 1 and 2 with high refresh, both ways,
  Direct3D 12 and Vulkan: the hashes of the CPU alone and 0 of 195 million vertices different (2026-12-21).

* `MMPC_MESH_VERIFY=1` compares every mesh with memory each time it is used, and VU1 memory with what every UNPACK done in turn
  leaves each time something reads it. `MMPC_MESH_CACHE=0` sends the models through every frame, to compare with.

**Found on the way.**

* SDL's Direct3D 12 backend gives storage buffers raw views, so the shaders read them as byte-address buffers.
* AMD's Vulkan compiler (driver 32.0.21025, Windows) goes wrong on `x == constant || ...` with whole numbers, the equality
  first: it then takes x for the constant in all that follows. It broke every product (1 x 1 = 0) until the shaders avoided
  the form (`exact_float.hlsli`).
* SDL's Vulkan backend moves buffers now and then at a submit (its defragmentation) and does not know that another thread
  may be recording work on them. Only the window thread uses the GPU in play; the frame tests read back from a second
  thread, so on Vulkan they read each frame until two readings agree.

## SMAA (N6)

`smaa = on` in settings.ini (`MMPC_RENDER_SMAA=1`, off by default) smooths the finished picture's edges with SMAA 1x,
the reference implementation by Jimenez et al. (MIT; `src/render/shaders/smaa.hlsli`, its tables in
`src/render/smaa_area_tex.h` and `smaa_search_tex.h`) at its high preset: luma edge detection, the blending weights
from the precomputed area and search tables, then neighbourhood blending, three full-screen passes
(`render_smaa_edge.hlsl`, `render_smaa_weight.hlsl`, `render_smaa_blend.hlsl`, set up for SDL3's bindings by
`smaa_setup.hlsli`). It runs on the picture just drawn into a texture of its own, which the window then shows: the
render targets keep what was drawn (the next frame reads them back, as the GS does its field buffers), and the native
shots and the frame hash are as without it. It works with MSAA or without, on Direct3D 12 and Vulkan (checked in the
city at 1280x896 on both). MSAA smooths the geometry's edges where its samples fall; SMAA also takes the edges MSAA
leaves, such as those inside textures and the 2D.

## Anisotropic filtering (N6)

The PS2 game has no mipmaps: the GS takes one bilinear sample a pixel however many texels the pixel covers, so distant
ground, roofs and slanted walls shimmer and show moire. `MMPC_RENDER_ANISO=1|2|4|8|16` (settings `anisotropic`, 16 by
default) gives every texture mip levels made from its own texels (each texel the mean of the four below it, the colour
weighted by alpha so that transparent texels do not darken the edges) and, where a texture is drawn smaller than its
texels, takes up to that many bilinear samples along the long axis of the pixel's footprint, from the level where each
covers about a texel across the short axis, blended with the next level (trilinear). Everything else is sampled as before:
a texture drawn at or above its size, 2D drawn one texel to a pixel (text, the HUD, movies) and the previous frame. The
GS's wrap modes hold at every level. An atlas cell keeps its texels at its place shifted down at each level (the pages
have levels down to a texel a cell), so no level mixes neighbouring textures. With `1` the frames are the same bit for bit
as without it (the eleven camera views). At 3840x2688 (scale 6) in the explore autoplay every frame is still drawn with 16
samples, and the pacing is the same as without them.

Two mistakes in it, in every release up to v1.1, were fixed on 2026-12-26:

* The game leaves out a pixel whose alpha is 0, and the mean over a fence's bars and holes hardly ever is, so fences and
  railings filled up with distance. A draw that tests its alpha and is not blended now has its holes exactly where the GS's
  own sample has them, and only its colour is the mean.
* The footprint's short axis was taken from the pixel's steps across and down, whichever was shorter. On a trim that reads one
  row of its texture both go along that row, so it read a coarse level, with the picture beside it on the sheet mixed in (a
  yellow roof edge went purple). It is the ellipse's own axis now (the singular values of the two steps).

Checked with 16 samples against 1, both pictures averaged over 12 x 12 pixels, so that shimmer does not count and a wrong
colour does: of 18 views of the city walking and turning, 165 such areas were off by more than 12 of 255 before, none
after; the menus none, the camera views 6 slightly (15 at most).

With MSAA the game's alpha test is made at each sample of a pixel (its own texture place, `SV_Coverage`), for textures that
have texels with alpha 0 and draws that are not blended. MSAA alone only smooths the edges of triangles, and a fence is one
triangle with holes, so its bars stayed jagged and broke up into dots at a distance. Checked 2026-12-26: without MSAA the 18
city views are the same to the byte as before, Direct3D 12 and Vulkan agree, 4 samples agree with 8 (averaged over 12 x 12
pixels), and in the menus and camera views the changes looked at were on such textures only. Fullscreen 2560x1440 at view distance 4, 16:9, MSAA 4
and SMAA, turning: 136.8 pictures a second on average (139.5 without it).

## Widescreen (N6)

`MMPC_WIDESCREEN=1` (16:9) or `W:H` (for example `21:9`) opens the city's view that much wider than 4:3 at the same height
(Hor+). It needs the native renderer, which shows the wider picture, and is off by default (`src/port/enhance.h`, the
port's first enhancement switch; with it off the port runs as before).

* In the game: nothing changes. The city's own visibility test, draw lists and camera stay the PS2's (the camera's
  projection is part of what a save keeps, so a save made with widescreen on is the same as one made without). What the
  sides add, k = (W/H) / (4/3) times the width (4/3 for 16:9), is drawn by the extras pass (below), so the game's logic
  is the same with widescreen on as off.
* In the renderer: the city marks its frame list at the world camera's packet (`port::enhance::markFrameList`), and as that
  packet's camera block reaches the renderer's VU1 memory, the screen matrix and the clip matrix are narrowed in x by k
  about the screen centre, so every program (models, terrain, water, weather) draws the wider view into the 640 pixels
  (the effect of the PCSX2 widescreen patch, which changes the camera's x scale at 0x12A92C). A city frame drawn that way
  goes to render targets k times as wide and is shown at 4:3 times k. The HUD keeps its 4:3 proportions in the middle:
  the city marks where the HUD starts (at the HUD camera's packet), the chain walker turns each mark into a VIF NOP, and
  what is drawn from there on is drawn 1/k as wide around the centre, with its x 0 on a whole render pixel so text stays
  as sharp. 2D primitives across the whole width (the sky, fades, the Z clear) and frame-buffer reads still fill the
  width, and a HUD piece that covers the 4:3 screen (the pause window's frame) is marked as a backdrop: its points at or
  past the 4:3 edges go out to the wide edges.
* The centre of the world keeps its 4:3 scale (the middle of a 16:9 frame matches the 4:3 frame at the same render scale),
  and HUD pieces placed over the world by the game's own 4:3 projection (the cursor's arrow and info window) stay over what
  they belong to; talk scenes show their residents at their proportions and more of the room.
  Movies, the title and the scenes outside the city stay 4:3.
* A first version (fb0f304) changed the game's camera instead, once, as the city was built: loading a save restores the
  camera's projection, so after a load the city was the 4:3 view stretched to 16:9 (people and buildings a third too wide),
  and saving with it on would have written the changed projection into the save.
* The town is the same as in a 4:3 run. The first versions widened the game's own visibility test, and since the game
  walks a pedestrian only while it draws them, a 16:9 run's pedestrians differed from a 4:3 run's within the city's first
  300 frames; with the extras pass, guest memory is the same at every record of the explore autoplay (below).
* Speed at 16:9: 59.9 frames a second in the city at 2x scale, as at 4:3 (152 of 162 two-second windows over a whole
  evening and the change of day; the lowest 58.0, at the change of day), measured before the extras pass, which adds about
  1 ms of game thread time a frame at 16:9.
* Checked against 4:3 runs of the same scripts (the middle of each wide frame against the 4:3 frame): the eleven camera
  views at 16:9 and 21:9, the laptop and its town pages, notebook and bag, the pause menu, a talk scene, an evening into
  night and the next day, leaving the city (the fade covers the whole width; the title's screens are 4:3 again), and split
  mode (the emulated half 4:3, the native half wide).

## View distance and the extras pass (N6)

`MMPC_VIEW_DISTANCE=<factor>` (`1.5`, `2`, `3`, up to `4`) or `max` (4; settings `view_distance`, off by default) draws
the city that many times as far as the PS2 does, with the fog moved out by the same factor. Like widescreen it needs the
native renderer.

The top is 4. That was set for speed, which the native render thread limited (the CPU side: VIF unpacks, the VU1 programs, the GS
draw list). Since the models and the terrain are worked out on the GPU (2026-12-22), street level holds 59.3 or more at 4 with high
refresh, in fullscreen ([figures](#geometry-on-the-gpu-gg)). The figures from here to the end of the paragraph are from before
that. At street level (zoomed in, looking along the streets, where a longer view draws the most) the game holds 60
frames a second at 2 and 3 (59.3 at worst at 3), and runs at 47 to 58 at 4. In the explore autoplay 2 and 3 stay at 60,
and 4 runs at 60 most of the time (58.9 or more in 9 of every 10 two-second windows) and drops to about 51 at worst. Fully
zoomed out the camera looks down and every setting holds 60. Measured in borderless fullscreen at 2560x1440 (scale 4,
2560x1792, anisotropic 16) with the window focused, on an i7-9700K and a Radeon RX 6900 XT. On the morning of 2026-11-20,
before that day's render thread work and the extras pass's trimmed lists (below), street level ran at 31 to 47 at 3 and
24 to 38 at 4, and the explore autoplay dropped to 32 and 23; 8 (which reached the whole map from anywhere on it) ran at
13 to 24. The window size makes no difference to these figures (a 640x448 window and fullscreen gave the same within 0.1 frames
a second), and the GPU is not what limits them: at 4 it was at most 62% busy, about 10 ms a frame at 60, and 15 to 40%
while the game waited on the render thread.

The rule for both: the game's logic stays the PS2's. Drawing more the plain way would change the town, since the game's
draw code also moves pedestrians on, steps their animation, turns them to the player and ticks counters. So what a wider
or longer view adds is drawn by the extras pass (`src/port/extras.cpp`), with the game's own draw code, and then undone:

* When frame N's list is about to be sent (`DmaList_KickFrame`) and the city drew its world in it, guest memory is
  snapshotted (`patches/0161`, `0179`: a copy of RDRAM kept beside it, brought up to date with the pages Windows' write watch
  says were written; plus the scratchpad and the timer state), with
  the processor's registers; no time is charged and no thread switch happens meanwhile.
* The tiles the larger view sees are found with `Terrain_Draw`'s own test (its projection widened by k, its reach and far
  distance times the view distance), less the tiles the game's own walk drew that frame, and drawn near to far in batches
  of up to 96 through the game's passes (terrain, buildings, people, water, weather, claim marks) into the other DMA list,
  made the current one meanwhile (the game's appends measure the room left from the current list's start, so one lying
  above it would look full). The renderer copies each batch out and draws it in frame N's stream where the HUD starts,
  after the game's world. The layers that move on in their draw (waves, rain, snow, the head-turn timers) are not stepped
  again for each batch, so the extras show them as the frame has them.
* A batch fills only its own quads of the terrain buffer's 624 slots (one a tile, so at most 96), but the game's chunk
  lists send every slot, the empty ones flagged off, through every pass that runs them: the chunk packet the ground, the
  sea and lake bottoms, the lit roads and the weather's ground pass call (24 chunks of 26 quads), the water's list (39 of
  16), the rain's and the snow's (78 of 8), and the cliff sides' (20 chunks of 36 triangles). For each batch the pass puts
  a RET in place of each list's first chunk past the batch's last quad or triangle, and puts the chunk back once the
  renderer has the batch. The chunks left out hold only flagged-off slots, which draw nothing: with the deterministic timer
  every frame's draw list is the same with and without it (6,514 frames of the street-level script and 6,996 of the
  explore autoplay at 4), and a batch carries about a third of the data it did (146 KB instead of 428 KB); street level at
  4 went from 36 to 51 frames a second to 47 to 58, and 3 to a steady 60. `MMPC_EXTRAS_TRIM=0` sends the lists
  whole, as the game does (a number picks lists: 1 the chunk packet, 2 water, 4 rain, 8 snow, 16 sides).
* The cliff sides go into the buffer the side packet draws. The game writes its sides into the buffer of the frame's parity
  but keeps the first buffer's packet in both of its side packet slots, so the first buffer is drawn on every frame (on odd
  frames the game shows the sides it found the frame before). The pass first wrote by parity too, so on odd frames every
  batch drew the game's own sides again instead of its own, and the far sides were missing every other frame.
* `MMPC_EXTRAS_DEBUG=1` draws what the pass adds in flat magenta, without fog and whatever is in front, to see it.
* Then guest memory and the registers are put back. People outside the PS2's view are thus drawn where the game has them,
  standing: their step, pose and flags are undone every frame. They walk once they come into the PS2's own view.
* In the renderer, the world camera's upload gets its far plane moved out by the view distance as well, in the clip matrix
  and in the depth the screen matrix gives (`render_vif.cpp`, `moveFarPlane`): the city camera's far plane is at 50 while
  the game's terrain stops at 28 to 35, and the programs drop a triangle with a corner past it. The fog moves out the same
  way: the programs take fog = a + b / w, so b times the factor puts every fog level that many times farther.
* Snowflakes keep the PS2's fog distance. Every ground quad stamps the same flakes (one of eight turns and 32 offsets), a
  pattern that repeats every few tiles; the PS2's white fog hid it, and with the fog moved out the far streets showed a
  carpet of flakes. The snow program reads the PS2's fog at each flake (b as the game set it) and draws a share of a
  quad's flakes as large as that fog is clear: all near the camera, fewer as the PS2's fog thickens, none where the PS2
  showed only fog (`render_vu1_weather.cpp`).
* Checked: with `PS2X_TIMER0=frame`, the explore autoplay off, at 16:9, at view distance 2 and with both, all 32 MB of RDRAM
  and the scratchpad are identical at each of 24 records (`MMPC_CAPTURE_KEEP_PORTS=1`, so the ported code ran).
  Again on 2026-11-20 after the list trimming and the side fix, at 4 (24 records, ported code, settings file): identical.
  `MMPC_EXTRAS_STATS=1` logs the pass's tiles, batches, cliff-side triangles, pages put back and game thread time.

## Any frame rate

`frame_rate` (`MMPC_FRAME_RATE`) is how many pictures a second are shown: `60`, the game's own frames; a number up to 300; or `auto`, by
the display (the default). The game itself runs at 59.94 whatever it says and is not touched. The pictures between two of its frames show the camera,
the people, the vehicles, the player, the park rides, the water, the rain and the snow on their way from one to the other. (v1.0 had
`high_refresh`, one picture halfway between two frames; it counts as `auto` now.)

**When.** The window loop presents on a clock of its own (`ps2x::host::setPresentInterval`, `patches/0181`), not at the game's vertical
blanks; it still takes the host's input at each of them, when the game reads its pad. Every frame carries the vertical blank it was made
after, its place on the game's timeline, and each picture shows one moment of that timeline (`PictureClock`, `render_clock.h`): a frame's
length and the time frames lately took to be made before the picture is due, so that the frame after that moment is there. A picture between
two frames can only be drawn once the second is known, which is why the picture is that far behind the game.

**`auto`.** A display with adaptive sync (FreeSync, G-Sync, VRR) refreshes when a picture comes, as long as they come no faster than it
can, so there `auto` stays 2% or 3 pictures a second under its rate: 141 on a 144 Hz display. A display that keeps its own rhythm gets
4% more than its rate, 150 at 144, so that there is a new picture at each refresh. Which it is gets measured (`render_display.h`): the game starts
under the rate and counts the display's refreshes for a second and a half (`D3DKMTWaitForVerticalBlankEvent`); they come as often as the
pictures, or as often as ever. It is measured only while the window has the focus (`patches/0182` keeps that right). It measures again when the window goes to another display or in or out of fullscreen, since the same display
may follow a game in fullscreen and not in a window. Where it cannot be measured (Linux), `auto` stays under the rate. A display of up to about 70 Hz gets the
game's own frames alone, and the work for the others rests. On a 144 Hz FreeSync display, 2026-12-22: in fullscreen it refreshed 100.0 times a second at
100 pictures and 141.0 at 141, on Direct3D 12 and Vulkan; in a window, and on a second display without adaptive sync, 144, and `auto` went to 150.

**What moves.**

* A second VIF1 (`Vif1` with set 1: its own native programs, `render_vu1.h nativeProgram`) runs every transfer beside the first, on a thread
  of its own when the transfer is long (the frame list is most of a frame). `BetweenRuns` hands its program runs over one by one, whichever
  side is ahead waiting; `MMPC_BETWEEN_THREAD=0` runs both on the render thread, to compare. It draws the frame's world as the frame
  before saw it: at each upload of the world camera (the port marks it, `Span::WorldCamera`) it puts the screen and clip matrices of the
  same upload a frame ago in their place. A camera that went somewhere else (turned by over 30 degrees or moved by over 4 tiles) is left.
* The port says whose model it is queueing (`port::enhance::Moving` in `Person_Draw`, `Vehicle_Draw`, `Player_Draw` and
  `BldgAmusementPark_Draw`), and the chain walker sends each instance slot's part along with its tag. The second VIF1 gives every part
  its matrix of a frame ago. A part that was not drawn then, or that jumped (more than a tile, or an axis by over 60 degrees), stays where
  the frame has it.
* The water, the rain and the snow move by themselves, by parameters their layers upload. The second VIF1's programs keep those of the frame
  before (`LayerBefore`, `render_vu1.h`): the waves and the scrolling texture coordinates of the water, how far each drop and flake
  has fallen, how far the flakes have turned. What starts over (a texture at its end, a drop at the ground) goes on over the seam: a drop just put
  back at the top comes from above it. The water's faces are therefore laid out for both runs (`FaceRun::OwnBefore`); all other terrain
  has one copy. The rain's splashes change picture every two frames, as on the PS2.
* So every vertex has two places: the frame's, and where it was a frame before (`Frame::betweenVertices`, one for each vertex, so the same
  batches draw both). Which triangles draw is the frame's to say: the buildings' clipping mode cuts by the frame's camera in both runs
  (`VuProgram::decideBy`). What is not from a world program (the HUD, movies) stays where the frame has it, but for the sky and the
  cursor's name (below).
* The vertex shader blends the two for each picture (`render_draw.hlsl`), so a frame's geometry is made once and drawn as often as
  pictures are shown. A point moves in a straight line before the divide by its depth, so the divided positions are weighed by it: a picture at the
  frame's moment is the frame to the bit, and one at the frame before's is that frame.

**Mouse look.** The game takes the mouse 59.94 times a second and shows what it made of it two to three frames later. So while the mouse looks
around, each picture is also turned by what the mouse did since (`LateLook`, `render_look.h`), read right before it is drawn
(`ps2x::host::pollMouse`, `patches/0183`):

* `CityCamera_Update` leaves the frame's eye, target and player, and how far the mouse had gone when the game took it
  (`port::enhance::Look`). The rest of the mouse's way turns the camera about the player, or swings the eye over them within the game's own bounds.
* A vertex still holds its place before the divide (its Q is 1 / w), so the new camera is one matrix on it in the vertex shader. The player
  turns with the camera, so their parts get the swing alone. What comes to lie behind the camera is not drawn.
* The sky is a flat picture that the game slides along with the camera's direction, so it slides on, between any two frames as well. The name and the
  arrow at what the player points at are HUD, but go with their place in the city, by whole pixels of the picture.
* The game picks its scenery 1 to 3 degrees past the screen's edge. While the mouse looks around, the extras pass draws more: 4 degrees to each side
  and 2 up and down at rest, up to 15 the faster it goes. A picture is never turned beyond that, so its edges are always there.
  It takes 0.7 to 1 ms of the game thread (4:3, view distance 1).

Tests: `MMPC_MOUSE_LATE=<degrees>[:<up and down>]` with `MMPC_MOUSE_SCRIPT` turns every picture by that much, and `MMPC_MOUSE_SPIN=<degrees a
second>[:<up and down>]` is a mouse that goes at that speed. 2026-12-24: a picture turned by 4 degrees, or tilted by 3, against the one the game
itself makes after such a turn: 94 to 99.5% of the pixels the same (the rest: people who walked on, the name, rain), at every zoom level, in clear weather, rain and
snow, on Direct3D 12 and Vulkan. At 90 degrees a second and 141 pictures the camera is on average 3.4 degrees (37 ms) farther along than
without it, and off an even turn by 0.003 to 0.04 degrees (0.03 to 0.06 without). The game's memory is the same with the pictures
turned or not (20 of 20 snapshots, but for the clock in a save folder's date).

**Drawing.** A picture between two frames goes into targets of its own, reading as previous frame what the frame reads. The frame's own
picture is drawn only when something needs it: a present that shows it, a shot, or a next frame that reads it or draws over what was
there (a talk overlay, a menu, a movie; `settleTargets`). Such frames get it right after a present (`ps2x::host::setAfterPresent`), so it does not
hold one up. A frame in which nothing moved gets no pictures of its own.

**Cost.** Core i7-9700K and RX 6900 XT, borderless fullscreen at 2560x1440 on 144 Hz displays, a busy street at view distance 4 (the longest),
2026-12-23; pictures a second on average and over the slowest 2 seconds:

| Settings | Asked | Average | Slowest |
|---|---|---|---|
| `auto` | 150 | 149 | 145 |
| `auto`, 16:9, MSAA 4, SMAA | 150 | 147 | 135 |
| `auto`, 16:9, MSAA 4, SMAA, on the display that follows | 141 | 138 | 129 |
| `300` | 300 | 274 | 235 |

The game's own rate stayed at 59.2 or more in all of them. A picture is about 27 to 30 ms behind the game. With the mouse turning all the time
(2026-12-24) the second row became 146 on average and 123 at the slowest, against 148 and 132 without it the same day, and at the default settings it was 150 and 145.

**Checked** (2026-12-22):

* With the deterministic timer the frames themselves are the same with it on and off, and both places of every vertex are the same worked out on
  the processor and on the card, on Direct3D 12 and Vulkan, in snow and in rain (`MMPC_FRAME_HASH=2`, 5,000 frames each).
* `MMPC_SHOT_MOMENT=<0..1>` with `MMPC_SHOT_NATIVE` writes the picture at that moment before the frame too, as `<name>-between.ppm`. At 0
  it should be the frame before: seen from above with much water, 0.4 to 0.8% of the pixels change visibly (by more than 8 of 255) from one
  frame to the next in clear weather and 4 to 5.5% in rain and snow, and between that picture and the frame before under 0.01% in clear weather, up to
  0.3% in snow, and in rain under 0.02% or, when the splashes change picture, 0.8%.
* `MMPC_FRAME_PACING=1` logs how evenly pictures are presented and go along the game's timeline.

For tests, `MMPC_DISPLAY_HZ=<rate>[:<presents>]` takes the display's rate as that (for the first `<presents>` presents only when given, then the
display's own).

## Native only (N5)

`MMPC_RENDERER=native` also turns on a frame skip that skips every frame (`patches/0157`, `ps2xFrameSkipSetAlways`): the
emulated VU1 runs no program and the emulated GS draws no primitive, while VIF unpacks, image transfers, CLUT loads and
GS register writes all still happen (patch 0145's machinery), and the vertical blanks keep their place in real time.

* The game state is unchanged by it: with the deterministic timer (`PS2X_TIMER0=frame`), 20 snapshots of a loaded city
  under the explore autoplay (GameUpdate every 300 frames, 6,000 frames) are byte for byte the same in RDRAM and the
  scratchpad with the native renderer alone and with the emulated picture (`tools/lockstep_compare.py`).
* Speed, explore autoplay in a snowy city: the game holds 59.5 to 60 frames a second and the native renderer draws 113 to
  120 of every 120 (the game thread spends about 0.5 to 1.3 ms of a frame in the renderer, the render thread about 10 ms).
  The emulated build in the same run keeps the game near its speed by frame skip but draws 28 to 50 frames in every 120,
  each taking 28 to 49 ms.
* Nothing the programs set is lost. Each transfer takes FRAME, XYOFFSET, SCISSOR, ZBUF and TEST of both contexts from
  the emulated GS, which sees the game's own register writes but not what the skipped VU1 programs would have sent.
  The programs set none of those five: the only register writes in what they send are PRIM and TEX0_1, and the
  `MMPC_RENDER_VU1TEST` comparison checks every GIF tag's register list against captured runs. A program the renderer
  has no native version of draws nothing (counted per program: "runs without a native program" in the renderer's
  timing line).
* The emulated picture is not fetched either: the window loop leaves it in the GS (`ps2x::host::setFrameWanted`,
  `patches/0177`), where it was copied and uploaded every vertical blank before without ever being shown.
