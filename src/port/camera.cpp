// The camera: the view, projection, fog and light matrices, the city camera that follows the player and the clock, and the
// sky behind it.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>

namespace mm
{
    using packet::addressOf;
    using packet::putWords;
    using packet::tagAddress;

    // ---- the base camera

    // A camera's defaults: three light directions and colours with an ambient level (and their matrices, as
    // mm_Camera_UpdateLightMatrices, which the original has inline), the projection (distance 768, scale 1 by
    // 0.47, centre 2048, depth 1 to 16777000, near 0.01, far 50, view 2046 by 2046), an eye at (0, 0, -5)
    // looking at the origin with y up (view and world-to-screen matrices), fog from 24 to 28 and the VU1
    // packet. The original's frame is reserved whole: the view direction is its slot at sp + 0x20.
    GuestPtr<Camera> Camera_ctor(GuestPtr<Camera> camera)
    {
        using namespace vu0;
        port::GuestFrame<0x30> frame;
        const GuestPtr<Vec4> direction{frame.ptr().address + 0x20u};
        const auto at = [&](const Vec4 &v) { return GuestPtr<Vec4>::of(v).address; };
        const auto set4 = [](Vec4 &v, float x, float y, float z, float w) {
            v.x = x;
            v.y = y;
            v.z = z;
            v.w = w;
        };
        BaseObject_ctor(static_cast<int>(camera.address));
        set4(camera->lightDir[0], 0.0f, 1.5f, 0.5f, 1.0f);
        set4(camera->lightDir[1], 1.5f, -0.5f, 0.5f, 1.0f);
        set4(camera->lightDir[2], -1.5f, 0.5f, 0.5f, 1.0f);
        set4(camera->lightRgb[0], 0.5f, 0.5f, 0.5f, 1.0f);
        set4(camera->lightRgb[1], 0.2f, 0.2f, 0.2f, 1.0f);
        set4(camera->lightRgb[2], 0.2f, 0.2f, 0.2f, 1.0f);
        set4(camera->ambient, 0.45f, 0.45f, 0.45f, 1.0f);
        Camera_UpdateLightMatrices(camera);
        camera->distance = 768.0f;
        camera->scaleX = 1.0f;
        camera->scaleY = 0.47f;
        camera->centreX = 2048.0f;
        camera->centreY = 2048.0f;
        camera->depthMax = 1.0f;
        camera->depthMin = 16777000.0f;
        camera->zNear = 0.01f;
        camera->zFar = 50.0f;
        camera->viewWidth = 2046.0f;
        camera->viewHeight = 2046.0f;
        camera->unk_1D8 = 1.0f;
        camera->unk_1DC = 10.0f;
        Camera_UpdateProjection(camera);
        set4(camera->eye, 0.0f, 0.0f, -5.0f, 1.0f);
        set4(camera->target, 0.0f, 0.0f, 0.0f, 1.0f);
        set4(camera->up, 0.0f, 1.0f, 0.0f, 1.0f);
        vf(4) = load(GuestPtr<Vec4>::of(camera->target));
        vf(5) = load(GuestPtr<Vec4>::of(camera->eye));
        set(vf(4), sub(vf(4), vf(5)), XYZW);
        store(direction, vf(4));
        Vec3_Normalize(direction, direction);
        sdk::sceVu0CameraMatrix(at(camera->view[0]), at(camera->eye), direction.address, at(camera->up));
        sdk::sceVu0MulMatrix(at(camera->worldScreenA[0]), at(camera->screenA[0]), at(camera->view[0]));
        sdk::sceVu0MulMatrix(at(camera->worldScreenB[0]), at(camera->screenB[0]), at(camera->view[0]));
        camera->fogNear = 24.0f;
        camera->fogFar = 28.0f;
        set4(camera->fogA, 0.0f, 0.0f, 0.0f, -1530.0f);
        set4(camera->fogB, 0.0f, 0.0f, 0.0f, 42840.0f);
        Camera_BuildPacket(camera);
        return camera;
    }

    void Camera_SetEyeTarget(GuestPtr<Camera> camera, GuestPtr<Vec4> eye, GuestPtr<Vec4> target)
    {
        camera->eye = *eye;
        camera->target = *target;
    }

    // The light matrices from the three light directions and colours (the colour matrix's w column is
    // cleared afterwards).
    void Camera_UpdateLightMatrices(GuestPtr<Camera> camera)
    {
        const auto at = [&](const Vec4 &v) { return GuestPtr<Vec4>::of(v).address; };
        sdk::sceVu0NormalLightMatrix(at(camera->normalLight[0]), at(camera->lightDir[0]), at(camera->lightDir[1]), at(camera->lightDir[2]));
        sdk::sceVu0LightColorMatrix(at(camera->lightColour[0]), at(camera->lightRgb[0]), at(camera->lightRgb[1]), at(camera->lightRgb[2]),
                                    at(camera->ambient));
        camera->lightColour[0].w = 0.0f;
        camera->lightColour[1].w = 0.0f;
        camera->lightColour[2].w = 0.0f;
    }

