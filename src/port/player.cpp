// The player: moving and turning with the pad, the animation and footsteps, what it points at, placing buildings, the floor
// and the objects it walks against; and its stamina.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "interface.h"
#include "places.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <cstddef>
#include <cstdio>

namespace mm
{
    namespace
    {
        // Player.step: what the player is in the middle of.
        enum : int32_t
        {
            kNoStep = 0,
            kStepsForwards = 1,
            kStepsBack = 2,
            kTurnsRight = 3,
            kTurnsLeft = 4,
            kStepsLeft = 5,
            kStepsRight = 6,
        };

        // Player.animation: standing, or one of the three ways of moving plus the direction.
        enum : int32_t
        {
            kStands = 0,
            kStandsInWater = 1,
            kStandsUnpopular = 2,
            kWalks = 4,
            kWades = 8,
            kLaysRoad = 12,
        };
        enum : int32_t
        {
            kForwards = 0,
            kBackwards = 1,
            kToTheRight = 2,
            kToTheLeft = 3,
        };
    }

    // ---- the player

    // The player starts in mode 0 at the origin, with its model from playerModel.
    GuestPtr<Player> Player_ctor(GuestPtr<Player> player)
    {
        player->model = globals::playerModel;
        player->mode = player_mode::kPhone;
        player->previousMode = 0;
        player->step = kNoStep;
        player->stepFrames = 0.0f;
        player->animTime = 0.0f;
        player->heading = 0.0f;
        player->position.x = 0.0f;
        player->position.y = 0.0f;
        player->position.z = 0.0f;
        player->position.w = 0.0f;
        player->visible = 0;
        player->target = -1;
        player->targetIsPerson = 0;
        player->unk_48 = 0;
        player->airTime = 0.0f;
        player->jumpSpeed = 0.0f;
        player->jumps = 0;
        return player;
    }

    // The player model's matrix.
    void Player_GetMatrix(GuestPtr<Player> player, GuestPtr<Vec4> matrix)
    {
        for (int row = 0; row < 4; ++row)
            matrix[row] = player->model->matrix[row];
    }

    // The player's model, animated while there is room for it, lit, in the bag's outfit.
    void Player_Draw(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        if (player->visible == 0)
            return;
        A3D_AnimateIfRoom(player->model, player->animation, player->animTime);
        A3DObject_UpdateMatrices(player->model);
        const port::enhance::Moving moving(port::enhance::Mover::Player, 0); // enhancement (MMPC_HIGH_REFRESH)
        Instance_DrawModelLit(player->model, player.field(&Player::colour), player->mode, city->bag->outfit);
    }

    // The player's animation from its movement and the pad. Standing still: in the water (at least 0.4 under its surface;
    // heights grow downwards), unpopular (approval below 0) or plain. Moving: laying road (the chalk, Cross held), wading or
    // walking, in the direction of the pad or of the step under way. A changed animation restarts at frame 0 (animTime);
    // frames advance by 1 and wrap to 0, or to a fifth of the length (mm_A3D_GetAnimLength) when moving. Laying road
    // while moving plays sound kLayRoad.
    void Player_UpdateAction(GuestPtr<Player> player, GuestPtr<Vec4> move, GuestPtr<CityScene> city)
    {
        const bool deep = !(player->position.y < 0.4f + city->waterLevel);
        const auto still = [&] { return move->x == 0.0f && move->z == 0.0f; };
        int anim = kStands;
        if (still())
            anim = deep ? kStandsInWater : (city->approval < 0 ? kStandsUnpopular : kStands);
        else
        {
            const auto moves = [&](int walk) {
                if (player->mode == player_mode::kChalk && padHeld(pad::kCross))
                    return walk + (kLaysRoad - kWalks);
                return deep ? walk + (kWades - kWalks) : walk;
            };
            if (padHeld(pad::kRightStickDown) || padHeld(pad::kDown) || player->step == kStepsBack)
                anim = moves(kWalks + kBackwards);
            else if (padHeld(pad::kRightStickLeft) || player->step == kStepsLeft)
                anim = moves(kWalks + kToTheLeft);
            else if (padHeld(pad::kRightStickRight) || player->step == kStepsRight)
                anim = moves(kWalks + kToTheRight);
            else if (padHeld(pad::kRightStickUp) || padHeld(pad::kUp) || player->step == kStepsForwards)
                anim = moves(kWalks + kForwards);
        }
        if (player->animation != anim)
        {
            player->animation = anim;
            player->animTime = 0.0f;
        }
        const ps2f length = A3D_GetAnimLength(player->model, player->animation);
        player->animTime += 1.0f;
        if (!(player->animTime < length))
            player->animTime = player->animation < kWalks ? ps2f(0.0f) : length / 5.0f;
        if (player->mode != player_mode::kChalk || !padHeld(pad::kCross) || still())
            return;
        playSound(se::kLayRoad);
    }

    // The player's footsteps (mm_Se_PlayVariant), on frames 10 and 30 of walking and frame 10 of
    // wading (3), and only on the ground (jump speed 0..0.01). Walking, in the water (at or under the water
    // level) gives 4; on dry ground the object on the tile decides: a road (type 4) or a type with flag kPeopleInside gives 0,
    // type 2 (wasteland) with weeds (look[4], read as entranceTile's low byte) at 1..9 gives 2, anything else 1. In
    // snow (weather kSnow) from 3:00 to 23:00, 0 becomes 1.
    void Player_PlayFootstep(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        const int anim = player->animation;
        uint8_t variant;
        if (anim >= kWalks && anim < kWades)
        {
            if (!(player->animTime == 10.0f) && !(player->animTime == 30.0f))
                return;
            variant = 4;
            if (player->position.y < city->waterLevel)
            {
                const int z = rowAt(player->position.z);
                const int x = columnAt(player->position.x);
                const GuestPtr<MapObject> obj = Map_GetTileObject(city->map, x, z);
                const uint16_t type = obj->type;
                const uint8_t kind = obj->entranceTile;
                if (type == 4 || (globals::buildingType(type)->flags & type_flag::kPeopleInside) != 0)
                    variant = 0;
                else
                    variant = type == 2 && kind != 0 && kind < 10 ? 2 : 1;
            }
            if (city->weatherToday == weather::kSnow && variant == 0 && city->clock >= clockTime(3) && city->clock <= clockTime(23))
                variant = 1;
        }
        else if (anim >= kWades && anim < kLaysRoad && player->animTime == 10.0f)
            variant = 3;
        else
            return;
        if (player->jumpSpeed < 0.0f || !(player->jumpSpeed <= 0.01f))
            return;
        Se_PlayVariant(variant);
    }

