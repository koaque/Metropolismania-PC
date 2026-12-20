// Names for the numbers the game's data and state are written in: pad buttons, the flag bits of tiles, objects, people,
// building types, the city and the stage, building categories and types, people's schedules, hours of the day. The struct
// fields that hold them are in config/types (game_types.h); each name says what the code that sets or tests the bit does.

#pragma once

#include <cstdint>

namespace mm
{
    // The end of a list, or nothing there: an object (MapTile.firstObject, MapPerson.inside, .target) and a person
    // (MapObject.firstPerson, MapPerson.nextHere). Both are one past the last record.
    inline constexpr uint16_t kNoPerson = 6000;
    inline constexpr uint16_t kNoObject = 0x3F80;
    // No tile (MapPerson.walkTile, .previousTile, MapObject.roadLinks): one past the 128 x 128 tiles.
    inline constexpr uint16_t kNoTile = 0x4000;
    inline constexpr int kStages = 25; // the missions
    inline constexpr int kWholeFamily = 6; // in place of a member (0 to 5)

    // The map is 128 by 128 tiles; a tile's number (MapObject.tile) is its column plus 128 for each row.
    inline constexpr int kMapSize = 128;
    inline constexpr int32_t kMapTiles = kMapSize * kMapSize;
    constexpr int xOf(uint16_t tile) { return tile & 0x7F; }
    constexpr int zOf(uint16_t tile) { return tile >> 7; }
    constexpr int tileOf(int x, int z) { return x + z * kMapSize; }
    constexpr bool onMap(int x, int z) { return x >= 0 && x < kMapSize && z >= 0 && z < kMapSize; }

    // What a frame's terrain can hold: the tiles drawn, the distance buckets they are sorted into (a quarter of a tile each), the vertices of
    // the ground's quads and of the cliffs' triangles.
    inline constexpr int kDrawnTiles = 600, kDistanceBuckets = 150, kGroundVertices = 2496, kCliffVertices = 2160;

    // FAMILY.BIN: the family ids stay below 10000 (0 is none) and a family has up to six members. The sets of families keep a bit for each.
    inline constexpr int kFamilies = 10000, kFamilyMembers = 6;
    inline constexpr int kFamilySetWords = (kFamilies + 31) / 32;

    // Places on the screen, 640 pixels by 224 lines (one field of the interlaced picture), in the GS's units: sixteenths of a pixel, the
    // screen in the middle of a drawing space of 4096 by 4096.
    namespace screen
    {
        constexpr int x(int pixel) { return (pixel + 0x6C0) * 16; }
        constexpr int y(int line) { return (line + 0x790) * 16; }
        constexpr int size(int pixels) { return pixels * 16; }
        // Depths: menus and their texts, frames over them, and what lies over everything.
        inline constexpr int kMenu = 0xFF0000, kFrame = 0x10000000, kFront = -0x100000;
        // A vertex's XY word (the GS's XYZ registers).
        constexpr uint32_t xy(int pixel, int line) { return static_cast<uint32_t>(x(pixel)) | static_cast<uint32_t>(y(line)) << 16; }
    }

    // Where the textures that stay lie in the GS's memory, in blocks of 256 bytes (mm_TitleScene_Load loads them): each sheet after its
    // palette, a picture of 64 by 64 taking 16. What is drawn once is sent to kUpload first, palette and texels.
    namespace texture_block
    {
        inline constexpr uint32_t kUpload = 0x1E00;
        inline constexpr uint32_t kGroundPalette = 0x2584, kGround = 0x2588, kWaterPalette = 0x2788, kWater = 0x278C;
        inline constexpr uint32_t kSpotPalette = 0x27A0, kSpot = 0x27A4, kSplashPalette = 0x27B4, kSplash = 0x27B8;
        constexpr uint32_t picture(uint32_t sheet, uint32_t index) { return sheet + 16 * index; }
    }

    // The note that plays a sound effect at its own pitch (middle C).
    inline constexpr int kOwnPitch = 60;
    inline constexpr int kFullVolume = 0x3FFF;

    // The EE's timer 0: the frame loop restarts it every frame, and what it reads in between serves as chance.
    inline constexpr uint32_t kTimer0Count = 0x10000000u;

    inline constexpr int kMaxApplicants = 32;