    // The view matrix from eye, target and up, and the two world-to-screen matrices. The view direction is
    // normalized on VU0 through a 16-byte stack slot, as in the original (its w ends up squared).
    void Camera_UpdateMatrices(GuestPtr<Camera> camera)
    {
        using namespace vu0;
        const auto at = [&](const Vec4 &v) { return GuestPtr<Vec4>::of(v).address; };
        port::GuestLocal<Vec4> direction;
        vf(4) = load(GuestPtr<Vec4>::of(camera->target));
        vf(5) = load(GuestPtr<Vec4>::of(camera->eye));
        set(vf(4), sub(vf(4), vf(5)), XYZW);
        store(direction, vf(4));
        vf(1) = load(direction);
        set(vf(2), mul(vf(1), vf(1)), XYZW);
        set(vf(2), add(vf(2), lane(vf(2), 1)), X);
        set(vf(2), add(vf(2), lane(vf(2), 2)), X);
        q() = rsqrt(x(vf(2)));
        set(vf(2), mul(vf(1), _mm_set1_ps(q())), XYZ);
        store(direction, vf(2));
        sdk::sceVu0CameraMatrix(at(camera->view[0]), at(camera->eye), direction.ptr().address, at(camera->up));
        sdk::sceVu0MulMatrix(at(camera->worldScreenA[0]), at(camera->screenA[0]), at(camera->view[0]));
        sdk::sceVu0MulMatrix(at(camera->worldScreenB[0]), at(camera->screenB[0]), at(camera->view[0]));
    }

    // The camera's three projection matrices from its view size, distance, scale, centre, depth range and near
    // and far planes: screenA (a perspective divide by z, then scale, centre and depth mapping, multiplied
    // on VU0 through a stack matrix), screenB (near/far projection) and screenC (view size to screen).
    void Camera_UpdateProjection(GuestPtr<Camera> camera)
    {
        // Declared in this order, the rows take the original's stack matrix at entry sp - 0x40.
        port::GuestLocal<Vec4> row3;
        port::GuestLocal<Vec4> row2;
        port::GuestLocal<Vec4> row1;
        port::GuestLocal<Vec4> row0;
        const ps2f zNear = camera->zNear, depthMin = camera->depthMin, zFar = camera->zFar, depthMax = camera->depthMax;
        const ps2f halfHeight = zNear * camera->viewHeight / camera->distance;
        const ps2f halfWidth = zNear * camera->viewWidth / camera->distance;
        const ps2f span = -zNear + zFar;
        const ps2f depthOffset = (-depthMin * zNear + depthMax * zFar) / span;
        const auto matrix = [](Vec4 &row0Of) { return GuestPtr<Vec4>::of(row0Of).address; };

        sdk::sceVu0UnitMatrix(matrix(camera->screenA[0]));
        camera->screenA[0].x = camera->distance;
        camera->screenA[1].y = camera->distance;
        camera->screenA[2].z = 0.0f;
        camera->screenA[3].w = 0.0f;
        camera->screenA[3].z = 1.0f;
        camera->screenA[2].w = 1.0f;
        const GuestPtr<Vec4> scale = row0.ptr();
        sdk::sceVu0UnitMatrix(scale.address);
        scale[0].x = camera->scaleX;
        scale[1].y = camera->scaleY;
        scale[2].z = zFar * zNear * (-depthMax + depthMin) / span;
        scale[3].x = camera->centreX;
        scale[3].y = camera->centreY;
        scale[3].z = depthOffset;
        sdk::sceVu0MulMatrix(matrix(camera->screenA[0]), scale.address, matrix(camera->screenA[0]));

        sdk::sceVu0UnitMatrix(matrix(camera->screenB[0]));
        camera->screenB[0].x = ps2f(2.0f) * camera->zNear / (halfWidth + halfWidth);
        camera->screenB[1].y = ps2f(2.0f) * camera->zNear / (halfHeight + halfHeight);
        camera->screenB[2].z = (camera->zFar + camera->zNear) / (camera->zFar - camera->zNear);
        camera->screenB[3].z = ps2f(-2.0f) * (camera->zFar * camera->zNear) / (camera->zFar - camera->zNear);
        camera->screenB[2].w = 1.0f;
        camera->screenB[3].w = 0.0f;

        sdk::sceVu0UnitMatrix(matrix(camera->screenC[0]));
        camera->screenC[0].x = halfWidth * (camera->distance * camera->scaleX) / camera->zNear;
        camera->screenC[1].y = halfHeight * (camera->distance * camera->scaleY) / camera->zNear;
        camera->screenC[2].z = (-camera->depthMin + camera->depthMax) / ps2f(2.0f);
        camera->screenC[3].z = (camera->depthMin + camera->depthMax) / ps2f(2.0f);
        camera->screenC[3].x = camera->centreX;
        camera->screenC[3].y = camera->centreY;
        camera->screenC[3].w = 1.0f;
    }

    // Fog range: stores near and far and the two fog coefficients the renderer uses,
    // (255 - 255 (far + near) / (far - near)) / 2 and 255 far near / (far - near), in that operation order.
    void Camera_SetFogRange(GuestPtr<Camera> camera, ps2f fogNear, ps2f fogFar)
    {
        camera->fogNear = fogNear;
        camera->fogFar = fogFar;
        const ps2f range = fogFar - fogNear;
        ps2f offset = ps2f(-255.0f) * (fogFar + fogNear);
        offset = offset / range;
        ps2f scale = fogFar * fogNear;
        scale = scale * ps2f(255.0f);
        offset = ps2f(255.0f) + offset;
        scale = scale / range;
        camera->fogA = Vec4{0.0f, 0.0f, 0.0f, offset / ps2f(2.0f)};
        camera->fogB = Vec4{0.0f, 0.0f, 0.0f, scale};
    }

