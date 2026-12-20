# city

The city scene and the building simulation.

City scene (`mm_CityScene_*`, object at gp `0x001BDD00`; it is also the `this` of most city code):

| Offset | Meaning |
|---|---|
| `+0x10` .. `+0x24` | mode stack (`mm_CityScene_PushMode`/`PopMode`), depth at `+0x24` |
| `+0x3C` | talk session (`talk`) |
| `+0x48` | laptop, `+0x4C` camera, `+0x50` map object, `+0x54` applicants, `+0x58` player |
| `+0x5C` | vacancies, `+0x60` bag, `+0x64` stamina, `+0x68` event manager, `+0x6C` phone calls |
| `+0x84` | clock in seconds (30 per tick before 6:00, then 3) |
| `+0x88` | month count: one month per in-game day, so the month is `+0x88 mod 12` |
| `+0x8C` | approval rate (-99..120), moved toward the pending change at `+0xBC` |
| `+0x90`, `+0x94`, `+0x98` | weather today, tomorrow, yesterday (0 clear, 2 rain, 3 snow) |
| `+0xA0`, `+0xA8` | placement scores (decaying averages, `mm_CityScene_RecordPlacementScore`) |
| `+0xB4` | flags: 2 holiday month (months 0, 3, 7, 10), 4 popular city (approval 118 or more), 0x40 pad focus returns after a talk |
| `+0xCC` | screen fade counter (`mm_CityScene_StartFade`) |

Building types (`mm_BldgType_*` and the category classes `mm_Bldg<Category>_*`): one object per type in the table at
gp `0x001BDBF8`, built from `DATA\BIN\STRTYPE.BIN` (0x9C-byte records, category at byte `+0x20`). Type fields:
`+0x110` name, `+0x134` kind, `+0x136` flags (`0x40` = people live or work there), `+0x13C`/`+0x13E` opening and closing times in minutes (closed in holiday months, city flag 2, for types with flag `0x2000`),
`+0x142` footprint size, `+0x145` category, `+0x147`/`+0x148` claim indexes, vtable at `+0x15C`. Vtable slots:
`+8` dtor, `+0xC` InitRecord, `+0x10` Tick, `+0x14` Draw, `+0x18` DrawPeople, `+0x24` IsOpen, `+0x28`/`+0x2C`
collision, `+0x34` DrawAnim. Categories and classes: 0 base (none, prohibited, rubble), 1 Wasteland `0x1BD3C0`,
2 Leveled land `0x1BD240`, 3 Road `0x1BD340`, 4 Field `0x1BD140`, 5 Outside (base), 6 Business `0x1BD1C0`,
7 Office `0x1BD080`, 8 Housing `0x1BD280`, 9 Port `0x1BD180`, 10 My Home `0x1BD2C0`, 11 Amusement Park
`0x1BD040`, 12 Ranch `0x1BD0C0`, 13 Pig Farm `0x1BD300`, 14 Small Goods `0x1BD380`, 15 Keep Out `0x1BD200`;
`0x1BD100` is the shared Building class of 6-13.

Claims (`mm_BldgClaims_*`) evaluate what a building's residents want (`claim`). While a claim is unmet the object's
claim meter (object `+0x10`) rises; `mm_ClaimMeter_Level` compares it with the thresholds at `*0x001BDA50`. A met
claim sets object flag 8 (approval +3), a maxed meter (above 0xFE) flag 0x40. The wants list (`mm_Wants_*`,
0x504 bytes at the start of the wants window, CityScene `+0x5C`) records the requests residents voice in
conversations (person, workplace, family, member, claim slot) and the entries events hold; up to 64 entries in
256 words. Applicants (`mm_Applicants_*`, list at city `+0x54`, 0x14-byte entries) are the families waiting to
move in.

Claim data (`DATA\BIN\CLAIM.BIN`, at `*0x001BDA50`) starts with the `ClaimThresholds` (low, high, meter step,
switch factor, spread step, hold time). Per building type, section B (`+0x147`) lists claim entries of 8 bytes: a flag
byte (0 a need, set a wish), the claimed id (from 0x8000 a group of ids in section D), a start value and a reach in
tiles; section C (`+0x148`) lists the ids the type provides with their values. `mm_BldgClaims_CountNearby` counts a
claim among the buildings of the id's tile lists that overlap the reach; `mm_BldgClaims_Pick` draws the building's
claim by those weights, `mm_BldgClaims_CheckMet` checks it, `mm_BldgClaims_WeighNeighbours` weighs it against the neighbours' and
`mm_BldgClaims_Spread` spreads it to them
over a 13 x 13 grid of weights at `0x001B8060`. Claim slot 0x18 means none, id 0x32 is "no entrance".

<!-- Generated below by tools/map_docs.py from config/port_status.csv. Edit function notes there, not here. -->

## Functions

185 functions (verified 185). Blocks: 55 can reach a thread switch, 7 make indirect calls that were not followed; both wait for native threading (P6) before porting.