    // A claim id from here on is a group of CLAIM.BIN's items (mm_Claim_GetGroup), below it one item.
    inline constexpr uint32_t kClaimGroup = 0x8000;

    // A family member's friendship (memberBytes).
    namespace member_byte
    {
        inline constexpr uint8_t kMeter = 0x7F, kFriend = 0x80;
    }

    // CharClass.traits: two scores of three bits for a family that moves in (mm_CityScene_RecordPlacementScore), and what is added to a
    // step of the friendship.
    namespace char_traits
    {
        inline constexpr uint32_t kPlacementA = 0xE00, kPlacementB = 0x7000, kFriendship = 0xE00000;
    }

    // MapObject.roadShape: the sides a road is open to, a bit each (1, 2, 4, 8); three or four of them are a junction, two next to each
    // other a bend.
    namespace road_shape
    {
        inline constexpr int kStraightZ = 5, kStraightX = 10;
        constexpr bool isBend(int shape) { return shape == 3 || shape == 6 || shape == 9 || shape == 12; }
        constexpr bool isJunction(int shape) { return shape == 7 || shape == 11 || shape == 13 || shape == 14 || shape == 15; }
    }

    // Two of the font's own characters, the marks of a text cut short.
    namespace glyph
    {
        inline constexpr uint8_t kTwoDots = 0xC4, kThreeDots = 0xCD;
    }

    // What people do in a building (BuildingType.activity): the kind, and whether its hours are shifted.
    namespace building_activity
    {
        inline constexpr uint32_t kKind = 0x7F, kShifted = 0x80;
    }

    // Pad buttons (mm_Pad_Pressed, mm_Pad_Held, mm_Pad_GetRepeat). The left stick pushed past a quarter of its travel counts as
    // the direction buttons; the right stick has bits of its own (mm_Pad_Update).
    namespace pad
    {
        inline constexpr uint32_t kL2 = 1u, kR2 = 2u, kL1 = 4u, kR1 = 8u;
        inline constexpr uint32_t kTriangle = 0x10u, kCircle = 0x20u, kCross = 0x40u, kSquare = 0x80u;
        inline constexpr uint32_t kSelect = 0x100u, kL3 = 0x200u, kR3 = 0x400u, kStart = 0x800u;
        inline constexpr uint32_t kActions = kTriangle | kCircle | kCross | kSquare | kSelect;
        inline constexpr uint32_t kUp = 0x1000u, kRight = 0x2000u, kDown = 0x4000u, kLeft = 0x8000u;
        inline constexpr uint32_t kRightStickUp = 0x100000u, kRightStickRight = 0x200000u;
        inline constexpr uint32_t kRightStickDown = 0x400000u, kRightStickLeft = 0x800000u;
    }

    // Who has the pad to themselves (mm_Pad_TakeFocus): the buttons taken are hidden from everyone else until the owner gives them back.
    namespace pad_focus
    {
        inline constexpr int kAnyone = -1; // mm_Pad_ReleaseFocus: whoever has it
        inline constexpr int kNobody = 0;
        inline constexpr int kPanel = 1;        // the applicants' card, the card messages, a ringing phone
        inline constexpr int kFirstMorning = 2; // the new city until 6:14
        inline constexpr int kPlayer = 3;       // a press of Cross until it is let go
        inline constexpr int kAfterTalk = 4;    // the talk before the farewell party, and the party's popup
    }

    // What a tick of the people brings with it (mm_MapPeople_Tick, handed to every person's update).
    namespace time_mark
    {
        inline constexpr uint32_t kTenMinutes = 1, kHour = 2, kDay = 4, kYear = 8;
    }

    // What the city scene draws (CityScene.shown).
    namespace city_part
    {
        inline constexpr int kBuildings = 0, kPeople = 1, kCursor = 2, kMinimap = 3; // the player is one of the people
    }

    // EventType.group: what an event is. An event's id is its group and its number within it (number << 8 | group).
    namespace event_group
    {
        inline constexpr uint8_t kRequests = 1;      // of the residents
        inline constexpr uint8_t kVisitors = 2;      // and incidents
        inline constexpr uint8_t kFarewellParty = 3; // no second event starts while it runs
        inline constexpr uint8_t kNews = 4;          // of the city, and trends
        inline constexpr uint8_t kPastimes = 5;      // of the residents, and gossip
        inline constexpr uint8_t kGamesOwn = 6;      // paydays, population milestones, the mission's end
    }

