/* Core game structs (guest view, 32-bit pointers). Offsets come from the decompiled code; fields named
   unk_XX are not understood yet. docs/map/<subsystem>.md describes each struct. Keep sizes exact: they
   are checked again by static_assert when src/port/ overlays them on guest memory. */

typedef struct CityScene CityScene;
typedef struct CityMap CityMap;
typedef struct TerrainNode TerrainNode;
typedef struct TerrainEntry TerrainEntry;
typedef struct TileLists TileLists;
typedef struct MapTile MapTile;
typedef struct MapObject MapObject;
typedef struct MapPerson MapPerson;
typedef struct BuildingType BuildingType;
typedef struct BuildingRecord BuildingRecord;
typedef struct LeveledType LeveledType;
typedef struct RoadType RoadType;
typedef struct OfficeType OfficeType;
typedef struct FieldType FieldType;
typedef struct Family Family;
typedef struct FamilyMember FamilyMember;
typedef struct Widget Widget;
typedef struct WidgetVtable WidgetVtable;
typedef struct TalkSession TalkSession;
typedef struct TalkView TalkView;
typedef struct MyHomeView MyHomeView;
typedef struct TalkPersonView TalkPersonView;
typedef struct TalkFarView TalkFarView;
typedef struct TalkPose TalkPose;
typedef struct WordsCtx WordsCtx;
typedef struct Words Words;
typedef struct WordsAnswer WordsAnswer;
typedef struct WordsBank WordsBank;
typedef struct WordsTypeBase WordsTypeBase;
typedef struct WordsTables WordsTables;
typedef struct WordsBlock WordsBlock;
typedef struct WordsBlockData WordsBlockData;
typedef struct WordsEventData WordsEventData;
typedef struct MemberPointer MemberPointer;
typedef struct PartyPopup PartyPopup;
typedef struct PartyPopupVtable PartyPopupVtable;
typedef struct Stamina Stamina;
typedef struct MemberStatus MemberStatus;
typedef struct SeRequest SeRequest;
typedef struct SeVoice SeVoice;
typedef struct SeSound SeSound;
typedef struct ClaimThresholds ClaimThresholds;
typedef struct SoundStatus SoundStatus;
typedef struct SoundCmdWavePlay SoundCmdWavePlay;
typedef struct SoundCmdWaveFade SoundCmdWaveFade;
typedef struct SoundCmdWaveVolume SoundCmdWaveVolume;
typedef struct SoundCmdTrackValue SoundCmdTrackValue;
typedef struct SoundCmdMidiPlay SoundCmdMidiPlay;
typedef struct SoundCmdMidiFade SoundCmdMidiFade;
typedef struct SoundCmdPair SoundCmdPair;
typedef struct SoundCmdWaveOpen SoundCmdWaveOpen;
typedef struct SoundCmdMidiOpen SoundCmdMidiOpen;
typedef struct SoundCmd SoundCmd;
typedef struct BgmTrack BgmTrack;
typedef struct AmbienceSound AmbienceSound;
typedef struct AmbienceCell AmbienceCell;
typedef struct ClaimEntry ClaimEntry;
typedef struct ClaimSupply ClaimSupply;
typedef struct ClaimTally ClaimTally;
typedef struct EventClaim EventClaim;
typedef struct EventClaimList EventClaimList;
typedef struct CityMapVtable CityMapVtable;
typedef struct BuildingTypeVtable BuildingTypeVtable;

/* The city map's class (0x10 bytes): 0x1BCED0 for the whole map, 0x1BCEE0 at the people level, 0x1BCEF0 at the object level,
   0x1BCF00 at the renderer level (the constructors and destructors set each in turn). */
struct CityMapVtable {
    uint8_t unk_00[8];
    uint32_t tick;             /* +0x08 mm_MapPeople_Tick (mm_MapObjects_Tick at the object level) */
    uint32_t clearObject;      /* +0x0C mm_CityMap_ClearObject (map, object id); empty below the whole map */
};

/* A building type class's virtual methods (docs/map/city.md; mm_BldgType_* are the base class's). Each takes the type first. */
struct BuildingTypeVtable {
    uint8_t unk_00[8];
    uint32_t dtor;             /* +0x08 the deleting destructor (mm_BldgType_DeleteAll) */
    uint32_t initRecord;       /* +0x0C a new object record of the type (mm_MapObj_Init) */
    uint32_t tick;             /* +0x10 an object's tick (mm_Map_PlaceObject, mm_MapObjects_Tick: non-zero there makes the object collapse into rubble) */
    uint32_t draw;             /* +0x14 one object of a stack (mm_CityRender_CollectObjects) */
    uint32_t drawPeople;       /* +0x18 the people at an object (mm_CityRender_UpdatePeople) */
    uint32_t groundTexture;    /* +0x1C non-zero: the tile gets a ground texture (mm_Terrain_DrawPatch) */
    uint32_t acceptsOn;        /* +0x20 whether the type can be placed on an object (mm_Map_CheckPlacement) */
    uint32_t isOpen;           /* +0x24 opening hours (mm_Bldg_IsOpen) */
    uint32_t nearestHit;       /* +0x28 the nearest hit and its distance (mm_Player_NearestObject) */
    uint32_t floorBelow;       /* +0x2C whether a segment from a point up by a lift (to y - lift; heights grow
                                  downwards) crosses the object, the highest crossing out: the surface the player is
                                  put on (mm_Player_FloorBelow) */
    uint32_t rayHit;           /* +0x30 whether a ray hits the object (mm_MapObj_RayHit) */
    uint32_t animate;          /* +0x34 every frame with the time of day (mm_BldgType_CallAll): the ride animations */
};

/* A distance bucket of the terrain draw list (mm_Terrain_Draw): 150 of them at CityMap +0x78, chained through the first two words
   at the start of each frame; tiles are linked in by the distance from the camera. */
struct TerrainNode {
    TerrainEntry *next;        /* +0x00 the first tile of the bucket, or the next bucket */
    TerrainEntry *prev;        /* +0x04 the same the other way round */
    uint32_t object;           /* +0x08 0 for a bucket */
};

/* A drawn tile of the terrain draw list (600 of them at CityMap +0x780). */
struct TerrainEntry {
    TerrainEntry *next;        /* +0x00 the bucket's first entry when this one was linked in */
    TerrainEntry *prev;        /* +0x04 the bucket's second link at that time */
    uint32_t object;           /* +0x08 object record index of the tile (0 for none) */
    float distance;            /* +0x0C from the camera */
};

/* Map tile (0x18 bytes): 128 x 128 of them at CityMap +0x04. */
struct MapTile {
    float height;              /* +0x00 terrain height, growing downwards (y points down): 0 ground level, above 0 lowered
                                  (the water's basins, the surface at waterLevel 0.5), below 0 raised (hills);
                                  loaded with lwc1 (mm_Map_GetTileHeightWord) */
    float verts[4];            /* +0x04 corner heights towards (-x,-z), (+x,-z), (+x,+z), (-x,+z) (mm_Map_UpdateTileGeometry) */
    uint16_t firstObject;      /* +0x14 0x3F80 = none */
    uint16_t flags;            /* +0x16 1 an object's corner tile, 2 and 4 the side its building faces (mm_Map_GetTileFacing), 8 leveled
                                  ground (under a type with flag 1: leveled land or a building on it), 0x10 walkable (under
                                  a type with flag 2, the road), 0x20 the sea (lowered by a type 7 terrain cell, kept under
                                  objects: layer B's sand bottom instead of a lake's rock, ambience 0x1C instead of 0x1D) */
};

