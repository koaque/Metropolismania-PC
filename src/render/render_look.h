// Mouse look at the rate of the pictures (docs/RENDERER.md "Any frame rate"). A picture between two of the game's frames shows the
// city as its camera saw it on the way from one to the other. Meanwhile the mouse went on. LateLook turns that picture as the game
// will have it once it takes the newest movement: the view turned about the player, and the eye swung over them (camera.cpp).
//
// Every vertex reaches the GPU as a place on the screen with its depth, x, y and z divided by w, and its Q is 1 / w. So the
// place in the world is still in it, and a change of the camera is one matrix on (x, y, z, 1) / Q: from the screen of the camera
// that made the picture back to the world, and to the screen of the camera turned (render_draw.hlsl). The sky is a flat picture
// that the game slides along with the camera's direction, so it is slid by the difference.

#pragma once

#include "enhance.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace mm::render
{
    // The city's camera as the in-between VIF1 met it: its screen matrix (a row for each world axis and one for the origin) in the
    // frame, and what stood in for it, the frame before's (Vif1::adjustWorldCamera).
    struct WorldView
    {
        std::array<float, 16> now{}, before{};
        bool known = false;
    };

    // What a frame carries for it.
    struct FrameLook
    {
        port::enhance::Look before, now;
        port::enhance::Label labelBefore, label;
        WorldView view;
        float offset[2] = {}; // the drawing offset its vertices were made with
    };

    // How a batch goes with the camera (DrawState::late).
    enum LateKind : uint8_t
    {
        LateNone = 0,
        LateWorld,
        LatePlayer, // the player turns with the camera: they keep their place on the screen but for the eye's swing
        LateSky,
        LateLabel, // the cursor's name and arrow
    };

    struct LateLook
    {
        bool moves = false; // `world` and `player` do something
        float world[16] = {}, player[16] = {}; // rows, on (x, y, z, 1) / q
        // the sky: its pictures' s, and how far down its bands and its pictures go (frame pixels)
        float skyTurn = 0.0f, skyBands = 0.0f, skyPictures = 0.0f;
        float labelX = 0.0f, labelY = 0.0f; // and the label's way (frame pixels of the 4:3 HUD)
        double yaw = 0.0, pitch = 0.0; // what the picture was turned by (radians), and the way of the mouse it shows
        double shown = 0.0;
        double wayBefore = 0.0, way = 0.0; // which way the camera looks (radians about the up axis), not turned and turned
    };

    namespace look
    {
        using Matrix = std::array<double, 16>; // rows; a point is a row vector: p' = p.x row0 + p.y row1 + p.z row2 + row3

        inline Matrix product(const Matrix &a, const Matrix &b) // first a, then b
        {
            Matrix out{};
            for (size_t i = 0; i < 4; ++i)
                for (size_t j = 0; j < 4; ++j)
                    for (size_t k = 0; k < 4; ++k)
                        out[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
            return out;
        }

        inline bool inverse(Matrix a, Matrix &out)
        {
            out = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            for (size_t column = 0; column < 4; ++column)
            {
                size_t best = column;
                for (size_t row = column + 1; row < 4; ++row)
                    if (std::fabs(a[row * 4 + column]) > std::fabs(a[best * 4 + column]))
                        best = row;
                const double pivot = a[best * 4 + column];
                if (!(std::fabs(pivot) > 1e-30))
                    return false;
                for (size_t k = 0; k < 4; ++k)
                {
                    std::swap(a[best * 4 + k], a[column * 4 + k]);
                    std::swap(out[best * 4 + k], out[column * 4 + k]);
                    a[column * 4 + k] /= pivot;
                    out[column * 4 + k] /= pivot;
                }
                for (size_t row = 0; row < 4; ++row)
                {
                    if (row == column)
                        continue;
                    const double times = a[row * 4 + column];
                    for (size_t k = 0; k < 4; ++k)
                    {
                        a[row * 4 + k] -= times * a[column * 4 + k];
                        out[row * 4 + k] -= times * out[column * 4 + k];
                    }
                }
            }
            return true;
        }

        struct Point
        {
            double x = 0.0, y = 0.0, z = 0.0;
        };
        inline Point between(const float (&a)[3], const float (&b)[3], double t)
        {
            return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
        }

        // Where a camera at `eye` looking at `target` stands: camera space to the world.
        inline Matrix placeOf(const Point &eye, const Point &target)
        {
            const double fx = target.x - eye.x, fy = target.y - eye.y, fz = target.z - eye.z;
            const double length = std::sqrt(fx * fx + fy * fy + fz * fz), flat = std::sqrt(fx * fx + fz * fz);
            const double x = fx / length, y = fy / length, z = fz / length, rx = fz / flat, rz = -fx / flat;
            // right (rx, 0, rz), then the way across both, then the way it looks
            return {rx, 0.0, rz, 0.0, y * rz, z * rx - x * rz, -y * rx, 0.0, x, y, z, 0.0, eye.x, eye.y, eye.z, 1.0};
        }

        // A point turned about the player as sceVu0RotMatrixY turns the camera's place by the player's heading.
        inline Point turned(const Point &p, const Point &about, double angle)
        {
            const double x = p.x - about.x, z = p.z - about.z, c = std::cos(angle), s = std::sin(angle);
            return {about.x + x * c + z * s, p.y, about.z - x * s + z * c};
        }

        inline double wrapped(double angle)
        {
            constexpr double kTurn = 6.283185307179586;
            return angle - kTurn * std::round(angle / kTurn);
        }
    }

    // The picture at `moment` (0 the frame before, 1 the frame) with the mouse's way now at `yaw` and `pitch` (enhance.h lookTravel).
    // `wide`: how many times wider than 4:3 the camera's view is.
    inline LateLook lateLook(const FrameLook &frame, double moment, double yaw, double pitch, double wide = 1.0)
    {
        using namespace look;
        LateLook out;
        if (!frame.view.known)
            return out;
        const double t = std::clamp(moment, 0.0, 1.0);
        const auto mixed = [&](double a, double b) { return a + (b - a) * t; };
        Matrix shown{}, turnedView{}, now{};
        for (size_t i = 0; i < 16; ++i)
        {
            shown[i] = mixed(frame.view.before[i], frame.view.now[i]);
            now[i] = frame.view.now[i];
        }
        turnedView = shown;

        const port::enhance::Look &a = frame.before, &b = frame.now;
        out.shown = mixed(a.yaw, b.yaw);
        if (b.known)
        {
            // no farther than the city was drawn for, which also lets it start and end over a frame where the mouse begins or ends to turn
            const auto turn = [](const port::enhance::Look &l) { return l.on && l.turns ? l.marginX : 0.0f; };
            const auto swing = [](const port::enhance::Look &l) { return l.on && l.swings ? l.marginY : 0.0f; };
            const double mostX = mixed(turn(a), turn(b)), mostY = mixed(swing(a), swing(b));
            out.yaw = std::clamp(yaw - out.shown, -mostX, mostX);
            out.pitch = std::clamp(pitch - mixed(a.pitch, b.pitch), -mostY, mostY);
        }
        out.shown += out.yaw;
        if (out.yaw != 0.0 || out.pitch != 0.0)
        {
            const Point eye = between(a.eye, b.eye, t), target = between(a.target, b.target, t), player = between(a.player, b.player, t);
            Point swung = eye;
            if (out.pitch != 0.0)
            {
                const double x = eye.x - player.x, z = eye.z - player.z, up = player.y - eye.y, back = std::sqrt(x * x + z * z);
                const double reach = std::sqrt(up * up + back * back), level = std::atan2(up, back);
                // never past the bounds, nor back from beyond one (the ground may hold the eye outside them)
                const double angle = std::clamp(level + out.pitch, std::min<double>(level, port::enhance::kLowestLook),
                                                std::max<double>(level, port::enhance::kHighestLook));
                const double y = player.y - reach * std::sin(angle);
                swung.y = std::clamp(y, std::min<double>(eye.y, b.highest), std::max<double>(eye.y, b.lowest));
                const double far = back > 1e-6 ? reach * std::cos(angle) / back : 1.0;
                swung.x = player.x + x * far;
                swung.z = player.z + z * far;
            }
            // The world as seen from the camera moved is the world moved the other way, seen from where the camera was.
            const Matrix place = placeOf(eye, target);
            Matrix toSwung, toTurned, toWorld;
            if (!inverse(placeOf(swung, target), toSwung) ||
                !inverse(placeOf(turned(swung, player, out.yaw), turned(target, player, out.yaw)), toTurned) || !inverse(shown, toWorld))
                return LateLook{};
            turnedView = product(product(toTurned, place), shown);
            const Matrix swungView = product(product(toSwung, place), shown);
            // a vertex: x and y less the drawing offset, y in lines of the whole frame, z as a part of 2^32
            constexpr double kDepth = 1.0 / 4294967296.0;
            const double ofx = frame.offset[0], ofy = frame.offset[1];
            const Matrix toVertex = {1, 0, 0, 0, 0, 2, 0, 0, 0, 0, kDepth, 0, -ofx, -2.0 * ofy, 0, 1};
            const Matrix fromVertex = {1, 0, 0, 0, 0, 0.5, 0, 0, 0, 0, 1.0 / kDepth, 0, ofx, ofy, 0, 1};
            const auto put = [&](const Matrix &view, float (&to)[16]) {
                const Matrix whole = product(product(product(fromVertex, toWorld), view), toVertex);
                for (size_t i = 0; i < 4; ++i) // as rows on a column
                    for (size_t j = 0; j < 4; ++j)
                        to[i * 4 + j] = static_cast<float>(whole[j * 4 + i]);
            };
            put(turnedView, out.world);
            put(swungView, out.player);
            out.moves = true;
        }

        // The sky as CityCamera_UpdateTimeOfDay puts it, by the way the camera looks (the w of the screen matrix's rows): built for the
        // frame's camera, shown with this one.
        const auto way = [](const Matrix &view) {
            const Point p{view[3], view[7], view[11]};
            const double length = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
            return length > 0.0 ? Point{p.x / length, p.y / length, p.z / length} : p;
        };
        const Point from = way(now), to = way(turnedView), still = way(shown);
        out.way = std::atan2(-to.x, -to.z);
        out.wayBefore = std::atan2(-still.x, -still.z);
        const auto horizon = [](const Point &p) { return std::clamp(-2048.0 * p.y, -1024.0, 512.0); };
        constexpr double kUnitsOfTurn = 0.95492965, kFramePixels = 2.0 / 16.0; // an XYZ unit is 1/16 pixel of a field's 224 lines
        out.skyTurn = static_cast<float>(kUnitsOfTurn * wrapped(std::atan2(-to.x, -to.z) - std::atan2(-from.x, -from.z)));
        out.skyBands = static_cast<float>((horizon(to) - horizon(from)) * kFramePixels);
        out.skyPictures = static_cast<float>(-4096.0 * (to.y - from.y) * kFramePixels);

        // The label: from the whole pixel the game drew it at to where its place is now, both kept on the screen as the game keeps
        // it (CityCursor_LayoutInfo). One that stands still stays where the game has it.
        const bool stands = frame.labelBefore.on && frame.labelBefore.x == frame.label.x && frame.labelBefore.y == frame.label.y;
        if (frame.label.on && !(stands && out.yaw == 0.0 && out.pitch == 0.0))
        {
            // its place goes along too (it lies ahead of the player), unless it went over to another one
            double p[3];
            const auto step = [&](size_t i) { return std::fabs(double(frame.label.place[i]) - frame.labelBefore.place[i]); };
            const bool along = frame.labelBefore.on && std::max({step(0), step(1), step(2)}) < 1.0;
            for (size_t i = 0; i < 3; ++i)
                p[i] = along ? mixed(frame.labelBefore.place[i], frame.label.place[i]) : frame.label.place[i];
            const auto at = [&](size_t lane) {
                return p[0] * turnedView[lane] + p[1] * turnedView[4 + lane] + p[2] * turnedView[8 + lane] + turnedView[12 + lane];
            };
            if (const double w = at(3); w > 0.5)
            {
                const auto keptX = [](double x) { return std::clamp(x - 1728.0, 72.0, 596.0); };
                const auto keptY = [](double y) { return std::clamp(y - 1936.0, 22.0, 224.0); };
                out.labelX = static_cast<float>(keptX(2048.0 + (at(0) / w - 2048.0) * wide) - std::floor(keptX(frame.label.x)));
                out.labelY = static_cast<float>(2.0 * (keptY(at(1) / w) - std::floor(keptY(frame.label.y))));
            }
        }
        return out;
    }
}