    // The events the code starts itself (EventType.id, mm_Event_Trigger).
    namespace event_id
    {
        inline constexpr int16_t kNoRetreat = 0x106, kManInTheLimelight = 0x206;
    }

    // The notices by number (mm_Notice_Show).
    namespace notice_text
    {
        inline constexpr int kHungry = 0, kLastDay = 1, kPickPlace = 2, kChangePlace = 3, kMoveTogether = 4, kStackUnits = 5, kOnTheCoast = 6;
    }

    // MapTile.flags
    namespace tile_flag
    {
        inline constexpr uint16_t kCorner = 1;      // an object's corner tile
        inline constexpr uint16_t kFacing = 6;      // the side its building faces (mm_Map_GetTileFacing), the number's low bit first
        inline constexpr uint16_t kFacingLow = 2, kFacingHigh = 4;
        inline constexpr uint16_t kLeveled = 8;     // under a type with type_flag::kLeveled
        inline constexpr uint16_t kWalkable = 0x10; // under a type with type_flag::kWalkable, the road
        inline constexpr uint16_t kSea = 0x20;      // lowered by a sea cell of the terrain, kept under objects
    }

    // MapObject.flags
    namespace object_flag
    {
        inline constexpr uint16_t kHighlight = 1;
        inline constexpr uint16_t kNeedPartlyMet = 2; // a need claim moved off its start value (mm_BldgClaims_CheckMet)
        inline constexpr uint16_t kVisited = 4; // handled in the current walk over the drawn objects, which clears it at its end
        inline constexpr uint16_t kClaimMet = 8;
        inline constexpr uint16_t kLit = 0x10;         // after dark: a road's street lamps, a business while open
        inline constexpr uint16_t kBuilt = 0x20;       // finished (mm_Bldg_Tick)
        inline constexpr uint16_t kMeterMaxed = 0x40;  // the claim meter reached its top
        inline constexpr uint16_t kHidden = 0x80;      // not drawn: what stands at the door of the home being looked into
        inline constexpr uint16_t kNewlyBuilt = 0x100; // until 6:00 to 7:00 the next morning
        inline constexpr uint16_t kInEvent = 0x200;    // takes part in a running event
    }

    // MapPerson.flags
    namespace person_flag
    {
        inline constexpr uint16_t kLook = 3;             // the member's look, 0 to 2: the class's model part
        inline constexpr uint16_t kAwayByCar = 4;        // gone off in its car
        inline constexpr uint16_t kHasCar = 8;           // member_flag::kDrives
        inline constexpr uint16_t kIllToday = 0x10;      // schedule row 30
        inline constexpr uint16_t kFollows = 0x20;       // MapPerson.follow, or the player when there is none
        inline constexpr uint16_t kUmbrella = 0x40;      // left a building in rain or snow
        inline constexpr uint16_t kRuns = 0x80;          // at twice the walking speed
        inline constexpr uint16_t kWalking = 0x100;      // clear: standing
        inline constexpr uint16_t kLeads = 0x200;        // MapPerson.follow, who follows until the next building: a parent on the way to daycare
        inline constexpr uint16_t kCultRecruit = 0x400;  // joined the Crazy Cult (until that event ends): wears its part, goes there
        inline constexpr uint16_t kOffTile = 0x800;      // in no object's list: the next update puts it on the tile it stands on
        inline constexpr uint16_t kDrawn = 0x1000;       // since the last update
    }