/* Placed object (0x1C bytes): building, road, field ..., at CityMap +0x08. */
struct MapObject {
    uint16_t type;             /* +0x00 building type index (table at gp 0x1BDBF8) */
    uint16_t id;               /* +0x02 own index */
    uint16_t tile;             /* +0x04 x = low 7 bits, z = bits 7 and up */
    uint16_t flags;            /* +0x06 1 highlight, 2 need partly met (a need claim moved off its start value; it met the
                                  claim once, mm_BldgClaims_CheckMet), 4 handled in the current
                                  walk over the drawn objects, 8 claim met, 0x10 lit (set by its draw after dark: a
                                  road's street lamps, a business while open), 0x20 built (mm_Bldg_Tick), 0x40 meter
                                  maxed, 0x80 hidden (at the door of the home being looked into), 0x100 newly built (until 6:00 to 7:00 the next morning), 0x200 event */
    uint16_t firstPerson;      /* +0x08 6000 = none */
    uint16_t nextOnTile;       /* +0x0A next object on the same tile */
    uint16_t family;           /* +0x0C family living here */
    uint16_t unk_0E;
    /* +0x10..+0x17: buildings keep their claim and people here; some classes use the bytes for their own data. */
    union {
        struct {
            uint16_t claimMeter;       /* +0x10 rises while the claim is unmet (mm_ClaimMeter_Level) */
            uint8_t claimSlot;         /* +0x12 entry in the type's claim section */
            uint8_t claimTimer;        /* +0x13 runs down while the claim is met or the meter maxed; its tenth speeds the meter (mm_BldgClaims_Evaluate) */
            uint16_t entranceTile;     /* +0x14 the walkable tile beside its footprint that people go in and out by, 0x4000 = none
                                          (mm_BldgType_FindEntrance) */
            uint8_t headingHere;       /* +0x16 people whose target it is (mm_MapPeople_RemoveForObject) */
            uint8_t occupants;         /* +0x17 people inside, kept by types with flag 0x40 (mm_EvActor_Stand) */
        };
        int32_t openSize;              /* +0x10 leveled land: the side of the open square of leveled land from here towards +x and
                                          +z, one more than the least of the three neighbours' (none with flag 1); a family's house
                                          fits when its size is at most this (mm_BldgLeveled_Tick) */
        uint8_t look[7];               /* +0x10 wasteland, random (mm_BldgWasteland_InitRecord): the x and z nudge (/400), the
                                          matrix (0..3), 0, the weed row (0 = none: cleared on steep tiles and next to a new home),
                                          the column (0..2), and 0..9 */
        uint8_t goodsMesh;             /* +0x10 small goods: the props mesh; from 0x27 on it also collides (mm_BldgSmallGoods_Draw) */
        uint16_t roadLinks[4];         /* +0x10 roads: per direction its shape opens to, the tile of the first piece along it that is
                                          not straight road, 0x4000 = none (mm_BldgRoad_FindNeighbours; vehicles follow them) */
    };
    /* +0x18..+0x1B: roads keep two halfwords, buildings four bytes. */
    union {
        struct {
            uint16_t roadShape;        /* +0x18 bit d = open towards direction d, 5 and 10 straight (added to the ground texture by
                                          mm_BldgRoad_GroundTexture) */
            uint16_t roadMesh;         /* +0x1A mesh drawn (0 = none; street lamps and traffic lights by range) */
        };
        struct {
            uint8_t variant;           /* +0x18 bits 3-7 pick the model variant (mm_Bldg_FloorBelow); while the object is
                                          being built (no flag 0x20) it counts the work, one a tick from 7:00 to 18:59, 24
                                          finishing it (mm_Bldg_Tick); a built one whose claim was met counts up to 0x2D from 1
                                          (mm_CityRender_CollectObjects) */
            uint8_t unitShape;         /* +0x19 housing: the unit shape (mm_BldgHousing_UnitAt, table 0x1B14F0) */
            uint8_t style;             /* +0x1A housing: the style, 26 meshes each (mm_BldgHousing_Draw) */
            uint8_t unk_1B;
        };
    };
};

/* Person on the map (0x30 bytes): 6000 records at CityMap +0x68 (6000 = none). */
struct MapPerson {
    float x;                   /* +0x00 */
    float y;                   /* +0x04 height */
    float z;                   /* +0x08 */
    float heading;             /* +0x0C atan2 of the facing (mm_Person_UpdatePose) */
    uint16_t nextHere;         /* +0x10 the next person in the list of the object they are at (MapObject.firstPerson), 6000 = none */
    uint16_t index;            /* +0x12 own index */
    uint16_t home;             /* +0x14 the family's own building, where it lives (and runs its shop or business), a
                                  vehicle's too (mm_Family_AssignHome) */
    uint16_t inside;           /* +0x16 object the person is in, 0x3F80 = outside */
    uint16_t walkTile;         /* +0x18 tile the person walks to (mm_Person_UpdatePose); the waypoint (mm_Path_NextWaypoint) */
    uint16_t previousTile;     /* +0x1A the waypoint before it; mm_Path_PickRoadLink never leads back there */
    uint16_t animFrame;        /* +0x1C the animation frame (mm_Person_Draw) */
    uint16_t destination;      /* +0x1E */
    uint16_t follow;           /* +0x20 follow target */
    uint16_t flags;            /* +0x22 bits 0-1 the look (the member's look, 0 to 2: the class's model part, 0 taking part 0
                                  or 3 by the family's parity), 4 gone off in its car, 8 has a car (member flag 4), 0x10 ill today (schedule row
                                  30), 0x20 follows `follow`, or the player when there is none (mm_EvActor_Follow, mm_EvActor_FollowPlayer),
                                  0x40 under an umbrella, 0x80 runs, 0x100 walking (clear: standing), 0x200 leads
                                  `follow`, 0x400 joined the Crazy Cult, 0x800 in no object's people list (put back on the
                                  tile it stands on by the next update), 0x1000 drawn since the last update */
    uint8_t charType;          /* +0x24 index into the character type table (gp 0x1BDA3C) */
    uint8_t cooldown;          /* +0x25 counts down one per tick to 0 (mm_Person_TickCounters) */
    uint8_t schedState;        /* +0x26 the schedule (mm_Schedule_Evaluate): 1 under 4, 2 daycare, 3 primary school, 4 junior
                                  high, 5 high school, 6 university, 0xF the home type's own; adults by their place in the
                                  family (schedule:: in game_constants.h names them all) */
    uint8_t activity;          /* +0x27 the schedule's activity this hour (mm_Person_ChooseDestination): 0 the field, 1 a
                                  port, 2 an office or factory, 4 school, 5 asleep (the night hours), 5, 6, 11 and 12 at
                                  home, 13 and 14 to and from daycare, 16 a visit, 18 a hospital */
    uint16_t target;           /* +0x28 building the person heads for, 0x3F80 = none (mm_Person_ChooseDestination) */
    uint16_t family;           /* +0x2A */
    union {
        uint16_t introduces;   /* +0x2C family this resident can introduce */
        uint16_t speed;        /* +0x2C vehicles: in 1/10000 of a tile a frame (mm_Vehicle_UpdateSpeedUndrawn) */
    };
    union {
        struct {
            uint8_t member;    /* +0x2E */
            uint8_t status;    /* +0x2F talk status: time since the last talk, talks just now and today (mm_TalkStatus_*) */
        };
        uint16_t awayTime;     /* +0x2E vehicles: off the road, 3 a tick; at 0xFD20 back at the depot (mm_Vehicle_Update) */
    };
};

/* Object lists per claim item (0x8040 bytes) at CityMap +0x0C: 80 lists packed into one array. */
struct TileLists {
    uint16_t items[0x3F80];    /* +0x0000 object ids, list by list */
    uint16_t start[0x50];      /* +0x7F00 first item of each list */
    uint16_t count[0x50];      /* +0x7FA0 items in each list */
};

