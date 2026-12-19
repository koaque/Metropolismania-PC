// The applicants: the families that wait for a home (32 entries; count is the number in use), choosing one, its card and
// placing it.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <bit>
#include <cmath>
#include <cstddef>

namespace mm
{
    namespace
    {
        // Applicants.mode
        enum : int32_t
        {
            kShut = 0,
            kSlidesIn = 1,
            kOpen = 2,
            kSlidesOut = 3,
            kPlacing = 4,
            kFliesAway = 5,
            kFliesBack = 6,
        };
    }

    // The applicants window base: the list cleared, its stage object (at +0x289), a text box of 18 by 4 (cardText) for the card,
    // the two card models (frameModel from 0x1F3B10 and cardModel from 0x1F3B68) with their matrices (frameMatrix, cardMatrix: the
    // models' own, and cardNodeA, cardNodeB: the second model's data pointers at +0x70 and +0x1F0), and the cursor state (-1 for
    // none in stateColour, enabled in enabled).
    GuestPtr<Applicants> ApplicantsBase_ctor(GuestPtr<Applicants> applicants)
    {
        Applicants_Clear(applicants);
        Stage_ctor(static_cast<int>(port::guest(&applicants->stage)));
        applicants->vtable = globals::kApplicantsBaseVtable;
        applicants->cardShown = 0;
        applicants->cardText = GuestPtr<TextBox>{lifetime::newTextBox(0x12, 4, -2)};
        TextBox_SetPos(applicants->cardText, 0x79C0, 0x8080, -0x100000);
        applicants->frameModel = globals::applicantFrameModel.get();
        applicants->cardModel = globals::applicantCardModel.get();
        applicants->frameMatrix = GuestPtr<Vec4>::of(applicants->frameModel->matrix[0]);
        applicants->cardMatrix = GuestPtr<Vec4>::of(applicants->cardModel->matrix[0]);
        applicants->cardNodeA = worldMatrix(modelNode(applicants->cardModel, 0));
        applicants->cardNodeB = worldMatrix(modelNode(applicants->cardModel, 2));
        applicants->top = 0;
        applicants->cursor = 0;
        applicants->rollPhase = 0.0f;
        applicants->rollDir = 0.0f;
        applicants->sliding = 0;
        applicants->relight = 0;
        applicants->stateColour = 0xFF;
        applicants->enabled = 1;
        return applicants;
    }

