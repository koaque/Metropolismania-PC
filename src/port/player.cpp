// The player: moving and turning with the pad, the animation and footsteps, what it points at, placing buildings, the floor
// and the objects it walks against; and its stamina.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <cstddef>
#include <cstdio>

namespace mm
{
    // ---- the player

    // The player starts in mode 0 at the origin, with its model from 0x1F3CD4.
    GuestPtr<Player> Player_ctor(GuestPtr<Player> player)
    {
        player->model = globals::playerModel.get();
        player->mode = 0;
        player->previousMode = 0;
        player->step = 0;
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
        Instance_DrawModelLit(player->model, player.field(&Player::colour), player->mode, city->bag->outfit);
    }

    // The player's animation from its movement and the pad. Standing still: 1 when at least 0.4 under the water
    // surface (heights grow downwards), else 2 while approval is below 0, else 0. Moving, by direction (pad bits or the
    // player's step code): 0x400000, 0x4000 or code 2 gives 5; 0x800000 or code 5 gives 7; 0x200000 or code 6 gives 6;
    // 0x100000, 0x1000 or code 1 gives 4; plus 8 while laying road (the chalk, Cross held), else plus 4 when at least
    // 0.4 under the surface. A changed animation restarts at frame 0 (animTime); frames advance by 1 and wrap to 0, or
    // to a fifth of the length (mm_A3D_GetAnimLength) for animations 4 and up. Walking with pad 0x40 held while moving
    // plays sound 5.
    void Player_UpdateAction(GuestPtr<Player> player, GuestPtr<Vec4> move, GuestPtr<CityScene> city)
    {
        const bool deep = !(player->position.y < ps2f(0.4f) + city->waterLevel);
        const auto still = [&] { return move->x == ps2f(0.0f) && move->z == ps2f(0.0f); };
        int anim = 0;
        if (still())
            anim = deep ? 1 : (city->approval < 0 ? 2 : 0);
        else
        {
            const auto pick = [&](int base) {
                if (player->mode == player_mode::kChalk && (Pad_Held(0) & pad::kCross) != 0)
                    return base + 8;
                return deep ? base + 4 : base;
            };
            if ((Pad_Held(0) & pad::kRightStickDown) != 0 || (Pad_Held(0) & pad::kDown) != 0 || player->step == 2)
                anim = pick(5);
            else if ((Pad_Held(0) & pad::kRightStickLeft) != 0 || player->step == 5)
                anim = pick(7);
            else if ((Pad_Held(0) & pad::kRightStickRight) != 0 || player->step == 6)
                anim = pick(6);
            else if ((Pad_Held(0) & pad::kRightStickUp) != 0 || (Pad_Held(0) & pad::kUp) != 0 || player->step == 1)
                anim = pick(4);
        }
        if (player->animation != anim)
        {
            player->animation = anim;
            player->animTime = 0.0f;
        }
        const ps2f length = A3D_GetAnimLength(player->model, player->animation);
        player->animTime = player->animTime + ps2f(1.0f);
        if (!(player->animTime < length))
            player->animTime = player->animation < 4 ? ps2f(0.0f) : length / ps2f(5.0f);
        if (player->mode != player_mode::kChalk || (Pad_Held(0) & pad::kCross) == 0 || still())
            return;
        Sound_PlaySe(se::kLayRoad, 0, 0x3C, 0.0f, 0.0f);
    }

    // The player's footsteps (mm_Se_PlayVariant), on frames 10 and 30 of animations 4-7 and frame 10 of
    // animations 8-11 (3), and only on the ground (jump speed 0..0.01). For 4-7, in the water (at or under the water
    // level) gives 4; on dry ground the object on the tile decides: a road (type 4) or a type with flag 0x40 gives 0,
    // type 2 (wasteland) with weeds (look[4], read as entranceTile's low byte) at 1..9 gives 2, anything else 1. In
    // snow (weather 3) from 3:00 to 23:00, 0 becomes 1.
    void Player_PlayFootstep(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        const int anim = player->animation;
        uint8_t variant;
        if (anim >= 4 && anim < 8)
        {
            if (!(player->animTime == ps2f(10.0f)) && !(player->animTime == ps2f(30.0f)))
                return;
            variant = 4;
            if (player->position.y < city->waterLevel)
            {
                const int z = sdk::fptosi(ps2f(64.0f) - player->position.z);
                const int x = sdk::fptosi(ps2f(64.0f) + player->position.x);
                const GuestPtr<MapObject> obj = Map_GetTileObject(city->map, x, z);
                const uint16_t type = obj->type;
                const uint8_t kind = static_cast<uint8_t>(obj->entranceTile);
                if (type == 4 || (GuestPtr<BuildingType>{globals::buildingTypeAddress(type)}->flags & type_flag::kPeopleInside) != 0)
                    variant = 0;
                else
                    variant = type == 2 && kind != 0 && kind < 10 ? 2 : 1;
            }
            if (city->weatherToday == 3 && variant == 0 && city->clock >= clockTime(3) && city->clock <= clockTime(23))
                variant = 1;
        }
        else if (anim >= 8 && anim < 12 && player->animTime == ps2f(10.0f))
            variant = 3;
        else
            return;
        if (player->jumpSpeed < ps2f(0.0f) || !(player->jumpSpeed <= ps2f(0.01f)))
            return;
        Se_PlayVariant(variant);
    }

