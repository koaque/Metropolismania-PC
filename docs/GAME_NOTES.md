# Game notes: Metropolismania (USA)

Everything here is for **SLUS-20377, disc VER 1.02** (boot ELF `SLUS_203.77`, file CRC32 `4FA3F727`, PCSX2 CRC `46FFB836`, SHA-1 `87ac40401d22a5745d09d94f52f6c1519748de8b`). Addresses do not carry over to other regions or revisions.

## Disc layout

CD-ROM, Mode 2, 2352-byte sectors, ISO 9660 volume `1_02`, publisher `NATSUME INC.`, mastered 2002-08-12. 143 files.

| Path | Contents |
|---|---|
| `SYSTEM.CNF` | `BOOT2 = cdrom0:\SLUS_203.77;1`, `VER = 1.02`, `VMODE = NTSC` |
| `SLUS_203.77` | Boot ELF, 777,264 bytes |
| `SYS/` | `IOPRP243.IMG` and IOP modules (below) |
| `DATA/` | `FONT1022.GF`, `FONT1220.GF`, `FONT1222.GF`, `GROUND.TEX`, `SPLASH.TEX`, `SPOT.TEX`, `WATER.TEX`, `STATIC.ICO` (memory card icon) |
| `DATA/A3D/` | `CHAR.A3D` (15 MB), `CHAROBJ.A3D`, `OBJECT.A3D`, `SKY.A3D`, `JUNK.A3D`, `DESTRUCT.A3D` |
| `DATA/A3D/INTRO/` | Title, loading and logo assets (`NATSUME.TEX`, `MF_US.TEX`, `LOGO.TEX`, `TITLE.A3D`, `TITLE.TEX`, ...) |
| `DATA/BIN/` | Game tables: `WORDS*.BIN` (text), `FAMILY.BIN`, `GOODS.BIN`, `EVENT.BIN`, `SCHEDULE.BIN`, `STAGE.BIN`, `PROFILE.BIN`, `CLAIM.BIN`, `COLLI.A3L`, `MYHOME.A3L`, ... |
| `DATA/MPEG/` | `OPENING.PSS`, `MISSION1-5.PSS`, `ENDING.PSS` (about 470 MB total) |
| `DATA/SOUND/` | `SE.BD` plus `HD/`, `BD/`, `SQ/` folders (24 songs each: synth header, sample bank, MIDI sequence) |

## Boot ELF

- One `PT_LOAD` segment: vaddr `0x00100000`, 0xBDA00 bytes in the file, 0x618280 bytes in memory (BSS up to `0x00718280`). The segment is read/write/execute, so Ghidra treats data as code unless told otherwise (see `config/layout.toml`).
- Stripped: `.symtab` and `.strtab` are empty, and there is no `.mdebug`.
- Compiler: Metrowerks CodeWarrior, `.comment` = "MW MIPS C Compiler (2.4.1.01)". The Metrowerks C++ runtime is linked (`__construct_array`, `__throw`, exception tables).
- Sony SDK 2.4.x libraries: libkernl 2430, libcdvd 2420, libgraph 2400, libdma 2400, libipu 2400, libmc 2430, libpad 2410, libscf 2400, libsdr 2400. libvu0 and libmpeg are also present.
- Ghidra finds 2,025 functions on its own. Applying the PS2Recomp analyzer's SDK names adds 66 more, giving **2,091 functions**, plus 12,288 executable labels (resume points and switch cases).

### Memory map highlights