    // The camera's VU1 packet, built in the packet buffer: a DMA cnt with a GIF A+D write of 0 to GS register
    // 0x3D (FOGCOL, the fog colour: mm_Camera_SetFogColour sets it), a ref to the camera's 0x12 quadwords from its
    // first screen matrix (both screen matrices, the light matrices, the fog vectors) unpacked to VU1 address 0, and a ret.
    void Camera_BuildPacket(GuestPtr<Camera> camera)
    {
        camera->packet = static_cast<uint32_t>(PacketBuf_Tell());
        const GuestPtr<uint32_t> p{camera->packet};
        const uint32_t words[20] = {
            0x10000002u, 0, 0x11000000u, 0x50000002u,                       // cnt 2; VIF flush, direct 2
            0x00008001u, 0x10000000u, 0x0000000Eu, 0,                       // GIF tag: 1 loop, eop, A+D
            0, 0, 0x0000003Du, 0,                                            // register 0x3D = 0
            0x30000012u, tagAddress(camera->worldScreenA), 0x01000101u, 0x6C120000u,   // ref 0x12; stcycl, unpack v4-32
            0x60000000u, 0, 0, 0,                                            // ret
        };
        for (uint32_t i = 0; i < 20; ++i)
            p[i] = words[i];
        PacketBuf_Seek(static_cast<int>((p + 20).address));
    }

    // Word 8 of the camera's packet (mm_Camera_BuildPacket): the data of the GS register 0x3D (FOGCOL), the fog colour.
    void Camera_SetFogColour(GuestPtr<Camera> camera, int colour) { port::store<int32_t>(camera->packet + 0x20u, colour); }