| Address | Function | Size | Blocks | Notes |
|---|---|---:|---|---|
| `0x001357F0` | `void mm_ClaimIcon_GetColor(uint32_t icon, int level, Vec4 *colour)` | 100 | no | (icon, level, colour) colour of a claim icon: id `icon` (bit 15 selects the second half), level `level` (0 = white 0x1B26C0) |
| `0x0013BDD0` | `uint8_t mm_TalkStatus_RecentTalks(uint8_t *status)` | 12 | no | talks in the last twenty minutes (bits 0-1, up to 2) |
| `0x0013BDE0` | `uint32_t mm_TalkStatus_TalksToday(uint8_t *status)` | 16 | no | talks today, counted only twenty minutes or more after the one before (bits 2-3, up to 2) |
| `0x0013BDF0` | `int mm_TalkStatus_LongApart(uint8_t *status)` | 36 | no | time level 14: no talk since before the last new year, or never |
| `0x0013BED0` | `void mm_TalkStatus_RecordTalk(uint8_t *status)` | 144 | no | a talk: today's count rises (only twenty minutes or more after the last), the recent count rises, the time level starts over |
| `0x0013BFD0` | `void mm_TalkStatus_AddFriendshipAfterBreak(int family, int member, uint8_t *status, int amount, int32_t *approval)` | 52 | no | from time level 12 (two hours or more since the last talk) the talk adds friendship points (mm_Family_AddFriendship) |
| `0x00150190` | `void mm_Wants_RemoveEventHold(WantsWin *wants, uint16_t eventId, int value)` | 272 | no | (wants, eventId, value) removes the holds of event `eventId` (EventType.id) with `value`, the hold's number (events ending); as in the original, the entry that moves into a removed one's place is skipped |
| `0x001502A0` | `int mm_Wants_AddEventHold(WantsWin *wants, uint16_t eventId, int value)` | 172 | no | (wants, eventId, value) a one-word entry held by event `eventId` (EventType.id) with `value`, the hold's number, when an entry and a word are free |
| `0x00150350` | `int mm_Wants_CheckEntry(WantsWin *wants, CityScene *city, uint16_t *entry)` | 208 | no | a want's state: 2 no longer holds (family gone, claim changed, meter not above the low threshold), 1 met (flags 0x48), 3 meter above the high threshold and not phoned yet, else 0 |
| `0x00150420` | `int mm_Wants_Find(WantsWin *wants, CityScene *city, uint32_t *claimSlot, uint32_t *object, uint32_t *person, int32_t *iterator)` | 292 | no | (wants, city, claimSlot, object, person, iterator) the next want (from *`iterator` on, which it advances) that still holds or is pressing: its claim slot, building and person into *`claimSlot`, *`object` and *`person`; event holds are passed over; 0 when none is left |
| `0x00150550` | `int mm_Wants_AddForPerson(WantsWin *wants, CityScene *city, MapPerson *person, int claimSlot)` | 256 | no | (wants, city, person, claimSlot) records person `person`'s want (claim slot `claimSlot`) when an entry and four words are free |
| `0x00150650` | `void mm_Wants_LoadState(WantsWin *wants, McManager *mc)` | 20 | no | reads the 0x504-byte list from the save file |
| `0x00150670` | `void mm_Wants_SaveState(WantsWin *wants, McManager *mc)` | 20 | no | writes it |
| `0x00150690` | `void mm_Wants_Prune(WantsWin *wants, CityScene *city)` | 672 | no | every 121st call: wants no longer holding are removed, met ones once the family's call is queued; pressing ones (state 3) get the call once |
| `0x00150940` | `int mm_Wants_HasRoom(WantsWin *wants, int words)` | 52 | no | (wants, words) entry count below 0x40 and at least `words` words left of 0x100 |
| `0x00150980` | `WantsWin *mm_Wants_ctor(WantsWin *wants)` | 16 | no | zeroes the two counters |
| `0x001550A0` | `int mm_Applicants_CountActive(Applicants *applicants)` | 68 | no | applicants whose state (+2) is below 7 |
| `0x001550F0` | `void mm_Applicants_LoadState(Applicants *applicants, McManager *mc)` | 20 | no | reads 0x284 bytes from the save file |
| `0x00155110` | `void mm_Applicants_SaveState(Applicants *applicants, McManager *mc)` | 20 | no | writes 0x284 bytes |
| `0x00155130` | `int mm_Applicants_Find(Applicants *applicants, uint32_t family)` | 60 | no | (applicants, family) index of the applicant for family `family` |
| `0x00155170` | `ApplicantEntry *mm_Applicants_FindFrom(Applicants *applicants, uint32_t *iterator, uint32_t state)` | 100 | no | (applicants, iterator, state) next applicant from iterator *`iterator` whose state (+2) is `state` (32 entries) |
| `0x001551E0` | `int mm_Applicants_Add(Applicants *applicants, int family, int month, uint16_t state)` | 184 | yes | (applicants, family, month, state) adds family `family` (max 32 entries of 0x14 bytes) |
| `0x001552A0` | `Applicants *mm_Applicants_Clear(Applicants *applicants)` | 132 | no | empties the list |
| `0x00156C50` | `int mm_Applicants_AnyWaiting(Applicants *applicants)` | 52 | no | whether any applicant entry is waiting (state 2) |
| `0x00156C90` | `void mm_Applicants_RemoveFamily(Applicants *applicants, uint32_t family)` | 80 | no | (applicants, family) removes the entry for family `family` |
| `0x00156CE0` | `void mm_Applicants_RemoveAt(Applicants *applicants, int index)` | 148 | no | (applicants, index) removes entry `index` and shifts the rest |
| `0x00156D80` | `void mm_Applicants_AssignToBuilding(Applicants *applicants, CityScene *city, int index)` | 512 | yes | places the family's object and assigns its home building, then removes the entry |
| `0x00156F80` | `void mm_Applicants_StartPlacing(Applicants *applicants, CityScene *city)` | 260 | yes | placing is over: the footprint of the chosen tile highlighted again, the pad focus taken back, the card flies back, the notice cleared |
| `0x00157090` | `void mm_Applicants_AddAndShow(Applicants *applicants, int family, int month, int select)` | 68 | yes | (applicants, family, month, select) mm_Applicants_Add, selected when `select` != 0 |
| `0x001570E0` | `ApplicantEntry *mm_Applicants_GetSelected(Applicants *applicants)` | 48 | no | selected entry or 0 |
| `0x00158A20` | `int mm_Placement_FindSpot(Player *player, CityScene *city, int family, int typeIndex, int x, int z, int half, TileRect *rect)` | 748 | no | (player, city, family, typeIndex, x, z, half, rect) a spot for a building of the family's type near (`x`, `z`): for a size 2 home the four tiles from one back along each axis, for size 3 the 5 x 5 tiles from the player's side (`half` from x and z), the first the map answers 2 for (placeable and highlighted); fills `rect` (x, z, x + size, z + size) and returns 1, else 0 |
| `0x00158D10` | `void mm_Player_PlaceBagItem(Player *player, CityScene *city)` | 756 | yes | placing an item from the bag: preview, confirm (button 0x40), place object, finish use |
| `0x00159010` | `void mm_Player_PlaceForApplicant(Player *player, CityScene *city)` | 780 | yes | placement preview for the selected applicant: footprint highlight green or red, then mm_Placement_FindSpot |
| `0x0015A580` | `void mm_CityAssets_LoadMyHome(void)` | 324 | yes | async load step for DATA\BIN\MYHOME.A3L |
| `0x0015A6D0` | `void mm_CityAssets_LoadChars(void)` | 468 | yes | async load step for DATA\A3D\CHAR.A3D |
| `0x0015A8B0` | `void mm_CityAssets_BuildCharParts(void)` | 480 | no | fills the character part table 0x1F3B90 from CHAR.A3D |
| `0x0015AA90` | `void mm_CityAssets_LoadCharObjs(void)` | 448 | yes | async load step for DATA\A3D\CHAROBJ.A3D |
| `0x0015AC50` | `void mm_CityAssets_LoadObjects(void)` | 448 | yes | async load step for DATA\A3D\OBJECT.A3D |
| `0x0015AE10` | `int mm_CityAssets_LoadStep(void)` | 356 | yes | state machine over the asset loads; returns when done |
| `0x0015FD70` | `void mm_Markers_Draw(Markers *markers)` | 184 | no | the base model, then each marker's node with its matrix |
| `0x0015FF10` | `Markers *mm_Markers_dtor(Markers *markers, int16_t deleteFlag)` | 76 | yes | the markers' destructor: the vtable set back to 0x1BCFC8, the object freed when asked |
| `0x0015FF60` | `Markers *mm_Markers_ctor(Markers *markers)` | 216 | no | four marker matrices, identity moved to the offsets at 0x1B0DB0 and 0.1 down |
| `0x00163690` | `int mm_Collide_MeshFloorBelow(void *unused_a0, int mesh, Vec4 *point, Vec4 *matrix, Vec4 *hit, float lift)` | 436 | no | whether the segment from the point up by `lift` (to y - lift; heights grow downwards) crosses a triangle of the mesh (the matrix places it); the highest crossing (smallest y) goes to *hit |
| `0x00163850` | `int mm_Collide_MeshNearestHit(void *unused_a0, int mesh, Vec4 *point, Vec4 *matrix, Vec4 *hit, float *distance, float range)` | 444 | no | the nearest crossing of a ray from the point along each triangle's normal within the range: its distance in *distance (100 when none), the point in *hit |
| `0x00163A10` | `void mm_BldgType_Animate(BuildingType *btype)` | 8 | no | base animate slot: nothing |
| `0x00163A20` | `int mm_BldgType_IsOpenAt(BuildingType *btype, CityScene *city, MapObject *obj)` | 184 | no | (btype, city, obj) open between openMinute and closeMinute (minutes of the day, `obj` shifts the time); closed in holiday months (city flag 2) for types with flag 0x2000 |
| `0x00163AE0` | `int mm_Clock_AddWrap(int unused_a0, int time, int offset)` | 52 | no | (unused_a0, time, offset) time + (offset mod 3600), wrapped at 86400 (seconds per day) |
| `0x00163B20` | `int mm_BldgType_IsMyHome(BuildingType *btype)` | 32 | no | type kind in 5..8, the My Home types |
| `0x00163B40` | `void mm_BldgType_DrawPerson(BuildingType *btype, CityScene *city, MapObject *obj, MapPerson *person, int mode)` | 256 | indirect | (btype, city, obj, person, mode) one person at a building (on a field or road, the ones those do not place): its colour from mm_BldgType_PersonLight, then its character class's draw slot at its own position and heading, in pose 6 (flag 0x40), 1 (flag 0x80) or 0 |
| `0x00163C40` | `void mm_BldgType_LightAt(BuildingType *btype, Vec4 *colour, Vec4 *position, uint32_t tile)` | 292 | no | (btype, colour, position, tile) the light a lit object at `tile` gives at `position`: 2.5 - min(max(d, 0), 1.5) in x, y and z, d being the horizontal distance from the footprint's centre; the last word then becomes the integer 12 (colour table entry 12, lit) |
| `0x00163D70` | `void mm_BldgType_PersonLight(BuildingType *btype, Vec4 *colour, MapPerson *person, CityScene *city)` | 400 | no | (btype, colour, person, city) the colour of a person (or of the player, whose position passes for one): the light (mm_BldgType_LightAt, called directly) of the first lit object (flag 0x10: street lamps, open businesses after dark) on its tile or on the four tiles beside the block (north, east, south, west); otherwise untinted with w 0 |
| `0x00163F00` | `uint16_t mm_BldgType_FindEntrance(BuildingType *btype, CityScene *city, int x, int z, int32_t *side)` | 344 | no | the walkable tile next to a building's footprint (size tiles from (x, z)), trying the four sides at distance 0, then 1 and 2 blocks out. Returns its object's tile and the side, or 0x4000 and side 0 |
| `0x00164060` | `int mm_BldgType_RayHit(BuildingType *btype)` | 8 | no | base rayHit slot: no hit (0) |
| `0x00164070` | `int mm_BldgType_FloorBelow(BuildingType *btype)` | 8 | no | base floorBelow slot |
| `0x00164080` | `int mm_BldgType_NearestHit(BuildingType *btype)` | 8 | no | base nearestHit slot |
| `0x00164090` | `uint8_t mm_BldgType_GroundTexture(BuildingType *btype)` | 8 | no | base groundTexture slot: the type's own ground texture (groundTexture) |
| `0x001640A0` | `int mm_BldgType_AcceptsOn(BuildingType *btype)` | 8 | no | base acceptsOn slot: any type can be placed on an object (1) |
| `0x001640B0` | `void mm_BldgType_DrawPeople(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, MapPerson *people)` | 356 | indirect | (btype, facing, city, obj, part, mode, people) base drawPeople slot (vtable 0x1BD000 +0x18): the people on the object's list, each with its colour (mm_BldgType_PersonLight), then its character class's draw slot at its position and heading, in pose 6 (flag 0x40), 1 (running, 0x80) or 0 |
| `0x00164220` | `void mm_BldgType_Draw(BuildingType *btype)` | 8 | no | base draw slot |
| `0x00164230` | `int mm_BldgType_Tick(BuildingType *btype)` | 8 | no | base tick slot |
| `0x00164240` | `void mm_BldgType_InitRecord(BuildingType *btype)` | 8 | no | base initRecord slot |
| `0x00164250` | `char *mm_BldgType_GetPostName(BuildingType *btype, int post)` | 44 | no | (btype, post) POSTNAME.BIN string (data at 0x1BDBC0): offset table entry for the type's post group (postGroup), then entry `post`; used by mm_WordsFn_TextOccupation |
| `0x00164280` | `BuildingType *mm_BldgType_BaseDtor(BuildingType *btype, int16_t deleteFlag)` | 136 | yes | vtable 0x1BD000; releases the shared name data when the last type goes |
| `0x00164310` | `BuildingType *mm_BldgType_BaseCtor(BuildingType *btype, BuildingRecord *record, uint16_t id)` | 1068 | yes | base constructor: shared DATA\BIN\POSTNAME.BIN, model and parameters |
| `0x00164770` | `BuildingType *mm_BldgAmusementPark_dtor(BuildingType *btype, int16_t deleteFlag)` | 128 | yes | category 11 (Amusement Park), vtable 0x1BD040 |
| `0x001647F0` | `void mm_BldgAmusementPark_DrawAnim(BuildingType *btype, int time)` | 232 | no | the ride model's animation (mm_A3D_AnimateIfRoom) runs between the opening hours and finishes its cycle after them |
| `0x001648E0` | `void mm_BldgAmusementPark_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 524 | no | (btype, facing, city, obj, part, mode, x, y, z) theme parks: lit after dark while open like a port, the plain part while being built; once built, the animated ride model, moved to the building |
| `0x00164AF0` | `BuildingType *mm_BldgAmusementPark_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 64 | yes | Building constructor, vtable 0x1BD040 |
| `0x00164B30` | `BuildingType *mm_BldgBusiness_dtor(BuildingType *btype, int16_t deleteFlag)` | 112 | yes | category 6 (factories, shops), vtable 0x1BD1C0 |
| `0x00164BA0` | `BuildingType *mm_BldgOffice_dtor(BuildingType *btype, int16_t deleteFlag)` | 128 | yes | category 7 (offices), vtable 0x1BD080 |
| `0x00164C20` | `int mm_BldgOffice_FloorBelow(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, uint32_t *part, float lift)` | 224 | no | (btype, obj, point, matrix, hit, part, lift) floorBelow slot: mm_Collide_MeshFloorBelow with the collision mesh of the block part *`part` (table 0x1B1428) |
| `0x00164D00` | `int mm_BldgOffice_NearestHit(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float *distance, uint32_t *part, float range)` | 224 | no | (btype, obj, point, matrix, hit, distance, part, range) nearestHit slot: mm_Collide_MeshNearestHit with the collision mesh of the block part *`part` (table 0x1B1408) |
| `0x00164DE0` | `void mm_BldgOffice_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 852 | no | (btype, facing, city, obj, part, mode, x, y, z) offices: the part word (bits 0-2, see mm_CityRender_CollectObjects; bit 3, set here for kind 0xC3, adds mesh 0x67) picks up to two meshes from the built mesh on, varied by the block's place along the street ((tile / size) % 3); part 0 of an object being built draws its construction stage |
| `0x00165140` | `int mm_BldgOffice_Tick(BuildingType *btype, CityScene *city, MapObject *obj, int timeFlags)` | 132 | no | building tick; a part still being built with another stacked on it is finished at once (0x120) |
| `0x001651D0` | `BuildingType *mm_BldgOffice_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 72 | yes | Building constructor, vtable 0x1BD080, extraMesh from the record's extraMesh |
| `0x00165220` | `BuildingType *mm_BldgRanch_dtor(BuildingType *btype, int16_t deleteFlag)` | 128 | yes | category 12 (Ranch), vtable 0x1BD0C0 |
| `0x001652A0` | `void mm_BldgRanch_DrawAnim(BuildingType *btype, int time)` | 232 | no | animals' animation between the opening hours |
| `0x00165390` | `void mm_BldgRanch_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 524 | indirect | (btype, facing, city, obj, part, mode, x, y, z) the ranch: its plain part while being built, the ranch models once built (the first always, then one of two by the type's isOpen answer) |
| `0x001655A0` | `BuildingType *mm_BldgRanch_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 88 | yes | Building constructor, vtable 0x1BD0C0, models from 0x1F3B50.. |
| `0x00165600` | `BuildingType *mm_Bldg_dtor(BuildingType *btype, int16_t deleteFlag)` | 96 | yes | intermediate Building class, vtable 0x1BD100 |
| `0x00165660` | `int mm_ClaimMeter_Level(uint16_t meter)` | 60 | no | (meter) claim meter `meter` against the thresholds at *0x1BDA50: 0 below low, 1 between, 2 above high |
| `0x001656A0` | `void mm_BldgClaims_Spread(BuildingType *btype, CityScene *city, MapObject *obj)` | 932 | no | the building's claim spreads to its neighbours: over the 13 x 13 weight grid (every other tile) each building first met there, and the objects stacked on it, with the same claim (flag and id), above the low threshold and not maxed, get their meter raised by weight x spread step; at 0xFF it maxes out (flag 0x40, hold time); a claim rising a band costs a point of approval |
| `0x00165A50` | `void mm_BldgClaims_Pick(BuildingType *btype, CityScene *city, MapObject *obj)` | 504 | no | draws the building's claim: each section B entry weighs its value among the nearby buildings (mm_BldgClaims_CountNearby; id 0x32 weighs its start value while the building has no entrance), one is drawn by weight as the claim slot and timer, a need not at its start value marks the building (flag 2) |
| `0x00165C50` | `uint32_t mm_BldgClaims_CountNearby(BuildingType *btype, CityScene *city, ClaimEntry *claim, TileRect *rect)` | 552 | no | the value of a claim entry (flag, id or section D group, start value, reach) among the buildings of its tile lists overlapping the rectangle: a need counts down from the start by each building's section C value (0 once met), a wish counts up (cap 0xFF) |
| `0x00165E80` | `void mm_BldgClaims_CheckMet(BuildingType *btype, CityScene *city, MapObject *obj)` | 712 | no | checks whether the claim is met (nothing missing nearby): flag 8, approval +3, sound and minimap mark; else meter handling |
| `0x00166150` | `void mm_BldgClaims_WeighNeighbours(BuildingType *btype, CityScene *city, MapObject *obj)` | 1768 | no | weighs the building's claims against its neighbours': the table at 0x1F4B90 sums, per claim, the weights and weighted meters of the neighbours holding it; the heaviest wins: the building's own claim moves its meter towards their average by half a step, another is taken when the meter is low enough (switch factor) |
| `0x00166840` | `int mm_BldgClaims_Evaluate(BuildingType *btype, CityScene *city, MapObject *obj, int rise)` | 628 | no | per building: claim check (mm_BldgClaims_CheckMet), meter rise by the rate, mm_BldgClaims_WeighNeighbours above the low threshold, flag 0x40 above 0xFE |
| `0x00166AC0` | `void mm_BldgClaims_DrawIcon(BuildingType *btype, MapObject *obj, Vec4 *colour)` | 372 | no | claim icon colour from the meter level (1 slow pulse, 2 fast pulse) |
| `0x00166C40` | `void mm_Bldg_InitRecordBase(BuildingType *btype, MapObject *obj)` | 12 | no | the object's claimSlot = 0x18 |
| `0x00166C50` | `BuildingType *mm_Bldg_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | base constructor, vtable 0x1BD100 |
| `0x00166C90` | `BuildingType *mm_BldgField_dtor(BuildingType *btype, int16_t deleteFlag)` | 96 | yes | category 4 (crop fields), vtable 0x1BD140 |
| `0x00166CF0` | `uint8_t mm_BldgField_GroundTexture(BuildingType *btype, MapObject *obj)` | 84 | no | a field's ground texture: the type's own while a claim is set, else by the claim meter (below 2, 30 and 60, then the full one) |
| `0x00166D50` | `void mm_BldgField_DrawPeople(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, MapPerson *people, float x, float y, float z)` | 472 | indirect | (btype, facing, city, obj, part, mode, people, x, y, z) the people of a field: residents with no activity are laid out at fixed spots round it in pose 5 (9 when it has a claim), anyone else is drawn as an occupant |
| `0x00166F30` | `void mm_BldgField_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 564 | no | (btype, facing, city, obj, part, mode, x, y, z) the crops of a field (none without a claim slot): the month cycle picks the stage, whose crop mesh is drawn as it is and whose growing mesh is scaled in height by the day's progress |
| `0x00167170` | `int mm_BldgField_Tick(BuildingType *btype, CityScene *city, MapObject *obj)` | 408 | no | marks residents on the minimap |
| `0x00167310` | `BuildingType *mm_BldgField_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 348 | yes | base constructor, vtable 0x1BD140, crop parameters from the record |
| `0x00167470` | `BuildingType *mm_BldgPort_dtor(BuildingType *btype, int16_t deleteFlag)` | 128 | yes | category 9 (fishing ports), vtable 0x1BD180 |
| `0x001674F0` | `int mm_BldgPort_FloorBelow(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float lift)` | 84 | no | (btype, obj, point, matrix, hit, lift) floorBelow slot: ports collide 2.5 higher (at ground level over their dug block): 2.5 comes off the matrix's translation y first, and stays off |
| `0x00167550` | `int mm_BldgPort_NearestHit(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float *distance, float range)` | 84 | no | (btype, obj, point, matrix, hit, distance, range) nearestHit slot: the built or stage collision mesh, 2.5 higher as in mm_BldgPort_FloorBelow |
| `0x001675B0` | `void mm_BldgPort_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 504 | no | (btype, facing, city, obj, part, mode, x, y, z) ports: like a business, lit after dark while open (hours of the object's own type), drawn 2.5 higher; once built from the business model |
| `0x001677B0` | `int mm_BldgPort_Tick(BuildingType *btype, CityScene *city, MapObject *obj, int timeFlags)` | 236 | no | (btype, city, obj, timeFlags) ports dig their 3x3 block down to 2.5 (heights grow downwards) and rebuild the ground around it, four tiles beyond the building |
| `0x001678A0` | `BuildingType *mm_BldgPort_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | Building constructor, vtable 0x1BD180 |
| `0x001678E0` | `int mm_Bldg_IsOpen(BuildingType *btype, CityScene *city, MapObject *obj)` | 72 | no | isOpen slot: opening hours for a building or its type |
| `0x00167930` | `int mm_Bldg_RayHit(BuildingType *btype)` | 8 | no | the building class's rayHit slot: always a hit (1) |
| `0x00167940` | `int mm_Bldg_FloorBelow(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float lift)` | 64 | no | (btype, obj, point, matrix, hit, lift) floorBelow slot: mm_Collide_MeshFloorBelow with the object's collision mesh (the built one, or the stage's by variant >> 3) |
| `0x00167980` | `int mm_Bldg_NearestHit(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float *distance, float range)` | 64 | no | (btype, obj, point, matrix, hit, distance, range) nearestHit slot: mm_Collide_MeshNearestHit with the object's collision mesh (the built one, or the stage's by variant >> 3) |
| `0x001679C0` | `int mm_BldgType_BuildingBeyondSide(BuildingType *btype, CityScene *city, int x, int z, int side)` | 368 | no | (btype, city, x, z, side) whether a building where families move in (type flag 8: offices, businesses, ports, housing) stands beyond `side` of the footprint at (`x`, `z`): the tile next to that side, then one and two blocks out; a walkable tile first ends the search with 0. mm_Bldg_Tick keeps the side mm_BldgType_FindEntrance found only for an entrance type (flag 0x20) with no such building beyond it |
| `0x00167B40` | `void mm_Bldg_DrawPeople(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, MapPerson *people, float x, float y, float z)` | 1452 | indirect | (btype, facing, city, obj, part, mode, people, x, y, z) the people at a built building of type flag 0x800, in four groups (residents living here, other residents, its vehicles, other vehicles) at the type's people spots for its facing, in pose 4 |
| `0x00168100` | `void mm_BldgBusiness_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 532 | no | (btype, facing, city, obj, part, mode, x, y, z) businesses and My Home: the claim icon tint while the city shows claims, lit after dark while open, the plain part while being built, the built mesh once built (the next mesh while closed, type flag 0x1000) |
| `0x00168320` | `int mm_Bldg_Tick(BuildingType *btype, CityScene *city, MapObject *obj, int timeFlags)` | 1204 | no | tick slot: the main part finds its entrance tile and side (road-grid parity) and levels the ground under the footprint (0.1 / multiples of 0.5); a built part runs the claims (the result) and drops the newly built flag between 6:00 and 7:00; a part being built counts its work from 7:00 to 18:59 and at 24 is built (flags 0x120); minimap colour by claim level |
| `0x001687E0` | `void mm_Bldg_InitRecord(BuildingType *btype, MapObject *obj)` | 44 | no | initRecord slot: base init, entranceTile = 0x4000 (none yet) |
| `0x00168810` | `BuildingType *mm_BldgBusiness_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | Building constructor, vtable 0x1BD1C0 |
| `0x00168850` | `BuildingType *mm_BldgKeepOut_dtor(BuildingType *btype, int16_t deleteFlag)` | 96 | yes | category 15 (Keep Out), vtable 0x1BD200 |
| `0x001688B0` | `void mm_BldgKeepOut_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 344 | no | (btype, facing, city, obj, part, mode, x, y, z) keep-out fences face into the map from the edge they stand on: the built mesh on low ground (height 0.8 or less), else the stage mesh at the water level |
| `0x00168A10` | `BuildingType *mm_BldgKeepOut_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | base constructor, vtable 0x1BD200 |
| `0x00168A50` | `BuildingType *mm_BldgLeveled_dtor(BuildingType *btype, int16_t deleteFlag)` | 96 | yes | category 2 (leveled land), vtable 0x1BD240 |
| `0x00168AB0` | `int mm_BldgLeveled_CheckArea(BuildingType *btype, CityScene *city, int x, int z, int size, int needsFlag2)` | 1152 | no | whether leveled ground can go on an area of `size` at (x, z): the ring around it is counted per side, how many of the `size` tiles along each side carry an object of a type with flag 2, with flag 0x40, and that are not roads (type 3). Sides that are full count |
| `0x00168F30` | `void mm_BldgLeveled_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 132 | no | (btype, facing, city, obj, part, mode, x, y, z) leveled ground: the type's mesh when the object's flag 1 is set |
| `0x00168FC0` | `int mm_BldgLeveled_Tick(BuildingType *btype, CityScene *city, MapObject *obj)` | 1128 | no | leveled ground: openSize takes the smallest of the neighbours' (x + 1, z), (x + 1, z + 1) and (x, z + 1) that are leveled ground without flag 1 at the same height (else 0), plus one while the object has no flag 1 |
| `0x00169430` | `BuildingType *mm_BldgLeveled_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 72 | yes | base constructor, vtable 0x1BD240, mesh from the record's builtMesh |
| `0x00169480` | `void mm_BldgType_CallAll(int time)` | 120 | indirect | calls a virtual method on every building type |
| `0x00169500` | `BuildingType *mm_BldgType_Create(int id, BuildingRecord *record)` | 716 | yes | building type object for a STRTYPE.BIN record by its class (typeClass) |
| `0x001697D0` | `void mm_BldgType_DeleteAll(void)` | 140 | yes | deletes every building type object |
| `0x00169860` | `void mm_BldgType_LoadAll(void)` | 248 | yes | loads DATA\BIN\STRTYPE.BIN (0x9C-byte records, 281 types) and creates the type objects |
| `0x00169960` | `BuildingType *mm_BldgHousing_dtor(BuildingType *btype, int16_t deleteFlag)` | 128 | yes | category 8 (housing), vtable 0x1BD280 |
| `0x001699E0` | `int mm_BldgHousing_FloorBelow(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, uint32_t *part, float lift)` | 196 | no | floorBelow slot |
| `0x00169AB0` | `int mm_BldgHousing_NearestHit(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float *distance, uint32_t *part, float range)` | 196 | no | nearestHit slot |
| `0x00169B80` | `void mm_BldgHousing_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 928 | no | (btype, facing, city, obj, part, mode, x, y, z) housing: parts 0..4 of the part word take one mesh (parts 3 and 4 two) from the built mesh on, offset per unit shape (table 0x1B14F0) and by 26 per style |
| `0x00169F20` | `uint8_t mm_BldgHousing_UnitAt(BuildingType *btype, int facing, int x, int z, int count, uint16_t rule, CityScene *city, uint32_t *isUnit, float height)` | 372 | no | (btype, facing, x, z, count, rule, city, isUnit, height) whether the tile (x, z) holds a unit of the same housing block: same rule, flag-1 tile, facing and height, and a built object (then *isUnit = 1). Returns its unit shape when more than `count` objects come before it on the tile, else 6 |
| `0x0016A0A0` | `void mm_BldgHousing_CountUnits(BuildingType *btype, CityScene *city, MapObject *obj)` | 756 | no | a housing object's unit shape (variant high byte) from the units two tiles away along its terrain axis (tables 0x1B1480, 0x1B14C0); a changed shape passes style (mesh low byte) on and recurses into the neighbours |
| `0x0016A3A0` | `int mm_BldgHousing_Tick(BuildingType *btype, CityScene *city, MapObject *obj, int timeFlags)` | 160 | no | building tick; once built the units are recounted, and a part still being built with another stacked on it is finished at once (0x120) |
| `0x0016A440` | `void mm_BldgHousing_InitRecord(BuildingType *btype, MapObject *obj)` | 80 | no | Building init; style = (tile / 2) mod 3 |
| `0x0016A490` | `BuildingType *mm_BldgHousing_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | Building constructor, vtable 0x1BD280 |
| `0x0016A4D0` | `BuildingType *mm_BldgMyHome_dtor(BuildingType *btype, int16_t deleteFlag)` | 128 | yes | category 10 (My Home), vtable 0x1BD2C0 |
| `0x0016A550` | `int mm_BldgMyHome_Tick(BuildingType *btype, CityScene *city, MapObject *obj)` | 376 | no | my Home: the common tick, and when it has nothing to report, the objects of type 2 along the side the home faces (the row or column next to it, one tile past each corner) lose their weeds (look[4] cleared) |
| `0x0016A6D0` | `BuildingType *mm_BldgMyHome_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | Building constructor, vtable 0x1BD2C0 |
| `0x0016A710` | `BuildingType *mm_BldgPigFarm_dtor(BuildingType *btype, int16_t deleteFlag)` | 128 | yes | category 13 (Pig Farm), vtable 0x1BD300 |
| `0x0016A790` | `void mm_BldgPigFarm_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 524 | no | (btype, facing, city, obj, part, mode, x, y, z) pig farms, drawn like theme parks: the claim icon tint, lit after dark within the opening hours, the built one from its own model, one being built from the city parts |
| `0x0016A9A0` | `BuildingType *mm_BldgPigFarm_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 64 | yes | Building constructor, vtable 0x1BD300 |
| `0x0016A9E0` | `BuildingType *mm_BldgRoad_dtor(BuildingType *btype, int16_t deleteFlag)` | 96 | yes | category 3 (road), vtable 0x1BD340 |
| `0x0016AA40` | `void mm_BldgRoad_FindNeighbours(BuildingType *btype, CityScene *city, MapObject *obj, int x, int z)` | 296 | no | a road piece's links (one tile per direction, 0x4000 = none): for each direction its shape opens to (bit d), the first road block along it that is not straight road |
| `0x0016AB70` | `void mm_BldgRoad_DrawPeople(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, MapPerson *people, float x, float y, float z)` | 908 | indirect | (btype, facing, city, obj, part, mode, people, x, y, z) a road: with the city flag 8 off its people are drawn as in a building (BldgType_DrawPeople); with it on, the residents that are neither class flag 1 nor person flag 0x100 are gathered by person index (up to four are drawn) and placed on the road by its shape (the corner table at 0x1B1670, 4 slots a shape) in pose 8, each at its ground height facing the table's way |
| `0x0016AF10` | `void mm_BldgRoad_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 688 | no | (btype, facing, city, obj, part, mode, x, y, z) a road piece under the facing 0 matrix, its street lamps lit after dark and its traffic lights by the city's light phase |
| `0x0016B1C0` | `int mm_BldgRoad_Tick(BuildingType *btype, CityScene *city, MapObject *obj)` | 1164 | no | road shape from neighbouring road blocks, fills its tiles up to ground level 0 when any is lowered, picks the lamp, traffic-light or slope mesh, marks the minimap |
| `0x0016B650` | `void mm_BldgRoad_InitRecord(BuildingType *btype, MapObject *obj)` | 24 | no | initRecord slot |
| `0x0016B670` | `int mm_BldgRoad_GroundTexture(BuildingType *btype, MapObject *obj)` | 16 | no | a road's ground texture: the type's own plus the object's road shape |
| `0x0016B680` | `BuildingType *mm_BldgRoad_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 88 | yes | base constructor, vtable 0x1BD340, two parameters from record bytes 0x90/0x91 |
| `0x0016B6E0` | `BuildingType *mm_BldgSmallGoods_dtor(BuildingType *btype, int16_t deleteFlag)` | 96 | yes | category 14 (Small Goods), vtable 0x1BD380 |
| `0x0016B740` | `int mm_BldgSmallGoods_FloorBelow(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float lift)` | 64 | no | segment test A when goodsMesh > 0x26 |
| `0x0016B780` | `int mm_BldgSmallGoods_NearestHit(BuildingType *btype, MapObject *obj, Vec4 *point, Vec4 *matrix, Vec4 *hit, float *distance, float range)` | 64 | no | segment test B when goodsMesh > 0x26 |
| `0x0016B7C0` | `void mm_BldgSmallGoods_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 316 | no | (btype, facing, city, obj, part, mode, x, y, z) small goods: their props mesh, on lowered ground at the drawn bottom's height unless the type has flag 1; at night the colour's w becomes 12 |
| `0x0016B900` | `int mm_BldgSmallGoods_Tick(BuildingType *btype, CityScene *city, MapObject *obj)` | 540 | no | entrance, terrain, minimap |
| `0x0016BB20` | `BuildingType *mm_BldgSmallGoods_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | base constructor, vtable 0x1BD380 |
| `0x0016BB60` | `BuildingType *mm_BldgWasteland_dtor(BuildingType *btype, int16_t deleteFlag)` | 96 | yes | category 1 (wasteland), vtable 0x1BD3C0 |
| `0x0016BBC0` | `void mm_BldgWasteland_Draw(BuildingType *btype, int facing, CityScene *city, MapObject *obj, uint32_t *part, int mode, float x, float y, float z)` | 296 | no | (btype, facing, city, obj, part, mode, x, y, z) wasteland: one of the weed and rock meshes (row look[4] - 1, column look[5]) under one of the four facings' matrices (look[2]), nudged by look[0] and look[1] / 400; nothing while look[4] is 0 |
| `0x0016BCF0` | `int mm_BldgWasteland_FindSpot(BuildingType *btype, CityScene *city, int unused_a2, uint32_t x, uint32_t z, uint32_t *spot)` | 332 | no | a straight road within three blocks of (x, z), searching outwards. Each direction is given up at the first walkable block that is not straight road, and the search of a ring stops at the first direction given up. Returns 1 with the direction in `spot` |
| `0x0016BE40` | `int mm_BldgWasteland_Tick(BuildingType *btype, CityScene *city, MapObject *obj)` | 1120 | no | drops the weeds (look[4]) of wasteland on a sloping tile (VU0 normals), plots its minimap colour by how much of it lies under the water, and on dry land may level it (a type 3 object) by a straight road |
| `0x0016C2A0` | `void mm_BldgWasteland_InitRecord(BuildingType *btype, MapObject *obj)` | 180 | no | random appearance bytes |
| `0x0016C360` | `BuildingType *mm_BldgWasteland_ctor(BuildingType *btype, BuildingRecord *record, int id)` | 52 | yes | base constructor, vtable 0x1BD3C0 |
| `0x00180520` | `int mm_CityScene_GetFade(CityScene *city)` | 8 | no | fade counter (fade), 0 when no fade runs |
| `0x00180530` | `void mm_CityScene_StartFade(CityScene *city, int speed)` | 52 | no | (city, speed) starts a fade (out or in by fadeLevel) at speed `speed` when none runs |
| `0x00180570` | `int mm_CityScene_InFarewellParty(CityScene *city)` | 20 | no | city flag 8: a farewell party is on (set when mm_EvFarewellParty_Update gathers the people, cleared at its end); people gather on the roads, schedules give the party row and the approval rise stops |
| `0x00180590` | `void mm_CityScene_AddApplicantFamily(CityScene *city, uint32_t family, int select)` | 212 | yes | (city, family, select) adds family `family` to the applicants and gives the residents who introduced it a new introduction |
| `0x00180670` | `int mm_CityScene_MissionProgress(CityScene *city)` | 212 | no | percent: the map counter for the goal type 0x1C5550 over the families in the city (0x1F32E0), capped at 100 |
| `0x00180750` | `int mm_CityScene_PopulationRank(CityScene *city)` | 132 | no | rank 1..8 from the map's population (100/300/500/1000/1500/2000/2500) |
| `0x001807E0` | `int mm_CityScene_ApprovalTier(CityScene *city)` | 60 | no | approval below 0, up to 50, up to 100, higher |
| `0x00180820` | `int mm_CityScene_ConductTier(CityScene *city)` | 48 | no | the residents' conduct average (conduct): below 200 0, below 300 1, else 2 |
| `0x00180850` | `int mm_CityScene_ProsperityTier(CityScene *city)` | 48 | no | the residents' prosperity average (prosperity): below 200 0, below 300 1, else 2 |
| `0x00180880` | `int mm_CityScene_SaveGame(CityScene *city, McManager *mc)` | 264 | no | writes the save: header, camera, stage, events, families, map, laptop, wants, applicants, player, stamina |
| `0x00180990` | `int mm_CityScene_LoadGame(CityScene *city)` | 2388 | yes | load screen (REPORT.TEX) and loading every *_LoadState from the memory card |
| `0x001812F0` | `int mm_CityScene_SaveStep(CityScene *city, McManager *mc)` | 308 | yes | save from the pause menu: map vertex buffers, open, write, wait |
| `0x00181430` | `void mm_CityScene_PopMode(CityScene *city)` | 68 | no | pops the scene mode stack (modeStack, modeDepth) |
| `0x00181480` | `void mm_CityScene_PushMode(CityScene *city, int mode)` | 56 | no | (city, mode) pushes mode `mode` on the mode stack |
| `0x001814C0` | `int mm_CityScene_GetMode(CityScene *city)` | 8 | no | current mode (modeStack[0]) |
| `0x001814D0` | `void mm_CityScene_RecordPlacementScore(CityScene *city, int conduct, int prosperity)` | 220 | no | (city, conduct, prosperity) a resident moves in with its class's `conduct` and `prosperity` (traits bits 12-14 and 9-11): two decaying averages (x10); once ten have been seen, the old sum keeps 9/10 |
| `0x001815B0` | `void mm_CityScene_AddApproval(CityScene *city, int delta)` | 16 | no | (city, delta) pending approval change (pendingApproval) += `delta` |
| `0x001815C0` | `int mm_CityScene_TalkEndChoosing(CityScene *city)` | 8 | no | tail call mm_Talk_EndChoosing(city->talk); pair of mm_CityScene_TalkSelectPerson |
| `0x001815D0` | `int mm_CityScene_TalkSelectPerson(CityScene *city, int family, int member)` | 8 | no | (city, family, member) talk view choice = slot of family `family` member `member` |
| `0x001815E0` | `int mm_CityScene_StartTalk(CityScene *city, int byFamily, int target, int member, int origin)` | 128 | yes | (city, byFamily, target, member, origin) mm_Talk_Start, then pushes mode 5 (the people, the cursor and the minimap are hidden meanwhile); `origin`: how the talk began (0 the cursor, 1 the town pages, 2 an event actor at a person, 3 a phone call; the town pages pass 3 for a family without a home while stage flag 2 is set) |
| `0x00181660` | `void mm_CityScene_UpdateApproval(CityScene *city)` | 204 | yes | every 6 frames moves the approval rate one step toward the pending change |
| `0x00181730` | `void mm_CityScene_TickClock(CityScene *city)` | 724 | no | clock, approval drift and events, new day: month, weather, map daily update |
| `0x00181A10` | `uint32_t mm_CityScene_Update(CityScene *city)` | 2600 | yes | city frame by mode: camera, cursor, player, menus, windows, events, drawing |
| `0x00182440` | `CityScene *mm_CityScene_dtor(CityScene *city, int16_t deleteFlag)` | 616 | yes | deletes every city subsystem |
| `0x00182700` | `CityScene *mm_CityScene_ctor(CityScene *city)` | 1252 | yes | creates camera, map, terrain, cursor, events, menus, windows, player, talk session |
| `0x0019B840` | `void mm_Building_GetFootprint(MapObject *building, int margin, TileRect *rect)` | 136 | no | (building, margin, rect) the building's footprint widened by `margin` on each side into `rect`: x0, z0, x1, z1 (x1 and z1 past the last tile) |
