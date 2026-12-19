// Inside a home: a TalkView with a free camera (its building model, the city and the home object as its target), the walls
// and floor it collides with, and the pad input.

#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <cstddef>

namespace mm
{
    using packet::addressOf;

    namespace
    {
        GuestPtr<MyHomeView> home(GuestPtr<TalkView> view) { return GuestPtr<MyHomeView>{view.address}; }

        // MyHome_ctor's frame.
        struct HomeCtorFrame
        {
            uint8_t gap_00[0x50];
            Vec4 step;                 // +0x50 the step in from the entrance
            Vec4 turn[4];              // +0x60 the turn by the facing
        };
        static_assert(offsetof(HomeCtorFrame, step) == 0x50 && offsetof(HomeCtorFrame, turn) == 0x60 &&
                      sizeof(HomeCtorFrame) == 0xA0);
    }

    // The view of a home's inside: the walls' blob, the object, the home's size; the viewer starts at the entrance
    // (x from the tile and half the size, y 0.5 under the object's height, z by the mirrored tile row minus half the
    // size), faces by the tile's facing and steps in by size / 2 - 0.1 along that facing.
    GuestPtr<TalkView> MyHome_ctor(GuestPtr<TalkView> talkView, GuestPtr<CityScene> city, int object)
    {
        using namespace vu0;
        port::GuestFrameOf<HomeCtorFrame> frame;
        const GuestPtr<Vec4> step = frame.at(&HomeCtorFrame::step), turn = frame.at(&HomeCtorFrame::turn);
        const GuestPtr<MyHomeView> view = home(talkView);
        TalkView_ctor(talkView, city);
        view->base.base.vtable = globals::kMyHomeVtable;
        view->collision = GuestPtr<void>{port::load<uint32_t>(globals::kMyHomeBlocks)};
        view->base.targetObject = object;
        const GuestPtr<MapObject> record = Map_GetRecord(view->base.city->map, view->base.targetObject);
        const GuestPtr<BuildingType> btype = typeOf(record);
        view->size = btype->size;
        const ps2f footprint = fromInt(btype->size);
        const ps2f half = footprint / ps2f(2.0f);
        view->target.x = (fromInt(xOf(record->tile)) - ps2f(64.0f)) + half;
        view->target.y = MapObj_GetHeight(view->base.city->map, static_cast<uint32_t>(object)) - ps2f(0.5f);
        view->target.z = (fromInt(0x80 - zOf(record->tile)) - ps2f(64.0f)) - half;
        view->target.w = 1.0f;
        view->position = view->target;
        const int facing = Map_GetTileFacing(view->base.city->map, record->tile);
        port::store<uint32_t>(view.field(&MyHomeView::facing).address,
                              port::load<uint32_t>(globals::kFacingHeadings + 4u * static_cast<uint32_t>(facing)));
        sdk::sceVu0RotMatrixY(turn.address, globals::kIdentityMatrix, view->facing);
        frame->step.x = ps2f(0.0f);
        frame->step.y = ps2f(0.0f);
        frame->step.z = ps2f(0.5f) * footprint - ps2f(0.1f);
        frame->step.w = ps2f(0.0f);
        applyMatrix(turn, step, step);
        vf(4) = load(view.field(&MyHomeView::position));
        vf(5) = load(step);
        set(vf(4), add(vf(4), vf(5)), XYZW);
        store(view.field(&MyHomeView::position), vf(4));
        view->pitch = ps2f(0.0f);
        return talkView;
    }

    // The tiles before the home entrance, by the facing: the footprint widened by one more than its size on three
    // sides (the facing side kept), clamped to the map (0..128).
    void MyHome_EntranceRect(GuestPtr<TalkView>, int facing, int x, int z, int size, GuestPtr<TileRect> rect)
    {
        const int e = size + 1;
        switch (facing)
        {
        case 0:
            *rect = TileRect{x - e, z, e + (x + size), e + (z + size)};
            break;
        case 1:
            *rect = TileRect{x - e, z - e, x + size, e + (z + size)};
            break;
        case 2:
            *rect = TileRect{x - e, z - e, e + (x + size), z + size};
            break;
        case 3:
            *rect = TileRect{x, z - e, e + (x + size), e + (z + size)};
            break;
        default:
            break;
        }
        for (int32_t *corner : {&rect->x0, &rect->z0, &rect->x1, &rect->z1})
            *corner = *corner < 0 ? 0 : (*corner < 129 ? *corner : 128);
    }