/* The city map object (0x2F90 bytes): tiles, objects, people, render and city levels in one object. */
struct CityMap {
    void *packedTiles;         /* +0x00 save buffer, 6 bytes per tile (mm_MapSave_*) */
    MapTile *tiles;            /* +0x04 */
    MapObject *objects;        /* +0x08 */
    TileLists *tileLists;      /* +0x0C */
    int32_t nextId;            /* +0x10 next record to try for a new object (mm_Map_CreateObject); its low half is the object's id */
    int32_t tickSlice;         /* +0x14 the objects ticked this frame are every 0x80th from it (0..0x7F, mm_MapObjects_Tick) */
    int32_t flag8Objects;      /* +0x18 new buildings for families (type flag 8) still to cost approval: one more for each placed
                                  (none less when one goes), one off with a point of approval at each sweep's end */
    int32_t flag8Pending;      /* +0x1C flag8Objects was not 0 at the last sweep's end (every 0x80 frames); handed to the
                                  type ticks; while it is set, each sweep's end takes one off flag8Objects and a point of
                                  approval */
    int16_t objectsChanged;    /* +0x20 objects were added or removed (mm_MapObjects_Tick then starts the claim re-check) */
    int16_t claimRecheck;      /* +0x22 frames of claim section C re-checks left (0x80 after a change) */
    int32_t objectCount;       /* +0x24 object records in use (of 0x3F80) */
    uint8_t newBuildings[6];   /* +0x28 new buildings for families (type flag 8) per month, this month first (up to 255;
                                  mm_CityMap_PushNewBuildings at each new month) */
    int16_t refreshDelay;      /* +0x2E frames until objectsChanged is set (0x81 after a flag-2 type is placed) */
    int32_t categoryCount[11]; /* +0x30 buildings per STRTYPE.BIN category (mm_MapObj_Delete; category 4 only without type flag 0x80) */
    int32_t bigCategory5Count; /* +0x5C category 5 buildings of size 3 and up */
    int32_t applicantWait;     /* +0x60 one more each sweep from 7:00 to 19:00 while applicants wait (0..4; cleared at night,
                                  with none waiting and after each placement); from 2 on leveled ground takes homes on
                                  fewer full sides (mm_BldgLeveled_CheckArea) */
    CityMapVtable *vtable;     /* +0x64 */
    MapPerson *people;         /* +0x68 */
    uint32_t freePerson;       /* +0x6C where the search for a free person record starts (mm_Family_PlaceInBuilding), wraps at 6000 */
    int32_t peopleInUse;       /* +0x70 person records in use, vehicles too (mm_MapPeople_RemoveForObject) */
    int32_t population;        /* +0x74 residents: people records of classes without flag 1 */
    TerrainNode buckets[150];  /* +0x78 */
    TerrainEntry sorted[600];  /* +0x780 */
    int32_t sortedCount;       /* +0x2D00 entries in use this frame (limit 600) */
    int32_t terrainQuads;      /* +0x2D04 vertices in the terrain buffer this frame (limit 0x9BD) */
    int32_t sideVertices;      /* +0x2D08 vertices in the cliff-side buffer this frame (limit 0x86E, mm_Terrain_BuildStrip) */
    void *terrainBuffers[2];   /* +0x2D0C 0x9C00 bytes each */
    void *terrainWrite;        /* +0x2D14 write position (mm_Terrain_AddQuad) */
    void *sideBuffers[2];      /* +0x2D18 cliff-side vertex buffers, 0x8700 bytes each */
    void *sideWrite;           /* +0x2D20 write position in the cliff-side buffer (mm_Terrain_BuildStrip) */
    uint8_t unk_2D24[0xC];
    TerrainPassParams groundParams; /* +0x2D30 the base ground pass (program 0x1A5EB0): mask 1, the high word of TEX0 (the quads
                                  bring the low word) */
    Vec4 sideColour;           /* +0x2E50 the cliff sides' parameters (program 0x1A76F0), VU1 0x1C..0x2C: colour scale */
    uint32_t sideTex0[4];      /* +0x2E60 VU1 0x1D */
    uint32_t sideOutputOffset[4]; /* +0x2E70 VU1 0x1E (0x6C) */
    uint32_t sideGifTag[4];    /* +0x2E80 VU1 0x1F: 36 loops of TEX0_1, then ST, RGBAQ, XYZF2 three times; PRIM 0xBB (triangles) */
    Vec4 sideScale;            /* +0x2E90 VU1 0x20 (0.25, 0.25, 0, 0) */
    Vec4 sideStq[12];          /* +0x2EA0 VU1 0x21..0x2C, along s only */
    uint32_t *chunkPackets[2]; /* +0x2F60 per terrain buffer: its quads to VU1 in chunks of 26 (0x680 bytes), each followed by MSCNT;
                                  CALLed once per pass after the pass's own packet */
    uint32_t *groundPacket;    /* +0x2F68 the program 0x1A5EB0 and groundParams */
    uint32_t *sidePackets[2];  /* +0x2F6C per side buffer: the program 0x1A76F0, the parameters and the triangles. The game stores the
                                  first's address in both (mm_Terrain_BuildSidePackets), so odd frames draw the even frame's buffer */
    RainLayer *rain;           /* +0x2F74 */
    SnowLayer *snow;           /* +0x2F78 */
    LitRoadLayer *litRoads;    /* +0x2F7C */
    WaterLayer *water;         /* +0x2F80 */
    WaterBottomLayer *waterBottom; /* +0x2F84 */
    PlacementLayer *placement; /* +0x2F88 */
    ClaimMetLayer *claimMet;          /* +0x2F8C the claim-met effects (layer A) */
};

/* A building type's record in DATA\BIN\STRTYPE.BIN (0x9C bytes): mm_BldgType_BaseCtor copies it into the type object, and
   some classes read more of it (mm_BldgLeveled_ctor, mm_BldgRoad_ctor, mm_BldgOffice_ctor, mm_BldgField_ctor). */
struct BuildingRecord {
    char name[0x20];           /* +0x00 */
    uint8_t typeClass;         /* +0x20 the class (mm_BldgType_Create): 0 and 5 the base, 1 wasteland, 2 leveled land, 3 road,
                                  4 field, 6 business, 7 office, 8 housing, 9 port, 10 my home, 11 amusement park, 12 ranch,
                                  13 pig farm, 14 small goods, 15 keep-out */
    uint8_t size;              /* +0x21 */
    uint8_t groundTexture;     /* +0x22 (BuildingType.groundTexture) */
    uint8_t rule;              /* +0x23 */
    uint16_t flags;            /* +0x24 */
    uint16_t maxStack;         /* +0x26 */
    uint8_t category;          /* +0x28 */
    uint8_t postGroup;         /* +0x29 */
    uint8_t claimB;            /* +0x2A */
    uint8_t claimC;            /* +0x2B */
    uint8_t unk_2C;            /* +0x2C 100 in all 232 building types, 0 in the 49 others (land, roads, homes, markers);
                                  copied to BuildingType +0x149, which nothing reads */
    uint8_t maxVisitors;       /* +0x2D */
    uint8_t schedule;          /* +0x2E */
    uint8_t activity;          /* +0x2F */
    uint16_t fieldType;        /* +0x30 BuildingType.fieldType */
    uint16_t openMinute;       /* +0x32 */
    uint16_t closeMinute;      /* +0x34 */
    uint16_t capacity;         /* +0x36 */
    uint8_t cooldown;          /* +0x38 */
    uint8_t ambientSound;      /* +0x39 */
    uint8_t unk_3A[2];
    int8_t callFlags;          /* +0x3C copied with the next three bytes */
    uint8_t unk_3D[3];
    Vec4 peopleSpots[4];       /* +0x40 fields read these as their lifts and heights */
    Vec4 talkEye;              /* +0x80 */
    uint8_t builtMesh;         /* +0x90 BuildingType.builtMesh; leveled land: its mesh; roads: the lamp mesh */
    uint8_t stageMesh;         /* +0x91 BuildingType.stageMesh; roads: the traffic light mesh */
    uint8_t extraMesh;         /* +0x92 offices: the extra mesh; roads: the slope mesh */
    uint8_t openNode;          /* +0x93 BuildingType.openNode */
    uint8_t modelNode;         /* +0x94 */
    uint8_t unk_95;
    uint8_t builtCollision;    /* +0x96 BuildingType.builtCollision */
    uint8_t stageCollision;    /* +0x97 BuildingType.stageCollision */
    uint8_t groupSpots[4];     /* +0x98 */
};