    namespace
    {
        // The resident on the object's tiles whose distance to the ray is at most 0.3 and who is nearest along it, less than 10 away (kNoPerson
        // for none).
        uint16_t nearestResident(GuestPtr<CityMap> map, GuestPtr<MapObject> obj, GuestPtr<Vec4> from, GuestPtr<Vec4> to, GuestPtr<Vec4> aim, GuestPtr<Vec4> hit,
                                 GuestPtr<ps2f> distance, GuestPtr<uint16_t> cursor)
        {
            using namespace vu0;
            *cursor = obj->firstPerson;
            ps2f best = 10.0f;
            uint16_t nearest = kNoPerson;
            while (const GuestPtr<MapPerson> person = People_Next(map, cursor))
            {
                const GuestPtr<CharClass> cls = globals::charClass(person->charType);
                if ((cls->flags & class_flag::kVehicle) == 0)
                {
                    *aim = Vec4{person->x, 0.0f, person->z, 1.0f};
                    Math_RayPlaneDistance(from, to, aim, hit, distance);
                    if (*distance <= 0.3f)
                    {
                        const ps2f along = distanceBetween(from, hit);
                        *distance = along;
                        if (!(best <= along))
                        {
                            nearest = person->index;
                            best = along;
                        }
                    }
                }
                *cursor = person->nextHere;
            }
            return nearest;
        }
    }

    // What the player points at. A kept target is dropped when it is gone (an empty record, a person not
    // found on its tile or inside a building with flag kPeopleInside) or after 30 frames more than pi/8 off the
    // player's heading. Then a ray steps from the player along the heading (kPickStep turned by it) towards a
    // point 8 ahead, tile by tile, until it leaves the map or reaches that point's tile: an object of a
    // type with flag kPeopleInside it hits (mm_MapObj_RayHit) becomes the target; on other tiles, while walking (mode
    // 0), the nearest resident whose distance to the ray is at most 0.3 and who is less than 10 away. The
    // city cursor is then set to the target.
    void Player_PickTarget(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        using namespace vu0;
        port::GuestFrame<0x170> frame;
        const GuestPtr<Vec4> aim = frame.local<Vec4>(0x90), from = frame.local<Vec4>(0xB0), to = frame.local<Vec4>(0xC0),
                             walk = frame.local<Vec4>(0xD0), hit = frame.local<Vec4>(0xE0);
        const GuestPtr<Vec4> turn = frame.local<Vec4>(0xF0), step = frame.local<Vec4>(0x130);
        const GuestPtr<uint32_t> hitData = frame.local<uint32_t>(0x140);
        const GuestPtr<ps2f> distance = frame.local<ps2f>(0x168);
        const GuestPtr<uint16_t> cursor = frame.local<uint16_t>(0x16E);

        if (globals::pickTimerStarted == 0)
        {
            globals::pickOffFrames = 0;
            globals::pickTimerStarted = 1;
        }
        const auto dropTarget = [&] {
            player->target = -1;
            globals::pickOffFrames = 0;
        };
        bool checkAim = false;
        if (player->target != -1)
        {
            if (player->targetIsPerson == 0)
            {
                const GuestPtr<MapObject> obj = Map_GetRecord(city->map, player->target);
                if (obj->type == types::kNone)
                    dropTarget();
                else
                {
                    const ps2f half = fromInt(typeOf(obj)->size) / 2.0f;
                    *aim = Vec4{worldX(xOf(obj->tile)) + half, 0.0f, worldZ(zOf(obj->tile)) - half, 1.0f};
                }
                // A target found empty still takes the heading test, on the vector left in the frame.
                checkAim = true;
            }
            else
            {
                const GuestPtr<MapPerson> person = city->map->people + player->target;
                const int tx = columnAt(person->x);
                const int tz = rowAt(person->z);
                const GuestPtr<MapObject> obj = Map_FindPersonObjectOnTile(city->map, person->index, tileOf(tx, tz) & 0xFFFF);
                if (!obj || (typeOf(obj)->flags & type_flag::kPeopleInside) != 0)
                    dropTarget();
                else
                {
                    *aim = Vec4{person->x, 0.0f, person->z, 1.0f};
                    checkAim = true;
                }
            }
        }
        if (checkAim)
        {
            const GuestPtr<Vec4> direction = frame.local<Vec4>(0xA0);
            vf(4) = load(aim);
            vf(5) = load(player.field(&Player::position));
            set(vf(4), sub(vf(4), vf(5)), XYZW);
            unitVector(direction, vf(4));
            const ps2f angle = sdk::atan2f(direction->x, direction->z);
            const ps2f off = (1.5707964f + (-angle)) - player->heading;
            if (off <= -0.3926991f || !(off < 0.3926991f))
            {
                ++globals::pickOffFrames;
                if (globals::pickOffFrames >= 30)
                    dropTarget();
            }
        }

        sdk::sceVu0RotMatrixY(turn, globals::kIdentityMatrix, player->heading);
        *from = Vec4{player->position.x, 0.0f, player->position.z, 1.0f};
        *to = Vec4{0.0f, 0.0f, -8.0f, 1.0f};
        Math_MulMatVecVu0(to, turn, to);
        addVectors(to, to, from);
        *step = *globals::kPickStep;
        Math_MulMatVecVu0(step, turn, step);
        *walk = *player.field(&Player::position);
        const int endX = columnAt(to->x);
        const int endZ = rowAt(to->z);

        GuestPtr<MapObject> last = null;
        for (;;)
        {
            walk->x += step->x;
            walk->z += step->z;
            const int tx = columnAt(walk->x);
            const int tz = rowAt(walk->z);
            if (tx < 0 || tx >= kMapSize || tz < 0 || tz >= kMapSize || (tx == endX && tz == endZ))
                break;
            const GuestPtr<MapObject> obj = Map_GetTileObject(city->map, tx, tz);
            if (last == obj)
                continue;
            last = obj;
            const GuestPtr<BuildingType> btype = typeOf(obj);
            if (btype->kind == types::kSmallGoods)
                continue;
            if ((btype->flags & type_flag::kPeopleInside) != 0)
            {
                if (MapObj_RayHit(city->map, obj->tile, from, to, hitData.as<Vec4>()) == 0)
                    continue;
                player->target = obj->id;
                player->targetIsPerson = 0;
                break;
            }
            if (player->mode != player_mode::kPhone)
                continue;
            const uint16_t nearest = nearestResident(city->map, obj, from, to, frame.local<Vec4>(0x90), hit, distance, cursor);
            if (nearest == kNoPerson)
                continue;
            player->target = nearest;
            player->targetIsPerson = 1;
            break;
        }
        CityCursor_SetTarget(city->cursor, player->target, player->targetIsPerson, to);
    }

