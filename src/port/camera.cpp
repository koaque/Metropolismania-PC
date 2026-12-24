// The camera: the view, projection, fog and light matrices, the city camera that follows the player and the clock, and the
// sky behind it.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "interface.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>

namespace mm
{
    using namespace packet;

    namespace
    {
        // What a save keeps of the camera: the eye up to the fog's near distance.
        constexpr int kSavedCameraBytes = offsetof(Camera, fogFar) - offsetof(Camera, eye);
    }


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
        const GuestPtr<Vec4> direction = frame.local<Vec4>(0x20);
        const auto at = [](const Vec4 &v) { return ptrTo(v); };
        const auto set4 = [](Vec4 &v, float x, float y, float z, float w) {
            v.x = x;
            v.y = y;
            v.z = z;
            v.w = w;
        };
        BaseObject_ctor(camera);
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
        subtractVectors(direction, ptrTo(camera->target), ptrTo(camera->eye));
        Vec3_Normalize(direction, direction);
        sdk::sceVu0CameraMatrix(at(camera->view[0]), at(camera->eye), direction, at(camera->up));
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
        const auto at = [](const Vec4 &v) { return ptrTo(v); };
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
        const auto at = [](const Vec4 &v) { return ptrTo(v); };
        port::GuestLocal<Vec4> direction;
        subtractVectors(direction, ptrTo(camera->target), ptrTo(camera->eye));
        unitVector(direction, load(direction));
        sdk::sceVu0CameraMatrix(at(camera->view[0]), at(camera->eye), direction.ptr(), at(camera->up));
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
        const auto matrix = [](Vec4 &row0Of) { return ptrTo(row0Of); };

        sdk::sceVu0UnitMatrix(matrix(camera->screenA[0]));
        camera->screenA[0].x = camera->distance;
        camera->screenA[1].y = camera->distance;
        camera->screenA[2].z = 0.0f;
        camera->screenA[3].w = 0.0f;
        camera->screenA[3].z = 1.0f;
        camera->screenA[2].w = 1.0f;
        const GuestPtr<Vec4> scale = row0.ptr();
        sdk::sceVu0UnitMatrix(scale);
        scale[0].x = camera->scaleX;
        scale[1].y = camera->scaleY;
        scale[2].z = zFar * zNear * (-depthMax + depthMin) / span;
        scale[3].x = camera->centreX;
        scale[3].y = camera->centreY;
        scale[3].z = depthOffset;
        sdk::sceVu0MulMatrix(matrix(camera->screenA[0]), scale, matrix(camera->screenA[0]));

        sdk::sceVu0UnitMatrix(matrix(camera->screenB[0]));
        camera->screenB[0].x = 2.0f * camera->zNear / (halfWidth + halfWidth);
        camera->screenB[1].y = 2.0f * camera->zNear / (halfHeight + halfHeight);
        camera->screenB[2].z = (camera->zFar + camera->zNear) / (camera->zFar - camera->zNear);
        camera->screenB[3].z = -2.0f * (camera->zFar * camera->zNear) / (camera->zFar - camera->zNear);
        camera->screenB[2].w = 1.0f;
        camera->screenB[3].w = 0.0f;