/* Building type base (0x160 bytes): one object per type in the table at gp 0x1BDBF8; classes add fields after it. */
struct BuildingType {
    Vec4 peopleSpots[16];      /* +0x000 where the people of a building stand: four spots (x, y, z offsets and a heading, record
                                  +0x40), each turned for the four facings; spot k for facing f at 4k + f (mm_BldgType_BaseCtor,
                                  mm_Bldg_DrawPeople) */
    Vec4 talkEye;              /* +0x100 eye offset from the building for a talk, type flag 0x4000 (mm_TalkView_BuildingCamera) */
    char name[0x20];           /* +0x110 */
    uint8_t groupSpots[4];     /* +0x130 spots for each group of people, taken in turn: its workers, others, and the same two of
                                  class flag 1 (record +0x98; any of them sets flag 0x800, mm_Bldg_DrawPeople) */
    uint16_t kind;             /* +0x134 */
    uint16_t flags;            /* +0x136 1 leveled ground (leveled land and the buildings on it: tile flag 8, no
                                  bottom layer B), 2 walkable (the road: tile flag 0x10), 8 families move in (offices,
                                  businesses, ports, housing), 0x10 a port (the 22 port types: only on lowered ground;
                                  drawn, collided and talked to 2.5 higher, at ground level over its dug block), 0x20 an
                                  entrance, 0x40 people inside, 0x80 a field, 0x100 its people are one family,
                                  elsewhere workmates (mm_WordsFn_AreRelatives),
                                  0x200 its people may fall ill (mm_Person_Update), 0x400 its families
                                  keep the type's own schedule (mm_Schedule_Evaluate), 0x800 draws its people at groupSpots,
                                  0x1000 another mesh while closed, 0x2000 closed in the holiday
                                  months, 0x8000 a talk shows the finished building itself, 0x4000 own talk eye (talkEye) */
    uint16_t maxStack;         /* +0x138 objects of the type one tile holds (mm_Placement_CheckTypeRule); the top one of a full stack
                                  is drawn with flag 3 (mm_CityRender_CollectObjects) */
    uint16_t fieldType;        /* +0x13A farms: the type of the fields the family plants around it (mm_Person_TargetField) */
    uint16_t openMinute;       /* +0x13C minutes of the day */
    uint16_t closeMinute;      /* +0x13E */
    uint16_t capacity;         /* +0x140 */
    uint8_t size;              /* +0x142 footprint in tiles */
    uint8_t groundTexture;     /* +0x143 the ground texture of its tiles, 0 = none (mm_BldgType_GroundTexture) */
    uint8_t rule;              /* +0x144 */
    uint8_t category;          /* +0x145 STRTYPE.BIN category */
    uint8_t postGroup;         /* +0x146 group in POSTNAME.BIN (mm_BldgType_GetPostName) */
    uint8_t claimB;            /* +0x147 claim section B index */
    uint8_t claimC;            /* +0x148 claim section C index */
    uint8_t unk_149;           /* +0x149 from STRTYPE.BIN +0x2C (100 for buildings); nothing reads it */
    uint8_t maxVisitors;       /* +0x14A people heading here at most (mm_Person_FindBuildingInList) */
    uint8_t schedule;          /* +0x14B the type's own schedule row, after the fifteen shared ones (mm_Schedule_PickEntry) */
    uint8_t activity;          /* +0x14C what people do there (mm_Schedule_GetActivity) */
    uint8_t cooldown;          /* +0x14D a visitor's cooldown on leaving (mm_Person_Update) */
    uint8_t ambientSound;      /* +0x14E sound id, 0xFF = none (mm_Se_BuildingSoundState) */
    uint8_t openNode;          /* +0x14F the talk view's model node while the building is open (modelNode when closed) */
    uint8_t modelNode;         /* +0x150 */
    uint8_t builtMesh;         /* +0x151 the finished building's mesh (businesses and ports: in the business model, +1 for the
                                  closed sign with type flag 0x1000); offices and housing take their parts' meshes from it on */
    uint8_t stageMesh;         /* +0x152 while being built: the first construction mesh (city parts model), plus the stage
                                  (variant >> 3) */
    uint8_t unk_153;
    int8_t callFlags;          /* +0x154 bit 7: families of this type phone when introduced (mm_Person_TickCounters) */
    uint8_t unk_155[3];
    uint8_t builtCollision;    /* +0x158 collision mesh of a built object (flag 0x20) */
    uint8_t stageCollision;    /* +0x159 while being built: the first collision mesh, plus the stage (variant >> 3) */
    uint8_t unk_15A[2];
    BuildingTypeVtable *vtable; /* +0x15C */
};

/* Leveled land (0x170 bytes, mm_BldgLeveled_ctor). */
struct LeveledType {
    BuildingType base;
    int32_t mesh;              /* +0x160 record byte 0x90: drawn while the object's flag 1 is set (mm_BldgLeveled_Draw) */
    uint8_t unk_164[0xC];
};

/* Road (0x170 bytes, mm_BldgRoad_ctor): the first meshes of its pieces, record bytes 0x90..0x92 (mm_BldgRoad_Tick). */
struct RoadType {
    BuildingType base;
    int32_t lampMesh;          /* +0x160 street lamps: +0/+1 along z, +2/+3 along x */
    int32_t lightMesh;         /* +0x164 traffic lights: +0..+4 */
    int32_t slopeMesh;         /* +0x168 slopes: +1 along x */
    uint8_t unk_16C[4];
};

/* Office (0x170 bytes, mm_BldgOffice_ctor). */
struct OfficeType {
    BuildingType base;
    int32_t extraMesh;         /* +0x160 record byte 0x92: drawn with a block's first part, 0 = none (mm_BldgOffice_Draw) */
    uint8_t unk_164[0xC];
};

/* Field (0x210 bytes, mm_BldgField_ctor; the constructor fills +0x160..+0x18B from the record as groups of four). */
struct FieldType {
    BuildingType base;
    float cropLift;            /* +0x160 the crops are drawn this much higher (mm_BldgField_Draw) */
    float peopleLift;          /* +0x164 the residents at a field with a claim are drawn this much higher (mm_BldgField_DrawPeople) */
    float growingHeight[6];    /* +0x168 per stage of the month cycle, the growing crop's height (blended towards the next) */
    uint8_t cropMesh[6];       /* +0x180 per stage, drawn as it is; 0 = none */
    uint8_t growingMesh[6];    /* +0x186 per stage, scaled by the height; 0 = none (the last four are record +0x98..+0x9B) */
    uint8_t unk_18C[0x84];
};

/* Family member (0x48 bytes) inside a family record. */
struct FamilyMember {
    uint16_t charType;         /* +0x00 */
    uint8_t age;               /* +0x02 in years (0 to 85 in FAMILY.BIN); it picks the schedule (mm_Schedule_Evaluate) */
    uint8_t flags;             /* +0x03 1 female, 4 drives: the family gets a car
                                  (mm_Family_AssignHome) */
    uint8_t role;              /* +0x04 */
    uint8_t unk_05;            /* +0x05 0 for every member in FAMILY.BIN; nothing reads it */
    uint8_t unk_06;            /* +0x06 0 for every member in FAMILY.BIN and never written; only the talk scripts'
                                  condition #54 reads it (mm_WordsFn_MemberUnk06) */
    uint8_t look;             /* +0x07 the model part (0: by the family's parity, mm_Person_Draw), the person's first flags
                                  (mm_Family_AssignHome) and the talk card's variant (mm_TalkCard_FillText) */
    uint16_t acquaintances[16]; /* +0x08 family ids this member can introduce, 0 ends */
    char surname[16];          /* +0x28 the family name */
    char givenName[16];        /* +0x38 written before the surname ("%s %s", mm_TalkView_DrawPeople) */
};

/* Family record from FAMILY.BIN (0x1D4 bytes), cached in 256 slots at 0x1D52E0. */
struct Family {
    char name[0x20];           /* +0x00 the household's or the business' */
    uint16_t homeType;         /* +0x20 */
    uint16_t memberCount;      /* +0x22 */
    FamilyMember members[6];   /* +0x24 */
};

/* Member status entry (0x4 bytes): 256 of them at 0x1F32F0. */
struct MemberStatus {
    uint16_t family;
    uint8_t member;
    uint8_t status;            /* bits 0-1, bits 2-3, level in the high nibble */
};

/* Player stamina (0xC bytes) at 0x1BDBB8. */
struct Stamina {
    int32_t unk_00;            /* +0x00 cleared by mm_Stamina_Init and saved; nothing reads it */
    int32_t value;             /* +0x04 399999 at the start; drains every tick, food adds to it up to 2000000 */
    int32_t noticeTicks;       /* +0x08 ticks since the hunger notice was last shown; eating clears it (mm_Stamina_Tick) */
};

/* Widget base (0xC bytes): state machine for windows and talk classes. */
struct Widget {
    int32_t state;             /* +0x00 0 idle, 1 opening, 2 opened, 3 active, 4 closing, 5 closed */
    float timer;               /* +0x04 0 to 1 within a state (mm_Widget_Step) */
    WidgetVtable *vtable;      /* +0x08 0x1BD400 for the base class */
};

/* The farewell party's popup (8 bytes): a window frame over the city while the player reads the notice that the party begins. */
struct PartyPopup {
    PartyPopupVtable *vtable;  /* +0x00 0x1BD8E0 (0x1BD8B0 for its base class) */
    Frame *frame;              /* +0x04 */
};
struct PartyPopupVtable {
    uint8_t unk_00[8];
    uint32_t dtor;             /* +0x08 the deleting destructor (mm_PartyPopup_dtor) */
    uint32_t update;           /* +0x0C (city) */
    uint32_t draw;             /* +0x10 (pass) */
};