    // The player's grid steps. With no step under way and Circle not held, the pad starts one, each test
    // in turn and the last match winning: Up and Down (or the right stick) forwards and back, the right stick to
    // the sides, each lasting 2 / speed frames; Right and Left turn for 32 frames.
    // With no step under way the position also eases onto the middle of its 2 x 2 block (at most the speed per
    // frame) and the heading onto the nearest quarter turn (pi/64 per frame). The step then moves the move
    // vector by the speed along z or x, or turns the heading by pi/64 (kept within -pi..pi), until its frames
    // run out.
    void Player_Move(GuestPtr<Player> player, GuestPtr<Vec4> move)
    {
        // The float constants of the original: pi and its quarters, and the turn step pi/64.
        const ps2f pi = 3.1415927f, halfPi = 1.5707964f, quarterPi = 0.7853982f, threeQuarterPi = 2.3561945f;
        const ps2f twoPi = 6.2831855f, turn = 0.049087387f, zero = 0.0f;
        if (player->step == kNoStep)
        {
            if (!padHeld(pad::kCircle))
            {
                const auto start = [&](int step) {
                    player->stepFrames = 2.0f / player->moveSpeed;
                    player->step = step;
                };
                if (padHeld(pad::kUp) || padHeld(pad::kRightStickUp))
                    start(kStepsForwards);
                if (padHeld(pad::kDown) || padHeld(pad::kRightStickDown))
                    start(kStepsBack);
                if (padHeld(pad::kRightStickRight))
                    start(kStepsRight);
                if (padHeld(pad::kRightStickLeft))
                    start(kStepsLeft);
                if (padHeld(pad::kRight))
                {
                    player->step = kTurnsRight;
                    player->stepFrames = 32.0f;
                }
                if (padHeld(pad::kLeft))
                {
                    player->step = kTurnsLeft;
                    player->stepFrames = 32.0f;
                }
            }
            const ps2f centre = 64.0f, half = 0.5f;
            const auto toFloat = [](int v) { return fromInt(v); };
            const ps2f x = player->position.x;
            const ps2f targetX = (half + (toFloat(columnAt(x) | 1) - centre)) - half;
            const int column = rowAt(player->position.z) | 1;
            const ps2f targetZ = half + ((toFloat(128 - column) - centre) - half);
            const ps2f speed = player->moveSpeed;
            const ps2f dx = x - targetX;
            if (!(dx <= speed))
                player->position.x -= speed;
            else if (dx <= -speed)
                player->position.x += speed;
            else
                player->position.x = targetX;
            const ps2f z = player->position.z;
            const ps2f zSpeed = player->moveSpeed;
            const ps2f dz = z - targetZ;
            if (!(dz <= zSpeed))
                player->position.z = z - zSpeed;
            else if (dz <= -zSpeed)
                player->position.z = z + zSpeed;
            else
                player->position.z = targetZ;

            const ps2f h = player->heading;
            ps2f heading;
            if (!(h <= threeQuarterPi))
                heading = pi - h <= turn ? -pi : h + turn;
            else if (!(h <= halfPi))
                heading = h - halfPi <= turn ? halfPi : h - turn;
            else if (!(h <= quarterPi))
                heading = halfPi - h <= turn ? halfPi : h + turn;
            else if (!(h <= zero))
                heading = h <= turn ? zero : h - turn;
            else if (!(h <= -quarterPi))
                heading = h < -turn ? h + turn : zero;
            else if (!(h <= -halfPi))
                heading = halfPi + h <= turn ? -halfPi : h - turn;
            else if (!(h <= -threeQuarterPi))
                heading = -halfPi - h <= turn ? -halfPi : h + turn;
            else
                heading = pi + h <= turn ? -pi : h - turn;
            player->heading = heading;
        }
        const auto countDown = [&] {
            const ps2f left = player->stepFrames - 1.0f;
            player->stepFrames = left;
            if (left <= zero)
            {
                player->stepFrames = zero;
                player->step = kNoStep;
            }
        };
        switch (player->step)
        {
        case kStepsForwards:
            move->z -= player->moveSpeed;
            countDown();
            break;
        case kStepsBack:
            move->z += player->moveSpeed;
            countDown();
            break;
        case kTurnsRight:
        {
            const ps2f heading = player->heading + turn;
            player->heading = heading;
            if (!(heading < pi))
                player->heading = heading - twoPi;
            countDown();
            break;
        }
        case kTurnsLeft:
        {
            const ps2f heading = player->heading - turn;
            player->heading = heading;
            if (heading < -pi)
                player->heading = heading + twoPi;
            countDown();
            break;
        }
        case kStepsLeft:
            move->x += player->moveSpeed;
            countDown();
            break;
        case kStepsRight:
            move->x -= player->moveSpeed;
            countDown();
            break;
        default:
            break;
        }
    }

    // Switches the player to `mode` (-1: back to the previous one) and swallows the Cross press that
    // chose it.
    void Player_SetMode(GuestPtr<Player> player, int mode)
    {
        if (mode == player_mode::kBack)
            mode = player->previousMode;
        player->previousMode = player->mode;
        player->mode = mode;
        player->stepFrames = 0.0f;
        player->step = kNoStep;
        player->animTime = 0.0f;
        player->target = -1;
        Pad_SwallowCross();
    }

    // Turning and moving with the pad unless Circle is held: up and down set the z step, the analog
    // stick's sideways bits the x step, right and left turn by 0.02 (wrapping at pi).
    void Player_Turn(GuestPtr<Player> player, GuestPtr<ps2f> move)
    {
        if (padHeld(pad::kCircle))
            return;
        if (padHeld(pad::kUp) || padHeld(pad::kRightStickUp))
            move[2] = -player->moveSpeed;
        if (padHeld(pad::kDown) || padHeld(pad::kRightStickDown))
            move[2] = player->moveSpeed;
        if (padHeld(pad::kRightStickRight))
            move[0] = -player->moveSpeed;
        if (padHeld(pad::kRightStickLeft))
            move[0] = player->moveSpeed;
        const ps2f pi = 3.14159274f;
        if (padHeld(pad::kRight))
        {
            player->heading += 0.02f;
            if (!(player->heading < pi))
                player->heading = -pi;
        }
        if (padHeld(pad::kLeft))
        {
            player->heading -= 0.02f;
            if (player->heading < -pi)
                player->heading = pi;
        }
        // Mouse look (enhance.h): the mouse's sideways movement turns the player too, kept within -pi..pi.
        if (const float turn = port::enhance::mouseTurn(); turn != 0.0f)
        {
            constexpr float kPi = 3.14159274f;
            float heading = static_cast<float>(player->heading) + turn;
            while (heading >= kPi)
                heading -= 2.0f * kPi;
            while (heading < -kPi)
                heading += 2.0f * kPi;
            player->heading = ps2f(heading);
            if (port::enhance::mouseScripted())
                std::fprintf(stderr, "[mm] mouse turn: %.4f, heading %.4f\n", turn, heading);
        }
    }