| Range | Contents |
|---|---|
| `0x00100008` | `_start` (entry) |
| `0x00100000-0x00102700` | Metrowerks C++ runtime |
| `0x00102710-0x00105820` | libgraph, libdma, libvu0 |
| `0x00105880-0x0010D6E8` | libmpeg / libipu (movie decoding) |
| `0x0010D960-0x0010E1D0` | Kernel syscall wrappers (`SetGsCrt`, `CreateThread`, `FlushCache`, ...) |
| `0x00110000-0x00116xxx` | libkernl SIF (RPC, IOP heap, module loading, IOP reboot) |
| `0x0011A490-0x0011B9F0` | libcdvd |
| `0x0011BBF8-0x0011DC90` | libpad, libmc |
| `0x001A3C58` | End of EE code (`sceScfGetLocalTimefromRTC` ends here) |
| `0x001A3E98-0x001AB1B8` | **VU microcode** (about 29 KB, 26 programs end with an E-bit upper instruction; two large blocks of about 11.5 KB and 10.5 KB fit VU1's 16 KB micro memory) |
| `0x001AB5C0` | String `PsIIlibkernl2430`, then more code from `0x001AB5D8` |
| `0x001BAE80`, `0x001BCD90` | Static initializers (code placed after data by the Metrowerks linker) |

## Boot sequence (from call analysis)

`mm_App_ctor` (`0x00185740`):
1. `sceSifInitRpc`.
2. `sceSifRebootIop("cdrom0:\SYS\IOPRP243.IMG;1")` and `sceSifSyncIop`.
3. `sceSifInitIopHeap`, `sceFsReset`.
4. `sceSifLoadModule` for `SIO2MAN`, `PADMAN`, `MCMAN`, `MCSERV`.
5. `sceCdInit`, `sceCdMmode`.
6. `sceGsResetGraph`, `sceGsResetPath`, `sceGsSetDefDBuffDc`, `sceDmaReset`.
7. Calls `mm_InitSound`.

`mm_Sound_Init` (`0x0018F4A0`) calls `mm_Sound_LoadModules` (`0x0018F280`), which loads `LIBSD`, `SDRDRV`, `MODHSYN`, `MODMIDI`, `MODSEIN` and `YYSOUND` with `sceSifLoadModule`, printing "loading xxx.irx failed" on error. It then binds the game's sound RPC with `sceSifBindRpc`.

`mm_Movie_FileOpen` (`0x0019ED60`) resolves files with `sceCdSearchFile` and falls back to `sceOpen`/`sceLseek` ("Cannot open '%s'(sceCdSearchFile)").

## Game flow (from Ghidra decompilation)

- `mm_Main` (`0x0012AE20`): `mm_App_ctor`, then builds the game object on its stack (vtable `0x001BCE60`) and enters `mm_MainLoop` (`0x001854E0`), which never returns.
- `mm_MainLoop`, every frame: pad update, file pump (`mm_FileQueue_Pump`), memory card queue pump (`mm_McQueue_Pump`), the YYSound command flush (`mm_SoundCmd_Flush`), `sceGsSyncPath`, then the game object's `+0xC` method `mm_GameUpdate` (`0x0012ABA0`), then double-buffer swap of a 640x448 interlaced display (640x224 fields).
- Display: interlaced, SMODE2 = 3 (one 640x224 buffer per field, read every line). Two double buffers exist:
  - `0x001F5790`, swapped by `mm_MainLoop` once per game frame (`sceGsSetHalfOffset` = `0x00103730` and `0x00103998` on the draw environments, then `sceGsSwapDBuffDc`).
  - `0x00717DC0`, swapped by the VSync interrupt handler `0x0019C4C0` on every field, picking the buffer from the GS CSR FIELD bit. The handler then DMA-sends a prebuilt display list for that field: `mm_Movie_PictureQueueFront(0x00717DA0)` returns the current frame packet, and the two field packets sit `0x1C900` bytes apart (`+0x40` and `+0x1C940`). The city uses this path, so the same scene packet is re-sent (VIF1, VU1 and GS work included) on every field while the game logic runs much slower.
  - Buffer layout from `sceGsSetDefDBuffDc` (HLE in the runtime): frame buffers at pages `0x0` and `0x46`, Z buffer at `0x8C`. The odd-field buffer is drawn with OFY `0x7908` (half a line lower than `0x7900`).
- `mm_GameUpdate` is a state machine at `object+4`: 0/1 create the title scene, 2 run it, 3/7 create the stage scene, 4 run it, 5/6 create and run the city scene. Scene A is the boot/title flow; its sub-state lives at `sceneA+0xC0`:
  0 load title assets (`DATA\A3D\INTRO\*`, ground/water textures) and start `TITLE.SQ/HD/BD`; 1 memory card check; 2-5 logos and title; 6 title menu; 9/10 New Game / Continue (calls the city init functions, with a loading gauge); 11/12 hand over to scene B.
- Memory card access goes through a 64-entry async command queue at `0x001F5CF0` (`mm_McQueue_*`), pumped once per frame with non-blocking `sceMcSync`. The card manager (`mm_McManagerUpdate`) lists each card one entry per call with `sceMcGetDir(port, "*", mode = 0, 1, 2, ...)` and looks for the game's save directory and its `icon.sys` (964 bytes).
- Pad: `mm_Pad_Update` turns the pad's button bytes into `(data[2] << 8 | data[3]) ^ 0xFFFF`, so Cross = `0x0040`, Start = `0x0800`, and analog sticks add bits `0x100000`-`0x800000`.
- Files: `mm_File_Open` (`0x00184590`) opens `cdrom0:\...` with `sceOpen`; reads are pumped asynchronously by `mm_FileQueue_Pump`.

## Claims: why buildings stay or fall (from the port)

Every building type has a list of claims (`CLAIM.BIN` section B, `BuildingType.claimB`) and a list of what it supplies
(section C, `claimC`); each claim names an item (or, from `0x8000`, a group of items), a value and a reach in tiles
around the footprint. Building categories (`BuildingType.category`, from `STRTYPE.BIN`): 0 ground, markers and the
player's home, 1 office, 2 factory, 3 fishing port, 4 field, 5 home, 6 inn, 7 lessons and leisure, 8 shop,
9 restaurant, 10 public service.

- Homes need public services (hospital, police, a playground, schools), shops, restaurants, places to spend time and
  jobs within their reach; shops, offices, restaurants and services need residents (or staff) nearby, usually the
  claim with the largest value.
- A claim with `wish` set works the other way: what the neighbours supply counts up toward it. A home's wish claim on
  factories within 4 tiles is a complaint about them; building a factory there makes it worse.
- `mm_BldgClaims_Pick` draws one of the building's claims, weighted by how much of each is still unmet (a fully met
  claim cannot be drawn). `mm_BldgClaims_Evaluate` raises that claim's meter every evaluation; once a supplier within
  reach meets it, the claim ends. At 255 the meter holds for the hold time, then the claim settles: the building
  falls (`mm_MapObjects_Tick` lays rubble in its place) and the city's pending approval drops.
