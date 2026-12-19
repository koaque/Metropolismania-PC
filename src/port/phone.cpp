// Phone calls: the queue of calls and the ringing phone.

#include "game_functions.h"
#include "game_globals.h"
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
    }

    using packet::addressOf;

    GuestPtr<PhoneCalls> PhoneCall_ctor(GuestPtr<PhoneCalls> phone)
    {
        phone->iconModel = globals::menuWindowModel.get();
        for (PhoneCallEntry &call : phone->calls)
            call.family = 0;
        phone->state = kNoCall;
        phone->shown = 0;
        phone->frames = 0;
        phone->iconSlide = 0;
        return phone;
    }

    // An empty call queue.
    // Queues a phone call from a family member, unless that family already has one queued: the first free entry
    // (family 0) of four. 1 when queued.
    int PhoneCall_Post(GuestPtr<PhoneCalls> phone, int person, uint32_t family, uint16_t member, int familyOnly)
    {
        for (int i = 0; i < 4; ++i)
            if (phone->calls[i].family == family)
                return 0;
        for (int i = 0; i < 4; ++i)
        {
            PhoneCallEntry &call = phone->calls[i];
            if (call.family != 0)
                continue;
            call.person = person;
            call.family = static_cast<uint16_t>(family);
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
            for (int i = 0; i < 3; ++i)
                phone->calls[i] = phone->calls[i + 1];
            phone->calls[3].family = 0;
        }

        // Ending the call being shown: the queue moves up, the pad focus is released, the call state cleared, iconSlide negated and
        // the notice cleared.
        void endShownCall(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city)
        {
            shiftCalls(phone);
            Pad_ReleaseFocus(1);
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
        sdk::memset(port::guest(phone->calls), 0, 0x30);
    }

    // Withdraws the queued call of the family member: the shown one ends, another is cut out of the queue.
    void PhoneCall_Remove(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city, uint32_t family, uint32_t member)
    {
        const uint32_t first = port::guest(phone->calls), end = first + 0x30u;
        for (uint32_t entry = first; entry < end; entry += 0xCu)
        {
            const GuestPtr<PhoneCallEntry> call{entry};
            if (call->family != family || call->member != member)
                continue;
            if (entry == first && phone->state != kNoCall)
            {
                endShownCall(phone, city);
                return;
            }
            const int32_t left = static_cast<int32_t>(end - entry) / 12;
            if (left < 2)
                sdk::memset(entry, 0, 12);
            else
                sdk::memmove(entry, entry + 12u, (left - 1) * 12);
            return;
        }
    }

    // One frame of the phone calls (four queued, the first shown; each entry: the person, or 6000 for a call from a family member
    // without a person on the map, the family, the member and a flag). With nothing shown the first queued call is taken and the
    // pad focus with it. Ringing builds the caller's text once ("Unknown", the
    // family without friendship, or the member's name) and shows it as a notice; Circle accepts; the call ends after 600
    // frames, with Square, when the family is not in the city or (for a call of the family) when its flag is set and the city is not
    // popular, or when the person has no place on the map. An answered call waits 30 frames and then starts a talk with the person or the
    // member (a call of the family only when its flag is 0 or the city is popular with fewer than 32 applicants waiting) and ends
    // the call. Ending a call moves the later ones up, gives the pad back and swaps the sign of iconSlide (the notice is cleared when it
    // was shown). The result is 1 when no call is on.
    int PhoneCall_Update(GuestPtr<PhoneCalls> phone, GuestPtr<CityScene> city)
    {
        const auto entryOf = [&](int32_t index) { return GuestPtr<PhoneCallEntry>::of(phone->calls[0]) + index; };
        const auto endCall = [&](bool clearNotice) {
            int32_t index = phone->shown;
            for (; index < 3; ++index)
                *entryOf(index) = *entryOf(index + 1);
            entryOf(index)->family = 0;
            Pad_ReleaseFocus(1);
            phone->frames = 0;
            phone->state = kNoCall;
            phone->iconSlide = -phone->iconSlide;
            if (clearNotice)
                Notice_Clear(city->notice);
        };
        // The object the person is standing on, if the map has one for the person's tile.
        const auto objectOf = [&](uint32_t person) {
            const GuestPtr<MapPerson> who = city->map->people + static_cast<int>(person);
            const int x = sdk::fptosi(ps2f(64.0f) + who->x);
            const int z = sdk::fptosi(ps2f(64.0f) - who->z);
            return Map_FindPersonObjectOnTile(city->map, person & 0xFFFFu, static_cast<uint32_t>(x + (z << 7)) & 0xFFFFu);
        };
        const uint32_t caller = port::guest(phone->caller);
        const int32_t state = phone->state;
        if (state == kNoCall)
        {
            for (int32_t i = 0; i < 4; ++i)
            {
                if (entryOf(i)->family == 0)
                    continue;
                phone->state = kRinging;
                phone->caller[0] = 0;
                phone->shown = i;
                phone->frames = 0;
                Pad_TakeFocus(1, 0x1F0);
                phone->iconSlide = 1;
                phone->ringFrames = 0;
                break;
            }
        }
        else if (state == kRinging)
        {
            const GuestPtr<PhoneCallEntry> entry = entryOf(phone->shown);
            if (phone->caller[0] == 0)
            {
                const uint32_t family = entry->family;
                const uint32_t record = static_cast<uint32_t>(Family_Prefetch(static_cast<int>(family), 0));
                if (record != 0u)
                {
                    if (Family_GetTypeIndex(static_cast<int>(family)) == types::kBossHome)
                        sdk::sprintf(caller, globals::kPhoneTextBoss);
                    else if (Family_GetFriendship(static_cast<int>(family), entry->member) == 0)
                        sdk::sprintf(caller, globals::kPhoneTextStranger);
                    else
                        sdk::sprintf(caller, globals::kPhoneTextCaller, record + 0x48u * entry->member + 0x4Cu); // the member's name
                }
            }
            if (phone->caller[0] != 0)
                Notice_ShowCentered(city->notice, GuestPtr<char>{caller}, static_cast<int>(globals::kPhoneTextButtons));
            if ((Pad_Pressed(1) & pad::kCircle) != 0)
            {
                phone->frames = 0;
                phone->state = kAnswered;
                Notice_Clear(city->notice);
            }
            else
            {
                const int32_t counter = phone->frames + 1;
                phone->frames = counter;
                if (counter >= 600 || (Pad_Pressed(1) & pad::kSquare) != 0)
                    endCall(true);
                else
                {
                    const GuestPtr<PhoneCallEntry> shown = entryOf(phone->shown);
                    const uint32_t family = shown->family;
                    if (shown->person == kNoPerson)
                    {
                        if (Family_InCity(family) != 0 || (shown->familyOnly != 0 && (city->flags & city_flag::kPopular) == 0))
                            endCall(true);
                    }
                    else if (Family_InCity(family) == 0 || !objectOf(static_cast<uint32_t>(shown->person)))
                        endCall(true);
                }
            }
        }
        else
        {
            const int32_t counter = phone->frames + 1;
            phone->frames = counter;
            if (counter >= 30)
            {
                const GuestPtr<PhoneCallEntry> shown = entryOf(phone->shown);
                const uint32_t family = shown->family;
                if (shown->person == kNoPerson)
                {
                    if (shown->familyOnly == 0 || ((city->flags & city_flag::kPopular) != 0 && city->applicants->count < 0x20))
                        CityScene_StartTalk(city, 1, static_cast<int>(family), shown->member, talk_origin::kPhoneCall);
                }
                else if (Family_InCity(family) != 0)
                {
                    const GuestPtr<MapObject> object = objectOf(static_cast<uint32_t>(shown->person));
                    if (object)
                        CityScene_StartTalk(city, 0, object->id, shown->person, talk_origin::kPhoneCall);
                }
                endCall(false);
            }
        }
        return phone->state == kNoCall ? 1 : 0;
    }

    // The ringing phone icon: while a call shows (its slide not 0), the ring frame counter steps; every other 84 frames a
    // ring sound plays and the icon's colour alpha flips between 0 and 12 every other frame; the icon model's node 1 is placed
    // by the call counter's distance from 10 (sliding in over ten frames) and drawn.
    void PhoneCall_Draw(GuestPtr<PhoneCalls> phone)
    {
        port::GuestFrame<0x50> frame;
        const uint32_t sp = frame.ptr().address;
        if (phone->iconSlide == 0)
            return;
        const GuestPtr<Vec4> colour{sp + 0x40u}; // its fourth word an integer, as the luminosity change takes it
        colour->x = 1.0f;
        colour->y = 1.0f;
        colour->z = 1.0f;
        port::store<int32_t>(packet::addressOf(colour->w), 0);
        phone->ringFrames = phone->ringFrames + 1;
        const int32_t frames = phone->ringFrames;
        if ((divide(frames, 0x54) & 1) == 0)
        {
            Sound_PlaySe(se::kPhoneRings, 0, 0x3C, 0.0f, 0.0f);
            port::store<int32_t>(packet::addressOf(colour->w), ((frames >> 1) & 1) != 0 ? 0xC : 0);
        }
        const int distance = sdk::abs(phone->iconSlide);
        const ps2f slide = fromInt(10 - distance) / ps2f(10.0f);
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(phone->iconModel, 1));
        Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix});
        matrix[3].x = -0.76f;
        matrix[3].y = static_cast<float>(ps2f(0.62f) + slide);
        matrix[3].z = -2.62f;
        A3DObject_ChangeLuminosity(phone->iconModel, colour, 1);
        A3DObject_DrawNode(phone->iconModel, 1);
        if (phone->iconSlide < 10)
            phone->iconSlide = phone->iconSlide + 1;
    }

    GuestPtr<PhoneCalls> PhoneCall_DeletingDtor(GuestPtr<PhoneCalls> phone, int16_t deleteFlag)
    {
        if (phone && 0 < deleteFlag)
            sdk::operator_delete(phone.address);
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