/* A widget class's virtual methods (0x44 bytes, docs/map/ui.md); each takes the widget first. */
struct WidgetVtable {
    uint8_t unk_00[8];
    uint32_t dtor;             /* +0x08 the deleting destructor */
    uint32_t open;             /* +0x0C to state 1 */
    uint32_t close;            /* +0x10 to state 4 */
    uint32_t update;           /* +0x14 runs the handler of the state, answers the state after it */
    uint32_t step;             /* +0x18 (dt) the timer goes on by dt; at 1 the state advances (6 wraps to 0); 1 when it did */
    uint32_t getState;         /* +0x1C */
    uint32_t draw;             /* +0x20 (pass) */
    uint32_t isIdle;           /* +0x24 state 0 */
    uint32_t isActive;         /* +0x28 state 3 */
    uint32_t onState[6];       /* +0x2C the handlers: idle, opening, opened, active, closing, closed */
};

/* Talk pose entry (0x4 bytes). */
struct TalkPose {
    uint16_t family;
    uint8_t member;
    uint8_t pose;
};

/* Talk view base (0x270 bytes, vtable 0x1BD450): the building or family on screen with its people. The near views
   (TalkPersonView) and the far building view (TalkFarView) add camera vectors after it (allocations of 0x2A0 and
   0x290 bytes); the far view keeps its return eye over the targets. */
struct TalkView {
    Widget base;
    int32_t unk_0C;
    Vec4 eye;                  /* +0x10 camera eye at open */
    Vec4 target;               /* +0x20 camera target at open */
    A3DObject *buildingModel;  /* +0x30 the talk building model (0x1F3B2C) */
    CityScene *city;           /* +0x34 */
    uint8_t unk_38[8];
    float color[4];            /* +0x40 */
    uint8_t packet[0x20];      /* +0x50 draw packet */
    int32_t building;          /* +0x70 0x3F80 = by family */
    int32_t family;            /* +0x74 */
    TextBox *nameBoxes[4];     /* +0x78 the names shown */
    Frame *frames[4];          /* +0x88 their friendship frames */
    Frame *cursorFrame;        /* +0x98 */
    A3DObject *awayModel;      /* +0x9C the first CHAROBJ.A3D model (0x1F3B40), drawn for someone away */
    A3DObject *personModel;    /* +0xA0 the talk person model (0x1F3B7C), under classes with flag 2 */
    float rowX;                /* +0xA4 the people row's x (-0.3 at the start), scrolled 0.03 a frame */
    float idleTime;            /* +0xA8 counts frames, wraps at 180 */
    int32_t scrollMode;        /* +0xAC 1 the row of people scrolls, 2 the cursor moves, 3 waits for the conversation */
    int32_t scrollDir;         /* +0xB0 */
    int32_t scrollStep;        /* +0xB4 */
    int32_t forcedChoice;      /* +0xB8 -1 = none */
    int32_t cursorSlot;        /* +0xBC */
    int32_t cursorX;           /* +0xC0 */
    int32_t choiceSlot;        /* +0xC4 */
    int32_t peopleCount;       /* +0xC8 */
    int32_t firstShown;        /* +0xCC first person in view (three are shown) */
    int32_t anim[32];          /* +0xD0 per slot, 7 = idle */
    int32_t animFlip[32];      /* +0x150 */
    float animTime[32];        /* +0x1D0 */
    int32_t chosenSlot;        /* +0x250 */
    int32_t choosing;          /* +0x254 */
    int32_t forceLit;          /* +0x258 */
    int32_t unk_25C;
    union {
        struct {
            int32_t targetObject;      /* +0x260 the building, or the family on the phone */
            int32_t targetPerson;      /* +0x264 the person, or the member on the phone */
            uint8_t unk_268[8];
        };
        Vec4 farReturnEye;             /* +0x260 the far building view hands the camera back to it (TalkFarView) */
    };
};

/* The near and far views of a person (allocated 0x290 and 0x2A0 bytes): the talk view plus the camera. */
struct TalkPersonView {
    TalkView base;
    Vec4 eye;                  /* +0x270 behind the person, 1.3 along the view direction from 0.55 above the person */
    Vec4 target;               /* +0x280 the person, 0.45 above its position */
    float facing;              /* +0x290 atan2 of the view direction (x, z) */
};

/* The far view of a building (0x290 bytes, vtable 0x1BD540, mm_TalkBldgFar_ctor): the talk view, the camera target to
   return to (the eye is TalkView.farReturnEye) and the building. */
struct TalkFarView {
    TalkView base;
    Vec4 returnTarget;         /* +0x270 */
    int32_t building;          /* +0x280 */
    uint8_t unk_284[0xC];
};

/* The view inside a home (0x2A0 bytes, vtable 0x1BD810): the talk view plus the walk-around state (mm_MyHome_ctor). */
struct MyHomeView {
    TalkView base;
    Vec4 position;             /* +0x270 viewer position, from the home's entrance */
    Vec4 target;               /* +0x280 looked-at point (position minus 0.1 along the facing) */
    float facing;              /* +0x290 turn about y, from the tile's facing */
    float pitch;               /* +0x294 looking up and down, -0.05 to 0.1 */
    void *collision;           /* +0x298 the interior's triangle blob (table at 0x1F3CE0) */
    int32_t size;              /* +0x29C building size */
};

/* Talk session (0xC0 bytes, vtable 0x1BD770), one per city at CityScene +0x3C. */
struct TalkSession {
    Widget base;
    CityScene *city;           /* +0x0C */
    TalkView *view;            /* +0x10 */
    Widget *conversation;      /* +0x14 */
    int32_t building;          /* +0x18 0x3F80 = by family */
    int32_t person;            /* +0x1C 6000 = none */
    int32_t family;            /* +0x20 */
    int32_t member;            /* +0x24 6 = whole family */
    int32_t origin;            /* +0x28 how the talk began (mm_CityScene_StartTalk): 0 the cursor, 1 the town pages,
                                  2 an event actor at a person, 3 a phone call */
    int32_t peopleInside;      /* +0x2C the building type has flag 0x40 */
    int32_t singleTarget;      /* +0x30 */
    int32_t slot;              /* +0x34 */
    int32_t unk_38;
    int32_t endChoosing;       /* +0x3C */
    TalkPose poses[32];        /* +0x40 */
};

/* WORDS talk script context (0x140 bytes). A is the person talked to, B a second subject. */
struct WordsCtx {
    CityScene *city;           /* +0x00 */
    int32_t origin;            /* +0x04 how the talk began (TalkSession.origin), read by the script
                                  (mm_WordsFn_TalkOrigin) */
    uint16_t familyA;          /* +0x08 */
    uint16_t memberA;          /* +0x0A */
    MapPerson *personA;        /* +0x0C */
    MapObject *buildingA;      /* +0x10 */
    uint16_t buildingTypeB;    /* +0x14 */
    uint16_t familyB;          /* +0x16 */
    uint16_t memberB;          /* +0x18 */
    uint16_t memberIndex;      /* +0x1A */
    MapPerson *personB;        /* +0x1C */
    MapObject *buildingB;      /* +0x20 */
    BagSlot *bagSlot;          /* +0x24 the bag item the talk is about (mm_Words_SelectBagItem) */
    uint16_t result;           /* +0x28 */
    int16_t arg;               /* +0x2A */
    int32_t candidateCount;    /* +0x2C */
    uint16_t candidates[64];   /* +0x30 */
    uint8_t unk_B0[0x80];
    int32_t cancelAllowed;     /* +0x130 */
    int32_t fewChoicesLeft;    /* +0x134 fewer than two unused entries left in the script's menu (mm_Words_ApplyChoice) */
    int16_t eventSlot;         /* +0x138 */
    int16_t wantIndex;         /* +0x13A chosen want */
    int32_t friendshipChanged; /* +0x13C */
};

/* The WORDS script object at 0x1BDDF0 (gp-0x7B80); its methods take a pointer to it. A script runs a list of words
   (scriptWords, read from scriptPos on); a word of 5000 and up is a line of text, whose own words are read from column
   on (mm_Words_StepImpl, mm_Words_ExpandLine). */
struct Words {
    WordsCtx *ctx;             /* +0x00 0x140-byte context */
    int32_t eventKind;         /* +0x04 the event whose words block (WORDSEVE.BIN) eventBlock holds */
    int32_t eventLoaded;       /* +0x08 the script uses the event words (bank 3) */
    int32_t bound;             /* +0x0C banks 0 and 3 bound to the current blocks (first step); cleared when either changes */
    uint16_t scriptPos;        /* +0x10 the word being run in scriptWords */
    uint16_t unk_12;
    uint16_t column;           /* +0x14 the word reached in the current line of text; not 0 while a line is left part-way */
    uint8_t unk_16[2];
    void *commonData;          /* +0x18 WORDSCOM.BIN, read whole at start-up (bank 1) */
    void *typeData;            /* +0x1C WORDSTEN.BIN, read whole at start-up (bank 2 and its remaps) */
    void *eventBlock;          /* +0x20 one block of WORDSEVE.BIN (bank 3) */
    int16_t *scriptWords;      /* +0x24 the script block's words, or those the event block gives for it */
};