    namespace
    {
        GuestPtr<CityScene> viewCity(GuestPtr<TalkView> view) { return view->city; }

        uint32_t viewObject(GuestPtr<TalkView> view) { return static_cast<uint32_t>(view->targetObject); }
    }

    // The top objects before the home entrance get or lose flag 0x80.
    void MyHome_MarkEntrance(GuestPtr<TalkView> view, int set)
    {
        struct Locals
        {
            uint8_t gap_00[0x50];
            TileRect entrance;         // +0x50 the tiles before the entrance (x1 and z1 past them)
        };
        static_assert(offsetof(Locals, entrance) == 0x50 && sizeof(Locals) == 0x60);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<CityMap> map = viewCity(view)->map;
        const GuestPtr<MapObject> home = Map_GetRecord(map, static_cast<int>(viewObject(view)));
        const GuestPtr<BuildingType> type = typeOf(home);
        const int facing = Map_GetTileFacing(map, home->tile);
        const GuestPtr<TileRect> rect = frame.at(&Locals::entrance);
        MyHome_EntranceRect(view, facing, xOf(home->tile), zOf(home->tile), type->size, rect);
        for (int z = rect->z0; z < rect->z1; ++z)
        {
            for (int x = rect->x0; x < rect->x1; ++x)
            {
                const GuestPtr<MapObject> object = Map_GetTileObject(viewCity(view)->map, x, z);
                if (set != 0)
                    object->flags |= object_flag::kHidden;
                else
                    object->flags &= ~object_flag::kHidden;
            }
        }
    }

    // Leaving home: stamina below 399999 is refilled, the entrance marks are cleared, the view closes.
    void MyHome_Close(GuestPtr<TalkView> view)
    {
        const GuestPtr<Stamina> stamina = viewCity(view)->stamina;
        if (stamina->value < 0x61A7F)
            Stamina_Init(stamina);
        if ((Map_GetRecord(viewCity(view)->map, static_cast<int>(viewObject(view)))->flags & object_flag::kBuilt) != 0)
            MyHome_MarkEntrance(view, 0);
        Widget_Close(GuestPtr<Widget>{view.address});
    }

