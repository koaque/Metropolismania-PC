# char

People and the player character.

- Character types come from `DATA\BIN\CHARTYPE.BIN` (`CharTypeRecord`, 0x18 bytes: the kind (0 plain, 1 a person, 2 a
  vehicle), the voice, the flags, a person's walking speed, four model parts and three restart frames).
  `CharClass.restartFrames` gives the frame a looping animation starts over at, by the person's look. Class objects sit in the table at gp `0x001BDA3C`; vtables: base `0x001BCE70`, vehicles (kind 2)
  `0x001BCE90`, class 1 (people) `0x001BCEB0`; slots `+8` dtor, `+0xC` update, `+0x10` draw, `+0x14` drawAt (at a given matrix, in the talk views).
- People are the 0x30-byte records in the map object (`map`): `+0` x, `+8` z, `+0x10` next person on the tile,
  `+0x12` own index, `+0x14` home, `+0x16` building they are in (`0x3F80` = outside), `+0x1E` destination,
  `+0x20` follow target, `+0x22` flags, `+0x24` character type, `+0x26` schedule state, `+0x27` activity,
  `+0x28` the building the person heads for, `+0x2A` family, `+0x2C` family this resident can introduce, `+0x2E` member, `+0x2F` friendship status byte.
- The person flags, the schedules and the activities are named in `src/port/game_constants.h` (`person_flag`, `schedule`,
  `activity`). A family member's flag 1 (`FAMILY.BIN`) is the gender, set for women; it picks a spouse's schedule.
- `CHARTYPE.BIN`'s flags: 1 a vehicle (only type 52), 2 a small child (types 1 and 2, ages 0 to 6).
- Person flag `0x1000` means drawn since the last update: the draw sets it and the update clears it. A drawn person
  walks properly and a drawn vehicle steers every frame (`mm_Vehicle_MoveDrawn`); the others move more coarsely
  (`mm_Vehicle_MoveUndrawn` steers one frame in four).
- `mm_Person_*` moves people between home, work and other buildings by their schedules (`mm_Schedule_*`) and path
  waypoints (`mm_Path_*`, walkable tiles have flag `0x10`).
- `mm_Player_*` is the player: walking, turning, picking the building or person in front, placing bag items and homes
  for applicants.
- `mm_Stamina_*`: the player's stamina record (`0x001BDBB8`, maximum 399999). Eating restores it; sleeping at home
  refills it (`mm_MyHome_Close` in `talk`).
- `mm_StatusByte_*`: the friendship status byte (bits 0-1, bits 2-3, level in the high nibble).

<!-- Generated below by tools/map_docs.py from config/port_status.csv. Edit function notes there, not here. -->

## Functions

84 functions (verified 84). Blocks: 19 can reach a thread switch, 2 make indirect calls that were not followed; both wait for native threading (P6) before porting.

| Address | Function | Size | Blocks | Notes |
|---|---|---:|---|---|
| `0x0012E370` | `uint16_t mm_Path_PickRoadLink(CharClass *cls, CityScene *city, MapObject *target, MapObject *from, MapPerson *person)` | 1092 | no | the road link to take from one road block towards another: follows each link through bends, up to 9 blocks, nearest junction wins (was mm_Path_ScanLine) |
| `0x0012E7D0` | `uint16_t mm_Path_NextWaypoint(CharClass *cls, CityScene *city, MapPerson *person, int tile)` | 1588 | no | the person's next waypoint towards its building (inside), every 8th frame (else 0x4000): road entrance, shared links or mm_Path_PickRoadLink on roads, nearest road off them; sets walkTile and previousTile |
| `0x0012EE20` | `float mm_Path_TileDistance(int unused_a0, uint32_t tileA, uint32_t tileB)` | 176 | no | the distance between two tiles on the ground plane (VU0) |
| `0x0012EED0` | `void mm_CharType_Slot18(CharClass *cls)` | 8 | no | base slot18: empty |
| `0x0012EEE0` | `void mm_CharType_DrawAt(CharClass *cls)` | 8 | no | (cls) base drawAt slot (vtable 0x1BCE70 +0x14, kept by the class at 0x1BCE90): empty |
| `0x0012EEF0` | `void mm_CharType_Draw(CharClass *cls)` | 8 | no | base draw slot: empty |
| `0x0012EF00` | `int mm_CharType_Update(CharClass *cls)` | 8 | no | base update slot: returns 0 |
| `0x0012EF10` | `CharClass *mm_CharType_dtor(CharClass *cls, int16_t deleteFlag)` | 76 | yes | base vtable 0x1BCE70; delete when the flag is > 0 |
| `0x0012EF60` | `CharClass *mm_CharType_ctor(CharClass *cls, CharTypeRecord *record)` | 180 | no | base vtable 0x1BCE70; four model parts from the table 0x1F3B90 by record bytes 8/9/10/14, sizes from bytes 11-13, ids from bytes 2/4/0x14 |
| `0x0012F020` | `void mm_Vehicle_UpdateSpeedUndrawn(CharClass *cls, CityScene *city, MapPerson *vehicle, MapObject *obj, int dir, float dx, float dz)` | 3808 | no | a vehicle's speed (speed) for its next step: brakes behind vehicles heading the same way, at junctions against the lights (trafficPhase), gains on straight road; direction 4 tests the tiles around (mm_Char_CheckNeighbourTile) |
| `0x0012FF00` | `int mm_Char_CheckNeighbourTile(CharClass *cls, CityScene *city, MapPerson *person, int x, int z)` | 440 | no | whether, on the tile (x, z) or the eight around it, someone with a higher index who is outdoors and that is a vehicle stands within 0.8 of `person` |
| `0x001300C0` | `void mm_Vehicle_UpdateSpeedDrawn(CharClass *cls, CityScene *city, MapPerson *vehicle, MapObject *obj, int dir, float dx, float dz)` | 3808 | no | mm_Vehicle_UpdateSpeedUndrawn with gentler rules (brake 80, slow 20, follow at a 20th, gain 10), for a drawn vehicle |
| `0x00130FA0` | `void mm_Vehicle_MoveUndrawn(CharClass *cls, CityScene *city, MapPerson *vehicle, MapObject *obj, int tile)` | 2300 | no | a vehicle not drawn since its last update (person flag 0x1000 clear): on one frame in four steers for the waypoint or, on road, back into its lane (turning up to 0.16), sets the speed (mm_Vehicle_UpdateSpeedUndrawn), then moves along its heading and leaves the old tile's list |
| `0x001318A0` | `void mm_Vehicle_MoveDrawn(CharClass *cls, CityScene *city, MapPerson *vehicle, MapObject *obj, int tile)` | 2280 | no | a vehicle drawn since its last update (flag 0x1000): the same steering every frame, turning up to 0.04, with mm_Vehicle_UpdateSpeedDrawn |
| `0x00132190` | `void mm_Vehicle_Draw(CharClass *cls, CityScene *city, MapPerson *person, Vec4 *colour, int flags, Vec4 *place)` | 612 | no | (cls, city, person, colour, flags, place) the vehicle class's draw slot: an instance of the vehicle on the terrain (height from mm_Map_SampleHeight), within the draw range (0x1BD980) |
| `0x00132400` | `void mm_Vehicle_Update(CharClass *cls, CityScene *city, MapPerson *vehicle, uint32_t timeFlags)` | 1048 | yes | (cls, city, vehicle, timeFlags) the vehicle class's update slot: moves the vehicle (mm_Vehicle_MoveDrawn or mm_Vehicle_MoveUndrawn by the drawn flag) and updates its tile |
| `0x00132820` | `CharClass *mm_Vehicle_dtor(CharClass *cls, int16_t deleteFlag)` | 96 | yes | vtable 0x1BCE90, then the base destructor |
| `0x00132880` | `CharClass *mm_Vehicle_ctor(CharClass *cls, CharTypeRecord *record)` | 52 | no | (cls, record) the vehicle class (CHARTYPE.BIN records of kind 2, 0x24 bytes; mm_CharType_LoadAll): the base constructor, then vtable 0x1BCE90 |
| `0x001328C0` | `void mm_CharType_LoadAll(void)` | 416 | yes | loads DATA\BIN\CHARTYPE.BIN and creates one class object per 0x18-byte record (kind 0 base, 1 people, 2 vehicles) in the table at gp 0x1BDA3C |
| `0x00132A70` | `void mm_Person_CheckBuilding(CharClass *cls, CityScene *city, MapPerson *person)` | 244 | yes | a person inside a building (not 0x3F80) is checked against the schedule: nothing happens for a person with flag 0x20 or 4, or with flag 0x200 while the city's clock is below 0xC4E0, or whose activity is the building's one |
| `0x00132B70` | `void mm_Person_TickCounters(CharClass *cls, CityScene *city, MapPerson *person)` | 300 | no | the talk status tick (status), the cooldown countdown, and with city flag 4 the family a resident introduces (introduces) phones to ask about moving in (up to 4 calls) |
| `0x00132CA0` | `int mm_Person_ProbeTile(CharClass *cls, CityScene *city, MapPerson *person, uint32_t tile)` | 248 | no | whether someone with a higher index stands within 0.25 of `person` on the tile it would step onto. The list is walked in index order: the first lower or equal index ends the search |
| `0x00132DA0` | `void mm_Person_Walk(CharClass *cls, CityScene *city, MapPerson *person, MapObject *obj, int tile)` | 3528 | no | a person's walk each frame: aims at the building on its waypoint (or the followed person), keeps to a pavement lane on road, steps aside when the tile ahead is taken, turns and steps at its class's walking speed |
| `0x00133B70` | `void mm_Person_UpdatePose(CharClass *cls, CityScene *city, MapPerson *person, int unused_a3, int tile)` | 780 | no | on every 8th frame (by the person's index), turns the person towards the middle of the building on the tile it walks to and moves it one step along its facing (VU0, the matrix times the step vector): the class's walking speed plus (index & 3) / 2000, times 8, doubled while running (flag 0x80). A person that left `tile` is unlinked from it, unless flag 0x800 holds it there |
| `0x00133E80` | `void mm_Person_DrawAt(CharClass *cls, CityScene *city, MapPerson *person, uint32_t family, uint32_t member, Vec4 *matrix, Vec4 *colour, int32_t *mesh, float *phase)` | 700 | yes | (cls, city, person, family, member, matrix, colour, mesh, phase) people's drawAt slot (vtable 0x1BCEB0 +0x14), at a given matrix in the talk views: as mm_Person_Draw with a pose already chosen; the class's part and the schedule byte are those of the person, or (with none) of the family and member given: the member's look (FamilyMember look) when set, else by the family's parity (as in mm_Person_Draw). The pose of the talk session for the family and member is fetched into a local (claim state first for a person) |
| `0x00134140` | `void mm_CharType_TickSlots(void)` | 92 | no | counts down the 25 character type slot timers (0x1C5310) and frees a slot (0x1C5110 = 6000) when its timer reaches 0 |
| `0x001341A0` | `void mm_CharType_ClearSlots(void)` | 184 | no | frees all 25 character type slots (0x1C5110 = 6000) and clears their timers (0x1C5310) |
| `0x00134260` | `void mm_Person_TurnToPlayer(CharClass *cls, CityScene *city, MapPerson *person)` | 896 | no | turns a person's model part (nodes 0 and 3) to face the player, blended 9:1 with the direction kept in its slot (0x1C5110/0x1C5180/0x1C5310) (was mm_Person_BuildPose) |
| `0x001345E0` | `void mm_Person_Draw(CharClass *cls, CityScene *city, MapPerson *person, Vec4 *colour, int mode, int32_t *position, int animation)` | 1088 | yes | class 1 draw slot: person instances on the terrain, within the draw range |
| `0x00134A20` | `void mm_Person_Update(CharClass *cls, CityScene *city, MapPerson *person, uint32_t timeFlags)` | 3032 | yes | class 1 update slot: a person's behaviour per tick: target building, walking, waiting, random choices |
| `0x00135600` | `CharClass *mm_Person_dtor(CharClass *cls, int16_t deleteFlag)` | 96 | yes | vtable 0x1BCEB0, then the base destructor |
| `0x00135660` | `PersonClass *mm_Person_ctor(PersonClass *cls, CharTypeRecord *record)` | 136 | no | base constructor, vtable 0x1BCEB0, walkSpeed = the record's walkSpeed / 1e6 |
| `0x0013C010` | `void mm_TalkStatus_NewYear(uint8_t *status)` | 64 | no | the first day of the year: time levels 12 and 13 rise once (14 is the top) |
| `0x0013C050` | `void mm_TalkStatus_NewDay(uint8_t *status)` | 48 | no | midnight: today's talk count clears |
| `0x0013C080` | `void mm_TalkStatus_Tick(uint8_t *status)` | 108 | no | ten minutes of city time pass: the time level rises up to 12 (two hours); from level 2 (twenty minutes) the recent talk count clears |
| `0x001439D0` | `int mm_Player_FloorBelow(CityMap *map, float *position, Vec4 *hit, float lift)` | 1048 | indirect | the object surface the player stands on: each object on the 3 x 3 tiles round it is asked (floorBelow slot) whether a segment from the position up by 0.9 (heights grow downwards) crosses its mesh; *hit gets the highest crossing, whose y the player is put at |
| `0x00143DF0` | `int mm_Player_NearestObject(CityMap *map, float *position, Vec4 *hit, float *distance, float radius)` | 1144 | indirect | the nearest hit among the objects round the player: *distance starts at 100 and takes the smallest distance an object's type reports (nearestHit slot, with the hit point and the distance as outputs); *hit gets the hit point (four words). The answer is whether anything was hit |
| `0x00157D80` | `void mm_Player_LoadState(Player *player, McManager *mc)` | 20 | no | reads 0x38 bytes from the save file |
| `0x00157DA0` | `void mm_Player_SaveState(Player *player, McManager *mc)` | 20 | no | writes 0x38 bytes |
| `0x00157DC0` | `void mm_Player_GetMatrix(Player *player, Vec4 *matrix)` | 40 | no | the player model's matrix (model) |
| `0x00157DF0` | `void mm_Player_PlayFootstep(Player *player, CityScene *city)` | 528 | no | footsteps on frames 10/30 of the walking animations (4-7) and frame 10 of 8-11, on the ground only: variant by the object on the tile, the water level and snow |
| `0x00158000` | `void mm_Player_UpdateAction(Player *player, Vec4 *move, CityScene *city)` | 880 | no | the player's animation from its movement, pad direction and height (idle 0-2, moving 4-15), advances its frame; sound 5 while walking with pad 0x40 |
| `0x00158370` | `void mm_Player_PickTarget(Player *player, CityScene *city)` | 1704 | no | keeps or drops the player's target (gone, or 30 frames off the heading by pi/8), then steps a ray along the heading: a flag-0x40 building it hits, or while walking the nearest resident within 0.3 of the ray; sets the city cursor |
| `0x00159320` | `void mm_Player_SetMode(Player *player, int mode)` | 56 | no | (player, mode) mode `mode` (-1 = previous), remembers the previous mode, resets the mode timer |
| `0x00159360` | `int mm_Player_GetMode(Player *player)` | 8 | no | current mode |
| `0x00159370` | `void mm_Player_Draw(Player *player, CityScene *city)` | 100 | no | (player, city) the player's model, animated while there is room for it, lit, in the bag's outfit |
| `0x001593E0` | `void mm_Player_Move(Player *player, Vec4 *move)` | 1896 | no | the player's grid steps: the pad starts a step (forward/back/sideways 2/speed frames, turns 32 frames); idle, eases onto the block middle and a quarter turn; the step moves the move vector or turns pi/64 |
| `0x00159B50` | `void mm_Player_Turn(Player *player, float *move)` | 428 | no | turning and moving with the pad unless Circle is held: up and down set the z step, the analog stick's sideways bits the x step, right and left turn by 0.02 (wrapping at pi) |
| `0x00159D00` | `void mm_Player_Update(Player *player, CityScene *city)` | 1988 | yes | player per frame by mode: movement, camera, minimap, footsteps, placing items and homes |
| `0x0015A4D0` | `Player *mm_Player_DeletingDtor(Player *player, int16_t deleteFlag)` | 68 | yes | delete when the flag is > 0 |
| `0x0015A520` | `Player *mm_Player_ctor(Player *player)` | 92 | no | model 0x1F3CD4 (model), cleared state |
| `0x0015DB30` | `int16_t mm_Person_FindBuildingInList(CityScene *city, int list, int x, int z, int mode, int16_t skipA, int16_t skipB)` | 444 | no | the nearest building (city-block distance from (x, z), within the list's own range at 0x1B0D30) of tile list `list` whose family lives in the city, other than skipA and skipB. Mode 0 also wants room for visitors (headingHere below the type's maxVisitors), mode 1 room for occupants (occupants below the capacity). Ties go to the later entry. Returns 0x3F80 when none qualifies |
| `0x0015DCF0` | `uint32_t mm_Person_TargetField(CityScene *city, MapPerson *person)` | 800 | no | a farmer's field (type flag 0x80): the target while it is a field of the family with its meter below 120; else, around home, a field of the family with the meter below 60, or a new field of the farm type's fieldType placed where four tiles of ground, wasteland or type 10 lie flat; else home (activity 0) |
| `0x0015E010` | `uint16_t mm_Person_PickShopNearby(CityScene *city, MapPerson *person, int x, int z)` | 436 | no | a shop for someone at (x, z): tile lists from a random one on (64 tries), a shop (type flag 0x40) with a walkable entrance 5 to 9 tiles away, taken with a one-in-three chance; 0x3F80 for none (activity 9) |
| `0x0015E1D0` | `uint16_t mm_Person_TargetSchool(CityScene *city, MapPerson *person)` | 292 | no | the school for the person's schedule state nearest home (tile lists 0x17 to 0x1B: daycare for 2, primary school 3, junior high 4, high school 5, else university), kept as the target with one more heading there; a target of its own other than home stands (activity 4) |
| `0x0015E300` | `int mm_Person_BuildingHasRoom(CityScene *city, MapPerson *person, MapObject *building)` | 212 | no | whether the building stands on a walkable tile and has fewer than four residents inside (people with flag 0x100 not counted) |
| `0x0015E3E0` | `uint16_t mm_Person_TargetVisit(CityScene *city, MapPerson *person)` | 276 | no | where the person goes visiting: a target is kept while its building has room, else (friendship 48 and up, the home's claim meter at level 0, its entrance building with room) the entrance building, else home; home itself is never kept as a target (activity 16) |
| `0x0015E500` | `uint16_t mm_Person_PickUpFromDaycare(CityScene *city, MapPerson *person, int x, int z)` | 456 | no | at the building on tile (x, z), unless it is home, a daycare-age child of the family there follows the person, who waits, and home is the target; otherwise the first daycare (tile list 0x17) with such a child there; 0x3F80 for none (activity 14) |
| `0x0015E6D0` | `int16_t mm_Person_TakeToDaycare(CityScene *city, MapPerson *person)` | 296 | no | a daycare-age child of the family at home (a resident in schedule state 2) heads for its target or school (mm_Person_TargetSchool) and follows the person, who waits for it (flag 0x200); 0x3F80 when there is none (activity 13) |
| `0x0015E800` | `int16_t mm_Person_ChooseDestination(CityScene *city, MapPerson *person, uint32_t *activity, int exclude)` | 1492 | yes | where a resident goes next. The activity comes from the person's schedule entry (mm_Schedule_PickEntry): the clock, shifted by a spread of the person (the square root bits of 6 * family + member, mod 3600), picks the hour, and the row is chosen by the holiday month (+2) and bad weather (+1). It is kept in the person (activity) and in *activity (its low 5 bits) |
| `0x0015EE10` | `uint8_t mm_Schedule_BusinessActivity(CityScene *city, uint32_t family, int member)` | 416 | yes | the activity of the family's building type when the member's schedule byte for this hour has its upper three bits set (at the business), else 0 |
| `0x0015EFB0` | `uint8_t mm_Schedule_MemberActivity(CityScene *city, uint32_t family, int member)` | 384 | yes | the member's activity this hour: the low five bits of its schedule byte (row by the schedule state, column by the hour, variants for holidays and bad weather) |
| `0x0015F130` | `uint8_t mm_Schedule_GetActivity(CityScene *city, MapPerson *person)` | 520 | yes | what the person's schedule makes of the building it heads for (the target, or home with none): the building type's activity when the schedule byte's upper part is not 0, else 0 |
| `0x0015F340` | `uint8_t mm_Schedule_GetBuildingActivity(CityScene *city, MapPerson *person)` | 452 | yes | the same lookup's activity: the low five bits of the person's schedule byte |
| `0x0015F510` | `int mm_Schedule_PickEntry(int family, int member, int homeType, int state, int party, int ill)` | 120 | no | a person's schedule row: 29 during a farewell party, 30 when ill (person flag 0x10), for state 15 the home type's own (15 + its schedule), else the state's row |
| `0x0015F590` | `uint8_t mm_Schedule_Evaluate(uint32_t family, int member)` | 828 | yes | the schedule a family member follows (0 to 0xF): by age (byte +2, in years) 1 under 4, 2 daycare (4 to 6), 3 primary school (7 to 12), 4 junior high (13 to 15), 5 high school (16 to 18); older members by their place in the family (member 0, 1 or the rest), whether the family has a child under 2 or under 6 and whether the member has flag 1. The head of the family, and everyone in homes of type flag 0x400, gets 0xF (the home type's own; 6, university, for a head under 24 in Student Accom) |
| `0x0015F8D0` | `void mm_Schedule_Load(void)` | 68 | yes | loads DATA\BIN\SCHEDULE.BIN |
| `0x00162370` | `void mm_Stamina_LoadState(Stamina *stamina, McManager *mc)` | 20 | no | reads the 0xC-byte stamina record from the save file |
| `0x00162390` | `void mm_Stamina_SaveState(Stamina *stamina, McManager *mc)` | 20 | no | writes it |
| `0x001623B0` | `void mm_Stamina_Tick(Stamina *stamina, CityScene *city)` | 184 | no | stamina +4 drops by stamina/100000 + 1 per tick (not below 0) |
| `0x00162470` | `void mm_Stamina_Eat(Stamina *stamina, GoodsRecord *goods)` | 124 | no | eating goods of categories 0x11-0x14 adds to stamina |
| `0x001624F0` | `int mm_Stamina_Zero(Stamina *stamina)` | 8 | no | returns 0 (8 bytes); only reached by the tail call in mm_WordsFn_StaminaZero |
| `0x00162500` | `int mm_Stamina_HungerLevel(Stamina *stamina)` | 64 | no | 0 below 100000, else a higher level (event "Hunger") |
| `0x00162540` | `void mm_Stamina_Init(Stamina *stamina)` | 24 | no | stamina 399999 |
| `0x00162560` | `void mm_Stamina_CreateGlobal(void)` | 60 | yes | 0x1BDBB8 = new stamina record |
| `0x0019AA80` | `void mm_Person_ExitBuilding(CityScene *city, MapPerson *person)` | 160 | no | (city, person) if person `person` is inside a building: lowers the building's occupant count (occupants) and marks the person outside |
| `0x0019AE50` | `int mm_Person_IsOnOpenTile(CityScene *city, ActorRef *actor)` | 212 | no | whether the actor stands on a building of theirs that does not keep its people inside (type flag 0x40), never while flag 4 is set |
| `0x0019AF30` | `int mm_Person_IsAtBuilding(CityScene *city, ActorRef *actor, ActorRef *target)` | 232 | no | (city, actor, target) person `actor` (6000 counts as yes) stands at building `target` |
| `0x0019B020` | `MapPerson *mm_Person_FindIdleOfType(CityScene *city, MapObject *building, uint32_t charType)` | 136 | no | (city, building, charType) first person of char type `charType` whose home building is free (0x165660) |
| `0x0019B0B0` | `int mm_Person_IsNearBuilding(CityScene *city, MapPerson *person, MapObject *obj, int range)` | 424 | no | (city, person, obj, range) person position within `range` tiles of building `obj`'s footprint |
| `0x0019B260` | `int mm_Player_DistanceToBuilding(CityScene *city, ActorRef *actor)` | 360 | no | (city, actor) tiles between the player and the building of actor `actor` (footprint aware) |
| `0x0019B3D0` | `float mm_Player_DistanceToPerson(CityScene *city, ActorRef *actor)` | 104 | no | (city, actor) distance from the player to person `actor` (sqrt) |
| `0x0019B440` | `float mm_Player_DistanceToPoint(CityScene *city, float *point)` | 80 | no | (city, point) distance from the player to point `point` |
| `0x0019B490` | `float mm_Person_Distance(CityScene *city, ActorRef *actorA, ActorRef *actorB)` | 84 | no | (city, actorA, actorB) distance between persons `actorA` and `actorB` |