/* A WORDS answer record (4 bytes): how its string is picked, then its first string (the next record's first ends its
   strings). */
struct WordsAnswer {
    int16_t mode;              /* +0x00 below -9000 a string at random; -8900 and up action mode + 8927 picks it; from -8960
                                  the argument (mode + 8960) / 26 and action the remainder + 1; else the argument mode + 9000
                                  and action 0 (mm_Words_ExpandLine); also the entry's answer mode (mm_Words_GetEntryMode) */
    uint16_t first;            /* +0x02 */
};
/* A WORDS text bank (0x18 bytes): six tables, bound from a words block's header offsets. */
struct WordsBank {
    uint16_t *lineOffsets;     /* +0x00 per line: its first code in lineCodes */
    int16_t *lineCodes;        /* +0x04 a line's codes, one per column */
    uint16_t *choiceRanges;    /* +0x08 per choice code: its first string (the next one's first ends it) */
    WordsAnswer *answers;      /* +0x0C */
    uint16_t *stringOffsets;   /* +0x10 per string: its offset in strings */
    char *strings;             /* +0x14 */
};
/* A building type's first entry in each of the remaps of bank 2 (8 bytes). */
struct WordsTypeBase {
    uint16_t line;             /* +0x00 */
    uint16_t choice;           /* +0x02 */
    uint16_t answer;           /* +0x04 */
    uint16_t string;           /* +0x06 */
};
/* The WORDS tables at 0x7181C0 (0x74 bytes): the four banks (0 the script's own block, 1 WORDSCOM.BIN,
   2 WORDSTEN.BIN for the building type of the talk, 3 the event words of WORDSEVE.BIN), then bank 2's remaps, indexed
   from the type's base: its lines, choices and answers by entry, its strings by number (an offset into bank 2's strings). */
struct WordsTables {
    WordsBank banks[4];        /* +0x00 */
    WordsTypeBase *typeBases;  /* +0x60 by building type */
    uint16_t *lineRemap;       /* +0x64 */
    uint16_t *choiceRemap;     /* +0x68 */
    uint16_t *answerRemap;     /* +0x6C */
    uint16_t *stringRemap;     /* +0x70 */
};
/* An entry of the cache of WORDS.BIN script blocks (8 bytes, mm_WordsBlock_ctor; the cache's eight slots each point at
   a word that points at one). */
struct WordsBlock {
    int32_t number;            /* +0x00 the block held (0 while empty); block n starts at 4 + (n - 1) * the block size */
    uint8_t *data;             /* +0x04 one block: its first word the offset of its script words */
};

/* The start of a script block of WORDS.BIN (one per character type), byte offsets from the block's start. */
struct WordsBlockData {
    uint32_t words;            /* +0x00 the script's words */
    uint32_t bank[6];          /* +0x04 bank 0's six tables */
};
/* The start of a block of WORDSEVE.BIN (one per event kind). */
struct WordsEventData {
    uint32_t firstWords;       /* +0x00 a halfword per script block: the first of its words here, or below 0 (it keeps its own) */
    uint32_t words;            /* +0x04 the words */
    uint32_t bank[6];          /* +0x08 bank 3's six tables */
};
/* A pointer to a member function as the compiler stores it (12 bytes): the script callbacks' tables (mm_Words_CallCond). */
struct MemberPointer {
    int32_t delta;             /* +0x00 added to the object */
    int32_t slot;              /* +0x04 a virtual function's place in the vtable, or -1 */
    uint32_t function;         /* +0x08 the function, or for a virtual one where the object keeps its vtable */
};

/* The claim meter limits at the start of the claim data (gp 0x1BDA50). */
struct ClaimThresholds {
    uint16_t low;              /* +0x00 above it the claim shows (band 1) */
    uint16_t high;             /* +0x02 above it band 2 */
    uint8_t step;              /* +0x04 meter rise per evaluation */
    uint8_t switchFactor;      /* +0x05 a building takes the neighbours' claim when its meter times this is below their weighted meters (mm_BldgClaims_WeighNeighbours) */
    uint8_t spreadStep;        /* +0x06 meter rise per weight of a claiming neighbour (mm_BldgClaims_Spread) */
    uint8_t holdTime;          /* +0x07 claim timer once the meter maxes out */
};
/* A claim a building type can have (8 bytes): CLAIM.BIN section B holds each type's list (mm_Claim_GetList by
   BuildingType.claimB), ended by id 0; MapObject.claimSlot is the one the building has (mm_BldgClaims_Pick). */
struct ClaimEntry {
    uint8_t wish;              /* +0x00 0: what the neighbours supply counts down from the value (a need, met at 0);
                                  else it counts up from minus the value, up to 0xFF (mm_BldgClaims_CountNearby) */
    uint8_t unk_01;            /* +0x01 0 to 100 in steps of ten on the disc (100 in every event claim); no code
                                  reads it */
    uint16_t id;               /* +0x02 the item claimed, or from 0x8000 a group of items (mm_Claim_GetGroup) */
    uint16_t value;            /* +0x04 the starting value; for id 0x32 the weight while the building has no entrance */
    uint16_t reach;            /* +0x06 tiles around the footprint the neighbours count in */
};
/* An item a building type supplies (4 bytes): CLAIM.BIN section C holds each type's list (mm_Claim_GetSupplies by
   BuildingType.claimC), ended by id 0. */
struct ClaimSupply {
    uint16_t id;               /* +0x00 the item */
    uint16_t value;            /* +0x02 how much of it */
};
/* A claim's tally among a building's neighbours (4 bytes, mm_BldgClaims_WeighNeighbours): 0x1F4B90 holds two per item
   (need, then wish), the groups from item 0x40. */
struct ClaimTally {
    uint8_t own;               /* +0x00 the building itself has a value for it */
    uint8_t weight;            /* +0x01 the neighbours' weights */
    uint16_t meters;           /* +0x02 their claim meters times their weights */
};
/* A claim an event gives building types while it runs (0xC bytes, mm_Event_AddClaims): the claim, and the slot it is
   copied into, the end (id 0) of a type's claim list in section B, so the claim is added after the type's own. */
struct EventClaim {
    uint32_t slot;             /* +0x00 a word offset into the claim data */
    ClaimEntry claim;          /* +0x04 */
};
/* An event's claim list (CLAIM.BIN, globals::eventClaimList, by EventType.claimList - 1). On the disc each gives one
   need (value 60 to 100, reach 20) to the homes' claim lists, and some also to the offices' or the restaurants':
   list 0 a culture school (Learning New Things), 1 a travel agency (Overseas Travel Boom), 2 a fortune teller
   (Fortune Telling Boom), 3 a security firm (no event uses it), 4 pest control (Bug Damage), 5 an employment agency
   (Increasing Unemployment). */
struct EventClaimList {
    uint32_t count;            /* +0x00 */
    EventClaim claims[1];      /* +0x04 count of them */
};

/* Sound effect request (0x1C bytes): the frame's requests at 0x1F8710, kept in priority order by
   mm_Se_Request, count at 0x1BDD08 (up to 578). */
struct SeRequest {
    uint8_t sound;             /* +0x00 0xFF = none */
    uint8_t voice;             /* +0x01 from the sound's voice list */
    uint8_t unk_02[2];
    uint32_t owner;            /* +0x04 owner id (0xFFFF for sounds with flag 0x20) + (group * 16 + voice index) << 16 */
    uint16_t priority;         /* +0x08 the sound's priority bits << 8 + half the distance; lower comes first */
    uint8_t updateOnly;        /* +0x0A non-zero: only updates a voice already playing the sound, never starts one
                                  (mm_Se_AssignVoices; the building sounds pass object state flag 0x100) */
    uint8_t note;              /* +0x0B the note the sample plays at (60 as recorded; mm_Sound_PlaySe passes 60) */
    int16_t pitch;             /* +0x0C the voice's pitch */
    uint16_t voiceParam;       /* +0x0E second voice list byte + (sound flags & 0xF0) << 4 */
    int32_t volumeLeft;        /* +0x10 1..0x3FFF */
    int32_t volumeRight;       /* +0x14 */
    uint8_t cooldown;          /* +0x18 frames before the sound can start again once it starts (SeSound.cooldown;
                                  0 none) */
    uint8_t hold;              /* +0x19 frames its voice is kept without requests (SeVoice.hold) */
    uint8_t unk_1A[2];
};