    // Pass 1, while open (state 3): the light packets and, for a built home (flag 0x20), its model node (the type
    // node + 0x19) placed by the object matrix (w set to 1) and drawn.
    void MyHome_Draw(GuestPtr<TalkView> view, int pass)
    {
        if (pass != 1 || view->base.state != widget_state::kActive)
            return;
        LightSet_SelectProgram(viewCity(view)->lights, 1);
        const GuestPtr<MapObject> home = Map_GetRecord(viewCity(view)->map, static_cast<int>(viewObject(view)));
        if ((home->flags & object_flag::kBuilt) == 0)
            return;
        const GuestPtr<BuildingType> type = typeOf(home);
        const GuestPtr<A3DObject> model = view->buildingModel;
        const int node = type->modelNode + 0x19;
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(model, node));
        MapObj_GetMatrix(viewCity(view)->map, static_cast<int>(viewObject(view)), matrix);
        port::store<int32_t>(packet::addressOf(matrix[3].w), 1); // the matrix is up to date
        A3DObject_DrawNode(model, node);
    }

    namespace
    {
        // The interior's triangles are in the view's collision blob: a table of (floor start, wall start) index
        // pairs per building type's modelNode byte, then the triangles as in the
        // exterior collision meshes. The index of the next pair ends a range.
        uint32_t tableEntry(GuestPtr<MyHomeView> view, GuestPtr<BuildingType> btype, uint32_t word)
        {
            return port::load<uint32_t>(view->collision.address + 8u * btype->modelNode + 4u * word);
        }

        GuestPtr<BuildingType> homeType(GuestPtr<MyHomeView> view)
        {
            const GuestPtr<MapObject> record = Map_GetRecord(view->base.city->map, view->base.targetObject);
            return typeOf(record);
        }

        // MyHome_FloorHit's frame.
        struct FloorHitFrame
        {
            uint8_t gap_00[0xA0];
            Vec4 corners[3];           // +0xA0 the triangle, moved by the matrix
            Vec4 below;                // +0xD0 the position 0.51 lower, where the segment starts
            Vec4 crossing;             // +0xE0 where it crosses the triangle
        };
        static_assert(offsetof(FloorHitFrame, corners) == 0xA0 && offsetof(FloorHitFrame, below) == 0xD0 &&
                      offsetof(FloorHitFrame, crossing) == 0xE0 && sizeof(FloorHitFrame) == 0xF0);
    }

    // The home's floor under the viewer: the segment from 0.51 below the position up to it (heights grow downwards)
    // against the interior's floor triangles; of the crossings the highest (smallest y) wins and is stored in *hit. 1
    // when there was one.
    int MyHome_FloorHit(GuestPtr<TalkView> talkView, GuestPtr<Vec4> matrix, GuestPtr<Vec4> hit)
    {
        port::GuestFrameOf<FloorHitFrame> frame;
        const GuestPtr<Vec4> corners = frame.at(&FloorHitFrame::corners);
        const GuestPtr<MyHomeView> view = home(talkView);
        const GuestPtr<BuildingType> btype = homeType(view);
        uint32_t index = tableEntry(view, btype, 0);
        uint32_t offset = index * 4u;
        frame->below = view->position;
        frame->below.y = frame->below.y + ps2f(0.51f);
        ps2f nearest(100.0f);
        while (index < tableEntry(view, btype, 1))
        {
            const uint32_t triangle = view->collision.address + offset;
            vu0::applyMatrix(matrix, GuestPtr<Vec4>{triangle}, corners);
            vu0::applyMatrix(matrix, GuestPtr<Vec4>{triangle + 0x10u}, corners + 1);
            vu0::applyMatrix(matrix, GuestPtr<Vec4>{triangle + 0x20u}, corners + 2);
            if (Collide_SegmentTriangle(frame.at(&FloorHitFrame::below), view.field(&MyHomeView::position), corners,
                                        corners + 1, corners + 2, frame.at(&FloorHitFrame::crossing)) != 0)
            {
                const ps2f y = frame->crossing.y;
                if (!(nearest <= y))
                {
                    nearest = y;
                    *hit = frame->crossing;
                }
            }
            offset += 0x30u;
            index += 12u;
        }
        return nearest == ps2f(100.0f) ? 0 : 1;
    }

    namespace
    {
        // MyHome_WallHit's frame.
        struct WallHitFrame
        {
            uint8_t gap_00[0xA0];
            Vec4 corners[3];           // +0xA0 the triangle, moved by the matrix
            Vec4 hit;                  // +0xD0 where the ray meets it
            uint8_t gap_E0[0xC];
            ps2f distance;             // +0xEC how far along the ray
        };
        static_assert(offsetof(WallHitFrame, corners) == 0xA0 && offsetof(WallHitFrame, hit) == 0xD0 &&
                      offsetof(WallHitFrame, distance) == 0xEC && sizeof(WallHitFrame) == 0xF0);
    }

    // The walls: the same triangles of the wall range against the ray from the viewer along each wall's normal
    // within 0.2; the nearest distance is left in *distance (100 when none) and its hit point in *hit.
    int MyHome_WallHit(GuestPtr<TalkView> talkView, GuestPtr<Vec4> matrix, GuestPtr<Vec4> hit, GuestPtr<ps2f> distance)
    {
        port::GuestFrameOf<WallHitFrame> frame;
        const GuestPtr<Vec4> corners = frame.at(&WallHitFrame::corners);
        const GuestPtr<MyHomeView> view = home(talkView);
        const GuestPtr<BuildingType> btype = homeType(view);
        *distance = 100.0f;
        uint32_t index = tableEntry(view, btype, 1);
        uint32_t offset = index * 4u;
        while (index < tableEntry(view, btype, 2))
        {
            const uint32_t triangle = view->collision.address + offset;
            vu0::applyMatrix(matrix, GuestPtr<Vec4>{triangle}, corners);
            vu0::applyMatrix(matrix, GuestPtr<Vec4>{triangle + 0x10u}, corners + 1);
            vu0::applyMatrix(matrix, GuestPtr<Vec4>{triangle + 0x20u}, corners + 2);
            if (Collide_NormalRayTriangle(view.field(&MyHomeView::position), corners, corners + 1, corners + 2,
                                          frame.at(&WallHitFrame::hit), frame.at(&WallHitFrame::distance),
                                          ps2f(0.2f)) != 0)
            {
                const ps2f found = frame->distance;
                if (!(*distance <= found))
                {
                    *distance = found;
                    *hit = frame->hit;
                }
            }
            offset += 0x30u;
            index += 12u;
        }
        return *distance == ps2f(100.0f) ? 0 : 1;
    }

    namespace
    {
        // MyHome_Collide's frame.
        struct CollideFrame
        {
            uint8_t gap_00[0x30];
            Vec4 matrix[4];            // +0x30 the home object's matrix
            Vec4 hit;                  // +0x70 the wall's or the floor's hit point
            Vec4 toWall;               // +0x80 from the viewer to the wall's hit, flat and normalised
            uint8_t gap_90[0xC];
            ps2f distance;             // +0x9C the wall's distance
        };
        static_assert(offsetof(CollideFrame, matrix) == 0x30 && offsetof(CollideFrame, hit) == 0x70 &&
                      offsetof(CollideFrame, toWall) == 0x80 && offsetof(CollideFrame, distance) == 0x9C &&
                      sizeof(CollideFrame) == 0xA0);
    }

    // Keeps the viewer out of the walls (two passes: each wall found pushes the viewer back along its direction by what
    // is missing from 0.2) and on the floor (0.5 over a floor hit, else sinking by 0.05, never above -0.5).
    void MyHome_Collide(GuestPtr<TalkView> talkView)
    {
        using namespace vu0;
        port::GuestFrameOf<CollideFrame> frame;
        const GuestPtr<Vec4> matrix = frame.at(&CollideFrame::matrix), hit = frame.at(&CollideFrame::hit);
        const GuestPtr<Vec4> toWall = frame.at(&CollideFrame::toWall);
        const GuestPtr<MyHomeView> view = home(talkView);
        MapObj_GetMatrix(view->base.city->map, view->base.targetObject, matrix);
        for (int pass = 0; pass < 2; ++pass)
        {
            if (MyHome_WallHit(talkView, matrix, hit, frame.at(&CollideFrame::distance)) == 0)
                continue;
            vf(4) = load(hit);
            vf(5) = load(view.field(&MyHomeView::position));
            set(vf(4), sub(vf(4), vf(5)), XYZW);
            store(toWall, vf(4));
            frame->toWall.y = ps2f(0.0f);
            vf(1) = load(toWall);
            set(vf(2), mul(vf(1), vf(1)), XYZW);
            set(vf(2), add(vf(2), lane(vf(2), 1)), X);
            set(vf(2), add(vf(2), lane(vf(2), 2)), X);
            q() = rsqrt(x(vf(2)));
            set(vf(2), mul(vf(1), _mm_set1_ps(q())), XYZ);
            store(toWall, vf(2));
            if (frame->distance == ps2f(0.0f))
            {
                frame->toWall.x = ps2f(0.5f);
                frame->toWall.z = ps2f(0.5f);
                frame->distance = ps2f(0.01f);
            }
            const ps2f push = ps2f(0.201f);
            view->position.x = view->position.x - (push - frame->distance) * frame->toWall.x;
            view->position.z = view->position.z - (push - frame->distance) * frame->toWall.z;
        }
        if (MyHome_FloorHit(talkView, matrix, hit) != 0)
            view->position.y = frame->hit.y - ps2f(0.5f);
        else
            view->position.y = view->position.y + ps2f(0.05f);
        if (!(view->position.y <= ps2f(-0.5f)))
            view->position.y = ps2f(-0.5f);
    }

    namespace
    {
        // MyHome_Active's frame.
        struct ActiveFrame
        {
            uint8_t gap_00[0x20];
            Vec4 eye;                  // +0x20 the building camera's, for a home that is not walkable
            Vec4 target;               // +0x30
            Vec4 move;                 // +0x40 this frame's step, then the look ahead
            Vec4 turn[4];              // +0x50 the turn by the facing
        };
        static_assert(offsetof(ActiveFrame, eye) == 0x20 && offsetof(ActiveFrame, move) == 0x40 &&
                      offsetof(ActiveFrame, turn) == 0x50 && sizeof(ActiveFrame) == 0x90);
    }

    // Walking with the pad: Triangle forwards and Cross backwards (0.04 a frame along z), Circle and Square turn by
    // 0.02 (wrapping at plus and minus pi), the two bumpers tilt the view (limits -0.05 and 0.1), the other pad bits
    // step sideways by 0.04. The move is turned by the facing and added to the position, the walls and floor push
    // back, the position stays at least 0.5 above the building's base, and the camera looks from the position
    // at the point 0.1 ahead. A home that is not walkable (flag 0x20 of its object clear) just keeps its camera.
    void MyHome_Active(GuestPtr<TalkView> talkView)
    {
        using namespace vu0;
        port::GuestFrameOf<ActiveFrame> frame;
        const GuestPtr<MyHomeView> view = home(talkView);
        const GuestPtr<CityScene> city = view->base.city;
        if ((Map_GetRecord(city->map, view->base.targetObject)->flags & object_flag::kBuilt) == 0)
        {
            const GuestPtr<Vec4> eye = frame.at(&ActiveFrame::eye), target = frame.at(&ActiveFrame::target);
            TalkView_BuildingCamera(talkView, view->base.targetObject, eye, target);
            Camera_SetEyeTarget(GuestPtr<Camera>{view->base.city->cityCamera.address}, eye, target);
            Camera_UpdateMatrices(GuestPtr<Camera>{view->base.city->cityCamera.address});
            return;
        }
        const GuestPtr<Vec4> move = frame.at(&ActiveFrame::move), turn = frame.at(&ActiveFrame::turn);
        *move = *GuestPtr<Vec4>{globals::kZeroVector};
        if ((Pad_Held(0) & pad::kUp) != 0)
            frame->move.z = ps2f(-0.04f);
        if ((Pad_Held(0) & pad::kDown) != 0)
            frame->move.z = ps2f(0.04f);
        if ((Pad_Held(0) & pad::kRight) != 0)
        {
            const ps2f turned = view->facing + ps2f(0.02f);
            view->facing = turned;
            if (!(turned < ps2f(3.1415927f)))
                view->facing = ps2f(-3.1415927f);
        }
        if ((Pad_Held(0) & pad::kLeft) != 0)
        {
            const ps2f turned = view->facing - ps2f(0.02f);
            view->facing = turned;
            if (turned < ps2f(-3.1415927f))
                view->facing = ps2f(3.1415927f);
        }
        if ((Pad_Held(0) & pad::kRightStickUp) != 0)
            view->pitch = view->pitch - ps2f(0.001f);
        if ((Pad_Held(0) & pad::kRightStickDown) != 0)
            view->pitch = view->pitch + ps2f(0.001f);
        if ((Pad_Held(0) & pad::kRightStickLeft) != 0)
            frame->move.x = ps2f(0.04f);
        if ((Pad_Held(0) & pad::kRightStickRight) != 0)
            frame->move.x = ps2f(-0.04f);
        ps2f pitch = view->pitch;
        if (pitch < ps2f(-0.05f))
            pitch = ps2f(-0.05f);
        else if (!(pitch <= ps2f(0.1f)))
            pitch = ps2f(0.1f);
        view->pitch = pitch;
        sdk::sceVu0RotMatrixY(turn.address, globals::kIdentityMatrix, view->facing);
        applyMatrix(turn, move, move);
        vf(4) = load(view.field(&MyHomeView::position));
        vf(5) = load(move);
        set(vf(4), add(vf(4), vf(5)), XYZW);
        store(view.field(&MyHomeView::position), vf(4));
        MyHome_Collide(talkView);
        const ps2f floor = MapObj_GetHeight(city->map, static_cast<uint32_t>(view->base.targetObject)) - ps2f(0.5f);
        if (!(view->position.y <= floor))
            view->position.y = floor;
        frame->move = Vec4{ps2f(0.0f), ps2f(0.0f), ps2f(0.1f), ps2f(0.0f)};
        applyMatrix(turn, move, move);
        vf(4) = load(view.field(&MyHomeView::position));
        vf(5) = load(move);
        set(vf(4), sub(vf(4), vf(5)), XYZW);
        store(view.field(&MyHomeView::target), vf(4));
        view->target.y = view->target.y + view->pitch;
        Camera_SetEyeTarget(GuestPtr<Camera>{city->cityCamera.address}, view.field(&MyHomeView::position), view.field(&MyHomeView::target));
        Camera_UpdateMatrices(GuestPtr<Camera>{city->cityCamera.address});
        city->talkOverlay = 0;
    }

    namespace
    {
        GuestPtr<Camera> cityCamera(GuestPtr<TalkView> view) { return GuestPtr<Camera>{view->city->cityCamera.address}; }

        void cameraAt(GuestPtr<TalkView> view, GuestPtr<Vec4> eye, GuestPtr<Vec4> target)
        {
            Camera_SetEyeTarget(cityCamera(view), eye, target);
            Camera_UpdateMatrices(cityCamera(view));
        }

        // Occupant, person and phone views keep a camera of their own after the base view (TalkPersonView eye and target):
        // the far views return to it, the near views look through it. Person views draw the person (targetObject) turned by
        // the angle in facing.
        GuestPtr<Vec4> ownEye(GuestPtr<TalkView> view) { return GuestPtr<Vec4>::of(view.as<TalkPersonView>()->eye); }

        GuestPtr<Vec4> ownTarget(GuestPtr<TalkView> view) { return GuestPtr<Vec4>::of(view.as<TalkPersonView>()->target); }

        // The widget step moves the timer by dt and says (1) when the state is over.
        int64_t widgetStep(GuestPtr<Widget> widget, float dt) { return port::callGuest<int64_t>(widget->vtable->step, widget, dt); }

        // The camera moves between the one the view opened with (eye, target) and the near one stored after the
        // base view (TalkPersonView eye and target), blended by the widget timer t as (1 - t) * a + t * b:
        // opening from the first to the second, closing back (a and b swapped). The vectors are built in the
        // caller's 0x40-byte frame (eye at sp + 0x20, target at sp + 0x30), w 1.0; then the camera is set and updated
        // and the city's talkOverlay raised.
        void blendNearCamera(GuestPtr<TalkView> view, bool opening, uint32_t eyeAt, uint32_t targetAt)
        {
            const auto blend = [&](uint32_t out, uint32_t current, uint32_t dest) {
                for (uint32_t lane = 0; lane < 12; lane += 4)
                {
                    const ps2f t = view->base.timer;
                    const ps2f u = ps2f(1.0f) - t;
                    const ps2f from = port::load<float>((opening ? current : dest) + lane);
                    const ps2f to = port::load<float>((opening ? dest : current) + lane);
                    port::store<float>(out + lane, static_cast<float>(u * from + t * to));
                }
                GuestPtr<Vec4>{out}->w = 1.0f;
            };
            blend(eyeAt, GuestPtr<Vec4>::of(view->eye).address, ownEye(view).address);
            blend(targetAt, GuestPtr<Vec4>::of(view->target).address, ownTarget(view).address);
            cameraAt(view, GuestPtr<Vec4>{eyeAt}, GuestPtr<Vec4>{targetAt});
            view->city->talkOverlay = 1;
        }

        int64_t stepNearView(GuestPtr<TalkView> view) { return widgetStep(GuestPtr<Widget>::of(view->base), 0.1f); }
    }

    // My Home: opening marks the entrance once the step ends (if the home is built, flag 0x20); closing also
    // shows the HUD again.
    void MyHome_Opening(GuestPtr<TalkView> view)
    {
        port::GuestFrame<0x40> frame;
        blendNearCamera(view, true, frame.ptr().address + 0x20u, frame.ptr().address + 0x30u);
        if (stepNearView(view) != 0 && (Map_GetRecord(view->city->map, view->targetObject)->flags & object_flag::kBuilt) != 0)
            MyHome_MarkEntrance(view, 1);
    }

    void MyHome_Closing(GuestPtr<TalkView> view)
    {
        port::GuestFrame<0x40> frame;
        blendNearCamera(view, false, frame.ptr().address + 0x20u, frame.ptr().address + 0x30u);
        view->city->hudVisible[0] = 1;
        if (stepNearView(view) != 0)
        {
            view->city->talkOverlay = 0;
            view->base.state = widget_state::kIdle;
        }
    }

    namespace
    {
        // Each view class sets its own vtable (at +8), then runs the base view's destructor without deleting.
        GuestPtr<TalkView> talkViewDtor(GuestPtr<TalkView> view, int16_t deleteFlag, GuestPtr<WidgetVtable> vtable)
        {
            if (view)
            {
                view->base.vtable = vtable;
                TalkView_dtor(view, 0);
                if (0 < deleteFlag)
                    sdk::operator_delete(view.address);
            }
            return view;
        }
    }

    GuestPtr<TalkView> MyHome_dtor(GuestPtr<TalkView> view, int16_t deleteFlag)
    {
        return talkViewDtor(view, deleteFlag, globals::kMyHomeVtable);
    }

    PORT_FN(MyHome_ctor);
    PORT_FN(MyHome_EntranceRect);
    PORT_FN(MyHome_MarkEntrance);
    PORT_FN(MyHome_Close);
    PORT_FN(MyHome_Draw);
    PORT_FN(MyHome_FloorHit);
    PORT_FN(MyHome_WallHit);
    PORT_FN(MyHome_Collide);
    PORT_FN(MyHome_Active);
    PORT_FN(MyHome_Opening);
    PORT_FN(MyHome_Closing);
    PORT_FN(MyHome_dtor);
}