    // BuildingType.flags (STRTYPE.BIN)
    namespace type_flag
    {
        inline constexpr uint16_t kLeveled = 1;        // leveled land and the buildings on it
        inline constexpr uint16_t kWalkable = 2;       // the road
        inline constexpr uint16_t kBuildOver = 4;      // ground that gives way to a building
        inline constexpr uint16_t kFamilyMovesIn = 8;  // offices, businesses, ports, housing
        inline constexpr uint16_t kPort = 0x10;        // only on lowered ground
        inline constexpr uint16_t kEntrance = 0x20;
        inline constexpr uint16_t kPeopleInside = 0x40; // keeps its people inside (MapObject.occupants)
        inline constexpr uint16_t kField = 0x80;
        inline constexpr uint16_t kOneFamily = 0x100;  // its people are relatives (homes, fields, small shops), elsewhere workmates
        inline constexpr uint16_t kPeopleFallIll = 0x200;
        inline constexpr uint16_t kOwnSchedule = 0x400; // the whole family keeps the type's schedule (schedule::kHomeType)
        inline constexpr uint16_t kPeopleSpots = 0x800; // draws its people at BuildingType.groupSpots
        inline constexpr uint16_t kClosedSign = 0x1000; // another mesh while closed
        inline constexpr uint16_t kHolidays = 0x2000;   // closed in the holiday months (schools, factories)
        inline constexpr uint16_t kTalkEye = 0x4000;    // its own eye for a talk (BuildingType.talkEye)
        inline constexpr uint16_t kTalkShowsIt = 0x8000; // a talk shows the finished building itself, at talkEye
    }

    // CityScene.flags
    namespace city_flag
    {
        inline constexpr uint32_t kTintByClaim = 1u; // buildings tinted by claim
        inline constexpr uint32_t kHolidayMonth = 2u;
        inline constexpr uint32_t kPopular = 4u;     // approval 118 and up
        inline constexpr uint32_t kFarewellParty = 8u;
        inline constexpr uint32_t kSceneEnds = 0x10u;
        inline constexpr uint32_t kColdGoingRound = 0x20u;
        inline constexpr uint32_t kPadFocusAfterTalk = 0x40u;
    }

    // StageState.flags
    namespace stage_flag
    {
        inline constexpr uint16_t kMinimap = 1;       // shown (laptop entry 5 toggles it)
        inline constexpr uint16_t kEveryoneFriend = 2; // laptop entry 13, the developers' unlock
    }

    // CharClass.flags (CHARTYPE.BIN)
    namespace class_flag
    {
        inline constexpr uint16_t kVehicle = 1;    // the cars (the one record of kind 2)
        inline constexpr uint16_t kSmallChild = 2; // ages 0 to 6: stands on something in the talk views
    }

    // FamilyMember.flags (FAMILY.BIN)
    namespace member_flag
    {
        inline constexpr uint8_t kFemale = 1;
        inline constexpr uint8_t kDrives = 4; // the family gets a car
    }

    // CityScene.modeStack: what the city scene runs (mm_CityScene_Update).
    namespace city_mode
    {
        inline constexpr int32_t kLoadGame = 0, kWalk = 1, kLaptop = 2, kApplicants = 3;
        inline constexpr int32_t kPlaceHome = 4; // the player places the picked applicant's home
        inline constexpr int32_t kTalk = 5, kPause = 6, kTownPages = 7, kNotebook = 8, kBag = 9;
        inline constexpr int32_t kBuildingList = 10; // the cursor's list of the buildings stacked on a tile
        inline constexpr int32_t kPlaceGoods = 11, kFarewellParty = 12;
        inline constexpr int32_t kFirstMorning = 13; // a new city until 6:14
    }

    // Player.mode: what Cross does on the map (mm_Player_Update), by the thing taken from the laptop.
    namespace player_mode
    {
        inline constexpr int32_t kBack = -1;  // mm_Player_SetMode: the mode before
        inline constexpr int32_t kPhone = 0;  // talks to what it points at
        inline constexpr int32_t kChalk = 1;  // lays road
        inline constexpr int32_t kPlaceHome = 2;
        inline constexpr int32_t kExpulsionOrder = 3; // tears the building down
        inline constexpr int32_t kShovel = 4;
        inline constexpr int32_t kPlaceGoods = 5;
    }

    // The laptop's entries (globals::laptopEntries).
    namespace laptop_entry
    {
        inline constexpr int32_t kSaveOrQuit = 0, kPhone = 1, kChalk = 2, kApplicationForm = 3, kTownPages = 4, kCarNavigation = 5,
                                 kSmallBag = 6, kBigBag = 7, kPrettyBag = 8, kExpulsionOrder = 9, kNotebook = 10, kShovel = 11,
                                 kResignationLetter = 12;
        inline constexpr int32_t kScan = 13; // the developers' unlock (stage_flag::kEveryoneFriend)
    }