    // The applicants window embeds an empty Stage object at the odd offset +0x289, whose destructor is called with flag
    // 0.
    GuestPtr<Applicants> ApplicantsBase_dtor(GuestPtr<Applicants> applicants, int16_t deleteFlag)
    {
        if (applicants)
        {
            applicants->vtable = globals::kApplicantsBaseVtable;
            lifetime::deleteTextBox(port::guest(&applicants->cardText));
            Stage_DeletingDtor(static_cast<int>(port::guest(&applicants->stage)), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(applicants.address);
        }
        return applicants;
    }

    // The applicants window: the base, its table (0x1BCF70), the pointer state from mode to cardPoint (the point (0, 2.3, 0, 1) in
    // cardPoint is what the cards are placed at), mode 0 and nothing selected.
    GuestPtr<Applicants> Applicants_ctor(GuestPtr<Applicants> applicants)
    {
        ApplicantsBase_ctor(applicants);
        applicants->vtable = globals::kApplicantsVtable;
        applicants->assignIndex = 0;
        applicants->assignTimer = 0;
        applicants->mode = 0;
        applicants->cardPoint.x = 0.0f;
        applicants->cardPoint.y = 2.3f;
        applicants->cardPoint.z = 0.0f;
        applicants->cardPoint.w = 1.0f;
        Applicants_PlaceAt(applicants, GuestPtr<ps2f>::of(applicants->cardPoint.x));
        Applicants_SetMode(applicants, 0);
        Applicants_ScrollTo(applicants, -1);
        return applicants;
    }

    // The card text of the applicant under the cursor (top), built in the buffer at 0x1F3790: the family's names (or, for the
    // home types 5 to 8, the mayor's and the city's, or a fixed text when there are none) padded to 30 characters; for the other
    // types two numbers of the family; the month and the year (the entry's month count split by 12), the name of the home type
    // and its mark by the type's rule; and, 30 characters further on, a line of 26 bytes of the building's description (picked by the
    // applicant's claim section) and the size of the type. The state's colour (the table at 0x1BD998 for states below 8) is put
    // in stateColour and the text goes into the card's text box (cardText). Nothing without applicants.
    void Applicants_BuildInfo(GuestPtr<Applicants> applicants)
    {
        port::GuestFrame<0x90> frame;
        const uint32_t sp = frame.ptr().address;
        const uint32_t seat = sp + 0x68u, month = sp + 0x78u, year = sp + 0x70u, members = sp + 0x80u, size = sp + 0x88u;
        if (applicants->count == 0)
            return;
        const GuestPtr<ApplicantEntry> entry = applicants.as<ApplicantEntry>() + applicants->top;
        const GuestPtr<Family> family = Family_Get(entry->family, 0);
        const GuestPtr<BuildingType> type = globals::buildingType(family->homeType);
        Text_FormatPadded(GuestPtr<char>{seat}, family->members[0].age, 2);
        const int32_t months = entry->month;
        Text_FormatPadded(GuestPtr<char>{month}, remainder(months, 12) + 1, 2);
        Text_FormatPadded(GuestPtr<char>{year}, divide(months, 12) + 1, 3);
        Text_FormatPadded(GuestPtr<char>{members}, family->memberCount, 3);
        Text_FormatPadded(GuestPtr<char>{size}, type->size, 1);
        const uint32_t homeType = family->homeType;
        const bool official = homeType == 8 || homeType == 7 || homeType == 6 || homeType == 5;
        if (official)
        {
            if (port::load<int8_t>(globals::kMayorGivenName) == 0 && port::load<int8_t>(globals::kMayorName) == 0)
                sdk::strcpy(globals::kApplicantText, globals::kApplicantTextPlayer);
            else
                sdk::sprintf(globals::kApplicantText, globals::kApplicantTextName, globals::kMayorGivenName, globals::kMayorName);
        }
        else
            // the first member's names
            sdk::sprintf(globals::kApplicantText, globals::kApplicantTextName,
                         port::guest(family->members[0].givenName), port::guest(family->members[0].surname));
        port::store<uint8_t>(globals::kApplicantText + 0x19u, 0);
        int length = sdk::strlen(globals::kApplicantText);
        sdk::memset(globals::kApplicantText + static_cast<uint32_t>(length), 0x20, 0x1E - length);
        port::store<uint8_t>(globals::kApplicantText + 0x1Eu, 0);
        if (official)
            sdk::strcat(globals::kApplicantText, globals::kApplicantTextUnknown);
        else
            sdk::sprintf(globals::kApplicantText + static_cast<uint32_t>(sdk::strlen(globals::kApplicantText)),
                         globals::kApplicantTextLines, seat, members);
        sdk::sprintf(globals::kApplicantText + static_cast<uint32_t>(sdk::strlen(globals::kApplicantText)),
                     globals::kApplicantTextDate, month, year, port::guest(type->name));
        switch (type->rule)
        {
        case 4:
            sdk::strcat(globals::kApplicantText, globals::kApplicantTextUnit);
            break;
        case 3:
        case 2:
        case 1:
            sdk::strcat(globals::kApplicantText, globals::kApplicantTextBuilding);
            break;
        default:
            break;
        }
        sdk::strcat(globals::kApplicantText, globals::kApplicantTextNewline);
        const int base = sdk::strlen(globals::kApplicantText);
        const uint32_t line = globals::kApplicantText + static_cast<uint32_t>(base);
        const uint32_t table = globals::claimTexts.get();
        const uint32_t claim = applicants->claims[applicants->top];
        sdk::memcpy(line, table + port::load<uint16_t>(table + 2u * port::load<uint16_t>(table + 4u) + 2u * claim), 0x1A);
        port::store<uint8_t>(globals::kApplicantText + 0x1Au + static_cast<uint32_t>(base), 0);
        const int total = sdk::strlen(globals::kApplicantText);
        sdk::memset(globals::kApplicantText + static_cast<uint32_t>(total), 0x20, base + 0x1E - total);
        port::store<uint8_t>(globals::kApplicantText + 0x1Eu + static_cast<uint32_t>(base), 0);
        sdk::sprintf(line + 0x1Eu, globals::kApplicantTextMetres, size);
        const uint32_t state = static_cast<uint16_t>(entry->state);
        applicants->stateColour = state < 8 ? port::load<uint8_t>(globals::kApplicantStateColours + state) : 0;
        TextBox_SetText(applicants->cardText, GuestPtr<char>{globals::kApplicantText}, 0);
    }

    // Sets the applicants window mode (cardShown); mode 1 builds the card text of the applicant under the cursor.
    void Applicants_SetMode(GuestPtr<Applicants> applicants, int mode)
    {
        applicants->cardShown = mode;
        if (mode == 1)
            Applicants_BuildInfo(applicants);
    }

    // Puts the cursor on applicant `index` (the top one before is kept in savedTop): the card model's matrix is the standard one moved
    // 3 and 2.5 units from the first model's place, the view scrolls to nothing, the card text is built, and the mode goes to 1.
    void Applicants_Select(GuestPtr<Applicants> applicants, int index)
    {
        applicants->sliding = 1;
        applicants->slideFrame = 0;
        applicants->savedTop = static_cast<int32_t>(static_cast<uint32_t>(applicants->top));
        applicants->top = index;
        applicants->cursor = index;
        Mat4_Copy(applicants->cardNodeA, GuestPtr<Vec4>{globals::kIdentityMatrix});
        const Vec4 &frame = applicants->frameMatrix[3];
        Vec4 &card = applicants->cardNodeA[3];
        card.x = (ps2f(frame.x) - ps2f(3.0f)).v;
        card.y = (ps2f(frame.y) - ps2f(2.5f)).v;
        card.z = frame.z;
        Applicants_ScrollTo(applicants, -1);
        Applicants_BuildInfo(applicants);
        applicants->cardShown = 1;
        Applicants_BuildInfo(applicants);
    }

    int Applicants_AnyWaiting(GuestPtr<Applicants> applicants)
    {
        for (const ApplicantEntry &entry : applicants->entries)
            if (entry.state == 2)
                return 1;
        return 0;
    }

    int Applicants_Find(GuestPtr<Applicants> applicants, uint32_t family)
    {
        // count is not limited to 32 here, so step through guest memory like the original.
        const GuestPtr<ApplicantEntry> entries = GuestPtr<ApplicantEntry>::of(applicants->entries[0]);
        for (int i = 0; i < applicants->count; ++i)
            if (entries[i].family == family)
                return 1;
        return 0;
    }

    // The next entry from the iterator in the given state (guest address), or 0; advances the iterator.
    int Applicants_FindFrom(GuestPtr<Applicants> applicants, GuestPtr<uint32_t> iterator, uint32_t state)
    {
        while (*iterator <= 31)
        {
            const ApplicantEntry &entry = applicants->entries[(*iterator)++];
            if (static_cast<uint16_t>(entry.state) == state)
                return static_cast<int>(port::guest(&entry));
        }
        return 0;
    }

    // After entry `index` left the list (-1: none did): pulls the two list positions back over it, clamps
    // them to the list and refreshes each entry's claim section.
    void Applicants_ScrollTo(GuestPtr<Applicants> applicants, int index)
    {
        if (index != -1)
        {
            if (index < applicants->top)
                --applicants->top;
            if (index < applicants->cursor)
                --applicants->cursor;
        }
        if (applicants->count == 0)
            return;
        const auto clamp = [&](int value)
        {
            const int last = applicants->count - 1;
            return value < 0 ? 0 : (last < value ? last : value);
        };
        applicants->cursor = clamp(applicants->cursor);
        applicants->top = clamp(applicants->top);
        if (applicants->rollDir == ps2f(0.0f))
            applicants->relight = 1;
        const GuestPtr<ApplicantEntry> entries = GuestPtr<ApplicantEntry>::of(applicants->entries[0]);
        const GuestPtr<uint16_t> claims = GuestPtr<uint16_t>::of(applicants->claims[0]);
        for (int i = 0; i < applicants->count; ++i)
            claims[i] = GuestPtr<BuildingType>{globals::buildingTypeAddress(entries[i].type)}->claimC;
    }

    // Places the applicant card at `point`: both card models there (their matrices' last rows), and the card text
    // positioned and sized from the point's x, y and depth (z) through fixed factors.
    void Applicants_PlaceAt(GuestPtr<Applicants> applicants, GuestPtr<ps2f> point)
    {
        for (int32_t axis = 0; axis < 3; ++axis)
        {
            (GuestPtr<ps2f>::of(applicants->frameMatrix[3].x) + axis)[0] = point[axis];
            (GuestPtr<ps2f>::of(applicants->cardMatrix[3].x) + axis)[0] = point[axis];
        }
        const ps2f depth = point[2];
        const auto scaled = [](float factor, ps2f value) { return sdk::fptosi(ps2f(factor) * value); };
        const int x = scaled(144.0f, point[0]) + 0x77E;
        const int left = (x + scaled(45.0f, depth)) << 4;
        const int y = scaled(72.0f, point[1]) + 0x7D6;
        const int top = (y - scaled(7.1f, depth)) << 4;
        const int charWidth = 0xC0 - scaled(16.8f, depth);
        const int charHeight = 0xB0 - scaled(16.0f, depth);
        const int pitchX = 0xB0 - scaled(14.7f, depth);
        const int pitchY = 0xC0 - scaled(16.3f, depth);
        TextBox_SetPosAndSize(applicants->cardText, left, top, charWidth, charHeight, pitchX, pitchY, -0x100000);
    }

    // Removes entry `index`, moving the later ones up, and frees the last slot.
    void Applicants_RemoveAt(GuestPtr<Applicants> applicants, int index)
    {
        const GuestPtr<ApplicantEntry> entries = GuestPtr<ApplicantEntry>::of(applicants->entries[0]);
        int i = index;
        for (; i < applicants->count - 1; ++i)
            entries[i] = entries[i + 1];
        entries[i].state = 0;
        --applicants->count;
        Applicants_ScrollTo(applicants, index);
    }

    int Applicants_Clear(GuestPtr<Applicants> applicants)
    {
        applicants->count = 0;
        applicants->shownCount = 0;
        for (int i = 0; i < 32; ++i)
        {
            applicants->entries[i].state = 0;
            applicants->entries[i].index = static_cast<uint16_t>(i);
        }
        return static_cast<int>(applicants.address);
    }

    namespace
    {
        // The applicants card text: its place and size follow the card model's values (the x, y and, as the scale,
        // z of the translation row of cardNodeA): the pixel offsets scale with the model, the text box
        // shrinks with it.
        void placeCardText(GuestPtr<Applicants> applicants, int x, int y, ps2f scale)
        {
            const int xOffset = sdk::fptosi(ps2f(45.0f) * scale);
            const int yOffset = sdk::fptosi(ps2f(7.1f) * scale);
            const int width1 = 0xC0 - sdk::fptosi(ps2f(16.8f) * scale);
            const int width2 = 0xB0 - sdk::fptosi(ps2f(16.0f) * scale);
            const int width3 = 0xB0 - sdk::fptosi(ps2f(14.7f) * scale);
            const int width4 = 0xC0 - sdk::fptosi(ps2f(16.3f) * scale);
            TextBox_SetPosAndSize(applicants->cardText, (x + 0x77E + xOffset) * 0x10,
                                  ((y + 0x7D6) - yOffset) * 0x10, width1, width2, width3, width4, -0x100000);
        }
    }

    // The card slides in over the first 20 frames of its counter (slideFrame; its x grows by 0.15 a frame), stays, and
    // from frame 60 for 6 frames drifts (its y grows by 0.4 a frame); after that the counter, sliding and cardShown clear,
    // the cursor and the top entry take the saved entry (savedTop) and the list scrolls back to its first entry.
    void Applicants_Layout(GuestPtr<Applicants> applicants)
    {
        applicants->slideFrame = applicants->slideFrame + 1;
        const int32_t frame = applicants->slideFrame;
        Vec4 &place = applicants->cardNodeA[3];
        if (frame < 0x14)
        {
            place.x = ps2f(place.x) + ps2f(0.15f);
            const ps2f x = place.x, scale = place.z, y = place.y;
            const int pixelX = sdk::fptosi(ps2f(144.0f) * (ps2f(0.015f) + ps2f(1.1f) * x));
            const int pixelY = sdk::fptosi(ps2f(72.0f) * (y - ps2f(0.03f)));
            placeCardText(applicants, pixelX, pixelY, scale);
        }
        else if (frame >= 0x3C)
        {
            if (frame < 0x42)
            {
                place.y = ps2f(place.y) + ps2f(0.4f);
                const ps2f x = place.x, scale = place.z, y = place.y;
                const int pixelX = sdk::fptosi(ps2f(144.0f) * x);
                const int pixelY = sdk::fptosi(ps2f(72.0f) * (ps2f(1.11f) * y - ps2f(0.1f) * y));
                placeCardText(applicants, pixelX, pixelY, scale);
            }
            else
            {
                applicants->sliding = 0;
                const int32_t saved = applicants->savedTop;
                applicants->top = saved;
                applicants->cursor = saved;
                applicants->slideFrame = 0;
                Applicants_ScrollTo(applicants, -1);
                applicants->cardShown = 0;
            }
        }
    }

    // Placing is over: the applicant under the cursor, if a tile was chosen for it, gets its timer set and the footprint of its home
    // type highlighted on the map at that tile. The pad's focus (Triangle) is then taken for the window, the card flies back, the
    // card text is rebuilt and the notice line cleared.
    void Applicants_StartPlacing(GuestPtr<Applicants> applicants, GuestPtr<CityScene> city)
    {
        if (applicants->mode != kPlacing)
            return;
        GuestPtr<ApplicantEntry> entry{0u}; // with no applicants the game reads the start of memory
        if (applicants->count != 0)
            entry = applicants.as<ApplicantEntry>() + applicants->cursor;
        if (static_cast<uint16_t>(entry->state) == applicant_state::kToBePlaced)
        {
            entry->timer = 6;
            const uint32_t type = static_cast<uint32_t>(Family_GetTypeIndex(entry->family));
            const uint32_t tile = entry->tile;
            Map_HighlightArea(city->map, static_cast<int>(tile & 0x7Fu), static_cast<int>(tile >> 7), globals::buildingType(type)->size);
        }
        Pad_TakeFocus(1, static_cast<int>(pad::kTriangle));
        applicants->mode = kFliesBack;
        applicants->step = 0.02f;
        Applicants_SetMode(applicants, 1);
        Notice_Clear(city->notice);
    }

    void Applicants_LoadState(GuestPtr<Applicants> applicants, GuestPtr<McManager> mc) { SaveFile_Read(mc, static_cast<int>(applicants.address), 0x284); }

    // The entries not done yet.
    int Applicants_CountActive(GuestPtr<Applicants> applicants)
    {
        int active = 0;
        for (int i = 0; i < applicants->count; ++i)
            if (static_cast<uint16_t>(applicants->entries[i].state) < applicant_state::kDone)
                ++active;
        return active;
    }

    // The entry under the cursor, 0 with no applicants.
    int Applicants_GetSelected(GuestPtr<Applicants> applicants)
    {
        if (applicants->count == 0)
            return 0;
        return static_cast<int>((applicants.field(&Applicants::entries) + applicants->cursor).address);
    }

    void Applicants_RemoveFamily(GuestPtr<Applicants> applicants, uint32_t family)
    {
        for (int i = 0; i < applicants->count; ++i)
        {
            if (family == applicants->entries[i].family)
            {
                Applicants_RemoveAt(applicants, i);
                return;
            }
        }
    }

    void Applicants_SaveState(GuestPtr<Applicants> applicants, GuestPtr<McManager> mc) { SaveFile_Write(mc, static_cast<int>(applicants.address), 0x284); }

    // Adds a family to the applicants list (up to 32): state, family, the month, the home type of the family, and the
    // 0x4000 / 0x3F80 markers of an entry not yet placed. Returns the new entry's index, 0 when the list is full.
    int Applicants_Add(GuestPtr<Applicants> applicants, int family, int month, uint16_t state)
    {
        const int32_t index = applicants->count;
        if (!(index < 0x20))
            return 0;
        const GuestPtr<Family> record = Family_Get(family, 0);
        const GuestPtr<ApplicantEntry> entry = GuestPtr<ApplicantEntry>::of(applicants->entries[index]);
        entry->state = static_cast<int16_t>(state);
        entry->family = static_cast<uint16_t>(family);
        entry->month = month;
        entry->home = kNoObject;
        entry->type = record->homeType;
        entry->tile = kNoTile;
        entry->index = static_cast<uint16_t>(index);
        entry->timer = 0;
        applicants->count = applicants->count + 1;
        return index;
    }

    // Adds the family to the applicants and, when `select` is not 0, moves the cursor to the new entry.
    void Applicants_AddAndShow(GuestPtr<Applicants> applicants, int family, int month, int select)
    {
        const int index = Applicants_Add(applicants, family, month, applicant_state::kApplied);
        if (select != 0)
            Applicants_Select(applicants, index);
    }

    // One step of an applicant on its way to a home, by the entry's state (the ones not here do nothing). A new one waits five
    // frames and, unless three entries are already waiting or building, starts waiting. One to be placed waits nine frames, clears
    // the footprint's highlight on the map and tries to place the family's home (mm_Map_PlaceObject): without room it starts over,
    // otherwise it waits for the building to be built, moves the family in (mm_Family_AssignHome) and leaves the list.
    void Applicants_AssignToBuilding(GuestPtr<Applicants> applicants, GuestPtr<CityScene> city, int index)
    {
        const GuestPtr<ApplicantEntry> entry = GuestPtr<ApplicantEntry>::of(applicants->entries[index]);
        const auto setState = [&](uint16_t state) { entry->state = static_cast<int16_t>(state); };
        const auto tick = [&] {
            const int32_t timer = entry->timer + 1;
            entry->timer = timer;
            return timer;
        };
        switch (static_cast<uint16_t>(entry->state))
        {
        case applicant_state::kApplied:
            if (tick() >= 5)
            {
                int active = 0;
                for (uint32_t i = 0; i < 0x20u; ++i)
                {
                    const uint32_t state = static_cast<uint16_t>(applicants->entries[i].state);
                    if (state >= applicant_state::kWaiting && state <= applicant_state::kBuilding)
                        ++active;
                }
                if (active < 3)
                {
                    setState(applicant_state::kWaiting);
                    entry->timer = 0;
                }
            }
            break;
        case applicant_state::kToBePlaced:
            if (tick() >= 9)
            {
                const uint32_t family = entry->family;
                const uint32_t tile = entry->tile;
                const uint32_t homeType = Family_Get(static_cast<int>(family), 0)->homeType;
                Map_UnhighlightArea(city->map, static_cast<int>(tile & 0x7Fu), static_cast<int>(tile >> 7),
                                    globals::buildingType(homeType)->size);
                const int placed = Map_PlaceObject(city->map, static_cast<int>(family), static_cast<int>(homeType),
                                                   static_cast<int>(tile & 0x7Fu), static_cast<int>(tile >> 7), city);
                if (placed == kNoObject)
                    setState(applicant_state::kApplied);
                else
                {
                    entry->home = static_cast<uint16_t>(placed);
                    setState(applicant_state::kBuilding);
                }
            }
            break;
        case applicant_state::kBuilding:
            if ((Map_GetRecord(city->map, entry->home)->flags & object_flag::kBuilt) != 0)
                setState(applicant_state::kMovesIn);
            break;
        case applicant_state::kMovesIn:
            Family_AssignHome(city->map, city, entry->family, entry->home);
            setState(applicant_state::kMovedIn);
            break;
        case applicant_state::kMovedIn:
            setState(applicant_state::kDone);
            break;
        case applicant_state::kDone:
            Applicants_RemoveAt(applicants, index);
            break;
        default:
            break;
        }
    }

    // One frame of the applicants list. The card moves with a point (cardPoint: x, y, z) and a speed (step) that doubles every
    // frame. Shut, every 11 frames the next entry (of 32, assignIndex) goes a step on its way (mm_Applicants_AssignToBuilding), and
    // the list opens when the city goes to its mode. Open, Triangle closes it, Cross places the selected entry (unless its home is
    // already on its way), and left and right move on (the next family prefetched). Placing first flies the card away, clears the
    // highlight of a place chosen before, and gives the player the placing mode; while the home is being placed the notice says
    // where such a building can go; then the card flies back. The result is the city mode to go to.
    int Applicants_Update(GuestPtr<Applicants> applicants, GuestPtr<CityScene> city)
    {
        const uint32_t a = applicants.address;
        const auto loadF = [](uint32_t at) { return ps2f(std::bit_cast<float>(port::load<uint32_t>(at))); };
        const auto storeF = [](uint32_t at, ps2f value) { port::store<uint32_t>(at, std::bit_cast<uint32_t>(value.v)); };
        const auto place = [&]() { Applicants_PlaceAt(applicants, GuestPtr<ps2f>{a + 0x330u}); };
        // The cursor stays among the entries; the family of the entry it lands on is prefetched.
        const auto moveCursor = [&](int32_t step) {
            applicants->cursor = applicants->cursor + step;
            const int32_t moved = applicants->cursor;
            int32_t clamped = 0;
            if (moved >= 0)
            {
                clamped = applicants->count - 1;
                if (!(clamped < moved))
                    clamped = moved;
            }
            applicants->cursor = clamped;
            const int32_t at = applicants->cursor;
            Family_Prefetch(applicants->entries[at].family, 0);
        };
        // The entry under the cursor, or 0 with none.
        const auto selected = [&]() { return applicants->count == 0 ? 0u : a + 20u * static_cast<uint32_t>(applicants->cursor); };
        int result = CityScene_GetMode(city);
        switch (static_cast<uint32_t>(applicants->mode))
        {
        case kShut:
        {
            const int32_t timer = applicants->assignTimer + 1;
            applicants->assignTimer = timer;
            if (timer >= 11)
            {
                applicants->assignTimer = 0;
                Applicants_AssignToBuilding(applicants, city, applicants->assignIndex);
                const int32_t next = applicants->assignIndex + 1;
                applicants->assignIndex = next;
                if (!(next < 0x20))
                    applicants->assignIndex = 0;
            }
            if (result == city_mode::kApplicants)
            {
                applicants->mode = kSlidesIn;
                applicants->step = 0.02f;
                Applicants_SetMode(applicants, 1);
                Sound_PlaySe(se::kOpen, 0, 0x3C, 0.0f, 0.0f);
            }
            return result;
        }
        case kSlidesIn:
        {
            const ps2f arrival(0.21f);
            applicants->cardPoint.y = applicants->cardPoint.y - applicants->step;
            applicants->step = applicants->step + applicants->step;
            if (applicants->cardPoint.y <= arrival)
            {
                applicants->mode = kOpen;
                applicants->cardPoint.y = arrival;
                city->hudVisible[2] = 0;
                city->hudVisible[3] = 0;
            }
            place();
            return result;
        }
        case kOpen:
            if ((Pad_Pressed(0) & pad::kTriangle) != 0)
            {
                applicants->mode = kSlidesOut;
                applicants->step = 0.02f;
                city->hudVisible[2] = 1;
                city->hudVisible[3] = 1;
                Sound_PlaySe(se::kClose, 0, 0x3C, 0.0f, 0.0f);
            }
            else if ((Pad_Pressed(0) & pad::kCross) != 0)
            {
                const uint32_t state = static_cast<uint16_t>(applicants->entries[applicants->cursor].state);
                if ((state != applicant_state::kFree && state <= applicant_state::kToBePlaced) || state == applicant_state::kBoughtHouse)
                {
                    applicants->mode = kFliesAway;
                    applicants->step = 0.02f;
                }
            }
            else if ((Pad_GetRepeat() & pad::kLeft) != 0)
                moveCursor(-1);
            else if ((Pad_GetRepeat() & pad::kRight) != 0)
                moveCursor(1);
            return result;
        case kSlidesOut:
        {
            const ps2f out(2.3f);
            applicants->cardPoint.y = applicants->cardPoint.y + applicants->step;
            applicants->step = applicants->step + applicants->step;
            if (!(applicants->cardPoint.y < out))
            {
                applicants->mode = kShut;
                applicants->cardPoint.y = out;
                Applicants_SetMode(applicants, 0);
                result = city_mode::kWalk;
            }
            place();
            return result;
        }
        case kPlacing:
        {
            const GuestPtr<ApplicantEntry> entry{selected()};
            const int32_t state = static_cast<uint16_t>(entry->state);
            if (state == applicant_state::kApplied || state == applicant_state::kWaiting)
            {
                const int type = Family_GetTypeIndex(entry->family);
                const GuestPtr<BuildingType> record{globals::buildingTypeAddress(static_cast<uint32_t>(type))};
                const uint8_t sort = record->rule;
                if (sort == 4)
                    Notice_Show(city->notice, 5);
                else if (sort == 0)
                    Notice_Show(city->notice, (record->flags & type_flag::kPort) != 0 ? 6 : 2);
                else
                    Notice_Show(city->notice, 4);
            }
            else if (state == applicant_state::kToBePlaced)
                Notice_Show(city->notice, 3);
            return result;
        }
        case kFliesAway:
        {
            applicants->cardPoint.x = applicants->cardPoint.x - ps2f(0.8f) * applicants->step;
            applicants->cardPoint.y = applicants->cardPoint.y + ps2f(0.5f) * applicants->step;
            applicants->cardPoint.z = applicants->cardPoint.z + ps2f(2.0f) * applicants->step;
            applicants->step = applicants->step + applicants->step;
            if (!(applicants->cardPoint.y < ps2f(1.8f)))
            {
                const GuestPtr<ApplicantEntry> entry{selected()};
                if (static_cast<uint16_t>(entry->state) == applicant_state::kToBePlaced)
                {
                    const int type = Family_GetTypeIndex(entry->family);
                    const uint32_t position = entry->tile;
                    Map_UnhighlightArea(city->map, static_cast<int>(position & 0x7Fu), static_cast<int>(position >> 7),
                                        globals::buildingType(static_cast<uint32_t>(type))->size);
                }
                Player_SetMode(city->player, player_mode::kPlaceHome);
                result = city_mode::kPlaceHome;
                applicants->mode = kPlacing;
                applicants->cardPoint.x = -3.0f;
                applicants->cardPoint.y = 1.8f;
                applicants->cardPoint.z = 7.0f;
            }
            place();
            return result;
        }
        case kFliesBack:
        {
            const ps2f arrival(0.21f);
            applicants->cardPoint.x = applicants->cardPoint.x + ps2f(0.8f) * applicants->step;
            applicants->cardPoint.y = applicants->cardPoint.y - ps2f(0.5f) * applicants->step;
            applicants->cardPoint.z = applicants->cardPoint.z - ps2f(2.0f) * applicants->step;
            applicants->step = applicants->step + applicants->step;
            if (applicants->cardPoint.y <= arrival)
            {
                Player_SetMode(city->player, player_mode::kBack);
                result = city_mode::kApplicants;
                applicants->mode = kOpen;
                applicants->cardPoint.x = 0.0f;
                applicants->cardPoint.y = arrival;
                applicants->cardPoint.z = 0.0f;
                Applicants_ScrollTo(applicants, -1);
                Pad_ReleaseFocus(1);
            }
            place();
            return result;
        }
        default:
            return result;
        }
    }

    namespace
    {
        // The claim colour of the entry (the icon of the first item its home supplies, level 1, mm_ClaimIcon_GetColor)
        // with each of red, green and blue brought halfway to 1 from where it is, and colour table entry 12 (lit) in w.
        void entryColour(GuestPtr<Applicants> applicants, int32_t entry, GuestPtr<Vec4> out)
        {
            const uint32_t icon = Claim_GetSupplies(applicants->claims[entry])->id;
            ClaimIcon_GetColor(icon, 1, out);
            for (ps2f Vec4::*lane : {&Vec4::x, &Vec4::y, &Vec4::z})
            {
                const ps2f value = (*out).*lane;
                if (value < ps2f(1.0f))
                    (*out).*lane = ps2f(1.0f) - ps2f(0.5f) * (ps2f(1.0f) - value);
                else
                    (*out).*lane = ps2f(1.0f) + ps2f(0.5f) * (value - ps2f(1.0f));
            }
            port::store<int32_t>(out.field(&Vec4::w).address, 12);
        }
    }

    // The lighting of the applicant card's claim icons as the cursor and the shown entry (top) move. Idle (rollDir
    // 0), a gap between them starts a step: forward (top < cursor: direction +1, the icon of the top entry lit on the eight nodes of the
    // table at 0x1B7A10, the cursor's on the first) or backward (direction -1, rollPhase at 40, the other way round). Moving, the
    // phase runs by twice the direction; at 20 the shown entry steps toward the cursor (by the direction when they are next to each
    // other, else to the entry beside it), the info text is rebuilt (mode 1) and sound 9 plays; past 40 or below 0 the step ends and
    // the shown entry's icon is lit on all the nodes. An icon's colour (mm_ClaimIcon_GetColor, level 1) is brightened by halving
    // its distance from 1 on each of red, green and blue.
    void Applicants_DrawDetails(GuestPtr<Applicants> applicants)
    {
        struct Locals
        {
            uint8_t gap_00[0x60];
            Vec4 settled;              // +0x60 the colour once the roll ends
            Vec4 forward;              // +0x70 the colours as a roll forward starts
            Vec4 backward;             // +0x80 and a roll back
        };
        static_assert(offsetof(Locals, settled) == 0x60 && offsetof(Locals, forward) == 0x70 &&
                      offsetof(Locals, backward) == 0x80 && sizeof(Locals) == 0x90);
        port::GuestFrameOf<Locals> frame;
        // The index is kept among the entries (0 to count - 1).
        const auto clampIndex = [&](int32_t &index) {
            int32_t clamped = 0;
            if (index >= 0)
            {
                clamped = applicants->count - 1;
                if (!(clamped < index))
                    clamped = index;
            }
            index = clamped;
        };
        const auto model = [&]() { return applicants->frameModel; };
        const auto lightAll = [&](GuestPtr<Vec4> colour) {
            for (uint32_t node = 0; node < 8; ++node)
                A3DObject_ChangeLuminosity(model(), colour, port::load<uint8_t>(globals::kApplicantNodeGroups + node));
        };
        const auto lightFirst = [&](GuestPtr<Vec4> colour) { A3DObject_ChangeLuminosity(model(), colour, 0); };
        const GuestPtr<Vec4> forward = frame.at(&Locals::forward), backward = frame.at(&Locals::backward);
        const GuestPtr<Vec4> settled = frame.at(&Locals::settled);
        if (applicants->rollDir == ps2f(0.0f))
        {
            if (applicants->count == 0)
                return;
            const int32_t top = applicants->top, cursor = applicants->cursor;
            if (top < cursor)
            {
                applicants->rollDir = 1.0f;
                clampIndex(applicants->cursor);
                clampIndex(applicants->top);
                entryColour(applicants, applicants->top, forward);
                lightAll(forward);
                entryColour(applicants, applicants->cursor, forward);
                lightFirst(forward);
                applicants->stateColour = 0xFF;
            }
            else if (cursor < top)
            {
                applicants->rollDir = -1.0f;
                applicants->rollPhase = 40.0f;
                clampIndex(applicants->cursor);
                clampIndex(applicants->top);
                entryColour(applicants, applicants->top, backward);
                lightFirst(backward);
                entryColour(applicants, applicants->cursor, backward);
                lightAll(backward);
            }
            return;
        }
        if (applicants->rollPhase == ps2f(20.0f))
        {
            const int32_t top = applicants->top, cursor = applicants->cursor;
            if (std::abs(top - cursor) < 2)
                applicants->top = applicants->top + sdk::fptosi(applicants->rollDir);
            else if (cursor < top)
                applicants->top = cursor + 1;
            else
                applicants->top = cursor - 1;
            if (applicants->top < 0)
                applicants->top = 0;
            applicants->cardShown = 1;
            Applicants_BuildInfo(applicants);
            Sound_PlaySe(se::kTurnPage, 0, 0x3C, 0.0f, 0.0f);
        }
        const ps2f phase = applicants->rollPhase + ps2f(2.0f) * applicants->rollDir;
        applicants->rollPhase = phase;
        if (phase < ps2f(40.0f) && !(phase < ps2f(0.0f)))
            return;
        applicants->rollPhase = 0.0f;
        applicants->rollDir = 0.0f;
        entryColour(applicants, applicants->top, settled);
        lightAll(settled);
        lightFirst(settled);
    }

    // The applicants panel for one frame (nothing while enabled is 0). With mode 1 and entries: the details step
    // (Applicants_DrawDetails), the card model (frameModel) played at rollPhase and, once relight was set, lit again
    // with the shown entry's colour (the flag is cleared) on all of its nodes; then the model is drawn, a changed entry
    // count (shownCount) scrolls to the top, and the entries' icons are placed on the nodes of the icon model
    // (cardModel): the node is the second of the table at 0x1B7A18 for an entry of kind 4 to 7, else the first; the
    // matrix at that node is the identity moved by the entry's place (the spacing is 2.2 over the count, kept between
    // 0.05 and 0.1, along x; y 0.73 less than the card's; z 0.07 less for the shown entry, 0.001 more a place of
    // distance from the cursor less 0.03 for the others) and the node is drawn with the entry's brightened claim
    // colour. Past the entries the marker (cardNodeB, when stateColour is not 0xFF) is placed beside the card (an x
    // offset from the table at 0x1B7A20) and drawn on node 2. With no entries a white mesh 4 of the icon model is drawn
    // instead. Whenever the mode is not 0 and sliding is set, the layout runs and the shown entry's icon is drawn on
    // node 0; the card text (cardText) shows when cardShown is set and there are entries.
    void Applicants_Draw(GuestPtr<Applicants> applicants)
    {
        struct Locals
        {
            uint8_t gap_00[0x90];
            Vec4 colour;               // +0x90 an icon's colour
            Vec4 relit;                // +0xA0 the card's, when relit
        };
        static_assert(offsetof(Locals, colour) == 0x90 && offsetof(Locals, relit) == 0xA0 && sizeof(Locals) == 0xB0);
        port::GuestFrameOf<Locals> frame;
        const auto cardModel = [applicants]() { return applicants->frameModel; };
        const auto iconModel = [applicants]() { return applicants->cardModel; };
        const GuestPtr<Vec4> colour = frame.at(&Locals::colour), relit = frame.at(&Locals::relit);
        const uint8_t mode = applicants->enabled;
        if (mode == 0)
            return;
        if (mode == 1)
        {
            DmaList_QueueClearZ();
            const int32_t count = applicants->count;
            if (count > 0)
            {
                Applicants_DrawDetails(applicants);
                A3D_Animate(cardModel(), 0, applicants->rollPhase);
                const int32_t relight = applicants->relight;
                applicants->relight = 0;
                if (relight != 0)
                {
                    entryColour(applicants, applicants->top, relit);
                    A3DObject_ChangeLuminosity(cardModel(), relit, 0);
                    for (uint32_t node = 0; node < 8; ++node)
                        A3DObject_ChangeLuminosity(cardModel(), relit, port::load<uint8_t>(globals::kApplicantNodeGroups + node));
                }
                A3DObject_Draw(cardModel());
                const int32_t shown = applicants->count;
                const int32_t before = applicants->shownCount;
                applicants->shownCount = shown;
                if (shown != before)
                    Applicants_ScrollTo(applicants, -1);
                ps2f spacing = ps2f(2.2f) / ps2f(static_cast<float>(applicants->count));
                if (spacing < ps2f(0.05f))
                    spacing = ps2f(0.05f);
                else if (!(spacing <= ps2f(0.1f)))
                    spacing = ps2f(0.1f);
                for (int32_t i = 0; i < applicants->count; ++i)
                {
                    if (applicants->sliding != 0 && i == applicants->top)
                        continue;
                    const uint32_t kind = static_cast<uint16_t>(applicants->entries[i].state);
                    const uint32_t slot = kind >= 4u ? (kind < 8u ? 1u : 0u) : 0u;
                    const uint32_t nodeAt = globals::kApplicantFrameNodes + slot;
                    const uint32_t node = port::load<uint8_t>(nodeAt);
                    const GuestPtr<Vec4> world = GuestPtr<Vec4>::of(iconModel()->model->nodes[static_cast<int32_t>(node)].slot.matrix[0]);
                    Mat4_Copy(world, GuestPtr<Vec4>{globals::kIdentityMatrix});
                    const Vec4 &card = applicants->cardMatrix[3];
                    const ps2f place = ps2f(static_cast<float>(i)) * spacing;
                    world[3].x = (card.x + place) - ps2f(1.05f);
                    world[3].y = ps2f(-0.73f) + card.y;
                    const int32_t cursor = applicants->sliding != 0 ? applicants->savedTop : applicants->cursor;
                    if (cursor == i)
                        world[3].z = card.z - ps2f(0.07f);
                    else
                    {
                        const int32_t distance = std::abs(cursor - i);
                        world[3].z = (card.z + ps2f(0.001f) * ps2f(static_cast<float>(distance))) - ps2f(0.03f);
                    }
                    entryColour(applicants, i, colour);
                    Instance_DrawNode(iconModel(), colour, static_cast<int>(node), 0);
                }
                const uint8_t marker = applicants->stateColour;
                if (marker != 0xFF)
                {
                    const uint32_t markerMatrix = applicants->cardNodeB.address;
                    Mat4_Copy(GuestPtr<Vec4>{markerMatrix}, GuestPtr<Vec4>{globals::kIdentityMatrix});
                    Vec4 &markerAt = applicants->cardNodeB[3];
                    const Vec4 &frameAt = applicants->frameMatrix[3];
                    markerAt.x = frameAt.x + GuestPtr<ps2f>{globals::kApplicantMarkerX}[marker];
                    markerAt.y = frameAt.y;
                    markerAt.z = frameAt.z;
                    Instance_DrawNode(iconModel(), colour, 2, 0);
                }
            }
            else
            {
                frame->colour.x = 255.0f;
                frame->colour.y = 255.0f;
                frame->colour.z = 255.0f;
                port::store<int32_t>(colour.field(&Vec4::w).address, 12); // colour table entry 12
                Instance_DrawMesh(iconModel(), GuestPtr<Vec4>{applicants->frameMatrix.address}, colour, 4, 0);
            }
        }
        if (applicants->sliding != 0)
        {
            Applicants_Layout(applicants);
            DmaList_QueueClearZ();
            entryColour(applicants, applicants->top, colour);
            Instance_DrawNode(iconModel(), colour, 0, 0);
        }
        if (applicants->cardShown != 0 && applicants->count != 0)
            TextBox_Draw(applicants->cardText);
    }

    GuestPtr<Applicants> Applicants_dtor(GuestPtr<Applicants> applicants, int16_t deleteFlag)
    {
        if (applicants)
        {
            applicants->vtable = globals::kApplicantsVtable;
            ApplicantsBase_dtor(applicants, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(applicants.address);
        }
        return applicants;
    }

    PORT_FN(ApplicantsBase_ctor);
    PORT_FN(ApplicantsBase_dtor);
    PORT_FN(Applicants_ctor);
    PORT_FN(Applicants_BuildInfo);
    PORT_FN(Applicants_SetMode);
    PORT_FN(Applicants_Select);
    PORT_FN(Applicants_AnyWaiting);
    PORT_FN(Applicants_Find);
    PORT_FN(Applicants_FindFrom);
    PORT_FN(Applicants_ScrollTo);
    PORT_FN(Applicants_PlaceAt);
    PORT_FN(Applicants_RemoveAt);
    PORT_FN(Applicants_Clear);
    PORT_FN(Applicants_Layout);
    PORT_FN(Applicants_StartPlacing);
    PORT_FN(Applicants_LoadState);
    PORT_FN(Applicants_CountActive);
    PORT_FN(Applicants_GetSelected);
    PORT_FN(Applicants_RemoveFamily);
    PORT_FN(Applicants_SaveState);
    PORT_FN(Applicants_Add);
    PORT_FN(Applicants_AddAndShow);
    PORT_FN(Applicants_AssignToBuilding);
    PORT_FN(Applicants_Update);
    PORT_FN(Applicants_DrawDetails);
    PORT_FN(Applicants_Draw);
    PORT_FN(Applicants_dtor);
}
