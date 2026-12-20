// Phone calls: the queue of calls and the ringing phone.

#include "game_functions.h"
#include "game_globals.h"
#include "interface.h"
#include "people.h"
#include "render.h"
#include "sdk.h"

namespace mm
{
    namespace
    {
        // PhoneCalls.state
        enum : int32_t
        {
            kNoCall = 0,
            kRinging = 1,
            kAnswered = 2,
        };

        constexpr int kCalls = 4; // that can wait, the one that rings among them
    }

    // An empty call queue.
    GuestPtr<PhoneCalls> PhoneCall_ctor(GuestPtr<PhoneCalls> phone)
    {
        phone->iconModel = globals::menuWindowModel;
        for (PhoneCallEntry &call : phone->calls)
            call.family = 0;
        phone->state = kNoCall;
        phone->shown = 0;
        phone->frames = 0;
        phone->iconSlide = 0;
        return phone;
    }

    // Queues a phone call from a family member, unless that family already has one queued: the first free entry
    // (family 0) of four. 1 when queued.
    int PhoneCall_Post(GuestPtr<PhoneCalls> phone, int person, uint32_t family, uint16_t member, int familyOnly)
    {
        for (int i = 0; i < kCalls; ++i)
            if (phone->calls[i].family == family)
                return 0;
        for (int i = 0; i < kCalls; ++i)
        {
            PhoneCallEntry &call = phone->calls[i];
            if (call.family != 0)
                continue;
            call.person = person;
            call.family = family;
            call.member = member;
            call.familyOnly = familyOnly;
            return 1;
        }
        return 0;
    }

    namespace
    {
        // The queued calls move up one; the last is left as it was except its family cleared.
        void shiftCalls(GuestPtr<PhoneCalls> phone)
        {
            for (int i = 0; i < kCalls - 1; ++i)
                phone->calls[i] = phone->calls[i + 1];
            phone->calls[kCalls - 1].family = 0;
        }

        // Ending the call being shown: the queue moves up, the pad focus is released, the call state cleared, iconSlide negated and
        // the notice cleared.
        void endShownCall(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city)
        {
            shiftCalls(phone);
            Pad_ReleaseFocus(pad_focus::kPanel);
            phone->frames = 0;
            phone->state = kNoCall;
            phone->iconSlide = -phone->iconSlide;
            Notice_Clear(city->notice);
        }
    }

    // The shown call ends (if one is shown) and the whole queue is cleared.
    void PhoneCall_Next(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city)
    {
        if (phone->state != kNoCall)
            endShownCall(phone, city);
        sdk::memset(ptrTo(phone->calls), 0, kCalls * sizeof(PhoneCallEntry));
    }

    // Withdraws the queued call of the family member: the shown one ends, another is cut out of the queue.
    void PhoneCall_Remove(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city, uint32_t family, uint32_t member)
    {
        const GuestPtr<PhoneCallEntry> first = ptrTo(phone->calls), end = first + kCalls;
        for (GuestPtr<PhoneCallEntry> call = first; call < end; ++call)
        {
            if (call->family != family || call->member != member)
                continue;
            if (call == first && phone->state != kNoCall)
            {
                endShownCall(phone, city);
                return;
            }
            const int32_t left = end - call;
            if (left < 2)
                sdk::memset(call, 0, sizeof(PhoneCallEntry));
            else
                sdk::memmove(call, call + 1, (left - 1) * sizeof(PhoneCallEntry));
            return;
        }
    }

    namespace
    {
        // The call that is on ends: those behind it move up, the pad is given back and the icon slides out.
        void endCall(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city, bool clearNotice)
        {
            int32_t index = phone->shown;
            for (; index < kCalls - 1; ++index)
                phone->calls[index] = phone->calls[index + 1];
            phone->calls[index].family = 0;
            Pad_ReleaseFocus(pad_focus::kPanel);
            phone->frames = 0;
            phone->state = kNoCall;
            phone->iconSlide = -phone->iconSlide;
            if (clearNotice)
                Notice_Clear(city->notice);
        }

        // What stands on the tile of the person who calls, if the map has the person there.
        GuestPtr<MapObject> whereCallerIs(GuestPtr<CityScene> city, uint32_t person)
        {
            return Map_FindPersonObjectOnTile(city->map, person & 0xFFFF, tileOf(city->map->people + person));
        }

        // The first call that waits begins to ring, and the pad is the phone's.
        void nextCall(GuestPtr<PhoneCalls> phone)
        {
            for (int32_t i = 0; i < kCalls; ++i)
            {
                if (phone->calls[i].family == 0)
                    continue;
                phone->state = kRinging;
                phone->caller[0] = 0;
                phone->shown = i;
                phone->frames = 0;
                Pad_TakeFocus(pad_focus::kPanel, pad::kActions);
                phone->iconSlide = 1;
                phone->ringFrames = 0;
                break;
            }
        }

        // Who calls, as soon as the family's record is there: the boss, a stranger, or the member's name.
        void nameCaller(GuestPtr<PhoneCalls> phone, const PhoneCallEntry &call)
        {
            const uint32_t family = call.family;
            const GuestPtr<Family> record = Family_Prefetch(family, 0);
            if (!record)
                return;
            const GuestPtr<char> caller = ptrTo(phone->caller);
            if (Family_GetTypeIndex(family) == types::kBossHome)
                sdk::sprintf(caller, globals::kPhoneTextBoss);
            else if (Family_GetFriendship(family, call.member) == 0)
                sdk::sprintf(caller, globals::kPhoneTextStranger);
            else
                sdk::sprintf(caller, globals::kPhoneTextCaller, ptrTo(record->members[call.member].surname));
        }

