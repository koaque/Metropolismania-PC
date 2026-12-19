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
        laptop->model = globals::menuWindowModel.get();
        laptop->state = kShut;
        laptop->text = GuestPtr<TextBox>{0u};
        laptop->selected = 0;
        return laptop;
    }

    // The first-time entries from the template; the default count is 4 until something changes it.
    void Laptop_InitEntries()
    {
        if (globals::laptopDefaultSet.get() == 0)
        {
            globals::laptopDefaultCount.set(4);
            globals::laptopDefaultSet.set(1);
        }
        for (uint32_t i = 0; i < 14; ++i)
            port::store<uint32_t>(globals::kLaptopEntries + 4u * i, port::load<uint32_t>(globals::kLaptopTemplate + 4u * i));
        globals::laptopEntryCount.set(globals::laptopDefaultCount.get());
    }

    namespace
    {
        GuestPtr<int32_t> laptopEntry(int i) { return GuestPtr<int32_t>{globals::kLaptopEntries + 4u * static_cast<uint32_t>(i)}; }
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
            globals::laptopEntryCount.set(globals::laptopEntryCount.get() + 1);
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
            globals::laptopEntryCount.set(globals::laptopEntryCount.get() - 1);
            if (*laptopEntry(i) == -1)
                laptop->selected = laptop->selected - 1;
            return;
        }
    }

    void Laptop_SaveState(GuestPtr<Laptop>, GuestPtr<McManager> mc)
    {
        SaveFile_Write(mc, static_cast<int>(globals::laptopEntryCount.address), 4);
        SaveFile_Write(mc, static_cast<int>(globals::kLaptopEntries), 0x38);
    }

    // Runs the selected laptop entry (selected, into the entry list) and returns the scene mode to go to (the current one
    // when nothing changes). The car navigation switches the minimap; the resignation letter queues event 6 and is used up; the
    // scan is the developers' unlock: every family a friend, the other things added, the largest bag and 1000000000 money.
    int Laptop_RunEntry(GuestPtr<Laptop> laptop, GuestPtr<CityScene> city)
    {
        int mode = CityScene_GetMode(city);
        const uint32_t entry = port::load<uint32_t>(globals::kLaptopEntries + 4u * static_cast<uint32_t>(laptop->selected));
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
            globals::stageState()->flags = static_cast<uint16_t>(globals::stageState()->flags ^ stage_flag::kMinimap);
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
            Event_Trigger(city->events, 6, city, GuestPtr<MapPerson>{0});
            Laptop_RemoveEntry(laptop, laptop_entry::kResignationLetter);
            return city_mode::kWalk;
        case laptop_entry::kScan:
            Family_BefriendAll();
            globals::stageState()->flags = static_cast<uint16_t>(globals::stageState()->flags | stage_flag::kEveryoneFriend);
            for (const int added : {laptop_entry::kTownPages, laptop_entry::kCarNavigation, laptop_entry::kPrettyBag,
                                    laptop_entry::kExpulsionOrder, laptop_entry::kNotebook, laptop_entry::kResignationLetter})
                Laptop_AddEntry(laptop, added);
            Laptop_RemoveEntry(laptop, laptop_entry::kScan);
            port::store<uint16_t>(city->bag.address, 3);
            globals::stageState()->money = 1000000000;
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
        DmaList_QueueFade(0x50, 0);
        DmaList_QueueClearZ();
        if (laptop->text.address != 0u)
            TextBox_Draw(laptop->text);
        uint32_t node = globals::kLaptopEntries;
        for (int32_t i = 0; i < globals::laptopEntryCount.get(); ++i, node += 4u)
        {
            const uint32_t model = laptop->model.address;
            const int32_t nodeIndex = port::load<int32_t>(node);
            const GuestPtr<A3DNode> target = laptop->model->model->nodes + nodeIndex;
            const GuestPtr<Vec4> rows = laptop.field(&Laptop::entryMatrices) + 4 * i;
            for (int32_t row = 0; row < 4; ++row)
                target->slot.matrix[row] = rows[row];
            A3DObject_DrawNode(GuestPtr<A3DObject>{model}, nodeIndex);
            if (laptop->state == kPicking && i == laptop->selected)
            {
                frame->selected = *GuestPtr<Vec4>{globals::kLaptopSelectedColour};
                port::store<int32_t>(packet::addressOf(frame->selected.w), 0xC);
                A3DObject_ChangeLuminosity(laptop->model, frame.at(&Locals::selected), port::load<int32_t>(node));
            }
            else
            {
                frame->other = *GuestPtr<Vec4>{globals::kLaptopOtherColour};
                port::store<int32_t>(packet::addressOf(frame->other.w), 0);
                A3DObject_ChangeLuminosity(laptop->model, frame.at(&Locals::other), port::load<int32_t>(node));
            }
        }
    }

    // One frame of the laptop. The entries sit on a carousel (count at 0x1BDAB8, `selected`, the turn moving toward turnTarget). It
    // opens with the applicants panel and the HUD off and grows (scale +0.1, lift -0.25) until the scale reaches 1, then the text box
    // (text) shows the selected entry's text. Triangle leaves with nothing run, Cross leaves and runs the entry, left and right
    // turn the carousel by 0.1 a frame (direction at turnDir) until it is within 0.2 of the next entry's angle, where it snaps.
    // Closing shrinks it (scale -0.2, lift +0.2) until the scale is below 0.1, then deletes the text box, gives the HUD and the panel
    // back and runs the entry (mm_Laptop_RunEntry). The result is the city mode wanted next: walking pops the laptop's mode, its own
    // stays, any other is pushed.
    int Laptop_Update(GuestPtr<Laptop> laptop, GuestPtr<CityScene> city)
    {
        const auto loadF = [](uint32_t at) { return ps2f(std::bit_cast<float>(port::load<uint32_t>(at))); };
        const auto storeF = [](uint32_t at, ps2f value) { port::store<uint32_t>(at, std::bit_cast<uint32_t>(value.v)); };
        // The angle of an entry: a full turn over the entries, folded into -pi..pi.
        const auto angleOf = [&](int32_t index) {
            ps2f angle = (ps2f(6.2831855f) / fromInt(globals::laptopEntryCount.get())) * fromInt(index);
            if (!(angle < ps2f(3.1415927f)))
                angle = (angle - ps2f(3.1415927f)) - ps2f(3.1415927f);
            return angle;
        };
        const auto box = [&]() { return laptop->text; };
        const auto showSelected = [&]() {
            Laptop_SetItemText(laptop, city, port::load<uint32_t>(globals::kLaptopEntries + 4u * static_cast<uint32_t>(laptop->selected)));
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
            Sound_PlaySe(se::kLaptopOpens, 0, 0x3C, 0.0f, 0.0f);
            city->hudVisible[1] = 0;
            city->hudVisible[2] = 0;
            city->applicants->enabled = 0;
            break;
        }
        case kOpening:
            laptop->scale = laptop->scale + ps2f(0.1f);
            laptop->radius.z = laptop->radius.z - ps2f(0.25f);
            if (laptop->scale < ps2f(1.0f))
                break;
            laptop->scale = ps2f(1.0f);
            laptop->state = kPicking;
            laptop->radius.z = -2.0f;
            laptop->text = GuestPtr<TextBox>{lifetime::newTextBox(0xB, 5, -1)};
            TextBox_SetPos(box(), 0x6E80, 0x81C0, 100000);
            showSelected();
            break;
        case kPicking:
            if ((Pad_Pressed(0) & pad::kTriangle) != 0)
            {
                TextBox_SetText(box(), GuestPtr<char>{globals::kLaptopEmptyText}, 0);
                laptop->state = kLaptopCloses;
                Sound_PlaySe(se::kLaptopShuts, 0, 0x3C, 0.0f, 0.0f);
                laptop->cancelled = 1;
            }
            else if ((Pad_Pressed(0) & pad::kCross) != 0)
            {
                TextBox_SetText(box(), GuestPtr<char>{globals::kLaptopEmptyText}, 0);
                laptop->state = kLaptopCloses;
                laptop->cancelled = 0;
            }
            else if ((Pad_GetRepeat() & pad::kLeft) != 0)
            {
                TextBox_SetText(box(), GuestPtr<char>{globals::kLaptopEmptyText}, 0);
                laptop->selected = laptop->selected - 1;
                if (laptop->selected < 0)
                    laptop->selected = globals::laptopEntryCount.get() - 1;
                laptop->turnTarget = angleOf(laptop->selected);
                laptop->turnDir = 0;
                Sound_PlaySe(se::kLaptopTurns, 0, 0x3C, 0.0f, 0.0f);
                laptop->state = kTurning;
            }
            else if ((Pad_GetRepeat() & pad::kRight) != 0)
            {
                TextBox_SetText(box(), GuestPtr<char>{globals::kLaptopEmptyText}, 0);
                laptop->selected = laptop->selected + 1;
                if (!(laptop->selected < globals::laptopEntryCount.get()))
                    laptop->selected = 0;
                laptop->turnTarget = angleOf(laptop->selected);
                laptop->turnDir = 1;
                Sound_PlaySe(se::kLaptopTurns, 0, 0x3C, 0.0f, 0.0f);
                laptop->state = kTurning;
            }
            break;
        case kTurning:
        {
            const int32_t direction = laptop->turnDir;
            if (direction == 0)
            {
                const ps2f turn = laptop->turn - ps2f(0.1f);
                laptop->turn = turn;
                if (turn < ps2f(-3.1415927f))
                    laptop->turn = turn + ps2f(6.2831855f);
            }
            else if (direction == 1)
            {
                const ps2f turn = laptop->turn + ps2f(0.1f);
                laptop->turn = turn;
                if (!(turn < ps2f(3.1415927f)))
                    laptop->turn = (turn - ps2f(3.1415927f)) - ps2f(3.1415927f);
            }
            else
                break;
            const ps2f target = laptop->turnTarget, current = laptop->turn;
            if (current < target - ps2f(0.2f) || !(current <= ps2f(0.2f) + target))
                break;
            laptop->turn = target;
            laptop->state = kPicking;
            showSelected();
            break;
        }
        case kLaptopCloses:
        {
            laptop->scale = laptop->scale - ps2f(0.2f);
            laptop->radius.z = laptop->radius.z + ps2f(0.2f);
            if (!(laptop->scale < ps2f(0.1f)))
                break;
            laptop->scale = ps2f(0.1f);
            laptop->state = kShut;
            laptop->radius.z = 0.0f;
            if (laptop->text.address != 0u)
            {
                TextBox_dtor(box(), 1);
                laptop->text = GuestPtr<TextBox>{0u};
            }
            result = 1;
            city->hudVisible[1] = 1;
            city->hudVisible[2] = 1;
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
        for (int i = 0; i < globals::laptopEntryCount.get(); ++i)
            bits |= 1u << (port::load<uint32_t>(globals::kLaptopEntries + 4u * static_cast<uint32_t>(i)) & 31u);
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
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> turnY{sp + 0x40u}, tilt{sp + 0x80u}, scale{sp + 0xC0u}, unused{sp + 0x100u}, place{sp + 0x140u},
            radius{sp + 0x150u};
        const GuestPtr<Vec4> identity{globals::kIdentityMatrix};
        // The float constants of the original: pi, 2 pi and pi/12.
        const ps2f pi = 3.1415927f, twoPi = 6.2831855f, tiltAngle = 0.2617994f;
        sdk::sceVu0RotMatrixX(tilt.address, identity.address, tiltAngle);
        Mat4_Copy(scale, identity);
        const ps2f size = laptop->scale;
        scale[2].z = size;
        scale[1].y = size;
        scale[0].x = size;
        Mat4_Copy(unused, identity);
        unused[2].z = 5.0f;
        unused[1].y = 5.0f;
        unused[0].x = 5.0f;
        for (int i = 0; i < globals::laptopEntryCount.get(); ++i)
        {
            const int count = globals::laptopEntryCount.get();
            ps2f angle = (twoPi / fromInt(count)) * fromInt(count - i);
            if (!(angle < pi))
                angle = (angle - pi) - pi;
            angle = angle + laptop->turn;
            if (angle < -pi)
                angle = angle + twoPi;
            else if (!(angle < pi))
                angle = (angle - pi) - pi;
            sdk::sceVu0RotMatrixY(turnY.address, identity.address, angle);
            Mat4_MulVu0(turnY, turnY, tilt);
            *radius = laptop->radius;
            Math_MulMatVecVu0(place, turnY, radius);
            vf(4) = load(place);
            vf(5) = load(GuestPtr<Vec4>::of(laptop->centre));
            set(vf(4), add(vf(4), vf(5)), XYZW);
            store(place, vf(4));
            const GuestPtr<Vec4> entry = laptop.field(&Laptop::entryMatrices) + 4 * i;
            Mat4_Copy(entry, identity);
            entry[3] = *place;
            Mat4_MulVu0(entry, entry, scale);
            if (laptop->state == kPicking && i == laptop->selected)
            {
                vf(4) = load(entry + 3);
                vf(5) = load(GuestPtr<Vec4>{globals::kLaptopLift});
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
                if ((globals::stageState()->flags & stage_flag::kMinimap) != 0)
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
        TextBox_SetText(laptop->text, GuestPtr<char>{globals::kLaptopItemTexts + (line << 7)}, 0);
    }

    void Laptop_LoadState(GuestPtr<Laptop>, GuestPtr<McManager> mc)
    {
        SaveFile_Read(mc, static_cast<int>(globals::laptopEntryCount.address), 4);
        SaveFile_Read(mc, static_cast<int>(globals::kLaptopEntries), 0x38);
    }

    GuestPtr<Laptop> Laptop_dtor(GuestPtr<Laptop> laptop, int16_t deleteFlag)
    {
        if (laptop)
        {
            lifetime::deleteTextBox(laptop.field(&Laptop::text).address);
            if (0 < deleteFlag)
                sdk::operator_delete(laptop.address);
        }
        return laptop;
    }

    // ---- the Town's Pages

    // The book of the Town's Pages: a cursor frame, the book model (0x1F3B20) with its matrix moved to the reading position
    // (0x1B1A60), nothing loaded yet.
    GuestPtr<TownPages> TownPages_Init(GuestPtr<TownPages> pages)
    {
        const uint32_t memory = sdk::operator_new(0xC0u);
        uint32_t frame = 0u;
        if (memory != 0u)
            frame = Frame_ctor(GuestPtr<Frame>{memory}, 0x1E, 0x64, 0x64, 0x18, 0xC, 0x10000000u).address;
        pages->cursorFrame = GuestPtr<Frame>{frame};
        pages->book = globals::townPagesModel.get();
        pages->mode = 0;
        pages->bookMatrix = pages->book.field(&A3DObject::matrix);
        const GuestPtr<Vec4> bookPlace{globals::kTownPagesClosed};
        pages->bookMatrix[3].x = bookPlace->x;
        pages->bookMatrix[3].y = bookPlace->y;
        pages->bookMatrix[3].z = bookPlace->z;
        pages->openTime = 0.0f;
        for (uint32_t offset = 4u; offset <= 0x18u; offset += 4u)
            port::store<uint32_t>(pages.address + offset, 0u);
        pages->index = GuestPtr<TownPagesIndex>{0u};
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
        const int32_t types = globals::familyTypeCount.get();
        pages->index = GuestPtr<TownPagesIndex>{sdk::mw_NewArray(static_cast<uint32_t>(types) << 3)};
        const auto entry = [&](int32_t type) { return pages->index + type; };
        for (int32_t type = 0; type < types; ++type)
            entry(type)->count = 0;
        for (uint32_t family = 1; family < 10000u; ++family)
        {
            if (Family_IsKnown(family) == 0)
                continue;
            const int32_t type = Family_GetTypeIndex(static_cast<int>(family & 0xFFFFu));
            if (entry(type)->count == 0)
                entry(type)->firstFamily = static_cast<uint16_t>(family);
            entry(type)->count = static_cast<uint16_t>(entry(type)->count + 1u);
        }
        int32_t knownTypes = 0, pageCount = 0;
        for (int32_t type = 0; type < types; ++type)
        {
            const GuestPtr<TownPagesIndex> e = entry(type);
            if (e->count == 0)
            {
                e->startPage = 0;
                continue;
            }
            e->startPage = static_cast<uint16_t>(pageCount);
            ++knownTypes;
            pageCount += (static_cast<int32_t>(e->count) - 1) / 10 + 1;
        }
        pages->pageCount = pageCount;
        pages->contentsPages = (knownTypes + 9) / 10;
        if (pages->contentsPages == 0)
            pages->contentsPages = 1;
        for (int32_t type = 0; type < types; ++type)
        {
            const GuestPtr<TownPagesIndex> e = entry(type);
            const uint16_t start = e->startPage;
            if (start != 0xFFFFu)
                e->startPage = static_cast<uint16_t>(start + static_cast<uint16_t>(pages->contentsPages));
        }
        pages->pageCount = pages->pageCount + pages->contentsPages;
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
        const uint32_t sp = frame.ptr().address;
        const uint32_t text = sp + 0x70u, number = sp + 0xB0u, name = sp + 0xD0u;
        const auto clear = [&]() {
            for (int i = 0; i < 6; ++i)
                TextBox_SetText(pages->text[i], GuestPtr<char>{globals::kTownPagesEmptyText}, 0);
        };
        clear();
        pages->pageEntries = 0;
        Text_FormatPadded(GuestPtr<char>{text}, pages->page * 2 + 1, 4);
        TextBox_SetText(pages->text[3], GuestPtr<char>{text}, 0);
        Text_FormatPadded(GuestPtr<char>{text}, pages->page * 2 + 2, 4);
        TextBox_SetText(pages->text[4], GuestPtr<char>{text}, 0);
        if (pages->page < pages->contentsPages)
        {
            TownPages_FillContents(pages);
            return;
        }
        const int32_t types = globals::familyTypeCount.get();
        const auto entryAt = [&](int32_t type) { return pages->index + type; };
        int32_t type = 0;
        if (types > 0)
        {
            do
            {
                const GuestPtr<TownPagesIndex> entry = entryAt(type);
                if (entry->count != 0 && pages->page < static_cast<int32_t>(entry->startPage))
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
                     GuestPtr<char>::of(globals::buildingType(static_cast<uint32_t>(type))->name[0]).address);
        if (sdk::strlen(text) >= 0x13)
            port::store<uint8_t>(text + 0x12u, 0xCD);
        else
            sdk::strcat(text, globals::kTownPagesMark);
        port::store<uint8_t>(text + 0x13u, 0);
        TextBox_SetText(pages->text[2], GuestPtr<char>{text}, 0);
        TextBox_SetText(pages->text[5], GuestPtr<char>{globals::kTownPagesIndex}, 0);
        const GuestPtr<TownPagesIndex> entry = entryAt(type);
        uint32_t family = entry->firstFamily;
        const int32_t skip = (pages->page - static_cast<int32_t>(entry->startPage)) * 10;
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
        while (counted < static_cast<int32_t>(entryAt(type)->count))
        {
            if (Family_IsKnown(family) != 0)
            {
                const GuestPtr<Family> record = Family_Get(static_cast<int>(family), 1);
                Text_FormatPadded(GuestPtr<char>{number}, Family_MakePhoneNumber(static_cast<int>(family)), 8);
                for (uint32_t k = 7; k >= 4; --k)
                    port::store<uint8_t>(number + k + 1u, port::load<uint8_t>(number + k));
                port::store<uint8_t>(number + 4u, '-');
                port::store<uint8_t>(number + 9u, 0);
                sdk::strcpy(name, record.address);
                if (sdk::strlen(record.address) >= 0x13)
                {
                    port::store<uint8_t>(name + 0x12u, 0xCD);
                    port::store<uint8_t>(name + 0x13u, 0);
                }
                sdk::sprintf(text, globals::kTownPagesEntry, name, number);
                TextBox_AppendText(pages->text[rows < 5 ? 0 : 1], GuestPtr<char>{text}, 0);
                ++rows;
                ++counted;
            }
            ++family;
            if (rows >= 10)
                break;
        }
        pages->pageEntries = rows;
    }

    // The Town's Pages book for one frame. It slides in over 10 frames, opens, and after 25 frames makes the six text boxes (the
    // three lines and the page numbers), builds the index, fills the page and puts the cursor on its row. Open, Triangle closes the
    // book (the boxes and the index freed), Square goes back from a family page to the contents (a flip to the page and row it came
    // from), Cross picks the entry under the cursor (a contents entry opens its first page, a family page entry closes the book
    // with the family kept in chosenFamily; the last row, 10, closes it from the contents or goes back from a family page), and the
    // d-pad moves the cursor or turns the page (direction in turnBack). Turning moves the time by 6; when its whole part is 60 the
    // page changes and is filled. Closed, the city gets its update flags and the applicants panel back, and the talk with the
    // family kept starts (a family type's home, or the family itself with the developers' unlock) or, with none, the city mode is
    // popped. The cursor sprite (cursorX and cursorY) slides half the way to the row's place (the table at 0x1B1A70) a frame, and a
    // flip plays the model out and back, the page changed at 23.
    void TownPages_Update(GuestPtr<TownPages> pages, GuestPtr<CityScene> city)
    {
        const uint32_t p = pages.address, c = city.address;
        const auto loadF = [](uint32_t at) { return ps2f(std::bit_cast<float>(port::load<uint32_t>(at))); };
        const auto storeF = [](uint32_t at, ps2f value) { port::store<uint32_t>(at, std::bit_cast<uint32_t>(value.v)); };
        const auto box = [p](uint32_t at) { return GuestPtr<TextBox>{port::load<uint32_t>(p + at)}; };
        const auto book = [pages]() { return pages->book; };
        const auto state = [pages](int32_t value) { pages->mode = value; };
        const auto place = [&](int32_t row, uint32_t axis) {
            return port::load<int32_t>(globals::kTownPagesCursor + 8u * static_cast<uint32_t>(row) + axis);
        };
        const auto clearBoxes = [&]() {
            for (const uint32_t at : {0x4u, 0x8u, 0xCu, 0x10u, 0x14u, 0x18u})
                TextBox_SetText(box(at), GuestPtr<char>{globals::kTownPagesEmptyText}, 0);
        };
        // The book closes: the time 25, the boxes freed in their order, the index freed, sound 8.
        const auto closeBook = [&]() {
            state(kBookCloses);
            pages->openTime = 25.0f;
            for (const uint32_t at : {0x8u, 0x4u, 0x14u, 0x10u, 0xCu, 0x18u})
                if (box(at))
                {
                    TextBox_dtor(box(at), 1);
                    port::store<uint32_t>(p + at, 0u);
                }
            if (pages->index.address != 0u)
            {
                sdk::operator_delete(pages->index.address);
                pages->index = GuestPtr<TownPagesIndex>{0u};
            }
            Sound_PlaySe(se::kClose, 0, 0x3C, 0.0f, 0.0f);
        };
        // The book model's matrix moved along the path between the points at 0x1B1A50 and 0x1B1A60 (the time over ten).
        const auto slide = [&](ps2f time) {
            const ps2f t = time / ps2f(10.0f);
            const ps2f rest = ps2f(1.0f) - t;
            const auto lerp = [&](uint32_t to, uint32_t from) { return rest * loadF(from) + t * loadF(to); };
            storeF((pages->bookMatrix + 3).field(&Vec4::x).address, lerp(globals::kTownPagesOpen, globals::kTownPagesClosed));
            storeF((pages->bookMatrix + 3).field(&Vec4::y).address,
                   lerp(globals::kTownPagesOpen + 0x4u, globals::kTownPagesClosed + 0x4u));
            storeF((pages->bookMatrix + 3).field(&Vec4::z).address,
                   lerp(globals::kTownPagesOpen + 0x8u, globals::kTownPagesClosed + 0x8u));
        };
        // Goes back to the page and row the book came from (a flip).
        const auto goBack = [&]() {
            pages->targetPage = pages->savedPage;
            pages->targetRow = pages->savedRow;
            state(kFlipsTo);
            pages->openTime = 0.0f;
            clearBoxes();
        };
        const auto applicantsEnabled = [city](uint8_t value) { city->applicants->enabled = value; };
        const uint32_t current = static_cast<uint32_t>(pages->mode);
        if (current > kFlipsTo)
            return;
        switch (current)
        {
        case kBookStarts:
            pages->openTime = 0.0f;
            state(kBookOpens);
            city->hudVisible[1] = 0;
            city->hudVisible[2] = 0;
            applicantsEnabled(0);
            Sound_PlaySe(se::kOpen, 0, 0x3C, 0.0f, 0.0f);
            return;
        case kBookOpens:
        {
            const ps2f time = pages->openTime + ps2f(1.0f);
            pages->openTime = time;
            if (time <= ps2f(10.0f))
            {
                slide(time);
                return;
            }
            A3D_Animate(book(), 0, ps2f(8.0f) * (time - ps2f(10.0f)));
            if (pages->openTime < ps2f(25.0f))
                return;
            state(kBookOpen);
            struct Layout { uint32_t at; int columns, rows, x, y, a, b, c, d; };
            const Layout layout[] = {
                {0x4u, 0xA, 0xA, 0x71E0, 0x7DE0, 0, 0, 0xB0, 0}, {0x8u, 0xA, 0xA, 0x82B0, 0x7D60, 0, 0, 0xB0, 0}, {0xCu, 0xA, 1, 0x71E0, 0x7CC0, 0, 0, 0xB0, 0},
                {0x10u, 4, 1, 0x7620, 0x8520, 0, 0x90, 0, 0xA0}, {0x14u, 4, 1, 0x8710, 0x8520, 0, 0x90, 0, 0xA0}, {0x18u, 4, 1, 0x8B40, 0x8480, 0, 0x90, 0, 0xA0}};
            for (const Layout &l : layout)
            {
                port::store<uint32_t>(p + l.at, lifetime::newTextBox(l.columns, l.rows, -2));
                TextBox_SetPos(box(l.at), l.x, l.y, -0x100000);
                TextBox_SetCharSize(box(l.at), l.a, l.b, l.c, l.d);
            }
            TownPages_BuildIndex(pages);
            TownPages_FillPage(pages);
            const int row = TownPages_ClampCursor(pages, pages->row, 0);
            pages->targetRow = row;
            pages->row = row;
            pages->cursorX = place(pages->row, 0);
            pages->cursorY = place(pages->row, 4);
            return;
        }
        case kBookOpen:
        {
            const uint32_t pad = Pad_Pressed(0);
            if ((pad & pad::kTriangle) != 0u)
            {
                pages->chosenFamily = 0;
                closeBook();
                return;
            }
            const bool contents = pages->page < pages->contentsPages;
            if ((pad & pad::kSquare) != 0u)
            {
                if (contents)
                    return;
                Sound_PlaySe(se::kCancel, 0, 0x3C, 0.0f, 0.0f);
                goBack();
                return;
            }
            if ((pad & pad::kCross) != 0u)
            {
                const int32_t row = pages->row;
                if (contents)
                {
                    if (row == 10)
                    {
                        pages->chosenFamily = 0;
                        closeBook();
                        return;
                    }
                    const int entry = TownPages_SelectedEntry(pages);
                    pages->savedPage = pages->page;
                    pages->savedRow = pages->row;
                    pages->targetPage = pages->index[entry].startPage;
                    state(kFlipsTo);
                    pages->openTime = 0.0f;
                    clearBoxes();
                    Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
                    return;
                }
                Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
                if (row == 10)
                {
                    goBack();
                    return;
                }
                pages->chosenFamily = TownPages_SelectedEntry(pages);
                closeBook();
                return;
            }
            const auto cursorSound = [](bool moved) {
                if (moved)
                    Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
            };
            if ((Pad_Held(0) & pad::kLeft) != 0u)
            {
                const int32_t row = pages->row;
                if (place(row, 0) != 0)
                {
                    const int target = TownPages_ClampCursor(pages, row == 10 ? 4 : row - 5, 3);
                    pages->targetRow = target;
                    cursorSound(target != pages->row);
                    state(kCursorSlides);
                    return;
                }
                if (pages->page <= 0)
                    return;
                state(kTurnsPage);
                pages->turnBack = 1;
                pages->openTime = 120.0f;
                Sound_PlaySe(se::kTurnPage, 0, 0x3C, 0.0f, 0.0f);
                return;
            }
            if ((Pad_Held(0) & pad::kRight) != 0u)
            {
                const int32_t row = pages->row;
                if (place(row, 0) != 0)
                {
                    if (!(pages->page < pages->pageCount - 1))
                        return;
                    state(kTurnsPage);
                    pages->turnBack = 0;
                    pages->openTime = 0.0f;
                    Sound_PlaySe(se::kTurnPage, 0, 0x3C, 0.0f, 0.0f);
                    return;
                }
                Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
                pages->targetRow = TownPages_ClampCursor(pages, row + 5, 1);
                state(kCursorSlides);
                return;
            }
            if ((Pad_Held(0) & pad::kUp) != 0u)
            {
                const int32_t before = pages->targetRow;
                pages->targetRow = TownPages_ClampCursor(pages, pages->row - 1, 0);
                cursorSound(before != pages->targetRow);
                state(kCursorSlides);
                return;
            }
            if ((Pad_Held(0) & pad::kDown) != 0u)
            {
                const int32_t before = pages->targetRow;
                pages->targetRow = TownPages_ClampCursor(pages, pages->row + 1, 2);
                cursorSound(before != pages->targetRow);
                state(kCursorSlides);
            }
            return;
        }
        case kTurnsPage:
        {
            const bool back = pages->turnBack != 0;
            const ps2f time = back ? pages->openTime - ps2f(6.0f) : pages->openTime + ps2f(6.0f);
            pages->openTime = time;
            if (sdk::fptosi(time) == 60)
            {
                pages->page = pages->page + (back ? -1 : 1);
                TownPages_FillPage(pages);
            }
            A3D_Animate(book(), 0, ps2f(120.0f) + pages->openTime);
            const auto settle = [&](int direction) {
                const int row = TownPages_ClampCursor(pages, pages->row, direction);
                pages->targetRow = row;
                state(row == pages->row ? 2 : 5);
            };
            if (back)
            {
                if (pages->openTime <= ps2f(0.0f))
                {
                    pages->openTime = 0.0f;
                    settle(3);
                }
            }
            else if (!(pages->openTime <= ps2f(120.0f)))
            {
                pages->openTime = 0.0f;
                settle(1);
            }
            return;
        }
        case kBookCloses:
        {
            const ps2f time = pages->openTime - ps2f(1.0f);
            pages->openTime = time;
            if (!(time < ps2f(10.0f)))
            {
                A3D_Animate(book(), 0, ps2f(4.0f) * (time - ps2f(10.0f)));
                return;
            }
            slide(time);
            if (!(pages->openTime <= ps2f(0.0f)))
                return;
            city->hudVisible[1] = 1;
            city->hudVisible[2] = 1;
            applicantsEnabled(1);
            state(kBookStarts);
            const uint32_t family = static_cast<uint32_t>(pages->chosenFamily);
            if (family == 0u)
            {
                CityScene_PopMode(city);
                return;
            }
            const GuestPtr<MapObject> home = Map_FindFamilyHome(city->map, static_cast<uint16_t>(family));
            if (home.address != 0u)
                CityScene_StartTalk(city, 0, home->id, 0x1770, 1);
            else if ((globals::stageState()->flags & stage_flag::kEveryoneFriend) != 0u)
                CityScene_StartTalk(city, 1, static_cast<int>(family), 6, 3);
            else
                CityScene_StartTalk(city, 1, static_cast<int>(family), 6, 1);
            return;
        }
        case kCursorSlides:
        {
            const int32_t row = pages->targetRow;
            const int32_t targetX = place(row, 0);
            const int32_t x = pages->cursorX;
            int32_t xDiff = targetX - x;
            if (x == targetX)
            {
                if (pages->cursorY == place(row, 4))
                {
                    pages->row = row;
                    state(kBookOpen);
                    return;
                }
                xDiff = 0;
            }
            const int32_t stepX = xDiff / 2;
            const int32_t yDiff = place(row, 4) - pages->cursorY;
            const int32_t stepY = yDiff / 2;
            if (stepX == 0)
                pages->cursorX = targetX;
            else
                pages->cursorX = pages->cursorX + stepX;
            if (stepY == 0)
                pages->cursorY = place(pages->targetRow, 4);
            else
                pages->cursorY = pages->cursorY + stepY;
            return;
        }
        case kFlipsTo:
        {
            const ps2f time = pages->openTime;
            if (time <= ps2f(10.0f))
            {
                A3D_Animate(book(), 0, ps2f(120.0f) - ps2f(10.0f) * time);
                pages->openTime = pages->openTime + ps2f(1.0f);
            }
            else if (time == ps2f(11.0f))
                pages->openTime = time + ps2f(1.0f);
            else if (time <= ps2f(22.0f))
            {
                A3D_Animate(book(), 0, ps2f(10.0f) * (time - ps2f(10.0f)));
                pages->openTime = pages->openTime + ps2f(1.0f);
            }
            else if (time == ps2f(23.0f))
            {
                pages->openTime = 0.0f;
                pages->page = pages->targetPage;
                if (pages->page < pages->contentsPages)
                    pages->targetRow = pages->savedRow;
                else
                    pages->targetRow = 0;
                TownPages_FillPage(pages);
                state(kCursorSlides);
            }
            return;
        }
        default:
            return;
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
            for (int n = 0; n < page * 10; ++n)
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
        while (type < globals::familyTypeCount.get() && !(index[type].count != 0 && page < index[type].startPage))
            ++type;
        do
            --type;
        while (index[type].count == 0);
        const int first = index[type].firstFamily;
        const int skip = pages->row + (page - index[type].startPage) * 10;
        int offset = 0;
        for (int n = 0; n < skip; ++n)
        {
            do
                ++offset;
            while (Family_IsKnown(static_cast<uint32_t>(first + offset)) == 0);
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
        const uint32_t line = frame.ptr().address + 0x60u, number = frame.ptr().address + 0xA0u;
        const int types = globals::familyTypeCount.get();
        TextBox_SetText(pages->text[2], GuestPtr<char>{globals::kTownPagesHeading}, 0);
        TextBox_SetText(pages->text[5], GuestPtr<char>{globals::kTownPagesClose}, 0);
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
            if (!(type < types))
                break;
            const uint32_t name = port::guest(globals::buildingType(static_cast<uint32_t>(type))->name);
            Text_FormatPadded(GuestPtr<char>{number}, pages->index[type].startPage * 2 + 1, 4);
            for (uint32_t c = number; port::load<int8_t>(c) == ' '; ++c)
                port::store<uint8_t>(c, '-');
            sdk::strcpy(line, name);
            if (static_cast<uint32_t>(sdk::strlen(name)) >= 19)
            {
                port::store<uint8_t>(line + 18u, 0xCD);
                port::store<uint8_t>(line + 19u, 0);
            }
            sdk::strcat(line, globals::kTownPagesDashes);
            sdk::strcat(line, number);
            sdk::strcat(line, globals::kTownPagesNewline);
            TextBox_AppendText(row < 5 ? pages->text[0] : pages->text[1], GuestPtr<char>{line}, 0);
        }
        if (row == 0)
        {
            TextBox_AppendText(pages->text[0], GuestPtr<char>{globals::kTownPagesEmptyLeft}, 0);
            TextBox_AppendText(pages->text[1], GuestPtr<char>{globals::kTownPagesEmptyRight}, 0);
            pages->targetRow = 10;
            pages->row = 10;
            pages->cursorX = port::load<int32_t>(globals::kTownPagesCursor + 8u * static_cast<uint32_t>(pages->row));
            pages->cursorY = port::load<int32_t>(globals::kTownPagesCursor + 4u + 8u * static_cast<uint32_t>(pages->row));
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
            Frame_SetRect(pages->cursorFrame, pages->cursorX + 0x46, pages->cursorY + 0x4E, 0x18, 0xC);
            Dma_AppendCall(static_cast<int>(pages->cursorFrame.address));
        }
    }

    // The cursor frame, the contents index, then the six page texts.
    GuestPtr<TownPages> TownPages_dtor(GuestPtr<TownPages> pages, int16_t deleteFlag)
    {
        if (pages)
        {
            lifetime::deleteFrame(pages.field(&TownPages::cursorFrame).address);
            const uint32_t index = pages->index.address;
            if (index != 0u)
            {
                sdk::operator_delete(index);
                pages->index = GuestPtr<TownPagesIndex>{0u};
            }
            for (uint32_t offset = 4u; offset <= 0x18u; offset += 4u)
                lifetime::deleteTextBox(pages.address + offset);
            if (0 < deleteFlag)
                sdk::operator_delete(pages.address);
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
        const GuestPtr<char> number{frame.ptr().address + 0x20u};
        TextBox_SetText(box(), GuestPtr<char>{globals::kSoundTestBgmText}, 0); // "*** BGM Test ***", the controls, "Volume(+/-) "
        Text_FormatPadded(number, scene->volume, 5);
        TextBox_AppendText(box(), number, 0);
        TextBox_AppendText(box(), GuestPtr<char>{globals::kSoundTestTempo}, 0); // "Tempo(+/-)"
        const int tempo = scene->tempo;
        TextBox_AppendText(box(), GuestPtr<char>{tempo >= 0 ? globals::kSoundTestPlus : globals::kSoundTestMinus}, 0); // " " or "-"
        Text_FormatPadded(number, tempo >= 0 ? tempo : -tempo, 3);
        TextBox_AppendText(box(), number, 0);
        TextBox_AppendText(box(), GuestPtr<char>{globals::kSoundTestBgmNumber}, 0); // "BGM No:"
        Text_FormatPadded(number, scene->song, 2);
        TextBox_AppendText(box(), number, 0);
    }

    // The effect page's text: the controls, then the pan (signed: "L" or "R" and 2 digits, or "Center"), the
    // distance (2 wide), the note (3 wide), the pitch (signed, 5 wide) and the effect number
    // (effect, 3 wide).
    void SoundTest_SeText(GuestPtr<TitleScene> scene)
    {
        const auto box = [scene] { return scene->hintText; };
        const auto append = [&](uint32_t text) { TextBox_AppendText(box(), GuestPtr<char>{text}, 0); };
        port::GuestFrame<0x20> frame;
        const GuestPtr<char> number{frame.ptr().address + 0x10u};
        TextBox_SetText(box(), GuestPtr<char>{globals::kSoundTestSeText}, 0); // "*** SE Test ***" and the controls
        const int pan = scene->pan;
        if (pan > 0)
        {
            Text_FormatPadded(number, pan, 2);
            append(globals::kSoundTestRight); // "R"
            append(number.address);
        }
        else if (pan < 0)
        {
            Text_FormatPadded(number, -pan, 2);
            append(globals::kSoundTestLeft); // "L"
            append(number.address);
        }
        else
            append(globals::kSoundTestCentre); // "Center"
        append(globals::kSoundTestDistance); // "R1/R2 Distance(+/-)"
        Text_FormatPadded(number, scene->distance, 2);
        append(number.address);
        append(globals::kSoundTestNote); // "Note(+/-)"
        Text_FormatPadded(number, scene->note, 3);
        append(number.address);
        append(globals::kSoundTestPitch); // "Pitch(+/-)"
        const int pitch = scene->pitch;
        append(pitch < 0 ? globals::kSoundTestMinus : globals::kSoundTestPlus); // "-" or " "
        Text_FormatPadded(number, pitch < 0 ? -pitch : pitch, 5);
        append(number.address);
        append(globals::kSoundTestSeNumber); // "SE No:"
        Text_FormatPadded(number, scene->effect, 3);
        append(number.address);
    }

    // The effect page's input (pads repeated, pressed, held): up and down pick the effect (0 to 0x47, wrapping),
    // the note moves within 0..0x7F (reset to 0x3C), the pitch by 10 within +-0x4000 (reset to 0), the pan within
    // -10..10 and the distance within 0..16 (both reset with their two keys held). Pressing 0x40 plays the effect
    // (with the key held instead for effects whose flag 0x10 is clear at 0x1B2EE0), 0x10 stops it. Returns 1 when
    // the page changed.
    int SoundTest_SePage(GuestPtr<TitleScene> scene, uint32_t repeated, uint32_t pressed, uint32_t held)
    {
        int changed = 0;
        if (repeated == 0x1000)
        {
            scene->effect = static_cast<uint8_t>(scene->effect + 1);
            changed = 1;
            if (scene->effect > 0x47)
                scene->effect = static_cast<uint8_t>(0);
        }
        if (repeated == 0x4000)
        {
            scene->effect = static_cast<uint8_t>(scene->effect == 0 ? 0x47 : scene->effect - 1);
            changed = 1;
        }
        if ((repeated & 0x200000u) != 0)
        {
            changed = 1;
            if (scene->note < 0x7F)
                scene->note = static_cast<uint8_t>(scene->note + 1);
        }
        else if ((repeated & 0x800000u) != 0)
        {
            changed = 1;
            if (scene->note != 0)
                scene->note = static_cast<uint8_t>(scene->note - 1);
        }
        if ((pressed & 0x400u) != 0)
        {
            scene->note = static_cast<uint8_t>(0x3C);
            changed = 1;
        }
        const int pitch = scene->pitch;
        if ((repeated & 0x2000u) != 0)
        {
            changed = 1;
            if (pitch + 10 < 0x4000)
                scene->pitch = static_cast<int16_t>(pitch + 10);
        }
        else if ((repeated & 0x8000u) != 0)
        {
            changed = 1;
            if (-0x4000 < pitch + 10)
                scene->pitch = static_cast<int16_t>(pitch - 10);
        }
        if ((pressed & 0x200u) != 0)
        {
            scene->pitch = 0;
            changed = 1;
        }
        const int pan = scene->pan;
        if ((held & 4u) != 0 && (held & 1u) != 0)
        {
            scene->pan = static_cast<int8_t>(0);
            changed = 1;
        }
        else if ((repeated & 4u) != 0)
        {
            changed = 1;
            if (-10 < pan)
                scene->pan = static_cast<int8_t>(pan - 1);
        }
        else if ((repeated & 1u) != 0)
        {
            changed = 1;
            if (pan < 10)
                scene->pan = static_cast<int8_t>(pan + 1);
        }
        if ((held & 8u) != 0 && (held & 2u) != 0)
        {
            scene->distance = static_cast<uint8_t>(0);
            changed = 1;
        }
        else if ((repeated & 8u) != 0)
        {
            changed = 1;
            if (scene->distance != 0)
                scene->distance = static_cast<uint8_t>(scene->distance - 1);
        }
        else if ((repeated & 2u) != 0)
        {
            changed = 1;
            if (scene->distance < 0x10)
                scene->distance = static_cast<uint8_t>(scene->distance + 1);
        }
        const ps2f panScale = fromInt(scene->pan) / ps2f(10.0f);
        const ps2f distance = fromInt(scene->distance);
        const uint8_t effect = scene->effect;
        const bool onPress = (port::load<uint8_t>(globals::kSoundTable + 0x10u * effect) & 0x10u) != 0;
        if (onPress ? pressed == 0x40 : (held & 0x40u) != 0)
            Sound_PlaySe(effect, scene->pitch, scene->note, panScale, distance);
        if (pressed == 0x10)
            Se_StopOwner(static_cast<char>(scene->effect));
        return changed;
    }

    namespace
    {
        // The sound test screen's text for its current page (0 effects, 1 music); beyond that, the waiting text.
        void soundTestText(GuestPtr<TitleScene> scene)
        {
            const auto box = [scene] { return scene->hintText; };
            const uint32_t page = static_cast<uint32_t>(scene->testPage);
            if (page < 100)
            {
                if (page == 1)
                    SoundTest_BgmText(scene);
                else if (page == 0)
                    SoundTest_SeText(scene);
                return;
            }
            TextBox_SetText(box(), GuestPtr<char>{globals::kSoundTestHeading}, 0); // "*** Sound Test ***"
            TextBox_AppendText(box(), GuestPtr<char>{globals::kSoundTestWait}, 0); // "Just a moment..."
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
            scene->tempo = static_cast<int16_t>(tempo);
            SoundCmd_MidiSetTempo(0xF, static_cast<uint16_t>(tempo), 0);
            changed = 1;
        };
        const auto setVolume = [&](int volume) {
            scene->volume = volume;
            SoundCmd_MidiSetVolume(0xF, volume, 0);
            changed = 1;
        };
        if (repeated == 0x1000)
        {
            scene->song = static_cast<uint8_t>(scene->song + 1);
            changed = 1;
            if (scene->song > 0x13)
                scene->song = 0;
        }
        if (repeated == 0x4000)
        {
            scene->song = scene->song == 0 ? 0x13 : static_cast<uint8_t>(scene->song - 1);
            changed = 1;
        }
        const int tempo = scene->tempo;
        if ((repeated & 0x2000u) != 0)
        {
            if (tempo < 0xFF)
                setTempo(tempo + 1);
        }
        else if ((repeated & 0x8000u) != 0 && -0xFF < tempo)
            setTempo(tempo - 1);
        if ((pressed & 0x200u) != 0)
            setTempo(0);
        const int volume = scene->volume;
        if ((held & 4u) != 0 && (held & 1u) != 0)
            setVolume(0x27FF);
        else if ((held & 4u) != 0)
            setVolume(volume + 100 > 0x3FFF ? 0x3FFF : volume + 100);
        else if ((held & 1u) != 0)
            setVolume(volume - 100 < 0 ? 0 : volume - 100);
        const auto play = [&] {
            if (pressed == 0x40 && Sound_IsBusy() == 0)
            {
                if (static_cast<uint32_t>(scene->playingSong) == scene->song)
                {
                    SoundCmd_MidiSetVolume(0xF, scene->volume, 0);
                    SoundCmd_MidiSetTempo(0xF, static_cast<uint16_t>(scene->tempo), 0);
                    SoundCmd_MidiPlay(0xF, 7, 0, 0, 0);
                }
                else
                {
                    SoundCmd_MidiFade(0xF, 0, 100, 0);
                    scene->playingSong = static_cast<int32_t>(scene->song);
                    scene->bankLoading = 1;
                }
            }
            if (pressed == 0x10 && Sound_IsBusy() == 0)
                SoundCmd_MidiStop(0xF, 0);
        };
        if (scene->bankLoading == 0)
        {
            play();
            return changed;
        }
        if ((port::load<uint32_t>(static_cast<uint32_t>(Sound_GetStatus()) + 4u) & 0x8000u) == 0)
        {
            scene->bankLoading = 0;
            SoundCmd_MidiClose(7, 0);
            const int offset = 0x30 * static_cast<uint8_t>(scene->playingSong);
            SoundCmd_MidiOpen(7, static_cast<int>(globals::kBgmBanks) + offset,
                              static_cast<int>(globals::kBgmBanks + 0x10u) + offset,
                              static_cast<int>(globals::kBgmBanks + 0x20u) + offset, 0);
            SoundCmd_MidiSetVolume(0xF, scene->volume, 0);
            SoundCmd_MidiSetTempo(0xF, static_cast<uint16_t>(scene->tempo), 0);
            SoundCmd_MidiPlay(0xF, 7, 0, 0, 0);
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
        if (globals::soundTestStarted.get() == 0)
        {
            globals::soundTestStatic.set(0);
            globals::soundTestStarted.set(1);
        }
        int changed = 0;
        TexSprite_Draw(scene->titleSprite);
        A3DObject_Draw(scene->menuModel);
        const uint32_t pressed = Pad_Pressed(0);
        const uint32_t repeated = static_cast<uint32_t>(Pad_GetRepeat());
        const uint32_t held = Pad_Held(0);
        const auto box = [scene] { return scene->hintText; };
        const auto page = [scene] { return static_cast<uint32_t>(scene->testPage); };
        const auto setPage = [scene](uint32_t value) { scene->testPage = static_cast<int32_t>(value); };
        if (pressed == pad::kStart && page() < kStartsTest && scene->bankLoading == 0)
            setPage(kLeaves);
        switch (page())
        {
        case kLeaving:
            if (Sound_IsBusy() == 0)
                setPage(kLeft);
            break;
        case kLeaves:
            TextBox_SetText(box(), GuestPtr<char>{globals::kSoundTestHeading}, 0);
            TextBox_AppendText(box(), GuestPtr<char>{globals::kSoundTestWait}, 0);
            SoundCmd_MidiStop(0xF, 0);
            SoundCmd_MidiClose(7, 0);
            Sound_StopAllSequences();
            SoundCmd_WaveCloseBankSet();
            Sound_ResetVoices(1);
            SoundCmd_MidiOpen(7, static_cast<int>(globals::kTitleBankSq), static_cast<int>(globals::kTitleBankHd),
                              static_cast<int>(globals::kTitleBankBd), 0);
            setPage(page() + 1);
            break;
        case kStartsWaiting:
            if (Sound_IsBusy() == 0)
            {
                setPage(kEffects);
                soundTestText(scene);
            }
            break;
        case kStartsBanks:
            if ((port::load<uint32_t>(static_cast<uint32_t>(Sound_GetStatus()) + 4u) & 0x8000u) == 0)
            {
                SoundCmd_MidiClose(7, 0);
                SoundCmd_WaveCloseBankSet();
                Sound_ResetVoices(0);
                Sound_LoadPlaylandBanks();
                setPage(page() + 1);
            }
            break;
        case kStartsTest:
            scene->bankLoading = 0;
            soundTestText(scene);
            SoundCmd_MidiFade(0xF, 0, 0x10, 0);
            scene->effect = 0;
            scene->song = 0;
            scene->pitch = 0;
            scene->tempo = 0;
            scene->volume = 0x27FF;
            scene->pan = 0;
            scene->distance = 0;
            scene->playingSong = -1;
            setPage(page() + 1);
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
                setPage(kEffects);
            else
                changed = SoundTest_BgmPage(scene, repeated, pressed, held);
        }
        else if (page() == kEffects)
        {
            if (swap)
                setPage(kMusic);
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