- Ground that can be built over (wasteland, leveled land, road, rubble, keep out) has building type flag 4.

## Applicants and introductions (from the port)

- The applicant list holds 32 families. `mm_Applicants_Add` drops a family when it is full, so an introduction taken
  then is lost. The panel has no way to turn an application down.
- A waiting applicant (state 2, at most three at a time) settles by itself only on leveled ground of its building's
  size (`mm_BldgLeveled_Tick`); otherwise it waits for the player to place it.
- Each family member has up to 16 acquaintances. "Introduce me!" offers the first of them that can apply
  (`mm_Family_PickIntroduction`; `mm_Family_CanApply`: its type's stage reached, not in the city, never left it, not
  applying). A resident on the map carries their offer (`MapPerson.introduces`). Accepting ("Please introduce me!")
  makes it an applicant (`mm_WordsFn_InviteIntroduced`). The entry is hidden while the member is under 13 or their
  friendship is below 24.
- A family whose building fell and who left (`mm_Family_HasLeft`) never applies again.
- A call from the Town's Pages (laptop entry 4) is a chat with a known family, not an invitation: the introduction
  comes from "Introduce me!", and an old contact outside the city may offer to move in themselves.
- A family told No calls again and again. A ringing call ends with Circle (answer), Square (let it go) or after 600
  frames (`mm_PhoneCall_Update`).