        sdk::sceVu0UnitMatrix(matrix(camera->screenC[0]));
        camera->screenC[0].x = halfWidth * (camera->distance * camera->scaleX) / camera->zNear;
        camera->screenC[1].y = halfHeight * (camera->distance * camera->scaleY) / camera->zNear;
        camera->screenC[2].z = (-camera->depthMin + camera->depthMax) / 2.0f;
        camera->screenC[3].z = (camera->depthMin + camera->depthMax) / 2.0f;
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
        ps2f offset = -255.0f * (fogFar + fogNear);
        offset /= range;
        ps2f scale = fogFar * fogNear;
        scale *= 255.0f;
        offset = 255.0f + offset;
        scale /= range;
        camera->fogA = Vec4{0.0f, 0.0f, 0.0f, offset / 2.0f};
        camera->fogB = Vec4{0.0f, 0.0f, 0.0f, scale};
    }

    // The camera's VU1 packet, built in the packet buffer: a DMA cnt with a GIF A+D write of 0 to GS register
    // 0x3D (FOGCOL, the fog colour: mm_Camera_SetFogColour sets it), a ref to the camera's 0x12 quadwords from its
    // first screen matrix (both screen matrices, the light matrices, the fog vectors) unpacked to VU1 address 0, and a ret.
    void Camera_BuildPacket(GuestPtr<Camera> camera)
    {
        camera->packet = PacketBuf_Tell();
        const GuestPtr<uint32_t> p = camera->packet;
        const uint32_t words[20] = {
            cnt(2), 0, vif::kFlush, vif::direct(2),
            gif::last(1), gif::kOneRegister, gif::kAd, 0,
            0, 0, 0x0000003Du, 0,                                            // register 0x3D = 0
            ref(18), tagAddress(camera->worldScreenA), vif::kWhole, vif::unpack(18, 0),
            kRet, 0, 0, 0,
        };
        for (uint32_t i = 0; i < 20; ++i)
            p[i] = words[i];
        PacketBuf_Seek(p + 20);
    }

    // Word 8 of the camera's packet (mm_Camera_BuildPacket): the data of the GS register 0x3D (FOGCOL), the fog colour.
    void Camera_SetFogColour(GuestPtr<Camera> camera, int colour) { camera->packet[8] = colour; }

    GuestPtr<Camera> Camera_DeletingDtor(GuestPtr<Camera> camera, int16_t deleteFlag)
    {
        if (camera)
        {
            BaseObject_dtor(camera, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(camera);
        }
        return camera;
    }

    // ---- the city camera

    // The camera, the sky load and the sky packets.
    GuestPtr<CityCamera> CityCamera_BaseCtor(GuestPtr<CityCamera> camera)
    {
        port::GuestFrame<0x20> frame; // the original's frame: the sky packet's address lands in the DMA chain
        Camera_ctor(camera.as<Camera>());
        Sky_Load();
        Sky_BuildPackets(camera);
        return camera;
    }

    GuestPtr<CityCamera> CityCamera_ctor(GuestPtr<CityCamera> camera)
    {
        port::GuestFrame<0x20> frame;
        CityCamera_BaseCtor(camera);
        camera->base.eye = Vec4{0.0f, -29.0f, 1.6f, 1.0f};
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
        if (-1.15f < height)
            return 0;
        if (-7.1f < height)
            return 1;
        return 2;
    }

    // The city's lights and sky by the clock, each frame. The tables hold twelve two-hour slots per day (and
    // twelve more for weather other than clear); every colour is blended between this slot's and the next
    // slot's entry by the seconds t into the slot, ((7200 - t) x this + t x next) / 7200. Lights 0 and 1 point along (0, 1, 0) and (0, -1,
    // 0) turned by the day's angle about z and pi/8 about x, light 2 straight up in 0.2 grey, and the light matrices follow. The sky packet
    // (skyBands) gets its two colours (x 256 as GS bytes), its horizon from the view's pitch, its scroll from a frame counter and the
    // view's heading, and a shimmering grey. The original's frame is reserved whole.
    void CityCamera_UpdateTimeOfDay(GuestPtr<CityCamera> camera, GuestPtr<CityScene> city)
    {
        using namespace vu0;
        port::GuestFrame<0x170> frame;
        const GuestPtr<Vec4> dir0 = frame.local<Vec4>(0xC0), dir1 = frame.local<Vec4>(0xD0), turn = frame.local<Vec4>(0xE0),
                             tilt = frame.local<Vec4>(0x120), view = frame.local<Vec4>(0x160);
        const GuestPtr<Vec4> identity{globals::kIdentityMatrix};
        // The float constants of the original: pi, 2 pi, pi/8, the scroll step (2 pi per 69120 frames) and 3/pi.
        const ps2f pi = 3.1415927f, twoPi = 6.2831855f, eighthPi = 0.3926991f;
        const ps2f scrollStep = 0.00009090257f, toUnits = 0.95492965f, one = 1.0f;
        if (globals::timeOfDayStarted == 0)
        {
            globals::timeOfDayFrames = 0;
            globals::timeOfDayStarted = 1;
        }
        ++globals::timeOfDayFrames;
        const ps2f slotLength = 7200.0f;
        const ps2f t = sdk::fmodf(fromInt(city->clock), slotLength);
        int slot = city->clock / 7200;
        int next = slot + 1;
        if (next >= 12)
            next -= 12;
        if (city->weatherToday != weather::kClear)
        {
            slot += 12;
            next += 12;
        }
        // A table has three colours' lanes for each slot.
        const auto blend = [&](GuestPtr<ps2f> table, int lane) {
            const ps2f now = table[3 * slot + lane];
            const ps2f later = table[3 * next + lane];
            return ((slotLength - t) * now + t * later) / slotLength;
        };
        const auto setColour = [&](Vec4 &out, GuestPtr<ps2f> table) {
            out.x = blend(table, 0);
            out.y = blend(table, 1);
            out.z = blend(table, 2);
            out.w = one;
        };

        *dir0 = *globals::kSunDirections;
        *dir1 = *(globals::kSunDirections + 1);
        sdk::sceVu0RotMatrixZ(turn, identity, (twoPi * fromInt(city->clock)) / 86400.0f - pi);
        sdk::sceVu0RotMatrixX(tilt, identity, eighthPi);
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
        Camera_UpdateLightMatrices(camera.as<Camera>());

        const auto skyByte = [&](GuestPtr<ps2f> table, int lane) { return sdk::fptoui(256.0f * blend(table, lane)); };
        const uint32_t topR = skyByte(globals::kSkyColourBySlotA, 0);
        const uint32_t topG = skyByte(globals::kSkyColourBySlotA, 1);
        const uint32_t topB = skyByte(globals::kSkyColourBySlotA, 2);
        const uint32_t lowR = skyByte(globals::kSkyColourBySlotB, 0);
        const uint32_t lowG = skyByte(globals::kSkyColourBySlotB, 1);
        const uint32_t lowB = skyByte(globals::kSkyColourBySlotB, 2);
        // The words of the sky's packets (mm_Sky_BuildPackets) that change each frame.
        SkyBands &bands = camera->skyBands;
        SkyPicture &picture = camera->skyPicture;
        SkyGlow &glow = camera->skyGlow;
        const auto putFloat = [](uint32_t &word, ps2f value) { word = std::bit_cast<uint32_t>(static_cast<float>(value)); };
        const uint32_t lowColour = lowR | lowG << 8 | lowB << 16 | 0x80000000u;
        bands.topColour[0] = topR | topG << 8 | topB << 16 | 0x80000000u;
        bands.lowColour[0] = lowColour;
        Camera_SetFogColour(camera.as<Camera>(), bands.lowColour[0]);

        subtractVectors(view, ptrTo(base.target), ptrTo(base.eye));
        Vec3_Normalize(view, view);
        int horizon = 0 - static_cast<uint32_t>(sdk::fptosi(2048.0f * view->y));
        horizon = std::clamp(horizon, -1024, 512);
        const uint32_t high = static_cast<uint32_t>(horizon) << 16;
        bands.topLeft[0] = high + screen::xy(0, -32); // the bands' edges, raised by the pitch
        bands.topRight[0] = high + screen::xy(640, -32);
        bands.middleLeft[0] = high + screen::xy(0, 80);
        bands.middleRight[0] = high + screen::xy(640, 80);

        const int scroll = globals::timeOfDayFrames % 69120;
        const ps2f heading = sdk::atan2f(-view->x, -view->z);
        ps2f angle = (scrollStep * fromInt(scroll) - pi) + heading;
        if (!(angle <= pi))
            angle -= twoPi;
        else if (angle <= -pi)
            angle += twoPi;
        const ps2f scrollUnits = toUnits * angle;
        putFloat(picture.st0[0], scrollUnits); // the picture's left and right s, scrolled
        putFloat(picture.st1[0], one + scrollUnits);
        const uint32_t lift = static_cast<uint32_t>(sdk::fptosi(4096.0f * -view->y)) << 16;
        picture.xy0[0] = lift + screen::xy(-32, -136); // the corners, raised by the pitch
        picture.xy1[0] = lift + screen::xy(640, 128);
        glow.xy0[0] = lift + screen::xy(-32, -136);
        glow.xy1[0] = lift + screen::xy(640, 128);
        picture.colour[0] = lowColour; // the picture blends into the low colour
        const ps2f turnUnits = toUnits * heading;
        putFloat(glow.st0[0], turnUnits); // the glow turns with the view
        putFloat(glow.st1[0], one + turnUnits);
        int shimmer = globals::timeOfDayFrames % 30;
        if (shimmer >= 15)
            shimmer = 30 - shimmer;
        const uint32_t grey = 234 - (topB + static_cast<uint32_t>(shimmer) * 2);
        glow.colour[0] = grey << 24 | grey << 16 | grey << 8 | grey; // the glow's colour
    }

    namespace
    {
        // L1 or R1 steps the zoom level out to 3, L2 or R2 in to 0, and so does the mouse's wheel.
        void stepZoom(GuestPtr<CityCamera> camera)
        {
            if (padPressed(pad::kL1) || padPressed(pad::kR1))
            {
                ++camera->zoomLevel;
                if (camera->zoomLevel >= 4)
                    camera->zoomLevel = 3;
            }
            if (padPressed(pad::kL2) || padPressed(pad::kR2))
            {
                --camera->zoomLevel;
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
        }

        // The weather changes the camera over two hours: the last of a day before bad weather, and the first after it.
        bool lateBeforeWeather(GuestPtr<CityScene> city) { return city->weatherTomorrow != weather::kClear && city->clock > clockTime(22); }
        bool earlyAfterWeather(GuestPtr<CityScene> city) { return city->weatherYesterday != weather::kClear && city->clock < clockTime(2); }

        // Each zoom level's offset of the eye in the player's frame, by the weather.
        void levelsForWeather(GuestPtr<CityScene> city, GuestPtr<Vec4> levels)
        {
            const ps2f slotLength = 7200.0f, one = 1.0f;
            const auto copyLevels = [&](GuestPtr<Vec4> table) {
                for (int i = 0; i < 4; ++i)
                    levels[i] = table[i];
            };
            const auto blendLevels = [&](GuestPtr<Vec4> from, GuestPtr<Vec4> to, ps2f t) {
                const ps2f keep = one - t;
                for (int i = 0; i < 4; ++i)
                {
                    const Vec4 &a = from[i], &b = to[i];
                    levels[i].x = keep * a.x + t * b.x;
                    levels[i].y = keep * a.y + t * b.y;
                    levels[i].z = keep * a.z + t * b.z;
                    levels[i].w = one;
                }
            };
            if (city->weatherToday != weather::kClear)
                copyLevels(globals::kCameraLevelsWeather);
            else if (lateBeforeWeather(city))
                blendLevels(globals::kCameraLevelsClear, globals::kCameraLevelsWeather, fromInt(city->clock - clockTime(22)) / slotLength);
            else if (earlyAfterWeather(city))
                blendLevels(globals::kCameraLevelsWeather, globals::kCameraLevelsClear, fromInt(city->clock) / slotLength);
            else
                copyLevels(globals::kCameraLevelsClear);
        }

        // Enhancement: the mouse's share of where the eye wants to be.
        void swingByMouse(GuestPtr<CityCamera> camera, GuestPtr<Vec4> wanted)
        {
            // Mouse look (enhance.h): the eye swung up or down over the player, its distance kept, its height angle between 5
            // and 88 degrees (heights grow downwards, the eye sits behind at +z).
            if (const float pitch = port::enhance::mousePitch(); pitch != 0.0f)
            {
                const float up = -static_cast<float>(wanted->y), back = static_cast<float>(wanted->z);
                const float reach = std::sqrt(up * up + back * back);
                const float level = std::atan2(up, back);
                const float angle = std::clamp(level + pitch, port::enhance::kLowestLook, port::enhance::kHighestLook);
                port::enhance::mousePitchWas(angle - level);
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
        }

        // The eye moves towards where it wants to be by at most 0.8 a frame (0.1 on the first morning): height first, rising 1.5 times as fast,
        // while sinking lets the sideways step grow by 1.3. Level 0 holds it 0.5 above the player.
        void moveEye(Camera &base, GuestPtr<CityScene> city, int zoom, GuestPtr<Vec4> wanted, ps2f playerHeight, GuestPtr<Vec4> distance)
        {
            using namespace vu0;
            ps2f step = 0.8f;
            if (CityScene_GetMode(city) == city_mode::kFirstMorning)
                step = 0.1f;
            distanceBetween(distance, ptrTo(base.eye), wanted);
            if (distance->x <= step)
                step = distance->x;
            if (zoom == 0)
                base.eye.y = playerHeight - 0.5f;
            else
            {
                const ps2f y = base.eye.y;
                if (!(y <= wanted->y))
                {
                    const ps2f risen = y - 1.5f * step;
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
                    step *= 1.3f;
                }
            }
            const auto approach = [&](ps2f &value, ps2f goal) {
                const ps2f was = value;
                if (!(was <= goal))
                {
                    value = was - step;
                    if (value < goal)
                        value = goal;
                }
                else if (was < goal)
                {
                    value = was + step;
                    if (!(value <= goal))
                        value = goal;
                }
            };
            approach(base.eye.x, wanted->x);
            approach(base.eye.z, wanted->z);
        }

        // The target is 0.7 above the player at levels 2 and 3. At 0 and 1 it is 2 ahead of the player (level 1 at that point's height), eased
        // a fifth of the way a frame to 0.7 above the ground there (level 0: two thirds of the eye's height less 0.5, if that is higher, and
        // at once while the player jumps), and at least 0.2 above zero.
        void moveTarget(Camera &base, GuestPtr<CityScene> city, int zoom, GuestPtr<Vec4> position, GuestPtr<Vec4> turn, GuestPtr<Vec4> ahead)
        {
            if (zoom >= 2)
            {
                base.target = *position;
                base.target.y -= 0.7f;
            }
            else
            {
                *ahead = *globals::kCameraLookAhead;
                Math_MulMatVecVu0(ahead, turn, ahead);
                base.target.x = position->x + ahead->x;
                base.target.z = position->z + ahead->z;
                if (zoom == 1)
                    base.target.y = position->y + ahead->y;
                const ps2f targetGround = Map_SampleHeight(city->map, base.target.x, base.target.z) - 0.7f;
                const auto ease = [&](ps2f goal) {
                    const ps2f y = base.target.y;
                    if (y < goal)
                    {
                        const ps2f eased = y + (goal - y) / 5.0f;
                        base.target.y = eased;
                        if (!(eased <= goal))
                            base.target.y = goal;
                    }
                    else if (!(y <= goal))
                    {
                        const ps2f eased = y + (goal - y) / 5.0f;
                        base.target.y = eased;
                        if (eased < goal)
                            base.target.y = goal;
                    }
                };
                if (zoom == 0)
                {
                    ps2f goal = 2.0f * (base.eye.y / 3.0f) - ps2f(0.5f);
                    if (!(goal <= targetGround))
                        goal = targetGround;
                    if (0.0f == city->player->jumpSpeed)
                        ease(goal);
                    else
                        base.target.y = goal;
                }
                else
                    ease(targetGround);
                if (!(base.target.y <= -0.2f))
                    base.target.y = -0.2f;
            }
        }

        // The fog's far distance goes by the eye's height between the levels' heights, its near distance is 3 closer, and 14 more in bad weather
        // (ramped over the same two hours).
        void setFog(GuestPtr<Camera> camera, GuestPtr<CityScene> city, GuestPtr<Vec4> levels)
        {
            const ps2f eyeY = camera->eye.y;
            int level = 0;
            while (eyeY < levels[level + 1].y)
                ++level;
            const ps2f low = levels[level].y;
            const ps2f u = (eyeY - low) / (levels[level + 1].y - low);
            const auto fogAt = [](int i) { return ps2f(globals::fogFarByLevel[i]); };
            const ps2f fogFar = (1.0f - u) * fogAt(level) + u * fogAt(level + 1);
            ps2f extra = 0.0f;
            if (city->weatherToday != weather::kClear)
                extra = 14.0f;
            else if (lateBeforeWeather(city))
                extra = fromInt(city->clock - clockTime(22)) / 512.0f;
            else if (earlyAfterWeather(city))
                extra = 14.0f - fromInt(city->clock) / 512.0f;
            Camera_SetFogRange(camera, fogFar - (3.0f + extra), fogFar);
        }
    }

    // The city camera each frame (heights grow downwards). The projection is reset and the zoom level stepped. The wanted eye is the level's
    // offset turned with the player; at levels 2 and 3 the offset shortens while the player stands above ground level (y below 0), down to
    // level 3's. It stays no higher than level 3's height and at least 0.6 above the ground. Then the eye and the target move, and the fog and
    // the time of day follow. The original's frame is reserved whole: the level table sits at sp + 0xF0 and the fog's search reads past it.
    void CityCamera_Update(GuestPtr<CityCamera> camera, GuestPtr<CityScene> city)
    {
        using namespace vu0;
        port::GuestFrame<0x150> frame;
        const GuestPtr<Vec4> playerMatrix = frame.local<Vec4>(0x50), turn = frame.local<Vec4>(0x90), position = frame.local<Vec4>(0xD0),
                             wanted = frame.local<Vec4>(0xE0);
        const GuestPtr<Vec4> levels = frame.local<Vec4>(0xF0), ahead = frame.local<Vec4>(0x130), distance = frame.local<Vec4>(0x140);
        Camera &base = camera->base;
        const GuestPtr<Camera> cam = ptrTo(base);
        base.viewWidth = 2046.0f;
        base.viewHeight = 2046.0f;
        base.unk_1D8 = 1.0f;
        base.unk_1DC = 10.0f;
        base.depthMin = 16770000.0f;
        base.zNear = 0.1f;
        Camera_UpdateProjection(cam);
        Player_GetMatrix(city->player, playerMatrix);
        stepZoom(camera);
        levelsForWeather(city, levels);
        // The player's matrix without its translation, and its position.
        turn[0] = playerMatrix[0];
        turn[1] = playerMatrix[1];
        turn[2] = playerMatrix[2];
        store(turn + 3, vf(0));
        *position = playerMatrix[3];
        const int zoom = camera->zoomLevel;
        *wanted = levels[zoom];
        if (zoom >= 2 && position->y < 0.0f)
        {
            const ps2f z = wanted->z + position->y;
            wanted->z = z;
            if (z < levels[3].z)
                wanted->z = levels[3].z;
        }
        swingByMouse(camera, wanted);
        Math_MulMatVecVu0(wanted, turn, wanted);
        addVectors(wanted, position, wanted);
        if (wanted->y < levels[3].y)
            wanted->y = levels[3].y;
        const ps2f eyeGround = Map_SampleHeight(city->map, wanted->x, wanted->z) - 0.6f;
        if (!(wanted->y <= eyeGround))
            wanted->y = eyeGround;

        moveEye(base, city, zoom, wanted, playerMatrix[3].y, distance);
        moveTarget(base, city, zoom, position, turn, ahead);
        Camera_UpdateMatrices(cam);
        if (port::enhance::highRefresh()) // enhancement: for the pictures between two frames, turned by the mouse's newest movement
        {
            port::enhance::Look look;
            const auto keep = [](float (&to)[3], const Vec4 &from) { to[0] = static_cast<float>(from.x), to[1] = static_cast<float>(from.y), to[2] = static_cast<float>(from.z); };
            keep(look.eye, base.eye);
            keep(look.target, base.target);
            keep(look.player, *position);
            look.swings = zoom != 0;
            look.highest = static_cast<float>(levels[3].y);
            look.lowest = static_cast<float>(eyeGround);
            port::enhance::noteLook(look);
        }

        setFog(cam, city, levels);
        CityCamera_UpdateTimeOfDay(camera, city);
    }

    void CityCamera_SaveState(GuestPtr<CityCamera> camera, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, camera.field(&CityCamera::zoomLevel), 4);
        SaveFile_Write(mc, camera.field(&CityCamera::base).field(&Camera::eye), kSavedCameraBytes);
    }

    void CityCamera_LoadState(GuestPtr<CityCamera> camera, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, ptrTo(camera->zoomLevel), 4);
        SaveFile_Read(mc, ptrTo(camera->base.eye), kSavedCameraBytes);
    }

    GuestPtr<CityCamera> CityCamera_DeletingDtor(GuestPtr<CityCamera> camera, int16_t deleteFlag)
    {
        if (camera)
        {
            Camera_DeletingDtor(camera.as<Camera>(), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(camera);
        }
        return camera;
    }

    // ---- the sky

    // The sky's three packets in the city camera, filled in each frame by mm_CityCamera_UpdateTimeOfDay: skyBands, a
    // gouraud strip of two bands; skyPicture, a blended sprite of the 512 x 128
    // 4-bit texture at block 0x3EAE (palette 0x3F2E); skyGlow, an additive sprite (ALPHA 0x48, fixed 0x30) of
    // the 256 x 128 texture at 0x3F2F (palette 0x3F6F), the usual blend (0x44) restored after it. The sprites'
    // ST and heights are rewritten later.
    void Sky_BuildPackets(GuestPtr<CityCamera> camera)
    {
        const auto tex0 = [](uint32_t block, uint32_t width, int log2W, int log2H, uint32_t palette) {
            return packTex0({.tbp0 = block, .tbw = static_cast<uint32_t>(width), .psm = kPsmT4, .tw = static_cast<uint32_t>(log2W), .th = static_cast<uint32_t>(log2H),
                             .tcc = 1, .cbp = static_cast<uint32_t>(palette), .cld = 1});
        };
        const int skyW = Math_Log2(512), skyH = Math_Log2(128);
        const uint64_t skyTex = tex0(0x3EAE, 8, skyW, skyH, 0x3F2E);
        const int glowW = Math_Log2(256), glowH = Math_Log2(128);
        const uint64_t glowTex = tex0(0x3F2F, 4, glowW, glowH, 0x3F6F);
        emitWords(camera.field(&CityCamera::skyBands).as<uint32_t>(), {
            // skyBands: the bands
            cnt(10), 0, vif::kFlush, vif::direct(10),
            gif::last(9), gif::kOneRegister, gif::kAd, 0,
            prim::kTriangleStrip | prim::kGouraud, 0, kGsPrim, 0,
            0x80800000u, bitsOf(1.0f), kGsRgbaq, 0, // the top colour
            screen::xy(0, 0), 1, kGsXyzf2, 0, // the heights from the view's pitch
            screen::xy(640, 0), 1, kGsXyzf2, 0,
            0x80000000u, bitsOf(1.0f), kGsRgbaq, 0, // the low colour
            screen::xy(0, 80), 1, kGsXyzf2, 0,
            screen::xy(640, 80), 1, kGsXyzf2, 0,
            screen::xy(0, 224), 1, kGsXyzf2, 0,
            screen::xy(640, 224), 1, kGsXyzf2, 0,
            kRet, 0, 0, 0,
            // skyPicture: the sky texture
            cnt(8), 0, vif::kFlush, vif::direct(8),
            gif::last(7), gif::kOneRegister, gif::kAd, 0,
            0x70808080u, bitsOf(1.0f), kGsRgbaq, 0,
            low(skyTex), high(skyTex), kGsTex0_1, 0,
            prim::kSprite | prim::kTextured | prim::kBlended, 0, kGsPrim, 0,
            0, 0, kGsSt, 0, // the scroll
            screen::xy(0, 0), 1, kGsXyzf2, 0,
            bitsOf(1.0f), bitsOf(1.0f), kGsSt, 0,
            screen::xy(640, 112), 1, kGsXyzf2, 0,
            kRet, 0, 0, 0,
            // skyGlow: the glow
            cnt(10), 0, vif::kFlush, vif::direct(10),
            gif::last(9), gif::kOneRegister, gif::kAd, 0,
            blend::kAdd, 0x30, kGsAlpha1, 0, // additive, fixed 0x30
            0xFFFFFFFFu, bitsOf(1.0f), kGsRgbaq, 0,
            low(glowTex), high(glowTex), kGsTex0_1, 0,
            prim::kSprite | prim::kTextured | prim::kBlended, 0, kGsPrim, 0,
            0, 0, kGsSt, 0, // the heading
            screen::xy(0, 0), 1, kGsXyzf2, 0,
            bitsOf(1.0f), bitsOf(1.0f), kGsSt, 0,
            screen::xy(640, 112), 1, kGsXyzf2, 0,
            blend::kOver, 0x20, kGsAlpha1, 0, // the usual blend
            kRet, 0, 0, 0,
        });
    }

    // The three sky packets built into the city camera.
    void Sky_Draw(GuestPtr<CityCamera> camera)
    {
        Dma_AppendCall(ptrTo(camera->skyBands));
        Dma_AppendCall(ptrTo(camera->skyGlow));
        Dma_AppendCall(ptrTo(camera->skyPicture));
    }

    // Loads the sky model (file kPathSkyA3d) and drops it again at once, then sends an image transfer to the GS (BITBLTBUF,
    // TRXPOS, TRXREG and TRXDIR set up, then the data at kSkyUpload) straight to VIF1.
    void Sky_Load()
    {
        port::GuestFrame<0xA0> frame;
        const GuestPtr<uint32_t> packet = frame.local<uint32_t>(0x10);
        const GuestPtr<A3DObject> model = lifetime::create(A3DObject_Load, globals::kPathSkyA3d, 1);
        A3DObject_dtor(model, 1);
        const uint32_t words[] = {cnt(6), 0, vif::kFlush, vif::direct(6),
                                  4, gif::kOneRegister, gif::kAd, 0,
                                  0, 0, kGsTrxpos, 0,
                                  8, 2, kGsTrxreg, 0,
                                  0, destination(0x3F2E, 1, kPsmCt32), kGsBitbltbuf, 0,
                                  0, 0, kGsTrxdir, 0,
                                  gif::last(4), gif::kImage, 0, 0,
                                  ref(4), globals::kSkyUpload, 0, vif::direct(4),
                                  kRet, 0, 0, 0};
        for (uint32_t i = 0; i < 36; ++i)
            packet[i] = words[i];
        Dma_KickVif1Now(packet.address);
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
