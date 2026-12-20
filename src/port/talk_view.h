// What the talk views (talk.cpp) and the view into a home (myhome.cpp) share: their step, their cameras and their end.

#pragma once

#include "game_functions.h"
#include "game_globals.h"
#include "sdk.h"
#include "virtuals.h"

namespace mm
{
    // The widget step moves the timer by dt and says (1) when the state is over.
    inline int64_t widgetStep(GuestPtr<Widget> widget, float dt) { return callVirtual(widget, &WidgetVtable::step, dt); }

    inline GuestPtr<Camera> cityCamera(GuestPtr<TalkView> view) { return view->city->cityCamera.as<Camera>(); }

    inline void cameraAt(GuestPtr<TalkView> view, GuestPtr<Vec4> eye, GuestPtr<Vec4> target)
    {
        Camera_SetEyeTarget(cityCamera(view), eye, target);
        Camera_UpdateMatrices(cityCamera(view));
    }

    // Occupant, person and phone views keep a camera of their own after the base view: the far views return to it, the near views look
    // through it.
    inline GuestPtr<Vec4> ownEye(GuestPtr<TalkView> view) { return view.as<TalkPersonView>().field(&TalkPersonView::eye); }
    inline GuestPtr<Vec4> ownTarget(GuestPtr<TalkView> view) { return view.as<TalkPersonView>().field(&TalkPersonView::target); }

    // The camera moves between the one the view opened with and the near one of its own, by the widget timer: opening from the first to
    // the second, closing back. `eye` and `target` (in the caller's frame) get the place; the camera is set and updated and the city's
    // talkOverlay raised.
    inline void blendNearCamera(GuestPtr<TalkView> view, bool opening, GuestPtr<Vec4> eye, GuestPtr<Vec4> target)
    {
        const auto blend = [&](Vec4 &out, const Vec4 &current, const Vec4 &dest) {
            const Vec4 &from = opening ? current : dest, &to = opening ? dest : current;
            const ps2f t = view->base.timer;
            const ps2f u = 1.0f - t;
            out.x = u * from.x + t * to.x;
            out.y = u * from.y + t * to.y;
            out.z = u * from.z + t * to.z;
            out.w = 1.0f;
        };
        blend(*eye, view->eye, *ownEye(view));
        blend(*target, view->target, *ownTarget(view));
        cameraAt(view, eye, target);
        view->city->talkOverlay = 1;
    }

    inline int64_t stepNearView(GuestPtr<TalkView> view) { return widgetStep(view.field(&TalkView::base), 0.1f); }

    // Each view class sets its own vtable, then runs the base view's destructor without deleting.
    inline GuestPtr<TalkView> talkViewDtor(GuestPtr<TalkView> view, int16_t deleteFlag, GuestPtr<WidgetVtable> vtable)
    {
        if (view)
        {
            view->base.vtable = vtable;
            TalkView_dtor(view, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(view);
        }
        return view;
    }
}