    int Player_GetMode(GuestPtr<Player> player) { return player->mode; }

    void Player_SaveState(GuestPtr<Player> player, GuestPtr<McManager> mc) { SaveFile_Write(mc, player, offsetof(Player, animation)); }

    // Tiles from the player to the actor building: 0 on it, else the largest of the four distances beyond its
    // footprint edges.
    int Player_DistanceToBuilding(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        port::GuestFrame<0xA0> frame;
        const GuestPtr<MapObject> building = Map_GetRecord(city->map, actor->object);
        const int size = typeOf(building)->size;
        const int x0 = xOf(building->tile), z0 = zOf(building->tile), x1 = x0 + size, z1 = z0 + size;
        const GuestPtr<Vec4> matrix = frame.local<Vec4>(0x60);
        Player_GetMatrix(city->player, matrix);
        const int px = columnAt(matrix[3].x);
        const int pz = rowAt(matrix[3].z);
        if (px >= x0 && px < x1 && pz >= z0 && pz < z1)
            return 0;
        int distance = x0 - px;
        if (distance < px - x1)
            distance = px - x1;
        if (distance < z0 - pz)
            distance = z0 - pz;
        if (distance < pz - z1)
            distance = pz - z1;
        return distance;
    }

    namespace
    {
        // Player_DistanceToPerson's and Player_DistanceToPoint's frame.
        struct PlayerDistanceFrame
        {
            uint8_t gap_00[0x20];
            Vec4 playerMatrix[4];      // +0x20
        };
        static_assert(offsetof(PlayerDistanceFrame, playerMatrix) == 0x20 && sizeof(PlayerDistanceFrame) == 0x60);

        // The horizontal distance between a point and the player (the player matrix in `matrix`).
        ps2f distanceToPlayer(GuestPtr<CityScene> city, GuestPtr<Vec4> matrix, GuestPtr<float> point)
        {
            Player_GetMatrix(city->player, matrix);
            const ps2f dx = point[0] - matrix[3].x;
            const ps2f dz = point[2] - matrix[3].z;
            return sdk::sqrtf(dx * dx + dz * dz);
        }
    }

    ps2f Player_DistanceToPerson(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        port::GuestFrameOf<PlayerDistanceFrame> frame;
        return distanceToPlayer(city, frame.at(&PlayerDistanceFrame::playerMatrix), (city->map->people + actor->person).as<float>());
    }

    ps2f Player_DistanceToPoint(GuestPtr<CityScene> city, GuestPtr<ps2f> point)
    {
        port::GuestFrameOf<PlayerDistanceFrame> frame;
        return distanceToPlayer(city, frame.at(&PlayerDistanceFrame::playerMatrix), point.as<float>());
    }

    namespace
    {
        // Player_PlaceBagItem's frame.
        struct PlaceItemFrame
        {
            uint8_t gap_00[0x80];
            TileRect footprint;        // +0x80 the item's footprint (x1 and z1 inside it)
            Vec4 colour;               // +0x90 the highlight: blue when it can be placed, red when not
            uint8_t gap_A0[0xC];
            uint32_t kind;             // +0xAC the item's kind (mm_BagMenu_GetSetupKind): its building type is 0x115 on
        };
        static_assert(offsetof(PlaceItemFrame, footprint) == 0x80 && offsetof(PlaceItemFrame, colour) == 0x90 &&
                      offsetof(PlaceItemFrame, kind) == 0xAC && sizeof(PlaceItemFrame) == 0xB0);

        // The highlight's colours (r, g, b, a).
        constexpr Vec4 kCanPlace{0.0f, 0.0f, 255.0f, 64.0f}, kCannotPlace{255.0f, 0.0f, 0.0f, 64.0f};
    }

    // Placing a Small Goods item from the bag with the player's cursor: the item's footprint (the size of its
    // building type, the first small goods + the item's kind) is centred on the tile under the cursor (half a tile further for an odd size)
    // and tested (mm_Map_CanPlace); the footprint is highlighted in blue when it can be placed and red when not. Cross places it
    // (mm_Map_PlaceSmallGoods, sound kPlace, one of the item used up) or, when it cannot be placed, plays sound kCannotPlace; Triangle cancels
    // (sound kCancel, the item kept). Placing and cancelling, and an item with no setup kind (-1), take the player back to its previous
    // mode with the step, sway and target cleared.
    void Player_PlaceBagItem(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        port::GuestFrameOf<PlaceItemFrame> frame;
        const auto leave = [&]() {
            const int32_t previous = player->previousMode;
            player->previousMode = player->mode;
            player->mode = previous;
            player->stepFrames = 0.0f;
            player->step = kNoStep;
            player->animTime = 0.0f;
            player->target = -1;
            Pad_SwallowCross();
        };
        const uint32_t value = BagMenu_GetSetupKind(city->bag, frame.at(&PlaceItemFrame::kind));
        if (value == 0xFFFFFFFFu)
        {
            leave();
            return;
        }
        const uint32_t typeIndex = frame->kind + types::kFirstSmallGoods;
        const int32_t size = globals::buildingType(typeIndex)->size;
        const ps2f half = fromInt(size & 1) / 2.0f;
        const int x = sdk::fptosi(64.0f + (player->position.x + half - 0.5f));
        const int z = sdk::fptosi(ps2f(64.0f) - (0.5f + (player->position.z - half)));
        const int before = (size - 1) / 2, after = size / 2;
        const int x0 = x - before, z0 = z - before;
        frame->footprint = TileRect{x0, z0, x + after, z + after};
        const int canPlace = Map_CanPlace(city->map, 0, typeIndex, x0, z0);
        frame->colour = canPlace == 1 ? kCanPlace : kCannotPlace;
        Map_SetPlacementHighlight(city->map, placement_mark::kArea, frame.at(&PlaceItemFrame::footprint), frame.at(&PlaceItemFrame::colour));
        if (padPressed(pad::kCross))
        {
            if (canPlace == 1)
            {
                Map_PlaceSmallGoods(city->map, x0, z0, city, value, frame->kind);
                playSound(se::kPlace);
                BagMenu_FinishUse(city->bag, 1);
                leave();
            }
            else
                playSound(se::kCannotPlace);
            return;
        }
        if (padPressed(pad::kTriangle))
        {
            playSound(se::kCancel);
            BagMenu_FinishUse(city->bag, 0);
            leave();
        }
    }