    // ApplicantEntry.state: an applicant on its way to a home (mm_Applicants_AssignToBuilding).
    namespace applicant_state
    {
        inline constexpr uint16_t kFree = 0, kApplied = 1;
        inline constexpr uint16_t kWaiting = 2;    // at most three are waiting or building at a time
        inline constexpr uint16_t kToBePlaced = 3; // its tile is chosen
        inline constexpr uint16_t kBuilding = 4, kMovesIn = 5, kMovedIn = 6, kDone = 7;
        inline constexpr uint16_t kBoughtHouse = 8; // stays until the player places it
    }

    // Frame.style: the picture a small frame shows (mm_Frame_SetStyle).
    namespace frame_style
    {
        inline constexpr int kNone = 0;
        inline constexpr int kFriendship = 9; // plus the band, 1 to 4
        inline constexpr int kCross = 20, kSquare = 21, kTriangle = 23; // the buttons
        inline constexpr int kCursor = 30;
        inline constexpr int kPointsAtNothing = 50, kTalkCursor = 51, kPoints = 52, kExpels = 53;
    }

    // The letters of a list's items (mm_ListMenu_AddItems).
    namespace list_letters
    {
        inline constexpr int kNarrow = -1, kNormal = 0, kLarge = 1;
    }

    // Widget.state
    namespace widget_state
    {
        inline constexpr int32_t kIdle = 0, kOpening = 1, kOpened = 2, kActive = 3, kClosing = 4, kClosed = 5;
        inline constexpr int32_t kTyping = 6;    // a message window (mm_MsgWin_NextLine)
        inline constexpr int32_t kChoosing = 6;  // the talk session: whom to talk to (mm_Talk_ChooseInput)
        inline constexpr int32_t kMenu = 7, kNameEntry = 8; // the conversation, while its menu or the name entry is open
    }

    // The colours of the minimap (mm_Minimap_Plot), places in its palette.
    namespace minimap_colour
    {
        inline constexpr int kWater = 0, kShore = 8; // a tile in the water with all four beside it, or only partly
        inline constexpr int kLand = 1, kWeeds = 6, kDarkWeeds = 2;
        inline constexpr int kRoad = 3, kLeveled = 4, kBuilding = 5;
        inline constexpr int kGridLine = 7; // every 32nd row and column
        inline constexpr int kClaimRising = 9, kClaimHigh = 10; // these two blink, the second faster
    }

    // MemberStatus.status and MapPerson.status: how the player and someone have been talking (mm_TalkStatus_*).
    namespace talk_status
    {
        inline constexpr uint8_t kLately = 0x03, kToday = 0x0C; // talks, two at most
        inline constexpr uint8_t kLevel = 0xF0;                 // the time since the last one
        inline constexpr int kLongApart = 14;                   // the level of someone not talked to yet, or not for long
        inline constexpr uint8_t kNew = kLongApart << 4;
    }

    // How far a claim's meter has come (mm_ClaimMeter_Level).
    namespace claim_level
    {
        inline constexpr int kLow = 0, kRising = 1, kHigh = 2;
    }

    // How a talk began (mm_CityScene_StartTalk).
    namespace talk_origin
    {
        inline constexpr int kCursor = 0, kTownPages = 1, kEventActor = 2, kPhoneCall = 3;
    }

    // CityScene.weatherToday, .weatherTomorrow, .weatherYesterday
    namespace weather
    {
        inline constexpr int32_t kClear = 0, kRain = 2, kSnow = 3;
        inline constexpr int32_t kClearB = 1; // taken as clear weather; nothing ever sets it
    }

    // GoodsRecord.kind (GOODS.BIN)
    namespace goods
    {
        inline constexpr uint8_t kPresent = 0x10, kFood = 0x11, kMeal = 0x12, kDrink = 0x13, kBarDrink = 0x14, kClothes = 0x15, kMusic = 0x16;
        inline constexpr uint8_t kHouse = 0x19;
        // What the player places on the map: paving, things from lamps to pyramids, trees and mushrooms, and the Big Pyramid.
        inline constexpr uint8_t kPaving = 0x17, kOrnament = 0x1A, kPlant = 0x1B, kBigPyramid = 0x1C;
    }