/* A clock as the real-time clock keeps it, every field in BCD. (0x8 bytes) */
struct BcdClock {
    uint8_t status;            /* +0x00 */
    uint8_t second;            /* +0x01 */
    uint8_t minute;            /* +0x02 */
    uint8_t hour;              /* +0x03 */
    uint8_t pad;               /* +0x04 */
    uint8_t day;               /* +0x05 */
    uint8_t month;             /* +0x06 */
    uint8_t year;              /* +0x07 since 2000 */
};

/* A sound script (0x18 bytes, the table at 0x1B3410 by a voice's parameter): up to eight steps. */
struct SeScript {
    uint8_t ops[8];            /* +0x00 what a step does (sound.cpp script_op) */
    uint16_t args[8];          /* +0x08 */
};

/* Effect voice (0x30 bytes): 16 of group A (driver voices 0..15) then 15 of group B at 0x1F8140, given to the
   frame's requests by mm_Se_AssignVoices. */
struct SeVoice {
    uint8_t sound;             /* +0x00 0xFF = free */
    uint8_t voice;             /* +0x01 */
    uint8_t unk_02[2];
    uint32_t owner;            /* +0x04 as SeRequest */
    uint16_t priority;         /* +0x08 the highest is stolen first */
    int16_t pitch;             /* +0x0A group A, sent with flag 2 (mm_Se_ApplyVoiceParams) */
    uint8_t note;              /* +0x0C group A: the request's note, sent with mm_SoundCmd_WavePlay */
    uint8_t scriptStep;        /* +0x0D step in the sound script (mm_Se_UpdateVoices) */
    uint16_t scriptTimer;      /* +0x0E frames left in a wait step; pitch slides keep a step count in the high byte */
    uint16_t voiceParam;       /* +0x10 low byte: sound script (0x1B3410 + 0x18 each); 0x100 (sound flag 0x10): kept
                                  until stopped; 0x800: a group A wait step holds after the sound ends */
    int16_t volumeOffset;      /* +0x12 added to both volumes */
    int32_t volumeLeft;        /* +0x14 */
    int32_t volumeRight;       /* +0x18 */
    uint8_t flags;             /* +0x1C 1 volume changed, 2 pitch changed, 0x80 requested this frame; 0 stops it */
    uint8_t hold;              /* +0x1D frames left without requests */
    uint8_t unk_1E[2];
    int32_t heldLeft;          /* +0x20 loudest volumes requested while held, taken on ambience phase 3 */
    int32_t heldRight;         /* +0x24 */
    int16_t heldPitch;         /* +0x28 group A: the pitch of the loudest */
    uint8_t rest;              /* +0x2A group A: frames before a freed voice is reused (20 when started) */
    uint8_t unk_2B[5];         /* +0x2B the first three cleared when a group A voice starts; nothing reads them */
};

/* The sound driver's status (0x40 bytes) as YYSOUND sends it (0x20B7C0), and the game's view of it with the commands
   still queued merged in (0x20B840, mm_Sound_GetStatus). */
struct SoundStatus {
    int32_t result;            /* +0x00 the last command's result, -3 when the driver was busy (YYSOUND's ee_put[0]) */
    uint32_t midiPlaying;      /* +0x04 bit per sequence slot */
    uint32_t wavePlaying;      /* +0x08 bit per wave voice */
    uint32_t busy;             /* +0x0C the driver has work: its requests not run yet */
    int32_t lastId;            /* +0x10 the id of the last command taken, -1 when the driver was busy */
    int32_t checkResult;       /* +0x14 the request the EE waits for (command 0x3000): its id when it ran, minus it when it
                                  failed */
    uint32_t speechTracks;     /* +0x18 bit per wave track a spoken voice uses, from its start to its end mark; merged with the
                                  queued mask at 0x1BDD54, which nothing sets */
    uint8_t unk_1C[0x24];
};

/* The arguments of the sound commands, from +0x10 of a ring entry (SoundCmd). The commands on one track hold the YYSOUND
   driver's own argument block (YYSOUND.IRX's ST_* structs, config/iop/yysound_types.h), sent as it is: a request id
   the driver reports back, the track (an effect voice or a sequence slot), then the command's values. */
/* ST_WAVE_PLAY, command 3 (0xA bytes). */
struct SoundCmdWavePlay {
    uint16_t id;               /* +0x00 */
    uint8_t track;             /* +0x02 the effect voice */
    uint8_t file;              /* +0x03 the bank */
    uint16_t sound;            /* +0x04 the sound in the bank (jno) */
    uint8_t program;           /* +0x06 */
    uint8_t note;              /* +0x07 60 plays it as recorded */
    uint8_t loop;              /* +0x08 times to play it, 0 until stopped */
};
/* ST_WAVE_FADE, command 5 (0xC bytes). */
struct SoundCmdWaveFade {
    uint16_t id;               /* +0x00 */
    uint8_t track;             /* +0x02 */
    uint8_t unk_03;
    uint16_t leftGoal;         /* +0x04 */
    uint16_t rightGoal;        /* +0x06 */
    uint16_t leftStep;         /* +0x08 */
    uint16_t rightStep;        /* +0x0A */
};
/* ST_WAVE_VOL, command 6 (0xC bytes). */
struct SoundCmdWaveVolume {
    uint16_t id;               /* +0x00 */
    uint8_t track;             /* +0x02 */
    uint8_t unk_03;
    int32_t left;              /* +0x04 */
    int32_t right;             /* +0x08 */
};
/* One value for a track (8 bytes; ST_TRACK_VOL, ST_WAVE_PITCH, ST_MIDI_VOL, ST_MIDI_TEMPO): commands 7, 8, 0xF, 0x10, 0x11. */
struct SoundCmdTrackValue {
    uint16_t id;               /* +0x00 */
    uint8_t track;             /* +0x02 */
    uint8_t unk_03;
    union {
        int32_t volume;        /* +0x04 commands 7 (a wave track), 0xF (a sequence slot), 0x10 (its track volume) */
        uint16_t pitch;        /* +0x04 command 8 */
        uint16_t tempo;        /* +0x04 command 0x11 */
    };
};
/* ST_MIDI_PLAY, command 0xC (6 bytes). */
struct SoundCmdMidiPlay {
    uint16_t id;               /* +0x00 */
    uint8_t track;             /* +0x02 the sequence slot */
    uint8_t file;              /* +0x03 the bank opened by mm_SoundCmd_MidiOpen */
    uint8_t loop;              /* +0x04 times to play it, 0 until stopped */
};
/* ST_MIDI_FADE, command 0xE (8 bytes). */
struct SoundCmdMidiFade {
    uint16_t id;               /* +0x00 */
    uint8_t track;             /* +0x02 */
    uint8_t unk_03;
    uint16_t goal;             /* +0x04 */
    uint16_t step;             /* +0x06 */
};
/* Commands rebuilt when sent (8 bytes): a track or file byte and a request id, each a word here (2, 4, 0xB, 0xD). */
struct SoundCmdPair {
    uint32_t target;           /* +0x00 the wave bank (2), effect voice (4), sequence slot (0xB, 0xD); its low byte is sent */
    uint32_t id;               /* +0x04 its low half is sent */
};
/* command 1: built into ST_WAVE_OPEN with the path prefix when sent (0x10 bytes). */
struct SoundCmdWaveOpen {
    char *hdName;              /* +0x00 the file names (addresses) */
    char *bdName;              /* +0x04 */
    uint32_t id;               /* +0x08 its low half is sent */
    uint32_t type;             /* +0x0C its low byte is sent */
};
/* command 9: built into ST_MIDI_OPEN with the path prefixes when sent (0x10 bytes). */
struct SoundCmdMidiOpen {
    char *sqName;              /* +0x00 the file names (addresses) */
    char *hdName;              /* +0x04 */
    char *bdName;              /* +0x08 */
    uint32_t id;               /* +0x0C its low half is sent */
};
/* The files of a song's bank (mm_SoundCmd_MidiOpen): the sequence, the bank's header and its body. */
struct SongFiles {
    char sq[16];
    char hd[16];
    char bd[16];
};
typedef struct SongFiles SongFiles;
/* The files of a set of sounds (mm_SoundCmd_WaveOpen). */
struct SoundFiles {
    char hd[16];
    char bd[16];
};
typedef struct SoundFiles SoundFiles;
/* A sound command in the ring at 0x1FE6C0 (0xD0 bytes, 256 of them): queued by mm_SoundCmd_*, sent one a call by
   mm_SoundCmd_Flush as RPC functions 0x1001 to 0x3001. */