    namespace
    {
        // Player_PlaceForApplicant's frame.
        struct PlaceHomeFrame
        {
            uint8_t gap_00[0xB0];
            TileRect footprint;        // +0xB0 the building's footprint (x1 and z1 inside it; one past from
                                       // mm_Placement_FindSpot)
            Vec4 colour;               // +0xC0 the highlight's colour
        };
        static_assert(offsetof(PlaceHomeFrame, footprint) == 0xB0 && offsetof(PlaceHomeFrame, colour) == 0xC0 &&
                      sizeof(PlaceHomeFrame) == 0xD0);
    }

    // Placing the selected applicant's building with the player's cursor: the footprint of the building type of the family
    // (the type's size) is centred on the tile under the cursor as for a bag item and tested (mm_Map_CanPlace for
    // the family; 1 means free and is highlighted in blue). Any other answer but 2 asks mm_Placement_FindSpot for a spot nearby
    // (red when there is none); the highlight is mode 2 (cleared) when the spot is taken. Cross places it (levels the ground, the
    // applicant now to be placed on its tile, back to the list, sound kPlace) when it can be placed, else plays sound kCannotPlace; Triangle goes back to the
    // list (sound kCancel).
    void Player_PlaceForApplicant(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        port::GuestFrameOf<PlaceHomeFrame> frame;
        const GuestPtr<ApplicantEntry> entry = Applicants_GetSelected(city->applicants);
        const uint32_t family = entry->family;
        const int typeIndex = Family_GetTypeIndex(family);
        const int32_t size = globals::buildingType(typeIndex)->size;
        const ps2f half = fromInt(size & 1) / 2.0f;
        const int x = sdk::fptosi(64.0f + (player->position.x + half - 0.5f));
        const int z = sdk::fptosi(ps2f(64.0f) - (0.5f + (player->position.z - half)));
        const int before = (size - 1) / 2, after = size / 2;
        const int x0 = x - before, z0 = z - before;
        frame->footprint = TileRect{x0, z0, x + after, z + after};
        int placeable = Map_CanPlace(city->map, family, typeIndex, x0, z0);
        const GuestPtr<TileRect> rect = frame.at(&PlaceHomeFrame::footprint);
        const GuestPtr<Vec4> colour = frame.at(&PlaceHomeFrame::colour);
        if (placeable == 1)
        {
            frame->colour = kCanPlace;
            Map_SetPlacementHighlight(city->map, placement_mark::kArea, rect, colour);
        }
        else if (placeable == 2)
            Map_SetPlacementHighlight(city->map, placement_mark::kMarker, rect, colour);
        else
        {
            placeable = Placement_FindSpot(player, city, family, typeIndex, x, z, before, rect);
            if (placeable != 0)
                Map_SetPlacementHighlight(city->map, placement_mark::kMarker, rect, colour);
            else
            {
                frame->colour = kCannotPlace;
                Map_SetPlacementHighlight(city->map, placement_mark::kArea, rect, colour);
            }
        }
        if (padPressed(pad::kCross))
        {
            if (placeable == 0)
            {
                playSound(se::kCannotPlace);
                return;
            }
            Map_LevelArea(city->map, frame->footprint.x0, frame->footprint.z0, size, city);
            entry->state = applicant_state::kToBePlaced;
            entry->tile = tileOf(frame->footprint.x0, frame->footprint.z0);
            Applicants_StartPlacing(city->applicants, city);
            playSound(se::kPlace);
            return;
        }
        if (padPressed(pad::kTriangle))
        {
            playSound(se::kCancel);
            Applicants_StartPlacing(city->applicants, city);
        }
    }

    namespace
    {
        // Player_Update's frame.
        struct PlayerUpdateFrame
        {
            uint8_t gap_00[0x70];
            TileRect idleRect;         // +0x70 never written: turning the highlight off (mode 0) hands on what the
                                       // stack holds here and in idleColour
            Vec4 move;                 // +0x80 this frame's move (mm_Player_Move, mm_Player_Turn)
            Vec4 idleColour;           // +0x90
            Vec4 hit;                  // +0xA0 an object's hit point, then the floor's
            Vec4 spot;                 // +0xB0 where the player would stand
            Vec4 before;               // +0xC0 the position before the move
            uint8_t gap_D0[0xC];
            ps2f distance;             // +0xDC the hit's distance
        };
        static_assert(offsetof(PlayerUpdateFrame, idleRect) == 0x70 && offsetof(PlayerUpdateFrame, move) == 0x80 &&
                      offsetof(PlayerUpdateFrame, idleColour) == 0x90 && offsetof(PlayerUpdateFrame, hit) == 0xA0 &&
                      offsetof(PlayerUpdateFrame, before) == 0xC0 && offsetof(PlayerUpdateFrame, distance) == 0xDC &&
                      sizeof(PlayerUpdateFrame) == 0xE0);
    }

    namespace
    {
        // This frame's move by the mode, before it is turned by the heading: with the phone and the expulsion order the player turns, the
        // placing highlight shows and the target is picked; with the chalk he walks, and Cross held lays a road on the tile; with a home or
        // goods to place he turns and places them; with the shovel he only turns.
        void moveByMode(GuestPtr<Player> player, GuestPtr<CityScene> city, port::GuestFrameOf<PlayerUpdateFrame> &frame, int tileX, int tileZ)
        {
            const GuestPtr<Vec4> move = frame.at(&PlayerUpdateFrame::move);
            const auto showHighlight = [&]() {
                Map_SetPlacementHighlight(city->map, placement_mark::kNone, frame.at(&PlayerUpdateFrame::idleRect), frame.at(&PlayerUpdateFrame::idleColour));
            };
            switch (player->mode)
            {
            case player_mode::kPhone:
                Player_Turn(player, move.as<ps2f>());
                showHighlight();
                Player_PickTarget(player, city);
                break;
            case player_mode::kChalk:
                Player_Move(player, move);
                if (padHeld(pad::kCross))
                    Map_PlaceRoad(city->map, tileX, tileZ, city);
                showHighlight();
                break;
            case player_mode::kPlaceHome:
                Player_Turn(player, move.as<ps2f>());
                Player_PlaceForApplicant(player, city);
                break;
            case player_mode::kExpulsionOrder:
                Player_Turn(player, move.as<ps2f>());
                showHighlight();
                Player_PickTarget(player, city);
                break;
            case player_mode::kShovel:
                Player_Turn(player, move.as<ps2f>());
                break;
            case player_mode::kPlaceGoods:
                Player_Turn(player, move.as<ps2f>());
                Player_PlaceBagItem(player, city);
                break;
            default:
                break;
            }
        }