    // Which part of a stack of objects on one tile is drawn or hit (the draw, floor and hit slots' `part` word, its low three bits).
    namespace stack_part
    {
        inline constexpr uint32_t kAlone = 0; // the only object, or one that stands for the whole building
        inline constexpr uint32_t kBottom = 1, kMiddle = 2;
        inline constexpr uint32_t kTopOfFull = 3, kTop = 4; // the stack is at its type's height, or could grow
        inline constexpr uint32_t kMask = 7;
        inline constexpr uint32_t kRoofSign = 8; // set by the Aahn building, for the parts above it
    }

    // SeVoice.sound, SeRequest.sound and the like: none.
    inline constexpr uint8_t kNoSound = 0xFF;

    // SeSound.flags; the low four bits are the priority.
    namespace sound_flag
    {
        inline constexpr uint8_t kOwned = 0x10;       // plays for an owner until that one stops it
        inline constexpr uint8_t kSharedOwner = 0x20; // for nobody in particular
    }

    // SeVoice.voiceParam, SeRequest.voiceParam: the script in the low byte, the table's flags above it.
    namespace voice_param
    {
        inline constexpr uint16_t kScript = 0xFF, kOwned = 0x100;
    }

    // What a building or a place sounds like right now (mm_Se_BuildingSoundState, mm_Se_PickTerrainAmbience, mm_Se_InTimeWindow): the
    // sound in the low byte (kNoSound for none), and what else is known of it.
    namespace sound_state
    {
        inline constexpr uint32_t kSound = 0xFF;
        inline constexpr uint32_t kLate = 0x100;    // past the lead part of its window: a voice that plays goes on, none starts
        inline constexpr uint32_t kBuilt = 0x200;
        inline constexpr uint32_t kTypesOwn = 0x400;
    }

    // The city's music (globals::bgmState): what it goes by. It plays on sequence voice 15 from bank slot 7.
    namespace music
    {
        inline constexpr uint8_t kNormal = 0, kPopular = 1, kDisliked = 2, kFarewellParty = 3, kFadingOut = 4;
        inline constexpr int kVoice = 15, kSlot = 7;
        inline constexpr uint32_t kPopularBank = 3, kDislikedBank = 4, kFarewellPartyBank = 5; // N_POP, N_SAD and N_PARADE among the songs
        inline constexpr uint8_t kNoBank = 0xFF;
    }

    // What the WORDS script returns for a piece of a talk (mm_Words_Step, TalkConv.code). From -6000 up to kQuestions: a menu of a text
    // bank, 1000 a bank.
    namespace talk_code
    {
        inline constexpr int kNothing = -6009; // no result yet
        inline constexpr int kEnd = -6007;
        inline constexpr int kQuestions = -2005; // the main menu: the entries still offered to this person
        inline constexpr int kEvents = -2004, kWants = -2003;
        inline constexpr int kFood = -2002;  // what there is to eat and drink in the bag
        inline constexpr int kGoods = -2001; // four goods with their prices, and "don't buy"; the money panel shows
        inline constexpr int kNames = -2000; // and up: the player types StageState.names[code - kNames]
        inline constexpr int kAnswers = -1960; // and up: a typed answer the script checks
    }

    // Character types (CHARTYPE.BIN record numbers) that the code names; a person record of type 0 is free.
    namespace char_type
    {
        inline constexpr uint8_t kNone = 0;
        inline constexpr uint8_t kCar = 0x34; // a family's car
    }

    // The claim item (CLAIM.BIN) for a road at the door: met by an entrance, not by what stands near.
    inline constexpr uint8_t kRoadClaim = 50;