    GuestPtr<Camera> Camera_DeletingDtor(GuestPtr<Camera> camera, int16_t deleteFlag)
    {
        if (camera)
        {
            BaseObject_dtor(static_cast<int>(camera.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(camera.address);
        }
        return camera;
    }

    // ---- the city camera

    // The camera, the sky load and the sky packets.
    GuestPtr<CityCamera> CityCamera_BaseCtor(GuestPtr<CityCamera> camera)
    {
        port::GuestFrame<0x20> frame; // the original's frame: the sky packet's address lands in the DMA chain
        Camera_ctor(GuestPtr<Camera>{camera.address});
        Sky_Load();
        Sky_BuildPackets(camera);
        return camera;
    }

    GuestPtr<CityCamera> CityCamera_ctor(GuestPtr<CityCamera> camera)
    {
        port::GuestFrame<0x20> frame;
        CityCamera_BaseCtor(camera);
        putWords(addressOf(camera->base.eye), {0u, 0xC1E80000u, 0x3FCCCCCDu, 0x3F800000u}); // (0, -29, 1.6, 1)
        camera->zoomLevel = 1;
        return camera;
    }

    // Zoom levels 0 and 1 are kept; from 2 on, the camera's height above the ground decides: within 1.15
    // level 0, within 7.1 level 1, else 2. (The original then compares the height with -20.5 in double
    // precision through the SDK's soft-float helpers, but returns 2 either way.)
    int CityCamera_GetZoomLevel(GuestPtr<CityCamera> camera, GuestPtr<CityScene> city)
    {
        const int zoom = camera->zoomLevel;
        if (zoom < 2)
            return zoom;
        port::GuestFrame<0x20> frame; // Map_SampleHeight's stack vectors land where they did in the original
        const ps2f height = camera->base.eye.y - Map_SampleHeight(city->map, camera->base.eye.x, camera->base.eye.z);
        if (ps2f(-1.15f) < height)
            return 0;
        if (ps2f(-7.1f) < height)
            return 1;
        return 2;
    }

    // The city's lights and sky by the clock, each frame. The tables hold twelve two-hour slots per day (and
    // twelve more for weather other than clear); every colour is blended between this slot's and the next
    // slot's entry by the seconds t into the slot, ((7200 - t) x this + t x next) / 7200. Lights 0 and 1 point along (0, 1, 0) and (0, -1, 0) turned by the day's angle about z and pi/8
    // about x, light 2 straight up in 0.2 grey, and the light matrices follow. The sky packet (skyBands)
    // gets its two colours (x 256 as GS bytes), its horizon from the view's pitch, its scroll from a frame
    // counter and the view's heading, and a shimmering grey. The original's frame is reserved whole.
    void CityCamera_UpdateTimeOfDay(GuestPtr<CityCamera> camera, GuestPtr<CityScene> city)
    {
        using namespace vu0;
        port::GuestFrame<0x170> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> dir0{sp + 0xC0u}, dir1{sp + 0xD0u}, turn{sp + 0xE0u}, tilt{sp + 0x120u}, view{sp + 0x160u};
        const GuestPtr<Vec4> identity{globals::kIdentityMatrix};
        // The float constants of the original: pi, 2 pi, pi/8, the scroll step (2 pi per 69120 frames) and 3/pi.
        const ps2f pi = 3.1415927f, twoPi = 6.2831855f, eighthPi = 0.3926991f;
        const ps2f scrollStep = 0.00009090257f, toUnits = 0.95492965f, one = 1.0f;
        if (globals::timeOfDayStarted.get() == 0)
        {
            globals::timeOfDayFrames.set(0);
            globals::timeOfDayStarted.set(1);
        }
        globals::timeOfDayFrames.set(globals::timeOfDayFrames.get() + 1);
        const ps2f slotLength = 7200.0f;
        const ps2f t = sdk::fmodf(fromInt(city->clock), slotLength);
        int slot = city->clock / 7200;
        int next = slot + 1;
        if (!(next < 12))
            next -= 12;
        if (city->weatherToday != 0)
        {
            slot += 12;
            next += 12;
        }
        const auto blend = [&](uint32_t table, uint32_t lane) {
            const ps2f now = port::load<float>(table + 12u * static_cast<uint32_t>(slot) + 4u * lane);
            const ps2f later = port::load<float>(table + 12u * static_cast<uint32_t>(next) + 4u * lane);
            return ((slotLength - t) * now + t * later) / slotLength;
        };
        const auto setColour = [&](Vec4 &out, uint32_t table) {
            out.x = blend(table, 0);
            out.y = blend(table, 1);
            out.z = blend(table, 2);
            out.w = one;
        };

        *dir0 = *GuestPtr<Vec4>{globals::kSunDirections};
        *dir1 = *GuestPtr<Vec4>{globals::kSunDirections + 0x10u};
        sdk::sceVu0RotMatrixZ(turn.address, identity.address, (twoPi * fromInt(city->clock)) / ps2f(86400.0f) - pi);
        sdk::sceVu0RotMatrixX(tilt.address, identity.address, eighthPi);
        Mat4_MulVu0(turn, tilt, turn);
        Math_MulMatVecVu0(dir0, turn, dir0);
        Math_MulMatVecVu0(dir1, turn, dir1);
        Camera &base = camera->base;
        base.lightDir[0] = *dir0;
        setColour(base.lightRgb[0], globals::kLightColourBySlot0);
        base.lightDir[1] = *dir1;
        setColour(base.lightRgb[1], globals::kLightColourBySlot1);
        base.lightDir[2].x = 0.0f;
        base.lightDir[2].y = one;
        base.lightDir[2].z = 0.0f;
        base.lightDir[2].w = one;
        base.lightRgb[2].x = 0.2f;
        base.lightRgb[2].y = 0.2f;
        base.lightRgb[2].z = 0.2f;
        base.lightRgb[2].w = one;
        setColour(base.ambient, globals::kAmbientBySlot);
        Camera_UpdateLightMatrices(GuestPtr<Camera>{camera.address});

        const auto skyByte = [&](uint32_t table, uint32_t lane) { return sdk::fptoui(ps2f(256.0f) * blend(table, lane)); };
        const uint32_t topR = skyByte(globals::kSkyColourBySlotA, 0);
        const uint32_t topG = skyByte(globals::kSkyColourBySlotA, 1);
        const uint32_t topB = skyByte(globals::kSkyColourBySlotA, 2);
        const uint32_t lowR = skyByte(globals::kSkyColourBySlotB, 0);
        const uint32_t lowG = skyByte(globals::kSkyColourBySlotB, 1);
        const uint32_t lowB = skyByte(globals::kSkyColourBySlotB, 2);
        // The words of the sky's packets (mm_Sky_BuildPackets) that change each frame.
        uint32_t *const bands = camera->skyBands, *const picture = camera->skyPicture, *const glow = camera->skyGlow;
        const auto putFloat = [](uint32_t &word, ps2f value) { word = std::bit_cast<uint32_t>(static_cast<float>(value)); };
        const uint32_t lowColour = lowR | lowG << 8 | lowB << 16 | 0x80000000u;
        bands[12] = topR | topG << 8 | topB << 16 | 0x80000000u; // RGBAQ: the top colour
        bands[24] = lowColour;                                   // RGBAQ: the low colour
        Camera_SetFogColour(GuestPtr<Camera>{camera.address}, static_cast<int32_t>(bands[24]));

        vf(4) = load(GuestPtr<Vec4>::of(base.target));
        vf(5) = load(GuestPtr<Vec4>::of(base.eye));
        set(vf(4), sub(vf(4), vf(5)), XYZW);
        store(view, vf(4));
        Vec3_Normalize(view, view);
        int horizon = static_cast<int>(0u - static_cast<uint32_t>(sdk::fptosi(ps2f(2048.0f) * view->y)));
        if (horizon < -0x400)
            horizon = -0x400;
        else if (!(horizon < 0x201))
            horizon = 0x200;
        const uint32_t high = static_cast<uint32_t>(horizon) << 16;
        bands[16] = high + 0x77006C00u; // XYZ2: the band edges, raised by the pitch
        bands[20] = high + 0x77009400u;
        bands[28] = high + 0x7E006C00u;
        bands[32] = high + 0x7E009400u;

        const int scroll = globals::timeOfDayFrames.get() % 0x10E00;
        const ps2f heading = sdk::atan2f(-view->x, -view->z);
        ps2f angle = (scrollStep * fromInt(scroll) - pi) + heading;
        if (!(angle <= pi))
            angle = angle - twoPi;
        else if (angle <= -pi)
            angle = angle + twoPi;
        const ps2f scrollUnits = toUnits * angle;
        putFloat(picture[20], scrollUnits); // ST: the picture's left and right s, scrolled
        putFloat(picture[28], one + scrollUnits);
        const uint32_t lift = static_cast<uint32_t>(sdk::fptosi(ps2f(4096.0f) * -view->y)) << 16;
        picture[24] = lift + 0x70806A00u; // XYZ2: the corners, raised by the pitch
        picture[32] = lift + 0x81009400u;
        glow[28] = lift + 0x70806A00u;
        glow[36] = lift + 0x81009400u;
        picture[8] = lowColour; // RGBAQ: the picture blends into the low colour
        const ps2f turnUnits = toUnits * heading;
        putFloat(glow[24], turnUnits); // ST: the glow turns with the view
        putFloat(glow[32], one + turnUnits);
        int shimmer = globals::timeOfDayFrames.get() % 30;
        if (!(shimmer < 15))
            shimmer = 30 - shimmer;
        const uint32_t grey = 0xEAu - (topB + static_cast<uint32_t>(shimmer) * 2u);
        glow[12] = grey << 24 | grey << 16 | grey << 8 | grey; // the glow's colour
    }

    // The city camera each frame (heights grow downwards). The projection is reset, then the pad steps the zoom level:
    // L1 or R1 out to 3, L2 or R2 in to 0. Each level has an eye offset in the player's frame, from the clear weather
    // table or the other one, blended over the last two hours of a day before bad weather and the first two after it.
    // At levels 2 and 3 the offset shortens while the player stands above ground level (y below 0), down to level 3's.
    // The wanted eye stays no higher than level 3's height and at least 0.6 above the ground, and the camera's eye
    // moves towards it by at most 0.8 a frame (0.1 in mode 13): height first, rising 1.5 times as fast, while sinking
    // lets the sideways step grow by 1.3. Level 0 holds the eye 0.5 above the player. The target is 0.7 above the
    // player at levels 2 and 3; at 0 and 1 it is 2 ahead of the player (level 1 at that point's height), eased a fifth
    // of the way a frame to 0.7 above the ground there (level 0: two thirds of the eye's height less 0.5, if that is
    // higher, and at once while the player jumps), and at least 0.2 above zero. The fog's far distance is interpolated
    // by the eye's height between the levels' heights, its near distance 3 closer, and 14 more in bad weather (ramped
    // over the same two hours). The original's frame is reserved whole: the level table sits at sp + 0xF0 and the fog
    // search reads past it.
    void CityCamera_Update(GuestPtr<CityCamera> camera, GuestPtr<CityScene> city)
    {
        using namespace vu0;
        port::GuestFrame<0x150> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> playerMatrix{sp + 0x50u}, turn{sp + 0x90u}, position{sp + 0xD0u}, wanted{sp + 0xE0u};
        const GuestPtr<Vec4> levels{sp + 0xF0u}, ahead{sp + 0x130u}, distance{sp + 0x140u};
        Camera &base = camera->base;
        const GuestPtr<Camera> cam = GuestPtr<Camera>::of(base);
        base.viewWidth = 2046.0f;
        base.viewHeight = 2046.0f;
        base.unk_1D8 = 1.0f;
        base.unk_1DC = 10.0f;
        base.depthMin = 16770000.0f;
        base.zNear = 0.1f;
        Camera_UpdateProjection(cam);
        Player_GetMatrix(city->player, playerMatrix);
        if ((Pad_Pressed(0) & pad::kL1) != 0 || (Pad_Pressed(0) & pad::kR1) != 0)
        {
            camera->zoomLevel = camera->zoomLevel + 1;
            if (!(camera->zoomLevel < 4))
                camera->zoomLevel = 3;
        }
        if ((Pad_Pressed(0) & pad::kL2) != 0 || (Pad_Pressed(0) & pad::kR2) != 0)
        {
            camera->zoomLevel = camera->zoomLevel - 1;
            if (camera->zoomLevel < 0)
                camera->zoomLevel = 0;
        }
        // Mouse look (enhance.h): the wheel steps the zoom level as the shoulder buttons do; a new level starts at its own
        // height angle.
        if (const int steps = port::enhance::mouseZoom(); steps != 0)
            camera->zoomLevel = std::clamp(camera->zoomLevel + steps, 0, 3);
        static int s_lastZoom = -1;
        if (camera->zoomLevel != s_lastZoom)
        {
            s_lastZoom = camera->zoomLevel;
            port::enhance::mouseResetPitch();
        }

        const ps2f slotLength = 7200.0f, one = 1.0f;
        const auto copyLevels = [&](uint32_t table) {
            for (int i = 0; i < 4; ++i)
                levels[i] = GuestPtr<Vec4>{table}[i];
        };
        const auto blendLevels = [&](uint32_t from, uint32_t to, ps2f t) {
            const ps2f keep = one - t;
            for (int i = 0; i < 4; ++i)
            {
                const Vec4 &a = GuestPtr<Vec4>{from}[i], &b = GuestPtr<Vec4>{to}[i];
                levels[i].x = keep * a.x + t * b.x;
                levels[i].y = keep * a.y + t * b.y;
                levels[i].z = keep * a.z + t * b.z;
                levels[i].w = one;
            }
        };
        const bool lateBeforeWeather = city->weatherTomorrow != 0 && city->clock > clockTime(22);
        const bool earlyAfterWeather = city->weatherYesterday != 0 && city->clock < clockTime(2);
        if (city->weatherToday != 0)
            copyLevels(globals::kCameraLevelsWeather);
        else if (lateBeforeWeather)
            blendLevels(globals::kCameraLevelsClear, globals::kCameraLevelsWeather, fromInt(city->clock - clockTime(22)) / slotLength);
        else if (earlyAfterWeather)
            blendLevels(globals::kCameraLevelsWeather, globals::kCameraLevelsClear, fromInt(city->clock) / slotLength);
        else
            copyLevels(globals::kCameraLevelsClear);

        // The player's matrix without its translation, and its position.
        turn[0] = playerMatrix[0];
        turn[1] = playerMatrix[1];
        turn[2] = playerMatrix[2];
        store(turn + 3, vf(0));
        *position = playerMatrix[3];
        const int zoom = camera->zoomLevel;
        *wanted = levels[zoom];
        if (!(zoom < 2) && position->y < ps2f(0.0f))
        {
            const ps2f z = wanted->z + position->y;
            wanted->z = z;
            if (z < levels[3].z)
                wanted->z = levels[3].z;
        }
        // Mouse look (enhance.h): the eye swung up or down over the player, its distance kept, its height angle between 5
        // and 88 degrees (heights grow downwards, the eye sits behind at +z).
        if (const float pitch = port::enhance::mousePitch(); pitch != 0.0f)
        {
            const float up = -static_cast<float>(wanted->y), back = static_cast<float>(wanted->z);
            const float reach = std::sqrt(up * up + back * back);
            const float angle = std::clamp(std::atan2(up, back) + pitch, 0.087f, 1.536f);
            wanted->y = ps2f(-reach * std::sin(angle));
            wanted->z = ps2f(reach * std::cos(angle));
        }
        if (port::enhance::mouseScripted()) // the eye's angle and distance, logged when they change
        {
            const float up = -static_cast<float>(wanted->y), back = static_cast<float>(wanted->z);
            const float degrees = std::atan2(up, back) * 57.29578f, reach = std::sqrt(up * up + back * back);
            static float s_loggedDegrees = -1000.0f;
            static int s_loggedZoom = -1;
            if (std::fabs(degrees - s_loggedDegrees) > 0.01f || camera->zoomLevel != s_loggedZoom)
            {
                s_loggedDegrees = degrees;
                s_loggedZoom = camera->zoomLevel;
                std::fprintf(stderr, "[mm] mouse camera: zoom %d, eye at %.2f degrees, %.3f away\n", camera->zoomLevel, degrees, reach);
            }
        }
        Math_MulMatVecVu0(wanted, turn, wanted);
        vf(4) = load(position);
        vf(5) = load(wanted);
        set(vf(4), add(vf(4), vf(5)), XYZW);
        store(wanted, vf(4));
        if (wanted->y < levels[3].y)
            wanted->y = levels[3].y;
        const ps2f eyeGround = Map_SampleHeight(city->map, wanted->x, wanted->z) - ps2f(0.6f);
        if (!(wanted->y <= eyeGround))
            wanted->y = eyeGround;

        ps2f step = 0.8f;
        if (CityScene_GetMode(city) == 13)
            step = 0.1f;
        vf(4) = load(GuestPtr<Vec4>::of(base.eye));
        vf(5) = load(wanted);
        set(vf(6), sub(vf(5), vf(4)), XYZW);
        set(vf(7), mul(vf(6), vf(6)), XYZ);
        set(vf(8), add(vf(7), lane(vf(7), 1)), X);
        set(vf(8), add(vf(8), lane(vf(7), 2)), X);
        q() = sqrtQ(x(vf(8)));
        set(vf(9), add(vf(0), _mm_set1_ps(q())), XYZW);
        store(distance, vf(9));
        if (distance->x <= step)
            step = distance->x;
        if (zoom == 0)
            base.eye.y = playerMatrix[3].y - ps2f(0.5f);
        else
        {
            const ps2f y = base.eye.y;
            if (!(y <= wanted->y))
            {
                const ps2f risen = y - ps2f(1.5f) * step;
                base.eye.y = risen;
                if (risen < wanted->y)
                    base.eye.y = wanted->y;
            }
            else if (y < wanted->y)
            {
                const ps2f sunk = y + step;
                base.eye.y = sunk;
                if (!(sunk <= wanted->y))
                    base.eye.y = wanted->y;
                step = step * ps2f(1.3f);
            }
        }
        const auto approach = [&](ps2f &value, ps2f goal) {
            const ps2f v = value;
            if (!(v <= goal))
            {
                value = v - step;
                if (value < goal)
                    value = goal;
            }
            else if (v < goal)
            {
                value = v + step;
                if (!(value <= goal))
                    value = goal;
            }
        };
        approach(base.eye.x, wanted->x);
        approach(base.eye.z, wanted->z);

        if (!(zoom < 2))
        {
            base.target = *position;
            base.target.y = base.target.y - ps2f(0.7f);
        }
        else
        {
            *ahead = *GuestPtr<Vec4>{globals::kCameraLookAhead};
            Math_MulMatVecVu0(ahead, turn, ahead);
            base.target.x = position->x + ahead->x;
            base.target.z = position->z + ahead->z;
            if (zoom == 1)
                base.target.y = position->y + ahead->y;
            const ps2f targetGround = Map_SampleHeight(city->map, base.target.x, base.target.z) - ps2f(0.7f);
            const auto ease = [&](ps2f goal) {
                const ps2f y = base.target.y;
                if (y < goal)
                {
                    const ps2f eased = y + (goal - y) / ps2f(5.0f);
                    base.target.y = eased;
                    if (!(eased <= goal))
                        base.target.y = goal;
                }
                else if (!(y <= goal))
                {
                    const ps2f eased = y + (goal - y) / ps2f(5.0f);
                    base.target.y = eased;
                    if (eased < goal)
                        base.target.y = goal;
                }
            };
            if (zoom == 0)
            {
                ps2f goal = ps2f(2.0f) * (base.eye.y / ps2f(3.0f)) - ps2f(0.5f);
                if (!(goal <= targetGround))
                    goal = targetGround;
                if (ps2f(0.0f) == city->player->jumpSpeed)
                    ease(goal);
                else
                    base.target.y = goal;
            }
            else
                ease(targetGround);
            if (!(base.target.y <= ps2f(-0.2f)))
                base.target.y = -0.2f;
        }
        Camera_UpdateMatrices(cam);

        const ps2f eyeY = base.eye.y;
        int level = 0;
        while (eyeY < levels[level + 1].y)
            ++level;
        const ps2f low = levels[level].y;
        const ps2f u = (eyeY - low) / (levels[level + 1].y - low);
        const auto fogAt = [](int i) { return ps2f(port::load<float>(globals::kFogFarByLevel + 4u * static_cast<uint32_t>(i))); };
        const ps2f fogFar = (one - u) * fogAt(level) + u * fogAt(level + 1);
        ps2f extra = 0.0f;
        if (city->weatherToday != 0)
            extra = 14.0f;
        else if (lateBeforeWeather)
            extra = fromInt(city->clock - clockTime(22)) / ps2f(512.0f);
        else if (earlyAfterWeather)
            extra = ps2f(14.0f) - fromInt(city->clock) / ps2f(512.0f);
        Camera_SetFogRange(cam, fogFar - (ps2f(3.0f) + extra), fogFar);
        CityCamera_UpdateTimeOfDay(camera, city);
    }

    void CityCamera_SaveState(GuestPtr<CityCamera> camera, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, static_cast<int>(camera.field(&CityCamera::zoomLevel).address), 4);
        SaveFile_Write(mc, static_cast<int>(camera.field(&CityCamera::base).field(&Camera::eye).address), 0x1D4);
    }

    void CityCamera_LoadState(GuestPtr<CityCamera> camera, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, static_cast<int>(GuestPtr<int32_t>::of(camera->zoomLevel).address), 4);
        SaveFile_Read(mc, static_cast<int>(GuestPtr<Vec4>::of(camera->base.eye).address), 0x1D4);
    }