        // Triangle or a shoulder stick's button jumps, twice at most and not while already rising fast; gravity then speeds the fall (the
        // time in the air over 60, 9.8 and 0.01).
        void jumpAndFall(GuestPtr<Player> player)
        {
            if (padPressed(pad::kTriangle) || padPressed(pad::kL3) || padPressed(pad::kR3))
            {
                const ps2f speed = player->jumpSpeed;
                if (!(speed < -0.3f) && speed <= 0.07f && player->jumps < 2)
                {
                    player->jumpSpeed = ps2f(-0.25f);
                    player->airTime = 0.0f;
                    const int32_t jumps = player->jumps;
                    player->jumps = jumps + 1;
                    Se_PlayVariant(6);
                }
            }
            if (!(0.0f == player->jumpSpeed))
            {
                player->airTime += 0.016666668f;
                const ps2f pull = ps2f(0.01f) * (9.8f * player->airTime);
                const ps2f speed = player->jumpSpeed + pull;
                player->jumpSpeed = speed;
                player->position.y += speed;
            }
        }

        // The new spot against the nearest object (the radius 0.05 over the speed, at least 0.2). With the chalk a hit flips the grid step
        // and mirrors its frames; else the player is pushed out along the way to the hit. A second hit puts x and z back.
        void keepOutOfObjects(GuestPtr<Player> player, GuestPtr<CityScene> city, port::GuestFrameOf<PlayerUpdateFrame> &frame)
        {
            const GuestPtr<Vec4> hit = frame.at(&PlayerUpdateFrame::hit), spot = frame.at(&PlayerUpdateFrame::spot), before = frame.at(&PlayerUpdateFrame::before);
            const GuestPtr<ps2f> distance = frame.at(&PlayerUpdateFrame::distance);
            ps2f radius = 0.05f + player->moveSpeed;
            if (radius < 0.2f)
                radius = ps2f(0.2f);
            if (Player_NearestObject(city->map, spot.as<ps2f>(), hit, distance, radius) != 0)
            {
                if (player->mode == player_mode::kChalk)
                {
                    const int32_t step = player->step;
                    if (step == 1 || step == 2)
                    {
                        player->step = step == kStepsForwards ? kStepsBack : kStepsForwards;
                        player->stepFrames = 2.0f / player->moveSpeed - player->stepFrames;
                    }
                }
                else
                {
                    using namespace vu0;
                    const GuestPtr<Vec4> push = ptrTo(player->push);
                    subtractVectors(push, hit, spot);
                    player->push.y = 0.0f;
                    unitVector(push, load(push));
                    const ps2f out = (0.001f + radius) - *distance;
                    spot->x -= player->push.x * out;
                    spot->z -= player->push.z * out;
                }
            }
            if (Player_NearestObject(city->map, spot.as<ps2f>(), hit, distance, radius) != 0)
            {
                spot->x = before->x;
                spot->z = before->z;
            }
        }

        // The ground (at most 0.4 over the city's water level, or the top of what is there) lands a fall, settles a standing player (eased by
        // a fifth when far above, snapped when close) or lets him drop.
        void standOnGround(GuestPtr<Player> player, GuestPtr<CityScene> city, GuestPtr<Vec4> hit)
        {
            ps2f ground = Map_SampleHeight(city->map, player->position.x, player->position.z);
            const ps2f ceiling = 0.4f + city->waterLevel;
            if (!(ground <= ceiling))
                ground = ceiling;
            if (Player_FloorBelow(city->map, ptrTo(player->position.x), hit, 0.9f) != 0)
                ground = hit->y;
            const ps2f speed = player->jumpSpeed;
            if (!(speed <= 0.0f))
            {
                // Falling: lands when the player is below the ground.
                if (ground < player->position.y)
                {
                    player->airTime = ps2f(0.0f);
                    player->jumpSpeed = ps2f(0.0f);
                    player->position.y = ground;
                    player->jumps = 0;
                }
            }
            else if (0.0f == speed)
            {
                const ps2f height = player->position.y;
                const ps2f above = height - ground;
                if (!(above <= 0.1f))
                    player->jumpSpeed = (-above) / 5.0f;
                else if (ground < height)
                {
                    player->airTime = ps2f(0.0f);
                    player->position.y = ground;
                }
                else
                {
                    const ps2f below = ground - height;
                    if (!(below <= 0.1f))
                        player->jumpSpeed = ps2f(0.0005f);
                    else if (!(ground <= height))
                    {
                        player->airTime = ps2f(0.0f);
                        player->position.y = ground;
                    }
                }
            }
        }
    }