struct SoundCmd {
    int32_t command;           /* +0x00 1 to 0x18 (mm_SoundCmd_Flush lists them); 0 once retired */
    int32_t sent;              /* +0x04 set once sent; the entry is retired when the driver's reply word is set */
    int32_t kept;              /* +0x08 WavePlay and MidiPlay: 1 for a voice kept until stopped; nothing reads it */
    uint32_t openFile;         /* +0x0C the bank (WaveOpen) or slot (MidiOpen) the open commands load; its low byte is sent */
    union {
        SoundCmdWavePlay wavePlay;     /* +0x10 */
        SoundCmdWaveFade waveFade;     /* +0x10 */
        SoundCmdWaveVolume waveVolume; /* +0x10 */
        SoundCmdTrackValue trackValue; /* +0x10 */
        SoundCmdMidiPlay midiPlay;     /* +0x10 */
        SoundCmdMidiFade midiFade;     /* +0x10 */
        SoundCmdPair pair;             /* +0x10 */
        SoundCmdWaveOpen waveOpen;     /* +0x10 */
        SoundCmdMidiOpen midiOpen;     /* +0x10 */
        uint32_t loadPause;            /* +0x10 command 0x18: 1 while the disc is busy (its low byte is sent) */
        uint8_t args[0xC0];            /* +0x10 */
    };
};

/* A city music track (2 bytes, 13 at 0x1F8120): 0 to 2 the moods' own, 3 to 12 the tracks bought (mm_Bgm_SetTrackSlot). */
struct BgmTrack {
    uint8_t bank;              /* +0x00 the music bank, 0xFF = free */
    uint8_t enabled;           /* +0x01 */
};

/* An ambient sound (0x1C bytes, 11 at 0x1B35F0): where it is spread over the map and when it plays. */
struct AmbienceSound {
    uint8_t sound;             /* +0x00 the effect */
    uint8_t monthFrom;         /* +0x01 mm_Se_MatchSchedule's months (0 any) */
    uint8_t monthTo;           /* +0x02 */
    uint8_t length;            /* +0x03 minutes of the window in each hour (0 the whole hour range) */
    uint8_t lead;              /* +0x04 */
    uint8_t unk_05[3];
    uint8_t hours[4][2];       /* +0x08 from and to by the day's weather (0 fine, 1 to 3); from 0xFF: silent then */
    uint16_t counts[6];        /* +0x10 cells of the 4096-cell grid per variant (mm_Se_BuildAmbienceMap) */
};

/* A cell of the ambience grid (2 bytes, 4096 at 0x1FC690, a cell per 2 x 2 tiles). */
struct AmbienceCell {
    uint8_t sound;             /* +0x00 the ambient sound + 1, 0 none */
    uint8_t variant;           /* +0x01 */
};

/* Sound table entry (0x10 bytes) at 0x1B2EE0, by sound id (83). */
struct SeSound {
    uint8_t flags;             /* +0x00 0x0F priority, 0x10 owned (an owner id, kept until stopped), 0x20 shared owner */
    uint8_t maxVoices;         /* +0x01 requests started while playing is below it */
    uint8_t schedule;          /* +0x02 when a building's ambient sound plays (mm_Se_BuildingSoundState): 1 while open,
                                  2/3/4 a window in each hour, 5/10 on the hour, 11/12 in a month at night */
    uint8_t volume;            /* +0x03 percent, 0 = 100 */
    uint8_t playing;           /* +0x04 owned voices and requests started this frame (mm_Se_AssignVoices) */
    uint8_t cooldown;          /* +0x05 frames before it can start again */
    uint8_t unk_06[2];
    uint8_t voices[8];         /* +0x08 up to four (voice, parameter) pairs, voice 0xFF = none, 200 and up group B */
};

/* City scene (0xD8 bytes), gp 0x1BDD00. */
struct CityScene {
    StatusPanel *statusPanel;  /* +0x00 */
    TownPages *townPages;      /* +0x04 */
    PauseMenu *pauseMenu;      /* +0x08 */
    McManager *loadCard;       /* +0x0C the memory card manager while a saved game loads (mm_CityScene_LoadGame) */
    int32_t modeStack[5];      /* +0x10 */
    int32_t modeDepth;         /* +0x24 */
    int32_t talkOverlay;       /* +0x28 a near talk view has the camera; the city draws its overlay (mm_DmaList_QueueOtherOverlay) */
    int32_t shown[4];          /* +0x2C what is drawn: the buildings, the people and the player, the cursor, the minimap
                                  (game_constants.h city_part) */
    TalkSession *talk;         /* +0x3C */
    LightSet *lights;          /* +0x40 */
    Camera *camera;            /* +0x44 */
    Laptop *laptop;            /* +0x48 */
    CityCamera *cityCamera;    /* +0x4C */
    CityMap *map;              /* +0x50 */
    Applicants *applicants;    /* +0x54 */
    Player *player;            /* +0x58 */
    WantsWin *wants;           /* +0x5C wants window; starts with the wants list */
    Bag *bag;                  /* +0x60 */
    Stamina *stamina;          /* +0x64 */
    EventMgr *events;          /* +0x68 */
    PhoneCalls *phoneCalls;    /* +0x6C */
    CityCursor *cursor;        /* +0x70 */
    Minimap *minimap;          /* +0x74 */
    Markers *markers;          /* +0x78 */
    Notice *notice;            /* +0x7C */
    PartyPopup *overlay;       /* +0x80 over the city: the farewell party's popup, the only one there is */
    int32_t clock;             /* +0x84 seconds, starts at 6:00 */
    int32_t monthCount;        /* +0x88 one month per in-game day */
    int32_t approval;          /* +0x8C -99..120, starts at 50 */
    int32_t weatherToday;      /* +0x90 0 clear, 2 rain, 3 snow */
    int32_t weatherTomorrow;   /* +0x94 */
    int32_t weatherYesterday;  /* +0x98 */
    int32_t unk_9C;            /* +0x9C cleared by mm_CityScene_ctor; nothing reads it */
    int32_t prosperity;        /* +0xA0 decaying average (x10) of the residents' class traits bits 9-11 as they move in,
                                  starts at 250; low tiers gate recession, unemployment and bad debt events, the top one
                                  travel and gardening booms (EventType.prosperityTier) */
    int32_t prosperityCount;   /* +0xA4 moves counted, up to 10 */
    int32_t conduct;           /* +0xA8 the same for traits bits 12-14; the low tier gates the crime events (stalker crime,
                                  bad cops and teachers) */
    int32_t conductCount;      /* +0xAC */
    float waterLevel;          /* +0xB0 height of the water surface, 0.5 (heights grow downwards: deeper tiles are under
                                  water; mm_WaterLayer_Draw, mm_Se_PickTerrainAmbience) */
    uint32_t flags;            /* +0xB4 1 buildings tinted by claim (set at construction), 2 holiday month, 4 popular
                                  (approval 118+), 8 a farewell party is on, 0x10 the city scene ends, 0x20 a cold going
                                  round: rolled each month from October to March (1 in 4), more people fall ill
                                  (mm_Person_Update), 0x40 pad focus after a talk */
    int32_t paydayScore;       /* +0xB8 raised through the month; with the families moved in and out it decides the salary rise (mm_EvPayday_Update) */
    int32_t pendingApproval;   /* +0xBC */
    int32_t trafficPhase;      /* +0xC0 traffic lights: 0 lets traffic along z through, 2 along x, 1 and 3 neither (mm_Vehicle_UpdateSpeedUndrawn) */
    int32_t trafficTimer;      /* +0xC4 0..999 per tick: phase 0 below 400, 1 below 500, 2 below 900, then 3 */
    int32_t fadeLevel;         /* +0xC8 */
    int32_t fade;              /* +0xCC fade counter, 0 = none */
    int32_t fadeSpeed;         /* +0xD0 */
    int32_t fadeOverAll;       /* +0xD4 the fade is drawn at the top Z, over everything (mm_DmaList_QueueFade); set when the pause menu quits */
};