        // Whether a call has lost its point: one without a person (it comes from a family that looks for a home) when the family lives here by
        // now, or when it is for a popular city only and this one is not; one of a person who has left the city or is on no tile.
        bool isStale(GuestPtr<CityScene> city, const PhoneCallEntry &call)
        {
            if (call.person == kNoPerson)
                return Family_InCity(call.family) != 0 || (call.familyOnly != 0 && (city->flags & city_flag::kPopular) == 0);
            return Family_InCity(call.family) == 0 || !whereCallerIs(city, call.person);
        }

        // Ringing: the notice says who calls. Circle takes the call; Square, 600 frames or a call that has lost its point end it.
        void ring(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city)
        {
            if (phone->caller[0] == 0)
                nameCaller(phone, phone->calls[phone->shown]);
            if (phone->caller[0] != 0)
                Notice_ShowCentered(city->notice, ptrTo(phone->caller), globals::kPhoneTextButtons);
            if ((Pad_Pressed(pad_focus::kPanel) & pad::kCircle) != 0)
            {
                phone->frames = 0;
                phone->state = kAnswered;
                Notice_Clear(city->notice);
                return;
            }
            ++phone->frames;
            if (phone->frames >= 600 || (Pad_Pressed(pad_focus::kPanel) & pad::kSquare) != 0 || isStale(city, phone->calls[phone->shown]))
                endCall(phone, city, true);
        }

        // Answered: after 30 frames the talk starts, with the person where they are or with the family's member, and the call is over. A family
        // that asks to come to a popular city only gets its talk while there is room among the applicants.
        void startTalk(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city)
        {
            ++phone->frames;
            if (phone->frames < 30)
                return;
            const PhoneCallEntry &call = phone->calls[phone->shown];
            if (call.person == kNoPerson)
            {
                if (call.familyOnly == 0 || ((city->flags & city_flag::kPopular) != 0 && city->applicants->count < kMaxApplicants))
                    CityScene_StartTalk(city, 1, call.family, call.member, talk_origin::kPhoneCall);
            }
            else if (Family_InCity(call.family) != 0)
            {
                if (const GuestPtr<MapObject> object = whereCallerIs(city, call.person))
                    CityScene_StartTalk(city, 0, object->id, call.person, talk_origin::kPhoneCall);
            }
            endCall(phone, city, false);
        }
    }

    // One frame of the phone. The result is 1 when no call is on.
    int PhoneCall_Update(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city)
    {
        if (phone->state == kNoCall)
            nextCall(phone);
        else if (phone->state == kRinging)
            ring(phone, city);
        else
            startTalk(phone, city);
        return phone->state == kNoCall ? 1 : 0;
    }

    // The ringing phone icon: while a call shows (its slide not 0), the ring frame counter steps; every other 84 frames a
    // ring sound plays and the icon's colour alpha flips between 0 and 12 every other frame; the icon model's node 1 is placed
    // by the call counter's distance from 10 (sliding in over ten frames) and drawn.
    void PhoneCall_Draw(GuestPtr<PhoneCalls> phone)
    {
        port::GuestFrame<0x50> frame;
        if (phone->iconSlide == 0)
            return;
        const GuestPtr<Vec4> colour = frame.local<Vec4>(0x40); // its fourth word an integer, as the luminosity change takes it
        colour->x = 1.0f;
        colour->y = 1.0f;
        colour->z = 1.0f;
        colour->w = fromBits(0);
        ++phone->ringFrames;
        const int32_t frames = phone->ringFrames;
        if ((divide(frames, 84) & 1) == 0)
        {
            playSound(se::kPhoneRings);
            colour->w = fromBits(((frames >> 1) & 1) != 0 ? 12 : 0);
        }
        const int distance = sdk::abs(phone->iconSlide);
        const ps2f slide = fromInt(10 - distance) / 10.0f;
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(phone->iconModel, 1));
        Mat4_Copy(matrix, globals::kIdentityMatrix);
        matrix[3].x = -0.76f;
        matrix[3].y = 0.62f + slide;
        matrix[3].z = -2.62f;
        A3DObject_ChangeLuminosity(phone->iconModel, colour, 1);
        A3DObject_DrawNode(phone->iconModel, 1);
        if (phone->iconSlide < 10)
            ++phone->iconSlide;
    }

    GuestPtr<PhoneCalls> PhoneCall_DeletingDtor(GuestPtr<PhoneCalls> phone, int16_t deleteFlag)
    {
        if (phone && 0 < deleteFlag)
            sdk::operator_delete(phone);
        return phone;
    }

    PORT_FN(PhoneCall_ctor);
    PORT_FN(PhoneCall_Post);
    PORT_FN(PhoneCall_Next);
    PORT_FN(PhoneCall_Remove);
    PORT_FN(PhoneCall_Update);
    PORT_FN(PhoneCall_Draw);
    PORT_FN(PhoneCall_DeletingDtor);
}