    // The player for one frame. The speed follows the stamina (its count over 100000 over 140, plus 0.04; 0.02 with none). The mode makes the
    // move; moving, or rising, uses stamina. The move is turned by the heading and added to the position, the jump and the fall change the
    // height, objects and the ground stop it. Then the model's matrix follows, the light is the one of the building on the tile, the action,
    // the footsteps and the visibility (by the zoom) are updated, the cursor shows with the phone and the expulsion order, the minimap's view
    // is set, and the pad's focus is let go of unless Cross is held.
    void Player_Update(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        port::enhance::mouseFrame(); // the mouse look's share of this frame (enhance.h), for Player_Turn and the camera
        port::GuestFrameOf<PlayerUpdateFrame> frame;
        const GuestPtr<Vec4> move = frame.at(&PlayerUpdateFrame::move), hit = frame.at(&PlayerUpdateFrame::hit);
        const GuestPtr<Vec4> spot = frame.at(&PlayerUpdateFrame::spot), before = frame.at(&PlayerUpdateFrame::before);
        *move = *globals::kZeroVector;
        const int32_t count = city->stamina->value;
        if (count == 0)
            player->moveSpeed = ps2f(0.02f);
        else
        {
            const ps2f base = fromInt(count / 100000);
            player->moveSpeed = base;
            player->moveSpeed = 0.04f + base / 140.0f;
        }
        const int tileX = columnAt(player->position.x);
        const int tileZ = rowAt(player->position.z);
        moveByMode(player, city, frame, tileX, tileZ);
        if (!(0.0f == move->x) || !(0.0f == move->z) || player->jumpSpeed < 0.0f)
            Stamina_Tick(city->stamina, city);
        *before = player->position;
        const GuestPtr<Vec4> matrix = ptrTo(player->model->matrix);
        sdk::sceVu0RotMatrixY(matrix, globals::kIdentityMatrix, player->heading);
        sdk::sceVu0ApplyMatrix(move, matrix, move);
        {
            using namespace vu0;
            addVectors(ptrTo(player->position), ptrTo(player->position), move);
        }
        jumpAndFall(player);
        *spot = player->position;
        spot->y -= 0.15f;
        keepOutOfObjects(player, city, frame);
        player->position.x = spot->x;
        player->position.z = spot->z;
        standOnGround(player, city, hit);
        matrix[3].x = player->position.x;
        matrix[3].y = player->position.y;
        matrix[3].z = player->position.z;
        const GuestPtr<MapObject> tile = Map_GetTileObject(city->map, tileX, tileZ);
        BldgType_PersonLight(typeOf(tile), ptrTo(player->colour),
                              ptrTo(player->position).as<MapPerson>(), city); // the position as a person's x, y, z, heading
        Player_UpdateAction(player, move, city);
        Player_PlayFootstep(player, city);
        player->visible = CityCamera_GetZoomLevel(city->cityCamera, city) != 0 ? 1 : 0;
        const int32_t mode = player->mode;
        city->cursor->visible = (mode == player_mode::kPhone || mode == player_mode::kExpulsionOrder) ? 1 : 0;
        Minimap_SetView(city->minimap, ptrTo(player->position.x), player->heading);
        if ((Pad_Held(pad_focus::kPlayer) & pad::kCross) == 0)
            Pad_ReleaseFocus(pad_focus::kPlayer);
    }

    namespace
    {
        // Visits every object stack on the 3x3 tiles round the position, each object once (a list of the ids seen is
        // kept in the caller's frame at `list`), the stack's objects from the bottom up. For each the tile's placement
        // matrix (the matrix of the tile's facing, its position row set to the footprint's middle, the ground height
        // 0.8 higher for each object above the first (heights grow downwards) and the footprint's far edge) is built at
        // `matrix`, and a part word at `part` is kept: 1 for the first object, 2 for those above it, 3 for the top of
        // a full stack (its depth equals the type's maxStack), 4 for the top of a lower one and 0 for a lone object, the
        // 8 bit carried over. `visit(btype, obj)` returns true to stop the walk.
        template <typename Visit>
        bool eachObjectNear(GuestPtr<CityMap> map, GuestPtr<ps2f> position, GuestPtr<uint16_t> list, GuestPtr<Vec4> matrix, GuestPtr<uint32_t> part, Visit visit)
        {
            const int tileX = columnAt(position[0]);
            const int tileZ = rowAt(position[2]);
            int count = 0;
            for (int dz = -1; dz < 2; ++dz)
            {
                const int z = tileZ + dz;
                for (int dx = -1; dx < 2; ++dx)
                {
                    GuestPtr<MapObject> obj = map->objects;
                    if (z >= 0 && z < kMapSize && tileX + dx >= 0 && tileX + dx < kMapSize)
                        obj = map->objects + map->tiles[tileOf(tileX + dx, z)].firstObject;
                    const GuestPtr<BuildingType> firstType = globals::buildingType(obj->type);
                    bool seen = false;
                    for (int k = 0; k < count; ++k)
                        if (obj->id == list[k])
                        {
                            seen = true;
                            break;
                        }
                    if (seen)
                        continue;
                    ps2f lift = 0.0f;
                    list[count] = obj->id;
                    ++count;
                    uint32_t depth = 0;
                    *part = stack_part::kBottom;
                    for (;;)
                    {
                        ++depth;
                        if (obj->nextOnTile == kNoObject)
                        {
                            const uint32_t sign = *part & stack_part::kRoofSign;
                            if ((*part & stack_part::kMask) == stack_part::kBottom)
                                *part = sign | stack_part::kAlone;
                            else
                                *part = sign | (depth == firstType->maxStack ? stack_part::kTopOfFull : stack_part::kTop);
                        }
                        const int facing = Map_GetTileFacing(map, obj->tile);
                        for (int row = 0; row < 4; ++row)
                            matrix[row] = globals::buildingMatrices[4 * facing + row];
                        const GuestPtr<BuildingType> btype = typeOf(obj);
                        const ps2f half = fromInt(btype->size) / 2.0f;
                        const uint32_t tile = obj->tile;
                        Vec4 &position = matrix[3];
                        position.x = worldX(xOf(tile)) + half;
                        position.y = lift + Map_GetHeightAt(map, tileX + dx, z);
                        position.z = worldZ(zOf(tile)) - half;
                        if (visit(btype, obj))
                            return true;
                        if (obj->nextOnTile == kNoObject)
                            break;
                        lift -= 0.8f;
                        obj = map->objects + obj->nextOnTile;
                        *part = (*part & stack_part::kRoofSign) | stack_part::kMiddle;
                    }
                }
            }
            return false;
        }

        // Player_FloorBelow's frame.
        struct FloorBelowFrame
        {
            uint8_t gap_000[0x120];
            uint16_t seen[16];         // +0x120 the objects visited, one a tile of the nine
            Vec4 matrix[4];            // +0x140 the object's placement matrix
            uint8_t gap_180[0xC];
            uint32_t part;             // +0x18C the part word, as in the collision walks
        };
        static_assert(offsetof(FloorBelowFrame, seen) == 0x120 && offsetof(FloorBelowFrame, matrix) == 0x140 &&
                      offsetof(FloorBelowFrame, part) == 0x18C && sizeof(FloorBelowFrame) == 0x190);
    }

    // Whether an object round the player has a surface the position is under by at most `lift` (heights grow
    // downwards): each object's type is asked (floorBelow slot) with the position, the placement matrix, `hit` (where
    // the crossing goes; the player is put at its y) and the part word.
    int Player_FloorBelow(GuestPtr<CityMap> map, GuestPtr<ps2f> position, GuestPtr<Vec4> hit, ps2f lift)
    {
        port::GuestFrameOf<FloorBelowFrame> frame;
        const GuestPtr<Vec4> matrix = frame.at(&FloorBelowFrame::matrix);
        const GuestPtr<uint32_t> part = frame.at(&FloorBelowFrame::part);
        const bool found = eachObjectNear(map, position, ptrTo(frame->seen), matrix,
                                          part, [&](GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj) {
            return port::callGuest<int64_t>(btype->vtable->floorBelow, btype, obj, position, matrix, hit, part, lift) != 0;
        });
        return found ? 1 : 0;
    }