    // Sound effects the code plays by number (mm_Sound_PlaySe).
    namespace se
    {
        inline constexpr int kMove = 0, kDecide = 1, kCancel = 2;                        // in any list
        inline constexpr int kPlace = 3, kCannotPlace = 4, kLayRoad = 5;                  // on the map
        inline constexpr int kBuilding = 6; // a building going up
        inline constexpr int kOpen = 7, kClose = 8, kTurnPage = 9;                        // windows and books
        inline constexpr int kLaptopOpens = 0xA, kLaptopShuts = 0xB, kLaptopTurns = 0xC;
        inline constexpr int kEat = 0xE, kThrowAway = 0xF, kTakeOut = 0x10;               // the bag
        inline constexpr int kPoorPayday = 0x11, kBuy = 0x12, kNewFriend = 0x14, kNewNote = 0x15, kGoodPayday = 0x16, kNewApplicant = 0x17;
        inline constexpr int kEngine = 0x18, kHorn = 0x1A, kClaimMet = 0x1B, kRain = 0x36; // in the city
        inline constexpr int kSummerAfternoon = 0x37; // July and August, after 13:00 and 15:00
        inline constexpr int kFiveOClock = 0x3B;      // in a city of 100 people
        inline constexpr int kTalk = 0x13, kTalkOther = 0x3F; // a character typed in a message, the two voices
        inline constexpr int kPhoneRings = 0x27, kTearDown = 0x44, kAlien = 0x45, kThiefCaught = 0x46;
        inline constexpr int kTitleLogo = 0x4F, kCodeEntered = 0x50;
    }

    // What makes a sound (the group of mm_Se_Request and mm_Se_RequestForObject), and so where it is heard from.
    namespace sound_from
    {
        inline constexpr uint32_t kPlain = 0, kPerson = 1, kBuilding = 2, kTile = 3;
        inline constexpr uint32_t kNoPlace = 10; // a plain one with an owner of its own
    }

    // How a file on a memory card is opened (mm_McQueue_Open): the bits of the card library.
    namespace card_file
    {
        inline constexpr int kRead = 1, kWrite = 2, kCreate = 0x200;
    }

    // What the ground shows while something is being placed (mm_Map_SetPlacementHighlight).
    namespace placement_mark
    {
        inline constexpr int kNone = 0, kArea = 1, kMarker = 2;
    }

    // A memory card as the menus see it (mm_McManager_GetCardStatus).
    namespace card_status
    {
        inline constexpr int kReady = 0;
        inline constexpr int kFull = 1; // formatted, without room for a new save
        inline constexpr int kNoCard = 2, kUnformatted = 3;
        inline constexpr int kChecking = 4;
    }

    // BuildingType.rule (STRTYPE.BIN): what may stand on what. Only types of the same rule are stacked on one tile.
    namespace stack_rule
    {
        inline constexpr uint8_t kAlone = 0;
        inline constexpr uint8_t kOfficesA = 1, kOfficesB = 2, kOfficesC = 3; // small firms that share an office building; nothing has the third
        inline constexpr uint8_t kFlats = 4;
    }

    // BuildingRecord.typeClass (STRTYPE.BIN): the class a building type is made as (mm_BldgType_Create).
    namespace building_class
    {
        inline constexpr uint32_t kWasteland = 1, kLeveledLand = 2, kRoad = 3, kField = 4, kBusiness = 6, kOffice = 7, kHousing = 8,
                                  kPort = 9, kMyHome = 10, kAmusementPark = 11, kRanch = 12, kPigFarm = 13, kSmallGoods = 14, kKeepOut = 15;
        inline constexpr uint32_t kCount = 16; // 0 and 5 are the base class
    }

    // StageState.missionKind: what the city should have much of, besides its population (mm_CityScene_MissionProgress).
    namespace mission
    {
        inline constexpr uint32_t kNone = 0, kOffices = 1, kLessons = 2, kFishingPorts = 3, kFields = 4, kBigHomes = 5;
    }

    // BuildingType.category (STRTYPE.BIN)
    namespace category
    {
        inline constexpr uint8_t kNone = 0; // ground, the player's home, markers
        inline constexpr uint8_t kOffice = 1, kFactory = 2, kFishingPort = 3, kField = 4, kHome = 5, kInn = 6, kLessons = 7,
                                 kShop = 8, kRestaurant = 9, kPublic = 10;
    }

