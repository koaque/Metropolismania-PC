// The player's laptop: its entries, the Town's Pages and the sound test.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <bit>
#include <cstddef>

namespace mm
{
    namespace
    {
        // The sound test: the volume it starts with, and how far the pitch goes either way.
        constexpr int kTestVolume = 0x27FF, kPitchLimit = 0x4000;

        // Laptop.state
        enum : int32_t
        {
            kShut = 0,
            kOpening = 1,
            kPicking = 2,      // the selected entry is lifted
            kTurning = 3,      // the carousel, to the next entry
            kLaptopCloses = 4,
        };

        // TownPages.mode
        enum : int32_t
        {
            kBookStarts = 0,
            kBookOpens = 1,
            kBookOpen = 2,
            kTurnsPage = 3,
            kBookCloses = 4,
            kCursorSlides = 5,
            kFlipsTo = 6,      // targetPage
        };

        // TitleScene.testPage: the sound test
        enum : uint32_t
        {
            kEffects = 0,
            kMusic = 1,
            kStartsTest = 100,
            kStartsBanks = 101,
            kStartsWaiting = 102,
            kLeaves = 200,
            kLeaving = 201,
            kLeft = 300,
        };
    }

    using packet::addressOf;

    // ---- the laptop

    GuestPtr<Laptop> Laptop_ctor(GuestPtr<Laptop> laptop)
    {
        laptop->model = globals::menuWindowModel;
        laptop->state = kShut;
        laptop->text = null;
        laptop->selected = 0;
        return laptop;
    }

    // The first-time entries from the template; the default count is 4 until something changes it.
    void Laptop_InitEntries()
    {
        if (globals::laptopDefaultSet == 0)
        {
            globals::laptopDefaultCount = 4;
            globals::laptopDefaultSet = 1;
        }
        for (uint32_t i = 0; i < 14; ++i)
            globals::laptopEntries[i] = globals::laptopTemplate[i];
        globals::laptopEntryCount = globals::laptopDefaultCount;
    }

    namespace
    {
        GuestPtr<int32_t> laptopEntry(int i) { return globals::laptopEntries + i; }
    }

    // Adds an entry (14 slots, -1 free) unless it is there. Entries 6 to 8 are tiers of one thing: a better one
    // replaces a worse, a worse one is not added.
    void Laptop_AddEntry(GuestPtr<Laptop>, int entry)
    {
        for (int i = 0; i < 14; ++i)
            if (*laptopEntry(i) == entry)
                return;
        if (entry >= 6 && entry < 9)
        {
            for (int i = 0; i < 14; ++i)
            {
                const int32_t existing = *laptopEntry(i);
                if (existing < 6)
                    continue;
                if (entry >= existing)
                {
                    *laptopEntry(i) = entry;
                    return;
                }
                if (existing < 9)
                    return;
            }
        }
        for (int i = 0; i < 14; ++i)
        {
            if (*laptopEntry(i) != -1)
                continue;
            *laptopEntry(i) = entry;
            ++globals::laptopEntryCount;
            return;
        }
    }

    // Removes the entry: the ones after it move up, the last slot is freed, and the cursor (selected) steps back when
    // nothing follows.
    void Laptop_RemoveEntry(GuestPtr<Laptop> laptop, int entry)
    {
        for (int i = 0; i < 14; ++i)
        {
            if (*laptopEntry(i) != entry)
                continue;
            int last = i;
            for (; last < 13; ++last)
                *laptopEntry(last) = *laptopEntry(last + 1);
            *laptopEntry(last) = -1;
            --globals::laptopEntryCount;
            if (*laptopEntry(i) == -1)
                --laptop->selected;
            return;
        }
    }