    // What the player points at. A kept target is dropped when it is gone (an empty record, a person not
    // found on its tile or inside a building with flag 0x40) or after 30 frames more than pi/8 off the
    // player's heading. Then a ray steps from the player along the heading (0x1B0930 turned by it) towards a
    // point 8 ahead, tile by tile, until it leaves the map or reaches that point's tile: an object of a
    // type with flag 0x40 it hits (mm_MapObj_RayHit) becomes the target; on other tiles, while walking (mode
    // 0), the nearest resident whose distance to the ray is at most 0.3 and who is less than 10 away. The
    // city cursor is then set to the target.
    void Player_PickTarget(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        using namespace vu0;
        port::GuestFrame<0x170> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> aim{sp + 0x90u}, from{sp + 0xB0u}, to{sp + 0xC0u}, walk{sp + 0xD0u}, hit{sp + 0xE0u};
        const GuestPtr<Vec4> turn{sp + 0xF0u}, step{sp + 0x130u};
        const GuestPtr<uint32_t> hitData{sp + 0x140u};
        const GuestPtr<ps2f> distance{sp + 0x168u};
        const GuestPtr<uint16_t> cursor{sp + 0x16Eu};

        if (globals::pickTimerStarted.get() == 0)
        {
            globals::pickOffFrames.set(0);
            globals::pickTimerStarted.set(1);
        }
        const auto dropTarget = [&] {
            player->target = -1;
            globals::pickOffFrames.set(0);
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
                    const ps2f half = fromInt(typeOf(obj)->size) / ps2f(2.0f);
                    aim->x = static_cast<float>((fromInt(xOf(obj->tile)) - ps2f(64.0f)) + half);
                    aim->y = 0.0f;
                    aim->z = static_cast<float>((fromInt(128 - zOf(obj->tile)) - ps2f(64.0f)) - half);
                    aim->w = 1.0f;
                }
                // A target found empty still takes the heading test, on the vector left in the frame.
                checkAim = true;
            }
            else
            {
                const GuestPtr<MapPerson> person = city->map->people + player->target;
                const int tx = sdk::fptosi(ps2f(64.0f) + person->x);
                const int tz = sdk::fptosi(ps2f(64.0f) - person->z);
                const GuestPtr<MapObject> obj = Map_FindPersonObjectOnTile(city->map, person->index, static_cast<uint32_t>(tx + tz * 128) & 0xFFFFu);
                if (!obj || (typeOf(obj)->flags & type_flag::kPeopleInside) != 0)
                    dropTarget();
                else
                {
                    aim->x = person->x;
                    aim->y = 0.0f;
                    aim->z = person->z;
                    aim->w = 1.0f;
                    checkAim = true;
                }
            }
        }
        if (checkAim)
        {
            const GuestPtr<Vec4> direction{sp + 0xA0u};
            vf(4) = load(aim);
            vf(5) = load(player.field(&Player::position));
            set(vf(4), sub(vf(4), vf(5)), XYZW);
            vf(1) = vf(4);
            set(vf(2), mul(vf(1), vf(1)), XYZW);
            set(vf(2), add(vf(2), lane(vf(2), 1)), X);
            set(vf(2), add(vf(2), lane(vf(2), 2)), X);
            q() = rsqrt(x(vf(2)));
            set(vf(2), mul(vf(1), _mm_set1_ps(q())), XYZ);
            store(direction, vf(2));
            const ps2f angle = sdk::atan2f(direction->x, direction->z);
            const ps2f off = (ps2f(1.5707964f) + (-angle)) - player->heading;
            if (off <= ps2f(-0.3926991f) || !(off < ps2f(0.3926991f)))
            {
                globals::pickOffFrames.set(globals::pickOffFrames.get() + 1);
                if (globals::pickOffFrames.get() >= 30)
                    dropTarget();
            }
        }

        sdk::sceVu0RotMatrixY(turn.address, globals::kIdentityMatrix, player->heading);
        from->x = player->position.x;
        port::store<uint32_t>(from.address + 4u, 0);
        from->z = player->position.z;
        from->w = 1.0f;
        port::store<uint32_t>(to.address, 0);
        port::store<uint32_t>(to.address + 4u, 0);
        to->z = -8.0f;
        to->w = 1.0f;
        Math_MulMatVecVu0(to, turn, to);
        vf(4) = load(to);
        vf(5) = load(from);
        set(vf(4), add(vf(4), vf(5)), XYZW);
        store(to, vf(4));
        *step = *GuestPtr<Vec4>{globals::kPickStep};
        Math_MulMatVecVu0(step, turn, step);
        *walk = *player.field(&Player::position);
        const int endX = sdk::fptosi(ps2f(64.0f) + to->x);
        const int endZ = sdk::fptosi(ps2f(64.0f) - to->z);

        GuestPtr<MapObject> last{0};
        for (;;)
        {
            walk->x = static_cast<float>(ps2f(walk->x) + step->x);
            walk->z = static_cast<float>(ps2f(walk->z) + step->z);
            const int tx = sdk::fptosi(ps2f(64.0f) + walk->x);
            const int tz = sdk::fptosi(ps2f(64.0f) - walk->z);
            if (tx < 0 || tx >= 0x80 || tz < 0 || tz >= 0x80 || (tx == endX && tz == endZ))
                break;
            const GuestPtr<MapObject> obj = Map_GetTileObject(city->map, tx, tz);
            if (last == obj)
                continue;
            last = obj;
            const GuestPtr<BuildingType> btype = typeOf(obj);
            if (btype->kind == 0x118)
                continue;
            if ((btype->flags & type_flag::kPeopleInside) != 0)
            {
                if (MapObj_RayHit(city->map, obj->tile, static_cast<int>(from.address), static_cast<int>(to.address),
                                  static_cast<int>(hitData.address)) == 0)
                    continue;
                player->target = obj->id;
                player->targetIsPerson = 0;
                break;
            }
            if (player->mode != player_mode::kPhone)
                continue;
            *cursor = obj->firstPerson;
            ps2f best = 10.0f;
            uint16_t nearest = kNoPerson;
            while (const GuestPtr<MapPerson> person = People_Next(city->map, cursor))
            {
                const GuestPtr<CharClass> cls = globals::charClass(person->charType);
                if ((cls->flags & class_flag::kVehicle) == 0)
                {
                    aim->x = person->x;
                    aim->y = 0.0f;
                    aim->z = person->z;
                    aim->w = 1.0f;
                    Math_RayPlaneDistance(from, to, aim, hit, distance);
                    if (*distance <= ps2f(0.3f))
                    {
                        vf(4) = load(from);
                        vf(5) = load(hit);
                        set(vf(6), sub(vf(5), vf(4)), XYZW);
                        set(vf(7), mul(vf(6), vf(6)), XYZ);
                        set(vf(8), add(vf(7), lane(vf(7), 1)), X);
                        set(vf(8), add(vf(8), lane(vf(7), 2)), X);
                        q() = sqrtQ(x(vf(8)));
                        set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
                        const ps2f along = x(vf(9));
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
            if (nearest == kNoPerson)
                continue;
            player->target = nearest;
            player->targetIsPerson = 1;
            break;
        }
        CityCursor_SetTarget(city->cursor, static_cast<uint16_t>(player->target), player->targetIsPerson, to);
    }

    // The player's grid steps. With no step under way and pad 0x20 not held, the pad starts one, each test
    // in turn and the last match winning: Up or 0x100000 forwards (1), Down or 0x400000 back (2), 0x200000 (6)
    // and 0x800000 (5) to the sides, each lasting 2 / speed frames; Right (3) and Left (4) turn for 32 frames.
    // With no step under way the position also eases onto the middle of its 2 x 2 block (at most the speed per
    // frame) and the heading onto the nearest quarter turn (pi/64 per frame). The step then moves the move
    // vector by the speed along z or x, or turns the heading by pi/64 (kept within -pi..pi), until its frames
    // run out.
    void Player_Move(GuestPtr<Player> player, GuestPtr<Vec4> move)
    {
        // The float constants of the original: pi and its quarters, and the turn step pi/64.
        const ps2f pi = 3.1415927f, halfPi = 1.5707964f, quarterPi = 0.7853982f, threeQuarterPi = 2.3561945f;
        const ps2f twoPi = 6.2831855f, turn = 0.049087387f, zero = 0.0f;
        if (player->step == 0)
        {
            if ((Pad_Held(0) & pad::kCircle) == 0)
            {
                const auto start = [&](int step) {
                    player->stepFrames = ps2f(2.0f) / player->moveSpeed;
                    player->step = step;
                };
                if ((Pad_Held(0) & pad::kUp) != 0 || (Pad_Held(0) & pad::kRightStickUp) != 0) // up
                    start(1);
                if ((Pad_Held(0) & pad::kDown) != 0 || (Pad_Held(0) & pad::kRightStickDown) != 0) // down
                    start(2);
                if ((Pad_Held(0) & pad::kRightStickRight) != 0)
                    start(6);
                if ((Pad_Held(0) & pad::kRightStickLeft) != 0)
                    start(5);
                if ((Pad_Held(0) & pad::kRight) != 0) // right
                {
                    player->step = 3;
                    player->stepFrames = 32.0f;
                }
                if ((Pad_Held(0) & pad::kLeft) != 0) // left
                {
                    player->step = 4;
                    player->stepFrames = 32.0f;
                }
            }
            const ps2f centre = 64.0f, half = 0.5f;
            const auto toFloat = [](int v) { return ps2f(static_cast<float>(v)); };
            const ps2f x = player->position.x;
            const ps2f targetX = (half + (toFloat(sdk::fptosi(centre + x) | 1) - centre)) - half;
            const int column = sdk::fptosi(centre - player->position.z) | 1;
            const ps2f targetZ = half + ((toFloat(128 - column) - centre) - half);
            const ps2f speed = player->moveSpeed;
            const ps2f dx = x - targetX;
            if (!(dx <= speed))
                player->position.x = player->position.x - speed;
            else if (dx <= -speed)
                player->position.x = player->position.x + speed;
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
            const ps2f left = player->stepFrames - ps2f(1.0f);
            player->stepFrames = left;
            if (left <= zero)
            {
                player->stepFrames = zero;
                player->step = 0;
            }
        };
        switch (player->step)
        {
        case 1:
            move->z = move->z - player->moveSpeed;
            countDown();
            break;
        case 2:
            move->z = move->z + player->moveSpeed;
            countDown();
            break;
        case 3:
        {
            const ps2f h = player->heading + turn;
            player->heading = h;
            if (!(h < pi))
                player->heading = h - twoPi;
            countDown();
            break;
        }
        case 4:
        {
            const ps2f h = player->heading - turn;
            player->heading = h;
            if (h < -pi)
                player->heading = h + twoPi;
            countDown();
            break;
        }
        case 5:
            move->x = move->x + player->moveSpeed;
            countDown();
            break;
        case 6:
            move->x = move->x - player->moveSpeed;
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
        player->step = 0;
        player->animTime = 0.0f;
        player->target = -1;
        Pad_SwallowCross();
    }

    // Turning and moving with the pad unless Circle is held: up and down set the z step, the analog
    // stick's sideways bits the x step, right and left turn by 0.02 (wrapping at pi).
    void Player_Turn(GuestPtr<Player> player, GuestPtr<ps2f> move)
    {
        if ((Pad_Held(0) & pad::kCircle) != 0)
            return;
        if ((Pad_Held(0) & pad::kUp) != 0 || (Pad_Held(0) & pad::kRightStickUp) != 0)
            move[2] = -player->moveSpeed;
        if ((Pad_Held(0) & pad::kDown) != 0 || (Pad_Held(0) & pad::kRightStickDown) != 0)
            move[2] = player->moveSpeed;
        if ((Pad_Held(0) & pad::kRightStickRight) != 0)
            move[0] = -player->moveSpeed;
        if ((Pad_Held(0) & pad::kRightStickLeft) != 0)
            move[0] = player->moveSpeed;
        const ps2f pi = 3.14159274f;
        if ((Pad_Held(0) & pad::kRight) != 0)
        {
            player->heading = player->heading + ps2f(0.02f);
            if (!(player->heading < pi))
                player->heading = -pi;
        }
        if ((Pad_Held(0) & pad::kLeft) != 0)
        {
            player->heading = player->heading - ps2f(0.02f);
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

    void Player_SaveState(GuestPtr<Player> player, GuestPtr<McManager> mc) { SaveFile_Write(mc, static_cast<int>(player.address), 0x38); }

    // Tiles from the player to the actor building: 0 on it, else the largest of the four distances beyond its
    // footprint edges.
    int Player_DistanceToBuilding(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        port::GuestFrame<0xA0> frame;
        const GuestPtr<MapObject> building = Map_GetRecord(city->map, actor->object);
        const int size = typeOf(building)->size;
        const int x0 = xOf(building->tile), z0 = zOf(building->tile), x1 = x0 + size, z1 = z0 + size;
        const GuestPtr<Vec4> matrix{frame.ptr().address + 0x60u};
        Player_GetMatrix(city->player, matrix);
        const int px = sdk::fptosi(ps2f(64.0f) + ps2f(matrix[3].x));
        const int pz = sdk::fptosi(ps2f(64.0f) - ps2f(matrix[3].z));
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
        ps2f distanceToPlayer(GuestPtr<CityScene> city, GuestPtr<Vec4> matrix, uint32_t point)
        {
            Player_GetMatrix(city->player, matrix);
            const ps2f dx = ps2f(port::load<float>(point)) - ps2f(matrix[3].x);
            const ps2f dz = ps2f(port::load<float>(point + 8u)) - ps2f(matrix[3].z);
            return sdk::sqrtf(dx * dx + dz * dz);
        }
    }

    ps2f Player_DistanceToPerson(GuestPtr<CityScene> city, GuestPtr<ActorRef> actor)
    {
        port::GuestFrameOf<PlayerDistanceFrame> frame;
        return distanceToPlayer(city, frame.at(&PlayerDistanceFrame::playerMatrix), (city->map->people + actor->person).address);
    }

    ps2f Player_DistanceToPoint(GuestPtr<CityScene> city, GuestPtr<ps2f> point)
    {
        port::GuestFrameOf<PlayerDistanceFrame> frame;
        return distanceToPlayer(city, frame.at(&PlayerDistanceFrame::playerMatrix), point.address);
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
    // building type, 0x115 + the item's kind) is centred on the tile under the cursor (half a tile further for an odd size)
    // and tested (mm_Map_CanPlace); the footprint is highlighted in blue when it can be placed and red when not. Cross places it
    // (mm_Map_PlaceSmallGoods, sound 3, one of the item used up) or, when it cannot be placed, plays sound 4; Triangle cancels
    // (sound 2, the item kept). Placing and cancelling, and an item with no setup kind (-1), take the player back to its previous
    // mode with the step, sway and target cleared.
    void Player_PlaceBagItem(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        port::GuestFrameOf<PlaceItemFrame> frame;
        const auto leave = [&]() {
            const int32_t previous = player->previousMode;
            player->previousMode = player->mode;
            player->mode = previous;
            player->stepFrames = 0.0f;
            player->step = 0;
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
        const uint32_t typeIndex = frame->kind + 0x115u;
        const int32_t size = globals::buildingType(typeIndex)->size;
        const ps2f half = fromInt(size & 1) / ps2f(2.0f);
        const int x = sdk::fptosi(ps2f(64.0f) + (player->position.x + half - ps2f(0.5f)));
        const int z = sdk::fptosi(ps2f(64.0f) - (ps2f(0.5f) + (player->position.z - half)));
        const int before = (size - 1) / 2, after = size / 2;
        const int x0 = x - before, z0 = z - before;
        frame->footprint = TileRect{x0, z0, x + after, z + after};
        const int canPlace = Map_CanPlace(city->map, 0, static_cast<int>(typeIndex), x0, z0);
        frame->colour = canPlace == 1 ? kCanPlace : kCannotPlace;
        Map_SetPlacementHighlight(city->map, 1, frame.at(&PlaceItemFrame::footprint), frame.at(&PlaceItemFrame::colour));
        if ((Pad_Pressed(0) & pad::kCross) != 0)
        {
            if (canPlace == 1)
            {
                Map_PlaceSmallGoods(city->map, x0, z0, city, static_cast<uint8_t>(value), static_cast<int>(frame->kind));
                Sound_PlaySe(se::kPlace, 0, 0x3C, 0.0f, 0.0f);
                BagMenu_FinishUse(city->bag, 1);
                leave();
            }
            else
                Sound_PlaySe(se::kCannotPlace, 0, 0x3C, 0.0f, 0.0f);
            return;
        }
        if ((Pad_Pressed(0) & pad::kTriangle) != 0)
        {
            Sound_PlaySe(se::kCancel, 0, 0x3C, 0.0f, 0.0f);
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
    // applicant now to be placed on its tile, back to the list, sound 3) when it can be placed, else plays sound 4; Triangle goes back to the
    // list (sound 2).
    void Player_PlaceForApplicant(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        port::GuestFrameOf<PlaceHomeFrame> frame;
        const GuestPtr<ApplicantEntry> entry{static_cast<uint32_t>(Applicants_GetSelected(city->applicants))};
        const uint32_t family = entry->family;
        const int typeIndex = Family_GetTypeIndex(static_cast<int>(family));
        const int32_t size = globals::buildingType(static_cast<uint32_t>(typeIndex))->size;
        const ps2f half = fromInt(size & 1) / ps2f(2.0f);
        const int x = sdk::fptosi(ps2f(64.0f) + (player->position.x + half - ps2f(0.5f)));
        const int z = sdk::fptosi(ps2f(64.0f) - (ps2f(0.5f) + (player->position.z - half)));
        const int before = (size - 1) / 2, after = size / 2;
        const int x0 = x - before, z0 = z - before;
        frame->footprint = TileRect{x0, z0, x + after, z + after};
        int placeable = Map_CanPlace(city->map, static_cast<int>(family), typeIndex, x0, z0);
        const GuestPtr<TileRect> rect = frame.at(&PlaceHomeFrame::footprint);
        const GuestPtr<Vec4> colour = frame.at(&PlaceHomeFrame::colour);
        if (placeable == 1)
        {
            frame->colour = kCanPlace;
            Map_SetPlacementHighlight(city->map, 1, rect, colour);
        }
        else if (placeable == 2)
            Map_SetPlacementHighlight(city->map, 2, rect, colour);
        else
        {
            placeable = Placement_FindSpot(player, city, static_cast<int>(family), typeIndex, x, z, before, rect);
            if (placeable != 0)
                Map_SetPlacementHighlight(city->map, 2, rect, colour);
            else
            {
                frame->colour = kCannotPlace;
                Map_SetPlacementHighlight(city->map, 1, rect, colour);
            }
        }
        if ((Pad_Pressed(0) & pad::kCross) != 0)
        {
            if (placeable == 0)
            {
                Sound_PlaySe(se::kCannotPlace, 0, 0x3C, 0.0f, 0.0f);
                return;
            }
            Map_LevelArea(city->map, frame->footprint.x0, frame->footprint.z0, size, city);
            entry->state = applicant_state::kToBePlaced;
            entry->tile = static_cast<uint16_t>(static_cast<int16_t>(frame->footprint.x0) +
                                                (static_cast<int16_t>(frame->footprint.z0) << 7));
            Applicants_StartPlacing(city->applicants, city);
            Sound_PlaySe(se::kPlace, 0, 0x3C, 0.0f, 0.0f);
            return;
        }
        if ((Pad_Pressed(0) & pad::kTriangle) != 0)
        {
            Sound_PlaySe(se::kCancel, 0, 0x3C, 0.0f, 0.0f);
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

    // The player for one frame. The move speed follows the stamina object's counter (the count over 100000 over 140,
    // plus 0.04; 0.02 with none). The tile the player stands on (64 added to x, and to minus z as the row) is found,
    // then the move vector (zero to start) is made by the mode: 0 and 3 turn and show the placing highlight, 1
    // walks (Cross held lays a road on the tile) and shows it, 2 turns and places a family, 4 only turns, 5 turns and
    // places a bag item (3 and 0 also pick the target). Moving, or rising, uses stamina. The vector is turned by the
    // heading (the model's matrix) and added to the position; Triangle or the two shoulder buttons jump (the speed
    // -0.25 when not already rising fast, two jumps at most); gravity then speeds the fall (the time in the air over
    // 60, 9.8 and 0.01) and moves the height. The new spot (0.15 higher) is checked against the nearest object (radius
    // 0.05 over the speed, at least 0.2): in the walk mode a hit flips the grid step and mirrors the step frames (2
    // over the speed minus them), in the other modes the player is pushed out along the unit direction to the hit; a
    // second hit puts x and z back. The height of the ground (at most 0.4 over the city's water level, or the colliding
    // object's top) then lands a fall (speed 0), settles a standing player (eased by a fifth when far above, snapped
    // when close) or ends a jump; the model's matrix follows, the building occupant of the tile is drawn, the action,
    // footstep and visibility (by the zoom) are updated, the cursor is shown with the phone and the expulsion order, the minimap view is
    // set and the pad focus 3 is let go of unless Cross is held.
    void Player_Update(GuestPtr<Player> player, GuestPtr<CityScene> city)
    {
        port::enhance::mouseFrame(); // the mouse look's share of this frame (enhance.h), for Player_Turn and the camera
        port::GuestFrameOf<PlayerUpdateFrame> frame;
        const auto map = [&]() { return city->map; };
        const GuestPtr<Vec4> move = frame.at(&PlayerUpdateFrame::move), hit = frame.at(&PlayerUpdateFrame::hit);
        const GuestPtr<Vec4> spot = frame.at(&PlayerUpdateFrame::spot), before = frame.at(&PlayerUpdateFrame::before);
        const GuestPtr<ps2f> distance = frame.at(&PlayerUpdateFrame::distance);
        *move = *GuestPtr<Vec4>{globals::kZeroVector};
        const int32_t count = city->stamina->value;
        if (count == 0)
            player->moveSpeed = ps2f(0.02f);
        else
        {
            const ps2f base = ps2f(static_cast<float>(count / 100000));
            player->moveSpeed = base;
            player->moveSpeed = ps2f(0.04f) + base / ps2f(140.0f);
        }
        const int tileX = sdk::fptosi(ps2f(64.0f) + player->position.x);
        const int tileZ = sdk::fptosi(ps2f(64.0f) - player->position.z);
        const auto showHighlight = [&]() {
            Map_SetPlacementHighlight(map(), 0, frame.at(&PlayerUpdateFrame::idleRect), frame.at(&PlayerUpdateFrame::idleColour));
        };
        switch (static_cast<uint32_t>(player->mode))
        {
        case player_mode::kPhone:
            Player_Turn(player, GuestPtr<ps2f>{move.address});
            showHighlight();
            Player_PickTarget(player, city);
            break;
        case player_mode::kChalk:
            Player_Move(player, move);
            if ((Pad_Held(0) & pad::kCross) != 0u)
                Map_PlaceRoad(map(), static_cast<uint32_t>(tileX), static_cast<uint32_t>(tileZ), city);
            showHighlight();
            break;
        case player_mode::kPlaceHome:
            Player_Turn(player, GuestPtr<ps2f>{move.address});
            Player_PlaceForApplicant(player, city);
            break;
        case player_mode::kExpulsionOrder:
            Player_Turn(player, GuestPtr<ps2f>{move.address});
            showHighlight();
            Player_PickTarget(player, city);
            break;
        case player_mode::kShovel:
            Player_Turn(player, GuestPtr<ps2f>{move.address});
            break;
        case player_mode::kPlaceGoods:
            Player_Turn(player, GuestPtr<ps2f>{move.address});
            Player_PlaceBagItem(player, city);
            break;
        default:
            break;
        }
        if (!(ps2f(0.0f) == move->x) || !(ps2f(0.0f) == move->z) || player->jumpSpeed < ps2f(0.0f))
            Stamina_Tick(city->stamina, city);
        *before = player->position;
        const GuestPtr<Vec4> matrix = GuestPtr<Vec4>::of(player->model->matrix[0]);
        sdk::sceVu0RotMatrixY(matrix.address, globals::kIdentityMatrix, player->heading);
        sdk::sceVu0ApplyMatrix(move.address, matrix.address, move.address);
        {
            using namespace vu0;
            vf(4) = load(GuestPtr<Vec4>::of(player->position));
            vf(5) = load(move);
            set(vf(4), add(vf(4), vf(5)), XYZW);
            store(GuestPtr<Vec4>::of(player->position), vf(4));
        }
        if ((Pad_Pressed(0) & pad::kTriangle) != 0u || (Pad_Pressed(0) & pad::kL3) != 0u || (Pad_Pressed(0) & pad::kR3) != 0u)
        {
            const ps2f speed = player->jumpSpeed;
            if (!(speed < ps2f(-0.3f)) && speed <= ps2f(0.07f) && player->jumps < 2)
            {
                player->jumpSpeed = ps2f(-0.25f);
                player->airTime = 0.0f;
                const int32_t jumps = player->jumps;
                player->jumps = jumps + 1;
                Se_PlayVariant(6);
            }
        }
        if (!(ps2f(0.0f) == player->jumpSpeed))
        {
            player->airTime = player->airTime + ps2f(0.016666668f);
            const ps2f pull = ps2f(0.01f) * (ps2f(9.8f) * player->airTime);
            const ps2f speed = player->jumpSpeed + pull;
            player->jumpSpeed = speed;
            player->position.y = player->position.y + speed;
        }
        *spot = player->position;
        spot->y = spot->y - ps2f(0.15f);
        ps2f radius = ps2f(0.05f) + player->moveSpeed;
        if (radius < ps2f(0.2f))
            radius = ps2f(0.2f);
        if (Player_NearestObject(map(), GuestPtr<ps2f>{spot.address}, hit, distance, radius) != 0)
        {
            if (player->mode == player_mode::kChalk)
            {
                const int32_t step = player->step;
                if (step == 1 || step == 2)
                {
                    player->step = step == 1 ? 2 : 1;
                    player->stepFrames = ps2f(2.0f) / player->moveSpeed - player->stepFrames;
                }
            }
            else
            {
                using namespace vu0;
                const GuestPtr<Vec4> push = GuestPtr<Vec4>::of(player->push);
                vf(4) = load(hit);
                vf(5) = load(spot);
                set(vf(4), sub(vf(4), vf(5)), XYZW);
                store(push, vf(4));
                player->push.y = 0.0f;
                vf(1) = load(push);
                set(vf(2), mul(vf(1), vf(1)), XYZW);
                set(vf(2), add(vf(2), lane(vf(2), 1)), X);
                set(vf(2), add(vf(2), lane(vf(2), 2)), X);
                q() = rsqrt(x(vf(2)));
                set(vf(2), mul(vf(1), _mm_set1_ps(q())), XYZ);
                store(push, vf(2));
                const ps2f out = (ps2f(0.001f) + radius) - *distance;
                spot->x = spot->x - player->push.x * out;
                spot->z = spot->z - player->push.z * out;
            }
        }
        if (Player_NearestObject(map(), GuestPtr<ps2f>{spot.address}, hit, distance, radius) != 0)
        {
            spot->x = before->x;
            spot->z = before->z;
        }
        player->position.x = spot->x;
        player->position.z = spot->z;
        ps2f ground = Map_SampleHeight(map(), player->position.x, player->position.z);
        const ps2f ceiling = ps2f(0.4f) + city->waterLevel;
        if (!(ground <= ceiling))
            ground = ceiling;
        if (Player_FloorBelow(map(), GuestPtr<ps2f>::of(player->position.x), hit, ps2f(0.9f)) != 0)
            ground = hit->y;
        const ps2f speed = player->jumpSpeed;
        if (!(speed <= ps2f(0.0f)))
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
        else if (ps2f(0.0f) == speed)
        {
            const ps2f height = player->position.y;
            const ps2f above = height - ground;
            if (!(above <= ps2f(0.1f)))
                player->jumpSpeed = (-above) / ps2f(5.0f);
            else if (ground < height)
            {
                player->airTime = ps2f(0.0f);
                player->position.y = ground;
            }
            else
            {
                const ps2f below = ground - height;
                if (!(below <= ps2f(0.1f)))
                    player->jumpSpeed = ps2f(0.0005f);
                else if (!(ground <= height))
                {
                    player->airTime = ps2f(0.0f);
                    player->position.y = ground;
                }
            }
        }
        matrix[3].x = player->position.x;
        matrix[3].y = player->position.y;
        matrix[3].z = player->position.z;
        const GuestPtr<MapObject> tile = Map_GetTileObject(map(), tileX, tileZ);
        BldgType_PersonLight(typeOf(tile), GuestPtr<Vec4>::of(player->colour),
                              GuestPtr<Vec4>::of(player->position).as<MapPerson>(), city); // the position as a person's x, y, z, heading
        Player_UpdateAction(player, move, city);
        Player_PlayFootstep(player, city);
        player->visible = CityCamera_GetZoomLevel(city->cityCamera, city) != 0 ? 1 : 0;
        const int32_t mode = player->mode;
        city->cursor->visible = (mode == player_mode::kPhone || mode == player_mode::kExpulsionOrder) ? 1 : 0;
        Minimap_SetView(city->minimap, GuestPtr<ps2f>::of(player->position.x), player->heading);
        if ((Pad_Held(3) & pad::kCross) == 0u)
            Pad_ReleaseFocus(3);
    }

    namespace
    {
        // Visits every object stack on the 3x3 tiles round the position, each object once (a list of the ids seen is
        // kept in the caller's frame at `list`), the stack's objects from the bottom up. For each the tile's placement
        // matrix (the matrix of the tile's facing, its position row set to the footprint's middle, the ground height
        // 0.8 higher for each object above the first (heights grow downwards) and the footprint's far edge) is built at
        // `matrix`, and a part word at `flagsAt` is kept: 1 for the first object, 2 for those above it, 3 for the top of
        // a full stack (its depth equals the type's maxStack), 4 for the top of a lower one and 0 for a lone object, the
        // 8 bit carried over. `visit(btype, obj)` returns true to stop the walk.
        template <typename Visit>
        bool eachObjectNear(GuestPtr<CityMap> map, GuestPtr<ps2f> position, uint32_t list, uint32_t matrix, uint32_t flagsAt, Visit visit)
        {
            const int tileX = sdk::fptosi(ps2f(64.0f) + ps2f(position[0]));
            const int tileZ = sdk::fptosi(ps2f(64.0f) - ps2f(position[2]));
            int count = 0;
            uint32_t listEnd = list;
            for (int dz = -1; dz < 2; ++dz)
            {
                const int z = tileZ + dz;
                for (int dx = -1; dx < 2; ++dx)
                {
                    GuestPtr<MapObject> obj = map->objects;
                    if (z >= 0 && z < 0x80 && tileX + dx >= 0 && tileX + dx < 0x80)
                        obj = map->objects + map->tiles[tileX + dx + z * 0x80].firstObject;
                    const uint32_t firstType = globals::buildingTypeAddress(obj->type);
                    bool seen = false;
                    for (int k = 0; k < count; ++k)
                        if (obj->id == port::load<uint16_t>(list + 2u * static_cast<uint32_t>(k)))
                        {
                            seen = true;
                            break;
                        }
                    if (seen)
                        continue;
                    ps2f lift = 0.0f;
                    ++count;
                    uint32_t depth = 0;
                    port::store<uint16_t>(listEnd, obj->id);
                    listEnd += 2u;
                    port::store<uint32_t>(flagsAt, 1);
                    for (;;)
                    {
                        ++depth;
                        if (obj->nextOnTile == kNoObject)
                        {
                            const uint32_t flags = port::load<uint32_t>(flagsAt);
                            if ((flags & 7u) == 1)
                                port::store<uint32_t>(flagsAt, flags & 8u);
                            else
                                port::store<uint32_t>(flagsAt, (flags & 8u) | (depth == GuestPtr<BuildingType>{firstType}->maxStack ? 3u : 4u));
                        }
                        const int facing = Map_GetTileFacing(map, obj->tile);
                        for (uint32_t row = 0; row < 0x40; row += 0x10)
                            *GuestPtr<Vec4>{matrix + row} = *GuestPtr<Vec4>{globals::kBuildingMatrices + static_cast<uint32_t>(facing) * 0x40u + row};
                        const GuestPtr<BuildingType> btype = typeOf(obj);
                        const ps2f half = fromInt(btype->size) / ps2f(2.0f);
                        const uint32_t tile = obj->tile;
                        Vec4 &position = GuestPtr<Vec4>{matrix}[3];
                        position.x = (fromInt(static_cast<int32_t>(tile & 0x7F)) - ps2f(64.0f)) + half;
                        position.y = lift + Map_GetHeightAt(map, tileX + dx, z);
                        position.z = (fromInt(0x80 - static_cast<int32_t>(tile >> 7)) - ps2f(64.0f)) - half;
                        if (visit(btype, obj))
                            return true;
                        if (obj->nextOnTile == kNoObject)
                            break;
                        lift = lift - ps2f(0.8f);
                        obj = map->objects + obj->nextOnTile;
                        port::store<uint32_t>(flagsAt, (port::load<uint32_t>(flagsAt) & 8u) | 2u);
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
        const bool found = eachObjectNear(map, position, frame.at(&FloorBelowFrame::seen).address, matrix.address,
                                          part.address, [&](GuestPtr<BuildingType> btype, GuestPtr<MapObject> obj) {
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
        eachObjectNear(map, position, frame.at(&NearestObjectFrame::seen).address, matrix.address, part.address,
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
        return ps2f(*distance) == ps2f(100.0f) ? 0 : 1;
    }

    void Player_LoadState(GuestPtr<Player> player, GuestPtr<McManager> mc) { SaveFile_Read(mc, static_cast<int>(player.address), 0x38); }

    GuestPtr<Player> Player_DeletingDtor(GuestPtr<Player> player, int16_t deleteFlag)
    {
        if (player && 0 < deleteFlag)
            sdk::operator_delete(player.address);
        return player;
    }

    // ---- stamina: drained by walking, filled by eating

    // The stamina record: 0, its value 399999 at the start, no hunger notice counted.
    void Stamina_CreateGlobal()
    {
        const uint32_t record = sdk::operator_new(0x10u);
        if (record != 0u)
        {
            const GuestPtr<Stamina> stamina{record};
            stamina->unk_00 = 0;
            stamina->noticeTicks = 0;
            stamina->value = 399999;
        }
        globals::staminaObject.set(record);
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
            Notice_Show(city->notice, 0);
            stamina->noticeTicks = 0;
        }
    }

    void Stamina_Init(GuestPtr<Stamina> stamina)
    {
        stamina->unk_00 = 0;
        stamina->value = 0x61A7F; // 399999
        stamina->noticeTicks = 0;
    }

    void Stamina_SaveState(GuestPtr<Stamina> stamina, GuestPtr<McManager> mc) { SaveFile_Write(mc, static_cast<int>(stamina.address), 0xC); }

    int Stamina_Zero(GuestPtr<Stamina>) { return 0; }

    // Food (goods kinds 0x11 to 0x14) adds 1000 per point of the goods' value, up to 2000000; any goods clear the notice
    // ticks.
    void Stamina_Eat(GuestPtr<Stamina> stamina, GuestPtr<GoodsRecord> goods)
    {
        const uint8_t category = goods->kind;
        if (category >= 0x11 && category <= 0x14)
        {
            stamina->value = static_cast<int32_t>(static_cast<uint32_t>(stamina->value) + 1000u * goods->value);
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

    void Stamina_LoadState(GuestPtr<Stamina> stamina, GuestPtr<McManager> mc) { SaveFile_Read(mc, static_cast<int>(stamina.address), 0xC); }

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