- Stage flag 2 (the game's own debug unlock, laptop entry 13) stays set until a new game (`mm_Stage_Reset`).

## The Crazy Cult (event 18, from the port)

- **Start.** The city clock queues it (`mm_CityScene_TickClock`, every 110 ticks) only while approval is 100 to 117, the
  city is not popular (flag 4, set at 118 and kept until approval falls below 100) and no farewell party is on (flag 8),
  with at least 100 residents. It takes the first story slot when that is free or holds an event of lower priority
  (`mm_Event_Trigger`), and happens once per town.
- **Joining.** From the start, every 30 game minutes the next resident in the map's people table without person flag
  0x400 takes it (`recruitNextResident` in `src/port/event_kinds.cpp`): table order, not distance or contact, and not starting
  from a cult member (none lives in town yet). Members are drawn with an extra model part, and the schedule step that
  picks an outing sends them to the nearest building of claim item 0x24, "hall", whose only suppliers are the Shadow
  Monk's Home and the Crazy Cult homes (`mm_Person_ChooseDestination`). Joining stops after phase 16; the event's end
  clears the flag from everyone (`mm_EvCrazyCult_End`).
- **Phases** (`EvCultData`, `mm_EvCrazyCult_*`). Actors: 0 Harapa (the Zen Monk), 1 the guru Dora bieda (the Shadow Monk),
  2 to 5 Asuka, Rouran, Uru and Menphis (the four Crazy Cult families). A talk offers actor 2's family (answer mode 0); 2 and 3 wait for its home and person; 4 to 7:
  from 7:00 the next day actor 2 calls (calls come back until answered) and brings actor 3 (mode 1); 8 and 9 wait for
  that home and person; **10 waits until every resident has joined**; 11 to 14: actor 3 calls and brings actors 4, 5
  and 1 at once, which needs three free places on the applicant list (modes 2 and 3); 15 and 16 wait for their homes and
  persons; **17 waits until the player has talked to each of those three** (mode 5, metBits); 18 to 21: the Zen
  Monk calls, moves in (mode 4) and is found; the steps after that run in the talk scripts, with the Zen Monk calling
  from 7:00 the next day until answered (27 to 29).
- **The ending, from the talk scripts** (WORDSEVE.BIN kind 18, `tools/words_dump.py`). The phase picks each cult
  character's line. The Zen Monk is Harapa, who wrote the "script" the cult abuses: his call (phase 19) asks to move
  in; at 22 he teaches it, a "Mondo": chains of yes/no questions whose answers must not contradict each other (a
  contradiction is "Wrong!" and the chain starts over). Then the player challenges Asuka (23), Uru, Rouran, Menphis and
  last the Guru, Dora bieda (27), each a Mondo where a contradiction loses ("You lose!", try again). Harapa then calls
  ("You've saved the town!") and the event ends ("Town came back to reality!", `WordsFn_FinishTalkEvent`), which
  clears everyone's flag.
- Asuka, the first cult member, cannot be turned down: "I'm not interested" gets "Don't say that! Asuka is a lovely
  man!" and the same question again. With 32 applicants already, accepting ends the talk without adding him, and the
  offer comes back.
- The flag lives on the town's people, not on the families: a town that ends with the event unfinished takes it with
  it, and a later town can start its own (seen in the mission bot's runs: stage 2 left it at phase 10, stage 5 began a
  new one from phase 0 with the same families).

## The other stories (events 3, 6, 8, 12, 13, 15 to 17 and 19, from the talk scripts)

Who the numbered actors of an event are is not in the code. The scripts say it (WORDSEVE.BIN, one block per event kind and character
type, the lines picked by actor and `EventData.var`; `tools/words_dump.py` writes them to `work/words/events.txt`), and FAMILY.BIN
has the names. `src/port/event_kinds.cpp` names each cast at its top and says at each phase what happens.

| Event | Actors | The story |
|---|---|---|
| 3 Delivery Man | 0 the shop, 1 the customer | In rain or snow a noodle, sushi or pizza bar has the player deliver a dish within two hours and bring the money back within one more |
| 6 Finds missing children | 0 the parent, 1 the child, 2 the family's first member | A child walks off during a phone call and follows the player home, or the parent, from 20:00, comes to meet them |
| 8 Shopping | 0 the resident, 1 to 4 the sellers | The player buys up to four goods and gets the money for them in advance |
| 12 Adoption | 0 the boss | Recruitment, by the look of it: the boss' lessons by phone, then six specialists who settle complaints (internal medicine, police, playground, printing company, daycare, primary school) |
| 13 Noodles | 1 the owner, 2 his son Jin, 3 Anzu, 4 to 6 the reporters, 7 to 9 their offices | Three reporters fail to get an interview, Jin leaves after a quarrel, Anzu finds him and takes his place in the shop, falls ill, and the two come back to marry |
| 15 Cave Man | 0 Hikaru, 1 Sayaka, 2 Yamazaki, 3 Mama Shibata, 4 Hikaru's mother, 5 the professor, 6 the playground, 7 the cave man | Food goes missing: the children feed somebody in a hole in the playground, who gave them a red stone |
| 16 Alien | 0 the child, 1 the supermarket, 2 the restaurant, 3 the school, 4 the police, 5 the alien | A theft of chili peppers leads to the shed behind the school |
| 17 Thief | 0 the thief, 1 and 2 the police officers, 3 the family robbed | The thief lives in one of the two special Studio Appartments |
| 19 Farewell Party | 0 the boss, 1 the player's best friend, 2 the guest who spoke last | The player's own, before the next town |

- The restaurant of the alien story is the one the player shows the child: the first of the four kinds with chili peppers (Pasta
  Restaurant, Curry House, Thai Restaurant, Mexican Bistro) they stand at together, whichever the event had picked at its start.
- `mm_EvActor_Phone`: an actor's call rings for 60 game minutes, then the phase goes back and it comes again.
- Person flag 0x20 follows `MapPerson.follow`, or the player when that is none. 0x200 marks the one who leads (a parent on the way to
  daycare, or bringing a lost child home).

## Hand-identified functions (config/symbols.csv, source = manual)

| Address | Name | Evidence |
|---|---|---|
| `0x0011B360` | `sceCdDiskReady` | Contains "Libcdvd bind err CdDiskReady" |
| `0x001159B8` | `sceSifLoadModule` | 32-byte wrapper directly after `_sceSifLoadModule` (0x00115790), passes a stack slot for the module result; called 12 times by the sound loader with `cdrom0:\SYS\*.IRX` paths |
| `0x001159D8` | `sceSifLoadStartModule` | Sibling wrapper of `_sceSifLoadModule` that passes the caller's result pointer through |
| `0x00185740` | `mm_App_ctor` | References `IOPRP243.IMG`, `SIO2MAN/PADMAN/MCMAN/MCSERV.IRX`; calls the SIF, CDVD and GS init functions above |
| `0x0018F280` | `mm_Sound_LoadModules` | References the six sound IRX paths and their "loading ... failed" messages |
| `0x0018F4A0` | `mm_Sound_Init` | Calls `mm_LoadSoundModules`, `sceSifInitRpc`, `sceSifBindRpc` ("error: sceSifBindRpc") |
| `0x0018E1B0` | `mm_SoundCmd_Flush` | Sends the queued YYSound commands; builds the `cdrom0:\DATA\SOUND\{,HD,BD,SQ}\` paths |
| `0x0019DE10` | `mm_PlayMissionMovie` | References `DATA\MPEG\MISSION` and `ENDING.PSS` |
| `0x0019DFA0` | `mm_PlayOpeningMovie` | References `DATA\MPEG\OPENING.PSS` |
| `0x0019ED60` | `mm_Movie_FileOpen` | See boot sequence |

Independent check: the SDK functions found from their own diagnostic strings (`sceGsSyncPath`, `sceGsPutDrawEnv`, `sceGsSetDefDispEnv`, `sceDmaSend` and the rest of libdma, `sceCdSearchFile`, `sceCdInit`, `sceCdReadClock`, `sceCdSt*`, `scePadInit`, `scePadPortOpen`, `sceMcInit`, `sceSdRemoteInit`) match the PS2Recomp analyzer's signature names at the same addresses in every case.

## Known patches from PCSX2

From `PCSX2/pcsx2_patches` (`SLUS-20377_46FFB836.pnach`, widescreen by Arapapa):
- `0x0012A92C`: X field of view constant (`lui t2, 0x3F80` to `0x3F40` for 16:9).
- `0x00185E04`: render fix (`lui v1, 0x3F80` to `0x3FB0`).
- `0x0012A42C`: zoom (optional).

## Leads for later milestones

- `ps2_analyzer` suggests 21 "potential self-modifying code" NOP patches (`0x0011AC68` ... `0x0013E238`). Checked: all 21 are ordinary `sw` stores to globals (libcdvd command state, the libmc busy flag in every `sceMc*` call, `__malloc_lock`/`__malloc_unlock`). They are flagged only because the single load segment is marked executable, so writes into `.data` look like writes into code. **Do not apply them**: they would break memory cards and malloc locking.
- `ps2_analyzer` also emits 216 instruction-to-MMIO hints and one jump table at `0x001B54F0` (89 entries). The Ghidra flow does not use them yet.
- `YYSOUND.IRX` (187 KB) is a custom sound driver, the largest IOP module; expect sound work there (M7).
- Texture format (`.TEX`): see [rootlm/metropolismaniaresearch](https://github.com/rootlm/metropolismaniaresearch) for the palettized layout.