    void Laptop_SaveState(GuestPtr<Laptop>, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, globals::laptopEntryCount.ptr(), 4);
        SaveFile_Write(mc, globals::laptopEntries, 14 * sizeof(int32_t));
    }

    // Runs the selected laptop entry (selected, into the entry list) and returns the scene mode to go to (the current one
    // when nothing changes). The car navigation switches the minimap; the resignation letter queues event 6 and is used up; the
    // scan is the developers' unlock: every family a friend, the other things added, the largest bag and 1000000000 money.
    int Laptop_RunEntry(GuestPtr<Laptop> laptop, GuestPtr<CityScene> city)
    {
        int mode = CityScene_GetMode(city);
        const uint32_t entry = globals::laptopEntries[laptop->selected];
        const auto player = [&](int playerMode) {
            Player_SetMode(city->player, playerMode);
            return city_mode::kWalk;
        };
        switch (entry)
        {
        case laptop_entry::kSaveOrQuit:
            return city_mode::kPause;
        case laptop_entry::kPhone:
            return player(player_mode::kPhone);
        case laptop_entry::kChalk:
            return player(player_mode::kChalk);
        case laptop_entry::kApplicationForm:
            return city_mode::kApplicants;
        case laptop_entry::kTownPages:
            return city_mode::kTownPages;
        case laptop_entry::kCarNavigation:
            globals::stageState->flags ^= stage_flag::kMinimap;
            return mode;
        case laptop_entry::kSmallBag:
        case laptop_entry::kBigBag:
        case laptop_entry::kPrettyBag:
            return city_mode::kBag;
        case laptop_entry::kExpulsionOrder:
            return player(player_mode::kExpulsionOrder);
        case laptop_entry::kNotebook:
            return city_mode::kNotebook;
        case laptop_entry::kShovel:
            return player(player_mode::kShovel);
        case laptop_entry::kResignationLetter:
            Event_Trigger(city->events, 6, city, null);
            Laptop_RemoveEntry(laptop, laptop_entry::kResignationLetter);
            return city_mode::kWalk;
        case laptop_entry::kScan:
            Family_BefriendAll();
            globals::stageState->flags |= stage_flag::kEveryoneFriend;
            for (const int added : {laptop_entry::kTownPages, laptop_entry::kCarNavigation, laptop_entry::kPrettyBag,
                                    laptop_entry::kExpulsionOrder, laptop_entry::kNotebook, laptop_entry::kResignationLetter})
                Laptop_AddEntry(laptop, added);
            Laptop_RemoveEntry(laptop, laptop_entry::kScan);
            city->bag->size = 3; // the biggest
            globals::stageState->money = 1000000000;
            return mode;
        default:
            return mode;
        }
    }

    // Draws the laptop: the fade and depth clear, its title text, and for each entry (count at 0x1BDAB8) the model node (list at
    // 0x1F36F0) with that entry's matrix (entryMatrices) copied into the node's draw slot first; the selected
    // entry (while picking) is lit with the colour at 0x1AF690 (alpha 12), the others with the one at 0x1AF6A0.
    void Laptop_Draw(GuestPtr<Laptop> laptop)
    {
        struct Locals
        {
            uint8_t gap_00[0x70];
            Vec4 selected;             // +0x70 the selected entry's colour (w the colour table entry, 12)
            Vec4 other;                // +0x80 the others' (entry 0)
        };
        static_assert(offsetof(Locals, selected) == 0x70 && offsetof(Locals, other) == 0x80 && sizeof(Locals) == 0x90);
        port::GuestFrameOf<Locals> frame;
        DmaList_QueueFade(80, 0);
        DmaList_QueueClearZ();
        if (laptop->text)
            TextBox_Draw(laptop->text);
        for (int32_t i = 0; i < globals::laptopEntryCount; ++i)
        {
            const uint32_t model = laptop->model.address;
            const int32_t nodeIndex = globals::laptopEntries[i]; // an entry's model node has its number
            const GuestPtr<A3DNode> target = laptop->model->model->nodes + nodeIndex;
            const GuestPtr<Vec4> rows = laptop.field(&Laptop::entryMatrices) + 4 * i;
            for (int32_t row = 0; row < 4; ++row)
                target->slot.matrix[row] = rows[row];
            A3DObject_DrawNode(GuestPtr<A3DObject>{model}, nodeIndex);
            if (laptop->state == kPicking && i == laptop->selected)
            {
                frame->selected = *globals::kLaptopSelectedColour;
                frame->selected.w = fromBits(12);
                A3DObject_ChangeLuminosity(laptop->model, frame.at(&Locals::selected), globals::laptopEntries[i]);
            }
            else
            {
                frame->other = *globals::kLaptopOtherColour;
                frame->other.w = fromBits(0);
                A3DObject_ChangeLuminosity(laptop->model, frame.at(&Locals::other), globals::laptopEntries[i]);
            }
        }
    }

    // One frame of the laptop. The entries sit on a carousel (count at 0x1BDAB8, `selected`, the turn moving toward turnTarget). It
    // opens with the applicants panel, the people and the cursor off and grows (scale +0.1, lift -0.25) until the scale reaches 1, then the text box
    // (text) shows the selected entry's text. Triangle leaves with nothing run, Cross leaves and runs the entry, left and right
    // turn the carousel by 0.1 a frame (direction at turnDir) until it is within 0.2 of the next entry's angle, where it snaps.
    // Closing shrinks it (scale -0.2, lift +0.2) until the scale is below 0.1, then deletes the text box, gives those and the panel
    // back and runs the entry (mm_Laptop_RunEntry). The result is the city mode wanted next: walking pops the laptop's mode, its own
    // stays, any other is pushed.
    int Laptop_Update(GuestPtr<Laptop> laptop, GuestPtr<CityScene> city)
    {
        // The angle of an entry: a full turn over the entries, folded into -pi..pi.
        const auto angleOf = [&](int32_t index) {
            ps2f angle = (6.2831855f / fromInt(globals::laptopEntryCount)) * fromInt(index);
            if (!(angle < 3.1415927f))
                angle = (angle - 3.1415927f) - ps2f(3.1415927f);
            return angle;
        };
        const auto showSelected = [&]() {
            Laptop_SetItemText(laptop, city, globals::laptopEntries[laptop->selected]);
        };
        int result = CityScene_GetMode(city);
        switch (laptop->state)
        {
        case kShut:
        {
            laptop->radius.x = 0.0f;
            laptop->radius.y = 0.0f;
            laptop->radius.z = 0.0f;
            laptop->radius.w = 1.0f;
            laptop->centre.x = -2.4f;
            laptop->centre.y = -0.82f;
            laptop->centre.z = 7.08f;
            laptop->centre.w = 0.0f;
            laptop->scale = 0.1f;
            const ps2f angle = angleOf(laptop->selected);
            laptop->turnTarget = angle;
            laptop->turn = angle;
            laptop->state = kOpening;
            Sound_PlaySe(se::kLaptopOpens, 0, kOwnPitch, 0.0f, 0.0f);
            city->shown[city_part::kPeople] = 0;
            city->shown[city_part::kCursor] = 0;
            city->applicants->enabled = 0;
            break;
        }
        case kOpening:
            laptop->scale += 0.1f;
            laptop->radius.z -= 0.25f;
            if (laptop->scale < 1.0f)
                break;
            laptop->scale = ps2f(1.0f);
            laptop->state = kPicking;
            laptop->radius.z = -2.0f;
            laptop->text = lifetime::newTextBox(11, 5, -1);
            TextBox_SetPos(laptop->text, screen::x(40), screen::y(140), 100000);
            showSelected();
            break;
        case kPicking:
            if ((Pad_Pressed(0) & pad::kTriangle) != 0)
            {
                TextBox_SetText(laptop->text, globals::kLaptopEmptyText, 0);
                laptop->state = kLaptopCloses;
                Sound_PlaySe(se::kLaptopShuts, 0, kOwnPitch, 0.0f, 0.0f);
                laptop->cancelled = 1;
            }
            else if ((Pad_Pressed(0) & pad::kCross) != 0)
            {
                TextBox_SetText(laptop->text, globals::kLaptopEmptyText, 0);
                laptop->state = kLaptopCloses;
                laptop->cancelled = 0;
            }
            else if ((Pad_GetRepeat() & pad::kLeft) != 0)
            {
                TextBox_SetText(laptop->text, globals::kLaptopEmptyText, 0);
                --laptop->selected;
                if (laptop->selected < 0)
                    laptop->selected = globals::laptopEntryCount - 1;
                laptop->turnTarget = angleOf(laptop->selected);
                laptop->turnDir = 0;
                Sound_PlaySe(se::kLaptopTurns, 0, kOwnPitch, 0.0f, 0.0f);
                laptop->state = kTurning;
            }
            else if ((Pad_GetRepeat() & pad::kRight) != 0)
            {
                TextBox_SetText(laptop->text, globals::kLaptopEmptyText, 0);
                ++laptop->selected;
                if (laptop->selected >= globals::laptopEntryCount)
                    laptop->selected = 0;
                laptop->turnTarget = angleOf(laptop->selected);
                laptop->turnDir = 1;
                Sound_PlaySe(se::kLaptopTurns, 0, kOwnPitch, 0.0f, 0.0f);
                laptop->state = kTurning;
            }
            break;
        case kTurning:
        {
            const int32_t direction = laptop->turnDir;
            if (direction == 0)
            {
                const ps2f turn = laptop->turn - 0.1f;
                laptop->turn = turn;
                if (turn < -3.1415927f)
                    laptop->turn = turn + 6.2831855f;
            }
            else if (direction == 1)
            {
                const ps2f turn = laptop->turn + 0.1f;
                laptop->turn = turn;
                if (!(turn < 3.1415927f))
                    laptop->turn = (turn - 3.1415927f) - ps2f(3.1415927f);
            }
            else
                break;
            const ps2f target = laptop->turnTarget, current = laptop->turn;
            if (current < target - 0.2f || !(current <= 0.2f + target))
                break;
            laptop->turn = target;
            laptop->state = kPicking;
            showSelected();
            break;
        }
        case kLaptopCloses:
        {
            laptop->scale -= 0.2f;
            laptop->radius.z += 0.2f;
            if (!(laptop->scale < 0.1f))
                break;
            laptop->scale = ps2f(0.1f);
            laptop->state = kShut;
            laptop->radius.z = 0.0f;
            if (laptop->text)
            {
                TextBox_dtor(laptop->text, 1);
                laptop->text = null;
            }
            result = 1;
            city->shown[city_part::kPeople] = 1;
            city->shown[city_part::kCursor] = 1;
            city->applicants->enabled = 1;
            if (laptop->cancelled == 0)
                result = Laptop_RunEntry(laptop, city);
            break;
        }
        default:
            break;
        }
        Laptop_Animate(laptop);
        if (result == 1)
            CityScene_PopMode(city);
        else if (result != 2)
            CityScene_PushMode(city, result);
        return result;
    }

    // Bit set of the active laptop entries (each entry is a bit number).
    uint32_t Laptop_CountActive()
    {
        uint32_t bits = 0;
        for (int i = 0; i < globals::laptopEntryCount; ++i)
            bits |= 1u << (globals::laptopEntries[i] & 31);
        return bits;
    }

    // The laptop's entries on a carousel, each frame. Entry i stands at angle (2 pi / count) x (count - i) plus
    // the carousel's turn, kept within -pi..pi; its matrix (from +0x50, 0x40 bytes each) is that turn about y
    // times a tilt of pi/12 about x, placed at the turned radius vector plus the centre and scaled by scale. In
    // While picking, the selected entry moves by kLaptopLift. The original's frame is reserved whole and its matrices
    // kept at their offsets; like the original it also builds a scale-5 matrix there that nothing reads.
    void Laptop_Animate(GuestPtr<Laptop> laptop)
    {
        using namespace vu0;
        port::GuestFrame<0x160> frame;
        const GuestPtr<Vec4> turnY = frame.local<Vec4>(0x40), tilt = frame.local<Vec4>(0x80), scale = frame.local<Vec4>(0xC0),
                             unused = frame.local<Vec4>(0x100), place = frame.local<Vec4>(0x140), radius = frame.local<Vec4>(0x150);
        const GuestPtr<Vec4> identity{globals::kIdentityMatrix};
        // The float constants of the original: pi, 2 pi and pi/12.
        const ps2f pi = 3.1415927f, twoPi = 6.2831855f, tiltAngle = 0.2617994f;
        sdk::sceVu0RotMatrixX(tilt, identity, tiltAngle);
        Mat4_Copy(scale, identity);
        const ps2f size = laptop->scale;
        scale[2].z = size;
        scale[1].y = size;
        scale[0].x = size;
        Mat4_Copy(unused, identity);
        unused[2].z = 5.0f;
        unused[1].y = 5.0f;
        unused[0].x = 5.0f;
        for (int i = 0; i < globals::laptopEntryCount; ++i)
        {
            const int count = globals::laptopEntryCount;
            ps2f angle = (twoPi / fromInt(count)) * fromInt(count - i);
            if (!(angle < pi))
                angle = (angle - pi) - pi;
            angle += laptop->turn;
            if (angle < -pi)
                angle += twoPi;
            else if (!(angle < pi))
                angle = (angle - pi) - pi;
            sdk::sceVu0RotMatrixY(turnY, identity, angle);
            Mat4_MulVu0(turnY, turnY, tilt);
            *radius = laptop->radius;
            Math_MulMatVecVu0(place, turnY, radius);
            vf(4) = load(place);
            vf(5) = load(ptrTo(laptop->centre));
            set(vf(4), add(vf(4), vf(5)), XYZW);
            store(place, vf(4));
            const GuestPtr<Vec4> entry = laptop.field(&Laptop::entryMatrices) + 4 * i;
            Mat4_Copy(entry, identity);
            entry[3] = *place;
            Mat4_MulVu0(entry, entry, scale);
            if (laptop->state == kPicking && i == laptop->selected)
            {
                vf(4) = load(entry + 3);
                vf(5) = load(globals::kLaptopLift);
                set(vf(4), add(vf(4), vf(5)), XYZW);
                store(entry + 3, vf(4));
            }
        }
    }

    // The text of laptop item `item` is the item's line of the table at 0x1AF6B0 (0x80 bytes each, 14 items), or the line
    // 14 further on when the thing is in use: the player's mode is its own (the phone, the chalk, the expulsion order, the
    // shovel), or the minimap shows (the car navigation). Items past 13 use their own line the same way.
    void Laptop_SetItemText(GuestPtr<Laptop> laptop, GuestPtr<CityScene> city, uint32_t item)
    {
        uint32_t line = item;
        if (item < 14)
        {
            const auto modeIs = [&](int mode) { return Player_GetMode(city->player) == mode; };
            switch (item)
            {
            case laptop_entry::kPhone:
                if (modeIs(0))
                    line += 14;
                break;
            case laptop_entry::kChalk:
                if (modeIs(1))
                    line += 14;
                break;
            case laptop_entry::kCarNavigation:
                if ((globals::stageState->flags & stage_flag::kMinimap) != 0)
                    line += 14;
                break;
            case laptop_entry::kExpulsionOrder:
                if (modeIs(3))
                    line += 14;
                break;
            case laptop_entry::kShovel:
                if (modeIs(4))
                    line += 14;
                break;
            default:
                break;
            }
        }
        TextBox_SetText(laptop->text, globals::kLaptopItemTexts + (line << 7), 0);
    }

    void Laptop_LoadState(GuestPtr<Laptop>, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, globals::laptopEntryCount.ptr(), 4);
        SaveFile_Read(mc, globals::laptopEntries, 14 * sizeof(int32_t));
    }

    GuestPtr<Laptop> Laptop_dtor(GuestPtr<Laptop> laptop, int16_t deleteFlag)
    {
        if (laptop)
        {
            lifetime::destroy(laptop->text);
            if (0 < deleteFlag)
                sdk::operator_delete(laptop);
        }
        return laptop;
    }

    // ---- the Town's Pages

    // The book of the Town's Pages: a cursor frame, the book model (0x1F3B20) with its matrix moved to the reading position
    // (0x1B1A60), nothing loaded yet.
    GuestPtr<TownPages> TownPages_Init(GuestPtr<TownPages> pages)
    {
        const GuestPtr<Frame> frame = lifetime::create(Frame_ctor, 30, 100, 100, 24, 12, 0x10000000u);
        pages->cursorFrame = frame;
        pages->book = globals::townPagesModel;
        pages->mode = 0;
        pages->bookMatrix = pages->book.field(&A3DObject::matrix);
        const GuestPtr<Vec4> bookPlace{globals::kTownPagesClosed};
        pages->bookMatrix[3].x = bookPlace->x;
        pages->bookMatrix[3].y = bookPlace->y;
        pages->bookMatrix[3].z = bookPlace->z;
        pages->openTime = 0.0f;
        for (GuestPtr<TextBox> &text : pages->text)
            text = null;
        pages->index = null;
        pages->page = 0;
        pages->targetRow = 0;
        pages->row = 0;
        pages->savedPage = 0;
        pages->savedRow = 0;
        return pages;
    }

    // Builds the book's index: one 8-byte entry per family type (count of known families, the first of them, the page the type
    // starts on), pages of 10 families each. The contents pages (10 types a page, at least one) come first, so every start page
    // moves up by their number, and the total page count includes them.
    void TownPages_BuildIndex(GuestPtr<TownPages> pages)
    {
        const int32_t types = globals::familyTypeCount;
        pages->index = sdk::mw_NewArray(static_cast<uint32_t>(types) << 3).as<TownPagesIndex>();
        const auto entry = [&](int32_t type) { return pages->index + type; };
        for (int32_t type = 0; type < types; ++type)
            entry(type)->count = 0;
        for (uint32_t family = 1; family < 10000; ++family)
        {
            if (Family_IsKnown(family) == 0)
                continue;
            const int32_t type = Family_GetTypeIndex(family & 0xFFFF);
            if (entry(type)->count == 0)
                entry(type)->firstFamily = family;
            ++entry(type)->count;
        }
        int32_t knownTypes = 0, pageCount = 0;
        for (int32_t type = 0; type < types; ++type)
        {
            const GuestPtr<TownPagesIndex> listing = entry(type);
            if (listing->count == 0)
            {
                listing->startPage = 0;
                continue;
            }
            listing->startPage = pageCount;
            ++knownTypes;
            pageCount += (listing->count - 1) / 10 + 1;
        }
        pages->pageCount = pageCount;
        pages->contentsPages = (knownTypes + 9) / 10;
        if (pages->contentsPages == 0)
            pages->contentsPages = 1;
        for (int32_t type = 0; type < types; ++type)
        {
            const GuestPtr<TownPagesIndex> listing = entry(type);
            const uint16_t start = listing->startPage;
            if (start != 0xFFFF)
                listing->startPage = start + pages->contentsPages;
        }
        pages->pageCount += pages->contentsPages;
    }

    // A page of the Town's Pages: all six texts are cleared, the entry count of the page reset and the two page numbers written
    // (2 * page + 1 and + 2). A page before the contents pages (mm_TownPages_FillContents) is the contents. Otherwise the type whose
    // listing holds the page is found in the index (the last type with families that starts at or before the page): its name
    // (cut at 18 bytes, or followed by a sign) goes in the heading, the INDEX label in the corner, and up to ten of its known
    // families are listed from the page's first one (ten a page): "name" and the phone number in the form 1234-5678, five in the
    // left text and five in the right.
    void TownPages_FillPage(GuestPtr<TownPages> pages)
    {
        port::GuestFrame<0xF0> frame;
        const GuestPtr<char> text = frame.local<char>(0x70), number = frame.local<char>(0xB0), name = frame.local<char>(0xD0);
        const auto clear = [&]() {
            for (int i = 0; i < 6; ++i)
                TextBox_SetText(pages->text[i], globals::kTownPagesEmptyText, 0);
        };
        clear();
        pages->pageEntries = 0;
        Text_FormatPadded(text, pages->page * 2 + 1, 4);
        TextBox_SetText(pages->text[3], text, 0);
        Text_FormatPadded(text, pages->page * 2 + 2, 4);
        TextBox_SetText(pages->text[4], text, 0);
        if (pages->page < pages->contentsPages)
        {
            TownPages_FillContents(pages);
            return;
        }
        const int32_t types = globals::familyTypeCount;
        const auto entryAt = [&](int32_t type) { return pages->index + type; };
        int32_t type = 0;
        if (types > 0)
        {
            do
            {
                const GuestPtr<TownPagesIndex> entry = entryAt(type);
                if (entry->count != 0 && pages->page < entry->startPage)
                    break;
                ++type;
            } while (type < types);
        }
        uint16_t before;
        do
        {
            before = entryAt(type - 1)->count; // the type before this one (index -1 reads before the table, as the original)
            --type;
        } while (before == 0);
        if (type == types)
        {
            clear();
            return;
        }
        sdk::sprintf(text, globals::kTownPagesMarkName,
                     globals::buildingType(type).field(&BuildingType::name));
        if (sdk::strlen(text) >= 19)
            text[18] = static_cast<char>(glyph::kThreeDots);
        else
            sdk::strcat(text, globals::kTownPagesMark);
        text[19] = 0;
        TextBox_SetText(pages->text[2], text, 0);
        TextBox_SetText(pages->text[5], globals::kTownPagesIndex, 0);
        const GuestPtr<TownPagesIndex> entry = entryAt(type);
        uint32_t family = entry->firstFamily;
        const int32_t skip = (pages->page - entry->startPage) * 10;
        int32_t counted = 0;
        if (skip > 0)
        {
            do
            {
                if (Family_IsKnown(family) != 0)
                    ++counted;
                ++family;
            } while (counted < skip);
        }
        int32_t rows = 0;
        while (counted < entryAt(type)->count)
        {
            if (Family_IsKnown(family) != 0)
            {
                const GuestPtr<Family> record = Family_Get(family, 1);
                Text_FormatPadded(number, Family_MakePhoneNumber(family), 8);
                for (int k = 7; k >= 4; --k)
                    number[k + 1] = number[k];
                number[4] = '-'; // 1234-5678
                number[9] = 0;
                sdk::strcpy(name, ptrTo(record->name));
                if (sdk::strlen(ptrTo(record->name)) >= 19)
                {
                    name[18] = static_cast<char>(glyph::kThreeDots);
                    name[19] = 0;
                }
                sdk::sprintf(text, globals::kTownPagesEntry, name, number);
                TextBox_AppendText(pages->text[rows < 5 ? 0 : 1], text, 0);
                ++rows;
                ++counted;
            }
            ++family;
            if (rows >= 10)
                break;
        }
        pages->pageEntries = rows;
    }

    namespace
    {
        // Where the cursor stands for a row (0 to 4 on the left page, 5 to 9 on the right, 10 the CLOSE button).
        int32_t placeX(int32_t row) { return globals::kTownPagesCursor[2 * row]; }
        int32_t placeY(int32_t row) { return globals::kTownPagesCursor[2 * row + 1]; }

        void clearBoxes(GuestPtr<TownPages> pages)
        {
            for (int i = 0; i < 6; ++i)
                TextBox_SetText(pages->text[i], globals::kTownPagesEmptyText, 0);
        }

        // The book closes: the time 25, the boxes freed in their order, the index freed, its sound.
        void closeBook(GuestPtr<TownPages> pages)
        {
            pages->mode = kBookCloses;
            pages->openTime = 25.0f;
            for (const int i : {1, 0, 4, 3, 2, 5})
                lifetime::destroy(pages->text[i]);
            if (pages->index)
            {
                sdk::operator_delete(pages->index);
                pages->index = null;
            }
            Sound_PlaySe(se::kClose, 0, kOwnPitch, 0.0f, 0.0f);
        }

        // Moves the book along the way between the table's two points, in ten frames.
        void slideBook(GuestPtr<TownPages> pages, ps2f time)
        {
            const ps2f t = time / 10.0f;
            const ps2f rest = 1.0f - t;
            const auto lerp = [&](ps2f to, ps2f from) { return rest * from + t * to; };
            const GuestPtr<Vec4> open = globals::kTownPagesOpen, closed = globals::kTownPagesClosed;
            pages->bookMatrix[3].x = lerp(open->x, closed->x);
            pages->bookMatrix[3].y = lerp(open->y, closed->y);
            pages->bookMatrix[3].z = lerp(open->z, closed->z);
        }

        // Goes back to the page and row the book came from (a flip).
        void goBack(GuestPtr<TownPages> pages)
        {
            pages->targetPage = pages->savedPage;
            pages->targetRow = pages->savedRow;
            pages->mode = kFlipsTo;
            pages->openTime = 0.0f;
            clearBoxes(pages);
        }

        // The book slides in over 10 frames, opens, and after 25 frames makes the six text boxes (the three lines and the page numbers),
        // builds the index, fills the page and puts the cursor on its row.
        void openBook(GuestPtr<TownPages> pages)
        {
            const ps2f time = pages->openTime + 1.0f;
            pages->openTime = time;
            if (time <= 10.0f)
            {
                slideBook(pages, time);
                return;
            }
            A3D_Animate(pages->book, 0, 8.0f * (time - 10.0f));
            if (pages->openTime < 25.0f)
                return;
            pages->mode = kBookOpen;
            struct Layout { int columns, rows, x, y, charWidth, charHeight, pitchX, pitchY; };
            static constexpr Layout kLayouts[6] = {
                {10, 10, screen::x(94), screen::y(78), 0, 0, screen::size(11), 0},
                {10, 10, screen::x(363), screen::y(70), 0, 0, screen::size(11), 0},
                {10, 1, screen::x(94), screen::y(60), 0, 0, screen::size(11), 0},
                {4, 1, screen::x(162), screen::y(194), 0, screen::size(9), 0, screen::size(10)},
                {4, 1, screen::x(433), screen::y(194), 0, screen::size(9), 0, screen::size(10)},
                {4, 1, screen::x(500), screen::y(184), 0, screen::size(9), 0, screen::size(10)},
            };
            for (int i = 0; i < 6; ++i)
            {
                const Layout &l = kLayouts[i];
                pages->text[i] = lifetime::newTextBox(l.columns, l.rows, -2);
                TextBox_SetPos(pages->text[i], l.x, l.y, screen::kFront);
                TextBox_SetCharSize(pages->text[i], l.charWidth, l.charHeight, l.pitchX, l.pitchY);
            }
            TownPages_BuildIndex(pages);
            TownPages_FillPage(pages);
            const int row = TownPages_ClampCursor(pages, pages->row, 0);
            pages->targetRow = row;
            pages->row = row;
            pages->cursorX = placeX(pages->row);
            pages->cursorY = placeY(pages->row);
        }

        // The book lies open. Triangle closes it, Square goes back from a family page to the contents, Cross picks the entry under the cursor
        // (a contents entry opens its first page, a family page's closes the book with the family kept in chosenFamily; row 10 closes it from
        // the contents or goes back from a family page), and the d-pad moves the cursor or turns the page.
        void readBook(GuestPtr<TownPages> pages)
        {
            const uint32_t pad = Pad_Pressed(0);
            if ((pad & pad::kTriangle) != 0)
            {
                pages->chosenFamily = 0;
                closeBook(pages);
                return;
            }
            const bool contents = pages->page < pages->contentsPages;
            if ((pad & pad::kSquare) != 0)
            {
                if (contents)
                    return;
                Sound_PlaySe(se::kCancel, 0, kOwnPitch, 0.0f, 0.0f);
                goBack(pages);
                return;
            }
            if ((pad & pad::kCross) != 0)
            {
                const int32_t row = pages->row;
                if (contents)
                {
                    if (row == 10)
                    {
                        pages->chosenFamily = 0;
                        closeBook(pages);
                        return;
                    }
                    const int entry = TownPages_SelectedEntry(pages);
                    pages->savedPage = pages->page;
                    pages->savedRow = pages->row;
                    pages->targetPage = pages->index[entry].startPage;
                    pages->mode = kFlipsTo;
                    pages->openTime = 0.0f;
                    clearBoxes(pages);
                    Sound_PlaySe(se::kDecide, 0, kOwnPitch, 0.0f, 0.0f);
                    return;
                }
                Sound_PlaySe(se::kDecide, 0, kOwnPitch, 0.0f, 0.0f);
                if (row == 10)
                {
                    goBack(pages);
                    return;
                }
                pages->chosenFamily = TownPages_SelectedEntry(pages);
                closeBook(pages);
                return;
            }
            const auto cursorSound = [](bool moved) {
                if (moved)
                    Sound_PlaySe(se::kMove, 0, kOwnPitch, 0.0f, 0.0f);
            };
            if ((Pad_Held(0) & pad::kLeft) != 0)
            {
                const int32_t row = pages->row;
                if (placeX(row) != 0)
                {
                    const int target = TownPages_ClampCursor(pages, row == 10 ? 4 : row - 5, 3);
                    pages->targetRow = target;
                    cursorSound(target != pages->row);
                    pages->mode = kCursorSlides;
                    return;
                }
                if (pages->page <= 0)
                    return;
                pages->mode = kTurnsPage;
                pages->turnBack = 1;
                pages->openTime = 120.0f;
                Sound_PlaySe(se::kTurnPage, 0, kOwnPitch, 0.0f, 0.0f);
                return;
            }
            if ((Pad_Held(0) & pad::kRight) != 0)
            {
                const int32_t row = pages->row;
                if (placeX(row) != 0)
                {
                    if (pages->page >= pages->pageCount - 1)
                        return;
                    pages->mode = kTurnsPage;
                    pages->turnBack = 0;
                    pages->openTime = 0.0f;
                    Sound_PlaySe(se::kTurnPage, 0, kOwnPitch, 0.0f, 0.0f);
                    return;
                }
                Sound_PlaySe(se::kMove, 0, kOwnPitch, 0.0f, 0.0f);
                pages->targetRow = TownPages_ClampCursor(pages, row + 5, 1);
                pages->mode = kCursorSlides;
                return;
            }
            if ((Pad_Held(0) & pad::kUp) != 0)
            {
                const int32_t before = pages->targetRow;
                pages->targetRow = TownPages_ClampCursor(pages, pages->row - 1, 0);
                cursorSound(before != pages->targetRow);
                pages->mode = kCursorSlides;
                return;
            }
            if ((Pad_Held(0) & pad::kDown) != 0)
            {
                const int32_t before = pages->targetRow;
                pages->targetRow = TownPages_ClampCursor(pages, pages->row + 1, 2);
                cursorSound(before != pages->targetRow);
                pages->mode = kCursorSlides;
            }
        }

        // A page turns, 6 a frame up to 120 or back to 0; at 60 the page changes and is filled.
        void turnPage(GuestPtr<TownPages> pages)
        {
            const bool back = pages->turnBack != 0;
            const ps2f time = back ? pages->openTime - 6.0f : pages->openTime + 6.0f;
            pages->openTime = time;
            if (sdk::fptosi(time) == 60)
            {
                pages->page += back ? -1 : 1;
                TownPages_FillPage(pages);
            }
            A3D_Animate(pages->book, 0, 120.0f + pages->openTime);
            const auto settle = [&](int direction) {
                const int row = TownPages_ClampCursor(pages, pages->row, direction);
                pages->targetRow = row;
                pages->mode = row == pages->row ? kBookOpen : kCursorSlides;
            };
            if (back)
            {
                if (pages->openTime <= 0.0f)
                {
                    pages->openTime = 0.0f;
                    settle(3);
                }
            }
            else if (!(pages->openTime <= 120.0f))
            {
                pages->openTime = 0.0f;
                settle(1);
            }
        }

        // The book shuts and slides out. Then the city gets its people, cursor and applicants back, and the talk with the family kept starts (at
        // home, or with the family itself under the developers' unlock) or, with none, the city mode is popped.
        void shutBook(GuestPtr<TownPages> pages, GuestPtr<CityScene> city)
        {
            const ps2f time = pages->openTime - 1.0f;
            pages->openTime = time;
            if (!(time < 10.0f))
            {
                A3D_Animate(pages->book, 0, 4.0f * (time - 10.0f));
                return;
            }
            slideBook(pages, time);
            if (!(pages->openTime <= 0.0f))
                return;
            city->shown[city_part::kPeople] = 1;
            city->shown[city_part::kCursor] = 1;
            city->applicants->enabled = 1;
            pages->mode = kBookStarts;
            const uint32_t family = pages->chosenFamily;
            if (family == 0)
            {
                CityScene_PopMode(city);
                return;
            }
            const GuestPtr<MapObject> home = Map_FindFamilyHome(city->map, family);
            if (home)
                CityScene_StartTalk(city, 0, home->id, kNoPerson, 1);
            else if ((globals::stageState->flags & stage_flag::kEveryoneFriend) != 0)
                CityScene_StartTalk(city, 1, family, 6, 3);
            else
                CityScene_StartTalk(city, 1, family, 6, 1);
        }

        // The cursor slides half the way to the row's place a frame.
        void slideCursor(GuestPtr<TownPages> pages)
        {
            const int32_t row = pages->targetRow;
            const int32_t targetX = placeX(row);
            const int32_t x = pages->cursorX;
            int32_t xDiff = targetX - x;
            if (x == targetX)
            {
                if (pages->cursorY == placeY(row))
                {
                    pages->row = row;
                    pages->mode = kBookOpen;
                    return;
                }
                xDiff = 0;
            }
            const int32_t stepX = xDiff / 2;
            const int32_t yDiff = placeY(row) - pages->cursorY;
            const int32_t stepY = yDiff / 2;
            if (stepX == 0)
                pages->cursorX = targetX;
            else
                pages->cursorX += stepX;
            if (stepY == 0)
                pages->cursorY = placeY(pages->targetRow);
            else
                pages->cursorY += stepY;
        }

        // A flip to targetPage plays the model out and back, the page changed at 23.
        void flipPages(GuestPtr<TownPages> pages)
        {
            const ps2f time = pages->openTime;
            if (time <= 10.0f)
            {
                A3D_Animate(pages->book, 0, ps2f(120.0f) - ps2f(10.0f) * time);
                pages->openTime += 1.0f;
            }
            else if (time == 11.0f)
                pages->openTime = time + 1.0f;
            else if (time <= 22.0f)
            {
                A3D_Animate(pages->book, 0, 10.0f * (time - 10.0f));
                pages->openTime += 1.0f;
            }
            else if (time == 23.0f)
            {
                pages->openTime = 0.0f;
                pages->page = pages->targetPage;
                if (pages->page < pages->contentsPages)
                    pages->targetRow = pages->savedRow;
                else
                    pages->targetRow = 0;
                TownPages_FillPage(pages);
                pages->mode = kCursorSlides;
            }
        }
    }

    // The Town's Pages book for one frame, by what it is doing.
    void TownPages_Update(GuestPtr<TownPages> pages, GuestPtr<CityScene> city)
    {
        switch (static_cast<uint32_t>(pages->mode))
        {
        case kBookStarts:
            pages->openTime = 0.0f;
            pages->mode = kBookOpens;
            city->shown[city_part::kPeople] = 0;
            city->shown[city_part::kCursor] = 0;
            city->applicants->enabled = 0;
            Sound_PlaySe(se::kOpen, 0, kOwnPitch, 0.0f, 0.0f);
            return;
        case kBookOpens: openBook(pages); return;
        case kBookOpen: readBook(pages); return;
        case kTurnsPage: turnPage(pages); return;
        case kBookCloses: shutBook(pages, city); return;
        case kCursorSlides: slideCursor(pages); return;
        case kFlipsTo: flipPages(pages); return;
        default: return;
        }
    }

    // Town's Pages cursor: entries 0..4 left, 5..9 right, 10 the CLOSE button. Off-page entries move to the
    // last entry, or to CLOSE when moving on (direction 2) or, on a short page, sideways (1).
    int TownPages_ClampCursor(GuestPtr<TownPages> pages, int cursor, int direction)
    {
        cursor = cursor < 0 ? 0 : cursor > 10 ? 10 : cursor;
        const int32_t entries = pages->pageEntries;
        if (entries == 0)
            return 10;
        if (cursor < 5)
        {
            if (entries <= cursor)
                cursor = direction == 2 ? 10 : entries - 1;
        }
        else if (entries <= cursor)
        {
            if (entries < 6)
                cursor = (direction == 1 || direction == 2) ? 10 : entries - 1;
            else
                cursor = direction == 2 ? 10 : entries - 1;
        }
        return cursor;
    }

    // The entry under the cursor. On a contents page: the family type in row `row`, counting only types with
    // known families, 10 per page. On a family page: the family id, counting known families from the first one
    // of the type whose listing the page belongs to.
    int TownPages_SelectedEntry(GuestPtr<TownPages> pages)
    {
        const int page = pages->page;
        if (page < pages->contentsPages)
        {
            const GuestPtr<TownPagesIndex> index = pages->index;
            int type = 0;
            for (int skipped = 0; skipped < page * 10; ++skipped)
            {
                while (index[type].count == 0)
                    ++type;
                ++type;
            }
            for (int row = 0;; ++row, ++type)
            {
                while (index[type].count == 0)
                    ++type;
                if (row >= pages->row)
                    return type;
            }
        }
        const GuestPtr<TownPagesIndex> index = pages->index;
        int type = 0;
        while (type < globals::familyTypeCount && !(index[type].count != 0 && page < index[type].startPage))
            ++type;
        do
            --type;
        while (index[type].count == 0);
        const int first = index[type].firstFamily;
        const int skip = pages->row + (page - index[type].startPage) * 10;
        int offset = 0;
        for (int skipped = 0; skipped < skip; ++skipped)
        {
            do
                ++offset;
            while (Family_IsKnown(first + offset) == 0);
        }
        return first + offset;
    }

    // A contents page (the current page): the next ten family types with known families, five per column, each
    // as the building type of the same number's name (cut after 18 characters with an 0xCD byte), then a line
    // of dashes and the page its listing starts on (2 x startPage + 1, padded with '-'). A page without any
    // gets the two explanation texts and the cursor on CLOSE (row 10). The lines are built in the original's
    // frame (sp + 0x60, the page number at + 0xA0).
    void TownPages_FillContents(GuestPtr<TownPages> pages)
    {
        port::GuestFrame<0xB0> frame;
        const GuestPtr<char> line = frame.local<char>(0x60), number = frame.local<char>(0xA0);
        const int types = globals::familyTypeCount;
        TextBox_SetText(pages->text[2], globals::kTownPagesHeading, 0);
        TextBox_SetText(pages->text[5], globals::kTownPagesClose, 0);
        int type = 0;
        const auto skipEmpty = [&] {
            while (pages->index[type].count == 0)
                ++type;
        };
        const int skip = pages->page * 10;
        for (int n = 0; n < skip; ++n, ++type)
            skipEmpty();
        int row = 0;
        for (; row < 10; ++row, ++type)
        {
            skipEmpty();
            if (type >= types)
                break;
            const GuestPtr<char> name = globals::buildingType(type).field(&BuildingType::name);
            Text_FormatPadded(number, pages->index[type].startPage * 2 + 1, 4);
            for (GuestPtr<char> c = number; *c == ' '; ++c)
                *c = '-';
            sdk::strcpy(line, name);
            if (static_cast<uint32_t>(sdk::strlen(name)) >= 19)
            {
                line[18] = static_cast<char>(glyph::kThreeDots);
                line[19] = 0;
            }
            sdk::strcat(line, globals::kTownPagesDashes);
            sdk::strcat(line, number);
            sdk::strcat(line, globals::kTownPagesNewline);
            TextBox_AppendText(row < 5 ? pages->text[0] : pages->text[1], line, 0);
        }
        if (row == 0)
        {
            TextBox_AppendText(pages->text[0], globals::kTownPagesEmptyLeft, 0);
            TextBox_AppendText(pages->text[1], globals::kTownPagesEmptyRight, 0);
            pages->targetRow = 10;
            pages->row = 10;
            pages->cursorX = globals::kTownPagesCursor[2 * pages->row];
            pages->cursorY = globals::kTownPagesCursor[2 * pages->row + 1];
        }
        pages->pageEntries = row;
    }

    // The book, its texts and, while the list has a cursor, the cursor frame over the current entry.
    void TownPages_Draw(GuestPtr<TownPages> pages)
    {
        A3DObject_Draw(pages->book);
        for (const int i : {0, 1, 3, 4, 2, 5})
            if (pages->text[i])
                TextBox_Draw(pages->text[i]);
        if (pages->text[5] && pages->mode != 6)
        {
            Frame_SetRect(pages->cursorFrame, pages->cursorX + 70, pages->cursorY + 78, 24, 12);
            Dma_AppendCall(pages->cursorFrame);
        }
    }

    // The cursor frame, the contents index, then the six page texts.
    GuestPtr<TownPages> TownPages_dtor(GuestPtr<TownPages> pages, int16_t deleteFlag)
    {
        if (pages)
        {
            lifetime::destroy(pages->cursorFrame);
            if (const GuestPtr<TownPagesIndex> index = pages->index)
            {
                sdk::operator_delete(index);
                pages->index = null;
            }
            for (GuestPtr<TextBox> &text : pages->text)
                lifetime::destroy(text);
            if (0 < deleteFlag)
                sdk::operator_delete(pages);
        }
        return pages;
    }

    // ---- the sound test

    // The BGM page of the sound test (`test`, its text box hintText): the controls, then the volume (5
    // wide), the tempo (signed, 3 wide) and the song number (song, 2 wide).
    void SoundTest_BgmText(GuestPtr<TitleScene> scene)
    {
        const auto box = [scene] { return scene->hintText; };
        port::GuestFrame<0x30> frame;
        const GuestPtr<char> number = frame.local<char>(0x20);
        TextBox_SetText(box(), globals::kSoundTestBgmText, 0); // "*** BGM Test ***", the controls, "Volume(+/-) "
        Text_FormatPadded(number, scene->volume, 5);
        TextBox_AppendText(box(), number, 0);
        TextBox_AppendText(box(), globals::kSoundTestTempo, 0); // "Tempo(+/-)"
        const int tempo = scene->tempo;
        TextBox_AppendText(box(), tempo >= 0 ? globals::kSoundTestPlus : globals::kSoundTestMinus, 0); // " " or "-"
        Text_FormatPadded(number, tempo >= 0 ? tempo : -tempo, 3);
        TextBox_AppendText(box(), number, 0);
        TextBox_AppendText(box(), globals::kSoundTestBgmNumber, 0); // "BGM No:"
        Text_FormatPadded(number, scene->song, 2);
        TextBox_AppendText(box(), number, 0);
    }

    // The effect page's text: the controls, then the pan (signed: "L" or "R" and 2 digits, or "Center"), the
    // distance (2 wide), the note (3 wide), the pitch (signed, 5 wide) and the effect number
    // (effect, 3 wide).
    void SoundTest_SeText(GuestPtr<TitleScene> scene)
    {
        const auto box = [scene] { return scene->hintText; };
        const auto append = [&](GuestPtr<char> text) { TextBox_AppendText(box(), text, 0); };
        port::GuestFrame<0x20> frame;
        const GuestPtr<char> number = frame.local<char>(0x10);
        TextBox_SetText(box(), globals::kSoundTestSeText, 0); // "*** SE Test ***" and the controls
        const int pan = scene->pan;
        if (pan > 0)
        {
            Text_FormatPadded(number, pan, 2);
            append(globals::kSoundTestRight); // "R"
            append(number);
        }
        else if (pan < 0)
        {
            Text_FormatPadded(number, -pan, 2);
            append(globals::kSoundTestLeft); // "L"
            append(number);
        }
        else
            append(globals::kSoundTestCentre); // "Center"
        append(globals::kSoundTestDistance); // "R1/R2 Distance(+/-)"
        Text_FormatPadded(number, scene->distance, 2);
        append(number);
        append(globals::kSoundTestNote); // "Note(+/-)"
        Text_FormatPadded(number, scene->note, 3);
        append(number);
        append(globals::kSoundTestPitch); // "Pitch(+/-)"
        const int pitch = scene->pitch;
        append(pitch < 0 ? globals::kSoundTestMinus : globals::kSoundTestPlus); // "-" or " "
        Text_FormatPadded(number, pitch < 0 ? -pitch : pitch, 5);
        append(number);
        append(globals::kSoundTestSeNumber); // "SE No:"
        Text_FormatPadded(number, scene->effect, 3);
        append(number);
    }

    // The effect page's input (pads repeated, pressed, held): up and down pick the effect (0 to 0x47, wrapping),
    // the note moves within 0..0x7F (reset to 0x3C), the pitch by 10 within +-0x4000 (reset to 0), the pan within
    // -10..10 and the distance within 0..16 (both reset with their two keys held). Pressing 0x40 plays the effect
    // (with the key held instead for effects whose flag 0x10 is clear at 0x1B2EE0), 0x10 stops it. Returns 1 when
    // the page changed.
    int SoundTest_SePage(GuestPtr<TitleScene> scene, uint32_t repeated, uint32_t pressed, uint32_t held)
    {
        int changed = 0;
        if (repeated == pad::kUp)
        {
            ++scene->effect;
            changed = 1;
            if (scene->effect > 71)
                scene->effect = 0;
        }
        if (repeated == pad::kDown)
        {
            scene->effect = scene->effect == 0 ? 71 : scene->effect - 1;
            changed = 1;
        }
        if ((repeated & pad::kRightStickRight) != 0)
        {
            changed = 1;
            if (scene->note < 127)
                ++scene->note;
        }
        else if ((repeated & pad::kRightStickLeft) != 0)
        {
            changed = 1;
            if (scene->note != 0)
                --scene->note;
        }
        if ((pressed & pad::kR3) != 0)
        {
            scene->note = kOwnPitch;
            changed = 1;
        }
        const int pitch = scene->pitch;
        if ((repeated & pad::kRight) != 0)
        {
            changed = 1;
            if (pitch + 10 < kPitchLimit)
                scene->pitch = pitch + 10;
        }
        else if ((repeated & pad::kLeft) != 0)
        {
            changed = 1;
            if (-kPitchLimit < pitch + 10)
                scene->pitch = pitch - 10;
        }
        if ((pressed & pad::kL3) != 0)
        {
            scene->pitch = 0;
            changed = 1;
        }
        const int pan = scene->pan;
        if ((held & pad::kL1) != 0 && (held & pad::kL2) != 0)
        {
            scene->pan = 0;
            changed = 1;
        }
        else if ((repeated & 4) != 0)
        {
            changed = 1;
            if (-10 < pan)
                scene->pan = pan - 1;
        }
        else if ((repeated & 1) != 0)
        {
            changed = 1;
            if (pan < 10)
                scene->pan = pan + 1;
        }
        if ((held & 8) != 0 && (held & 2) != 0)
        {
            scene->distance = 0;
            changed = 1;
        }
        else if ((repeated & 8) != 0)
        {
            changed = 1;
            if (scene->distance != 0)
                --scene->distance;
        }
        else if ((repeated & 2) != 0)
        {
            changed = 1;
            if (scene->distance < 16)
                ++scene->distance;
        }
        const ps2f panScale = fromInt(scene->pan) / 10.0f;
        const ps2f distance = fromInt(scene->distance);
        const uint8_t effect = scene->effect;
        const bool onPress = (globals::seSound(effect)->flags & sound_flag::kOwned) != 0;
        if (onPress ? pressed == pad::kCross : (held & pad::kCross) != 0)
            Sound_PlaySe(effect, scene->pitch, scene->note, panScale, distance);
        if (pressed == pad::kTriangle)
            Se_StopOwner(static_cast<char>(scene->effect));
        return changed;
    }

    namespace
    {
        // The sound test screen's text for its current page (0 effects, 1 music); beyond that, the waiting text.
        void soundTestText(GuestPtr<TitleScene> scene)
        {
            const auto box = [scene] { return scene->hintText; };
            const uint32_t page = scene->testPage;
            if (page < 100)
            {
                if (page == 1)
                    SoundTest_BgmText(scene);
                else if (page == 0)
                    SoundTest_SeText(scene);
                return;
            }
            TextBox_SetText(box(), globals::kSoundTestHeading, 0); // "*** Sound Test ***"
            TextBox_AppendText(box(), globals::kSoundTestWait, 0); // "Just a moment..."
        }
    }

    // The music page's input: up and down pick the song (0 to 0x13, wrapping), left and right the tempo (within
    // +-0xFF, reset on 0x200), the two keys 4 and 1 the volume (by 100 within 0..0x3FFF, both held 0x27FF). The
    // song plays on 0x40 (the same song again just plays; another first fades out and loads its bank once it is
    // out) and stops on 0x10. While a bank loads (bankLoading) the page waits for the driver. Returns 1 when the page
    // changed (the text is then rebuilt and drawn here, so 0 is returned when it drew).
    int SoundTest_BgmPage(GuestPtr<TitleScene> scene, uint32_t repeated, uint32_t pressed, uint32_t held)
    {
        int changed = 0;
        const auto setTempo = [&](int tempo) {
            scene->tempo = tempo;
            SoundCmd_MidiSetTempo(music::kVoice, tempo, 0);
            changed = 1;
        };
        const auto setVolume = [&](int volume) {
            scene->volume = volume;
            SoundCmd_MidiSetVolume(music::kVoice, volume, 0);
            changed = 1;
        };
        if (repeated == pad::kUp)
        {
            ++scene->song;
            changed = 1;
            if (scene->song > 19)
                scene->song = 0;
        }
        if (repeated == pad::kDown)
        {
            scene->song = scene->song == 0 ? 19 : (scene->song - 1);
            changed = 1;
        }
        const int tempo = scene->tempo;
        if ((repeated & pad::kRight) != 0)
        {
            if (tempo < 255)
                setTempo(tempo + 1);
        }
        else if ((repeated & pad::kLeft) != 0 && -255 < tempo)
            setTempo(tempo - 1);
        if ((pressed & pad::kL3) != 0)
            setTempo(0);
        const int volume = scene->volume;
        if ((held & pad::kL1) != 0 && (held & pad::kL2) != 0)
            setVolume(kTestVolume);
        else if ((held & pad::kL1) != 0)
            setVolume(volume + 100 > kFullVolume ? kFullVolume : volume + 100);
        else if ((held & pad::kL2) != 0)
            setVolume(volume - 100 < 0 ? 0 : volume - 100);
        const auto play = [&] {
            if (pressed == pad::kCross && Sound_IsBusy() == 0)
            {
                if (scene->playingSong == scene->song)
                {
                    SoundCmd_MidiSetVolume(music::kVoice, scene->volume, 0);
                    SoundCmd_MidiSetTempo(music::kVoice, scene->tempo, 0);
                    SoundCmd_MidiPlay(music::kVoice, music::kSlot, 0, 0, 0);
                }
                else
                {
                    SoundCmd_MidiFade(music::kVoice, 0, 100, 0);
                    scene->playingSong = scene->song;
                    scene->bankLoading = 1;
                }
            }
            if (pressed == pad::kTriangle && Sound_IsBusy() == 0)
                SoundCmd_MidiStop(music::kVoice, 0);
        };
        if (scene->bankLoading == 0)
        {
            play();
            return changed;
        }
        if ((Sound_GetStatus()->midiPlaying & 1u << music::kVoice) == 0)
        {
            scene->bankLoading = 0;
            SoundCmd_MidiClose(music::kSlot, 0);
            SongFiles &files = globals::kBgmBanks[static_cast<uint8_t>(scene->playingSong)];
            SoundCmd_MidiOpen(music::kSlot, ptrTo(files.sq), ptrTo(files.hd), ptrTo(files.bd), 0);
            SoundCmd_MidiSetVolume(music::kVoice, scene->volume, 0);
            SoundCmd_MidiSetTempo(music::kVoice, scene->tempo, 0);
            SoundCmd_MidiPlay(music::kVoice, music::kSlot, 0, 0, 0);
            play();
            return changed;
        }
        if (changed != 0)
            soundTestText(scene);
        TextBox_Draw(scene->hintText);
        return 0;
    }

    // The sound test screen, every frame: the backdrop and model, then the page (the pad is read here). It starts by resetting
    // the controls and loading the city's banks. Start leaves (the music and sequences stop and the menu's banks load); Select
    // swaps between the effects and music pages unless a bank is loading. Returns 1 when leaving is done.
    int SoundTest_Update(GuestPtr<TitleScene> scene)
    {
        if (globals::soundTestStarted == 0)
        {
            globals::soundTestStatic = 0;
            globals::soundTestStarted = 1;
        }
        int changed = 0;
        TexSprite_Draw(scene->titleSprite);
        A3DObject_Draw(scene->menuModel);
        const uint32_t pressed = Pad_Pressed(0);
        const uint32_t repeated = Pad_GetRepeat();
        const uint32_t held = Pad_Held(0);
        const auto box = [scene] { return scene->hintText; };
        const auto page = [scene] { return scene->testPage; };
        if (pressed == pad::kStart && page() < kStartsTest && scene->bankLoading == 0)
            scene->testPage = kLeaves;
        switch (page())
        {
        case kLeaving:
            if (Sound_IsBusy() == 0)
                scene->testPage = kLeft;
            break;
        case kLeaves:
            TextBox_SetText(box(), globals::kSoundTestHeading, 0);
            TextBox_AppendText(box(), globals::kSoundTestWait, 0);
            SoundCmd_MidiStop(music::kVoice, 0);
            SoundCmd_MidiClose(music::kSlot, 0);
            Sound_StopAllSequences();
            SoundCmd_WaveCloseBankSet();
            Sound_ResetVoices(1);
            SoundCmd_MidiOpen(music::kSlot, globals::kTitleBankSq, globals::kTitleBankHd,
                              globals::kTitleBankBd, 0);
            scene->testPage = page() + 1;
            break;
        case kStartsWaiting:
            if (Sound_IsBusy() == 0)
            {
                scene->testPage = kEffects;
                soundTestText(scene);
            }
            break;
        case kStartsBanks:
            if ((Sound_GetStatus()->midiPlaying & 1u << music::kVoice) == 0)
            {
                SoundCmd_MidiClose(music::kSlot, 0);
                SoundCmd_WaveCloseBankSet();
                Sound_ResetVoices(0);
                Sound_LoadPlaylandBanks();
                scene->testPage = page() + 1;
            }
            break;
        case kStartsTest:
            scene->bankLoading = 0;
            soundTestText(scene);
            SoundCmd_MidiFade(music::kVoice, 0, 16, 0);
            scene->effect = 0;
            scene->song = 0;
            scene->pitch = 0;
            scene->tempo = 0;
            scene->volume = kTestVolume;
            scene->pan = 0;
            scene->distance = 0;
            scene->playingSong = -1;
            scene->testPage = page() + 1;
            break;
        default:
            break;
        }
        if (page() >= kStartsTest)
        {
            TextBox_Draw(box());
            return page() == kLeft ? 1 : 0;
        }
        bool swap = false;
        if (pressed == pad::kSelect && scene->bankLoading == 0)
        {
            swap = true;
            changed = 1;
        }
        if (page() == kMusic)
        {
            if (swap)
                scene->testPage = kEffects;
            else
                changed = SoundTest_BgmPage(scene, repeated, pressed, held);
        }
        else if (page() == kEffects)
        {
            if (swap)
                scene->testPage = kMusic;
            else
                changed = SoundTest_SePage(scene, repeated, pressed, held);
        }
        if (changed != 0)
            soundTestText(scene);
        TextBox_Draw(box());
        return 0;
    }

    PORT_FN(Laptop_ctor);
    PORT_FN(Laptop_InitEntries);
    PORT_FN(Laptop_AddEntry);
    PORT_FN(Laptop_RemoveEntry);
    PORT_FN(Laptop_SaveState);
    PORT_FN(Laptop_RunEntry);
    PORT_FN(Laptop_Draw);
    PORT_FN(Laptop_Update);
    PORT_FN(Laptop_CountActive);
    PORT_FN(Laptop_Animate);
    PORT_FN(Laptop_SetItemText);
    PORT_FN(Laptop_LoadState);
    PORT_FN(Laptop_dtor);
    PORT_FN(TownPages_Init);
    PORT_FN(TownPages_BuildIndex);
    PORT_FN(TownPages_FillPage);
    PORT_FN(TownPages_Update);
    PORT_FN(TownPages_ClampCursor);
    PORT_FN(TownPages_SelectedEntry);
    PORT_FN(TownPages_FillContents);
    PORT_FN(TownPages_Draw);
    PORT_FN(TownPages_dtor);
    PORT_FN(SoundTest_BgmText);
    PORT_FN(SoundTest_SeText);
    PORT_FN(SoundTest_SePage);
    PORT_FN(SoundTest_BgmPage);
    PORT_FN(SoundTest_Update);
}