    namespace
    {
        // Player_NearestObject's frame.
        struct NearestObjectFrame
        {
            uint8_t gap_000[0x130];
            Vec4 hit;                  // +0x130 an object's hit point
            uint16_t seen[16];         // +0x140 the objects visited
            Vec4 matrix[4];            // +0x160 the object's placement matrix
            uint8_t gap_1A0[8];
            ps2f distance;             // +0x1A8 the hit's distance
            uint32_t part;             // +0x1AC the part word
        };
        static_assert(offsetof(NearestObjectFrame, hit) == 0x130 && offsetof(NearestObjectFrame, seen) == 0x140 &&
                      offsetof(NearestObjectFrame, matrix) == 0x160 && offsetof(NearestObjectFrame, distance) == 0x1A8 &&
                      offsetof(NearestObjectFrame, part) == 0x1AC && sizeof(NearestObjectFrame) == 0x1B0);
    }

    // The nearest hit among the objects round the player: *distance starts at 100 and takes the smallest distance an
    // object's type reports (nearestHit slot, with the hit point and the distance as outputs); *hit gets the hit point
    // (four words). The answer is whether anything was hit.
    int Player_NearestObject(GuestPtr<CityMap> map, GuestPtr<ps2f> position, GuestPtr<Vec4> hit, GuestPtr<ps2f> distance, ps2f radius)
    {
        port::GuestFrameOf<NearestObjectFrame> frame;
        const GuestPtr<Vec4> matrix = frame.at(&NearestObjectFrame::matrix);
        const GuestPtr<uint32_t> part = frame.at(&NearestObjectFrame::part);
        *distance = 100.0f;
        eachObjectNear(map, position, ptrTo(frame->seen), matrix, part,
                       [&](GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj) {
            const int64_t answer = port::callGuest<int64_t>(btype->vtable->nearestHit, btype, obj, position, matrix,
                                                            frame.at(&NearestObjectFrame::hit),
                                                            frame.at(&NearestObjectFrame::distance), part, radius);
            if (answer != 0 && frame->distance < *distance)
            {
                *distance = frame->distance;
                *hit = frame->hit;
            }
            return false;
        });
        return *distance == 100.0f ? 0 : 1;
    }

    void Player_LoadState(GuestPtr<Player> player, GuestPtr<McManager> mc) { SaveFile_Read(mc, player, offsetof(Player, animation)); }

    GuestPtr<Player> Player_DeletingDtor(GuestPtr<Player> player, int16_t deleteFlag)
    {
        if (player && 0 < deleteFlag)
            sdk::operator_delete(player);
        return player;
    }

    // ---- stamina: drained by walking, filled by eating

    // The stamina record: 0, its value 399999 at the start, no hunger notice counted.
    void Stamina_CreateGlobal()
    {
        const GuestPtr<Stamina> stamina = sdk::operator_new(16).as<Stamina>();
        if (stamina)
        {
            stamina->unk_00 = 0;
            stamina->noticeTicks = 0;
            stamina->value = 399999;
        }
        globals::staminaObject = stamina;
    }

    // Stamina drains by 1 + 1/100000 of itself per tick; the notice (city notice line, id 0) comes when
    // it drops below a 100000 step, at most every 8000 ticks.
    void Stamina_Tick(GuestPtr<Stamina> stamina, GuestPtr<CityScene> city)
    {
        const int before = stamina->value;
        stamina->value = before - (before / 100000 + 1);
        if (stamina->value < 0)
            stamina->value = 0;
        ++stamina->noticeTicks;
        if (stamina->value < before - before % 100000 && stamina->noticeTicks > 8000)
        {
            Notice_Show(city->notice, notice_text::kHungry);
            stamina->noticeTicks = 0;
        }
    }

    void Stamina_Init(GuestPtr<Stamina> stamina)
    {
        stamina->unk_00 = 0;
        stamina->value = 399999;
        stamina->noticeTicks = 0;
    }

    void Stamina_SaveState(GuestPtr<Stamina> stamina, GuestPtr<McManager> mc) { SaveFile_Write(mc, stamina, sizeof(Stamina)); }

    int Stamina_Zero(GuestPtr<Stamina>) { return 0; }

    // Food (goods kinds kFood to kBarDrink) adds 1000 per point of the goods' value, up to 2000000; any goods clear the notice
    // ticks.
    void Stamina_Eat(GuestPtr<Stamina> stamina, GuestPtr<GoodsRecord> goods)
    {
        const uint8_t category = goods->kind;
        if (category >= 17 && category <= 20)
        {
            stamina->value = static_cast<uint32_t>(stamina->value) + 1000 * goods->value;
            if (stamina->value > 2000000)
                stamina->value = 2000000;
        }
        stamina->noticeTicks = 0;
    }

    // 0 below 100000, 1 up to 1800000, 2 above.
    int Stamina_HungerLevel(GuestPtr<Stamina> stamina)
    {
        if (stamina->value < 100000)
            return 0;
        return stamina->value < 1800001 ? 1 : 2;
    }

    void Stamina_LoadState(GuestPtr<Stamina> stamina, GuestPtr<McManager> mc) { SaveFile_Read(mc, stamina, sizeof(Stamina)); }

    PORT_FN(Player_ctor);
    PORT_FN(Player_GetMatrix);
    PORT_FN(Player_Draw);
    PORT_FN(Player_UpdateAction);
    PORT_FN(Player_PlayFootstep);
    PORT_FN(Player_PickTarget);
    PORT_FN(Player_Move);
    PORT_FN(Player_SetMode);
    PORT_FN(Player_Turn);
    PORT_FN(Player_GetMode);
    PORT_FN(Player_SaveState);
    PORT_FN(Player_DistanceToBuilding);
    PORT_FN(Player_DistanceToPerson);
    PORT_FN(Player_DistanceToPoint);
    PORT_FN(Player_PlaceBagItem);
    PORT_FN(Player_PlaceForApplicant);
    PORT_FN(Player_Update);
    PORT_FN(Player_FloorBelow);
    PORT_FN(Player_NearestObject);
    PORT_FN(Player_LoadState);
    PORT_FN(Player_DeletingDtor);
    PORT_FN(Stamina_CreateGlobal);
    PORT_FN(Stamina_Tick);
    PORT_FN(Stamina_Init);
    PORT_FN(Stamina_SaveState);
    PORT_FN(Stamina_Zero);
    PORT_FN(Stamina_Eat);
    PORT_FN(Stamina_HungerLevel);
    PORT_FN(Stamina_LoadState);
}