    // Building types (STRTYPE.BIN record numbers) that the code names.
    namespace types
    {
        inline constexpr uint32_t kNone = 0, kOutside = 1, kWasteland = 2, kLeveledLand = 3, kRoad = 4, kMyHome = 5;
        inline constexpr uint32_t kProhibited = 9, kRubbleHeap = 10, kKeepOut = 11; // the map's edge, what was torn down, the hoardings
        inline constexpr uint32_t kPublishingFirm = 0x28, kNewspaperCompany = 0x29, kTvStation = 0x2C;
        inline constexpr uint32_t kZenMonksHome = 0xAC, kShadowMonksHome = 0xAD, kCrazyCult = 0xAE, kSpacemansHome = 0xAF,
                                  kStaffAccom = 0xB0, kCavemansHome = 0xB1, kBossHome = 0xB2, kStudentAccom = 0xB3,
                                  kStudioAppartmentB8 = 0xB8, kStudioAppartmentB9 = 0xB9, kAahn = 0xC3, kTailor = 0xE5, kSupermarket = 0xE7,
                                  kFarmMachinery = 0x96, kNoodleShop = 0x100, kPoliceStation104 = 0x104, kPoliceStation105 = 0x105,
                                  kPrimarySchool = 0x10A, kUniversity = 0x10D, kPlayground = 0x113, kFirstSmallGoods = 0x115, kSmallGoods = 0x118;
    }

    // The tile lists by claim item (mm_Map_GetTileList; what supplies the item in CLAIM.BIN) that people look for a place in.
    namespace tile_list
    {
        inline constexpr int kWorkplaces = 8, kPorts = 0xA; // offices and factories; fishing ports
        inline constexpr int kFoodShops = 0xB, kHouseholdShops = 0xC, kConvenienceStores = 0xD;
        inline constexpr int kRestaurants = 0x12, kRestaurantsB = 0x13;
        inline constexpr int kHospitals = 0x14, kParks = 0x15, kPoliceStations = 0x16;
        inline constexpr int kDaycare = 0x17, kPrimarySchools = 0x18, kJuniorHighs = 0x19, kHighSchools = 0x1A, kUniversities = 0x1B;
        inline constexpr int kCult = 0x24; // the Crazy Cult and the Shadow Monk's Home
    }

    // Whose schedule a person keeps (MapPerson.schedState, mm_Schedule_Evaluate): the rows of SCHEDULE.BIN.
    namespace schedule
    {
        inline constexpr uint8_t kNotChosen = 0; // mm_Schedule_Evaluate runs at the next use
        inline constexpr uint8_t kSmallChild = 1, kDaycare = 2, kPrimarySchool = 3, kJuniorHigh = 4, kHighSchool = 5, kUniversity = 6;
        inline constexpr uint8_t kNoJob = 7;        // sleeps until 8:00, out from 11:00 to 20:00
        inline constexpr uint8_t kShopper = 8, kShopperB = 11; // at home, shopping from 10:00 to 16:00
        inline constexpr uint8_t kBabyAtHome = 9;   // a spouse with a child under 2: shopping until 13:00
        inline constexpr uint8_t kChildInDaycare = 10; // a spouse with a child under 6: takes it there and fetches it
        inline constexpr uint8_t kWorker = 12;
        inline constexpr uint8_t kSenior = 13;      // 60 and up
        inline constexpr uint8_t kAsleep = 14;      // all day (the caught thief)
        inline constexpr uint8_t kHomeType = 15;    // the home type's own row (BuildingType.schedule, counted on from here)
        inline constexpr uint8_t kPartyRow = 29, kIllRow = 30; // everyone during the farewell party; a person ill today
    }

    // What a person does this hour (MapPerson.activity): the low five bits of a schedule byte. mm_Person_ChooseDestination turns
    // it into a building.
    namespace activity
    {
        inline constexpr uint32_t kField = 0, kPort = 1, kWork = 2, kStayAtTarget = 3, kSchool = 4, kAsleep = 5, kHome = 6;
        inline constexpr uint32_t kShopping = 7, kEatingOut = 8, kShopNearby = 9;
        inline constexpr uint32_t kGoingOut = 10; // a place for the schedule (scheduleDestinations)
        inline constexpr uint32_t kHomeB = 11, kHomeC = 12, kToDaycare = 13, kFromDaycare = 14;
        inline constexpr uint32_t kOwnBusiness = 15, kVisiting = 16, kEatingOutB = 17, kHospital = 18;
    }

    // The city clock (CityScene.clock) counts the seconds of the day.
    inline constexpr int32_t kSecondsPerHour = 3600, kSecondsPerDay = 86400;
    constexpr int32_t clockTime(int32_t hour, int32_t minute = 0) { return hour * kSecondsPerHour + minute * 60; }
}