    GuestPtr<CityCamera> CityCamera_DeletingDtor(GuestPtr<CityCamera> camera, int16_t deleteFlag)
    {
        if (camera)
        {
            Camera_DeletingDtor(GuestPtr<Camera>{camera.address}, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(camera.address);
        }
        return camera;
    }

    // ---- the sky

    // The sky's three packets in the city camera, filled in each frame by mm_CityCamera_UpdateTimeOfDay: skyBands, a
    // gouraud strip of two bands (colours in its fourth and seventh quadwords); skyPicture, a blended sprite of the 512 x 128
    // 4-bit texture at block 0x3EAE (palette 0x3F2E); skyGlow, an additive sprite (ALPHA 0x48, fixed 0x30) of
    // the 256 x 128 texture at 0x3F2F (palette 0x3F6F), the usual blend (0x44) restored after it. The sprites'
    // ST and heights are rewritten later.
    void Sky_BuildPackets(GuestPtr<CityCamera> camera)
    {
        const auto tex0 = [](uint32_t block, uint32_t width, int log2W, int log2H, uint32_t palette) {
            return block | (static_cast<uint64_t>(width) << 14) | (0x14ull << 20) | (static_cast<uint64_t>(log2W & 0xF) << 26) |
                   (static_cast<uint64_t>(log2H & 0xF) << 30) | (1ull << 34) | (static_cast<uint64_t>(palette) << 37) | (1ull << 61);
        };
        const int skyW = Math_Log2(0x200), skyH = Math_Log2(0x80);
        const uint64_t skyTex = tex0(0x3EAE, 8, skyW, skyH, 0x3F2E);
        const int glowW = Math_Log2(0x100), glowH = Math_Log2(0x80);
        const uint64_t glowTex = tex0(0x3F2F, 4, glowW, glowH, 0x3F6F);
        const uint32_t words[] = {
            // skyBands: the bands
            0x1000000Au, 0, 0x11000000u, 0x5000000Au,                         // cnt 10; VIF flush, direct 10
            0x00008009u, 0x10000000u, 0x0000000Eu, 0,                         // GIF tag: 9 loops, eop, A+D
            0x0Cu, 0, 0, 0,                                                   // PRIM: gouraud triangle strip
            0x80800000u, 0x3F800000u, 0x01u, 0,                               // RGBAQ: the top colour
            0x79006C00u, 1, 0x04u, 0,                                         // XYZ2 (heights from the view's pitch)
            0x79009400u, 1, 0x04u, 0,
            0x80000000u, 0x3F800000u, 0x01u, 0,                               // RGBAQ: the low colour
            0x7E006C00u, 1, 0x04u, 0,
            0x7E009400u, 1, 0x04u, 0,
            0x87006C00u, 1, 0x04u, 0,
            0x87009400u, 1, 0x04u, 0,
            0x60000000u, 0, 0, 0,                                             // ret
            // skyPicture: the sky texture
            0x10000008u, 0, 0x11000000u, 0x50000008u,                         // cnt 8; flush, direct 8
            0x00008007u, 0x10000000u, 0x0000000Eu, 0,                         // GIF tag: 7 loops, eop, A+D
            0x70808080u, 0x3F800000u, 0x01u, 0,                               // RGBAQ
            static_cast<uint32_t>(skyTex), static_cast<uint32_t>(skyTex >> 32), 0x06u, 0, // TEX0_1
            0x56u, 0, 0, 0,                                                   // PRIM: blended textured sprite
            0, 0, 0x02u, 0,                                                   // ST (the scroll)
            0x79006C00u, 1, 0x04u, 0,                                         // XYZ2
            0x3F800000u, 0x3F800000u, 0x02u, 0,                               // ST
            0x80009400u, 1, 0x04u, 0,                                         // XYZ2
            0x60000000u, 0, 0, 0,                                             // ret
            // skyGlow: the glow
            0x1000000Au, 0, 0x11000000u, 0x5000000Au,                         // cnt 10; flush, direct 10
            0x00008009u, 0x10000000u, 0x0000000Eu, 0,                         // GIF tag: 9 loops, eop, A+D
            0x48u, 0x30u, 0x42u, 0,                                           // ALPHA_1: additive, fixed 0x30
            0xFFFFFFFFu, 0x3F800000u, 0x01u, 0,                               // RGBAQ
            static_cast<uint32_t>(glowTex), static_cast<uint32_t>(glowTex >> 32), 0x06u, 0, // TEX0_1
            0x56u, 0, 0, 0,                                                   // PRIM
            0, 0, 0x02u, 0,                                                   // ST (the heading)
            0x79006C00u, 1, 0x04u, 0,                                         // XYZ2
            0x3F800000u, 0x3F800000u, 0x02u, 0,                               // ST
            0x80009400u, 1, 0x04u, 0,                                         // XYZ2
            0x44u, 0x20u, 0x42u, 0,                                           // ALPHA_1: the usual blend
            0x60000000u, 0, 0, 0,                                             // ret
        };
        const GuestPtr<uint32_t> p = camera.field(&CityCamera::skyBands);
        for (int32_t i = 0; i < static_cast<int32_t>(sizeof(words) / sizeof(words[0])); ++i)
            p[i] = words[i];
    }

    // The three sky packets built into the city camera.
    void Sky_Draw(GuestPtr<CityCamera> camera)
    {
        Dma_AppendCall(static_cast<int>(addressOf(camera->skyBands)));
        Dma_AppendCall(static_cast<int>(addressOf(camera->skyGlow)));
        Dma_AppendCall(static_cast<int>(addressOf(camera->skyPicture)));
    }

    // Loads the sky model (file 0x1B7F50) and drops it again at once, then sends an image transfer to the GS (BITBLTBUF,
    // TRXPOS, TRXREG and TRXDIR set up, then the data at 0x1B0DD0) straight to VIF1.
    void Sky_Load()
    {
        port::GuestFrame<0xA0> frame;
        const uint32_t packet = frame.ptr().address + 0x10u;
        uint32_t model = sdk::operator_new(0x60u);
        if (model != 0u)
            model = A3DObject_Load(GuestPtr<A3DObject>{model}, static_cast<int>(globals::kPathSkyA3d), 1).address;
        A3DObject_dtor(GuestPtr<A3DObject>{model}, 1);
        const uint32_t words[] = {0x10000006u, 0u, 0x11000000u, 0x50000006u,
                                  4u, 0x10000000u, 0xEu, 0u,
                                  0u, 0u, 0x51u, 0u,
                                  8u, 2u, 0x52u, 0u,
                                  0u, 0x13F2Eu, 0x50u, 0u,
                                  0u, 0u, 0x53u, 0u,
                                  0x8004u, 0x08000000u, 0u, 0u,
                                  0x30000004u, globals::kSkyUpload, 0u, 0x50000004u,
                                  0x60000000u, 0u, 0u, 0u};
        for (uint32_t i = 0; i < 36u; ++i)
            port::store<uint32_t>(packet + 4u * i, words[i]);
        Dma_KickVif1Now(packet);
    }

    PORT_FN(Camera_ctor);
    PORT_FN(Camera_SetEyeTarget);
    PORT_FN(Camera_UpdateLightMatrices);
    PORT_FN(Camera_UpdateMatrices);
    PORT_FN(Camera_UpdateProjection);
    PORT_FN(Camera_SetFogRange);
    PORT_FN(Camera_BuildPacket);
    PORT_FN(Camera_SetFogColour);
    PORT_FN(Camera_DeletingDtor);
    PORT_FN(CityCamera_BaseCtor);
    PORT_FN(CityCamera_ctor);
    PORT_FN(CityCamera_GetZoomLevel);
    PORT_FN(CityCamera_UpdateTimeOfDay);
    PORT_FN(CityCamera_Update);
    PORT_FN(CityCamera_SaveState);
    PORT_FN(CityCamera_LoadState);
    PORT_FN(CityCamera_DeletingDtor);
    PORT_FN(Sky_BuildPackets);
    PORT_FN(Sky_Draw);
    PORT_FN(Sky_Load);
}
