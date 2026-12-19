// The bag: up to 20 slots (4, 10 or 20 by its size) of goods, each naming a goods record by group and index
// (records of 0x88 bytes from 0x1BDAA0; each group's first record in the table at 0x1BDA9C), and the ten music
// tracks bought.

#include "game_functions.h"
#include "game_globals.h"
#include "widgets.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    // ---- the bag

    // Empty slots, no music tracks, and the bag model scaled by 7 at its place from 0x1AEF10.
    GuestPtr<Bag> Bag_ctor(GuestPtr<Bag> bag)
    {
        for (BagSlot &slot : bag->slots)
            slot.group = 0;
        for (BagMusicTrack &music : bag->musicTracks)
            music.track = -1;
        bag->model = globals::bagModel.get();
        bag->state = 0;
        bag->matrix = GuestPtr<Vec4>::of(bag->model->matrix[0]);
        bag->matrix[2].z = 7.0f;
        bag->matrix[1].y = 7.0f;
        bag->matrix[0].x = 7.0f;
        const GuestPtr<Vec4> place{globals::kBagShown};
        bag->matrix[3].x = place->x;
        bag->matrix[3].y = place->y;
        bag->matrix[3].z = place->z;
        bag->slide = 0.0f;
        bag->list = GuestPtr<ListMenu>{0u};
        bag->question = GuestPtr<MenuWin>{0u};
        bag->nameText = GuestPtr<TextBox>{0u};
        bag->size = 0;
        bag->cursor = 0;
        bag->outfit = 0;
        for (GuestPtr<Frame> &frame : bag->frames)
            frame = GuestPtr<Frame>{0u};
        for (GuestPtr<TextBox> &label : bag->labels)
            label = GuestPtr<TextBox>{0u};
        bag->setupSlot = -1;
        return bag;
    }

    // The player's bag object.
    void Bag_CreateGlobal()
    {
        const uint32_t memory = sdk::operator_new(0x1ACu);
        uint32_t bag = 0u;
        if (memory != 0u)
            bag = Bag_ctor(GuestPtr<Bag>{memory}).address;
        globals::bagObject.set(bag);
    }

    // ---- state of each subsystem in the save
    void Bag_LoadState(GuestPtr<Bag> bag, GuestPtr<McManager> mc) { SaveFile_Read(mc, static_cast<int>(bag.address), 0x16C); }

    void Bag_SaveState(GuestPtr<Bag> bag, GuestPtr<McManager> mc) { SaveFile_Write(mc, static_cast<int>(bag.address), 0x16C); }

    namespace
    {
        uint32_t slotAddress(GuestPtr<Bag> bag, uint32_t slot) { return bag.address + 4u + 16u * slot; }
    }

    // Puts the goods in the first empty slot (the bag gets size 1 if it had none); byte 6 comes from the goods
    // record.
    void Bag_AddItem(GuestPtr<Bag> bag, int group, int index, int16_t stage, int month, int16_t seller, uint8_t unk0E, uint8_t unk0F)
    {
        if (bag->size == 0)
            bag->size = 1;
        GuestPtr<BagSlot> slot{slotAddress(bag, 0)};
        while (slot->group != 0)
            ++slot;
        slot->group = static_cast<uint16_t>(group);
        slot->index = static_cast<uint16_t>(index);
        slot->stage = stage;
        slot->month = month;
        slot->seller = static_cast<uint16_t>(seller);
        slot->unk_0E = unk0E;
        slot->unk_0F = unk0F;
        slot->count = globals::goodsAt(static_cast<uint32_t>(group), static_cast<uint32_t>(index))->count;
    }

    // A music goods record puts its track (its value) in the first free music track entry (0xFFFF), unless one has it
    // already, and enables it in the BGM slot table.
    void Bag_AddMusicTrack(GuestPtr<Bag> bag, int group, int index)
    {
        const uint8_t track = globals::goodsAt(static_cast<uint32_t>(group), static_cast<uint32_t>(index))->value;
        for (const BagMusicTrack &music : bag->musicTracks)
            if (static_cast<uint16_t>(music.track) == track)
                return;
        for (BagMusicTrack &music : bag->musicTracks)
        {
            if (static_cast<uint16_t>(music.track) != 0xFFFFu)
                continue;
            music.track = track;
            music.enabled = 1;
            Bgm_SetTrackSlot(static_cast<char>(track), 1, 1);
            return;
        }
    }

    void Bag_Clear(GuestPtr<Bag> bag)
    {
        bag->size = 0;
        bag->outfit = 0;
        for (BagSlot &slot : bag->slots)
            slot.group = 0;
        for (BagMusicTrack &music : bag->musicTracks)
            music.track = -1;
    }

    // The slot whose goods record's name (offset) is `id`. Slots are read up to the bag's size, and past it while
    // they hold goods; 0 when none matches.
    int Bag_FindItem(GuestPtr<Bag> bag, uint32_t id)
    {
        const uint32_t end = slotAddress(bag, port::load<uint8_t>(globals::kBagSlotsBySize + bag->size));
        for (uint32_t slot = slotAddress(bag, 0);; slot += 16u)
        {
            const uint16_t group = GuestPtr<BagSlot>{slot}->group;
            if (group == 0 && !(slot < end))
                return 0;
            if (globals::goodsAt(group, GuestPtr<BagSlot>{slot}->index)->name == id)
                return static_cast<int>(slot);
        }
    }

    // Removes the slot: the ones after it move up and the last of the size is emptied; a size 1 bag left empty
    // has no size again.
    void Bag_RemoveSlot(GuestPtr<Bag> bag, GuestPtr<BagSlot> slot)
    {
        const int slots = port::load<uint8_t>(globals::kBagSlotsBySize + bag->size);
        for (int i = 0; i < slots; ++i)
        {
            if (slotAddress(bag, static_cast<uint32_t>(i)) != slot.address)
                continue;
            for (int j = i; j < slots - 1; ++j)
                bag->slots[j] = bag->slots[j + 1];
            bag->slots[slots - 1].group = 0;
            if (bag->size == 1 && bag->slots[0].group == 0)
                bag->size = 0;
            return;
        }
    }

    // ---- the bag menu

    namespace
    {
        // Bag.state
        enum : int32_t
        {
            kShut = 0,
            kSlidesIn = 1,
            kOpen = 2,
            kSlidesOut = 3,
            kThrowAway = 4, // asking
            kPlacing = 5,
            kPutAway = 6,   // to place something from it
            kComesBack = 7,
        };

        // The kinds that are placed in the city.
        bool isToPlace(uint32_t kind) { return kind == goods::kToPlace || kind - goods::kToPlaceB < 2u || kind == goods::kToPlaceD; }
    }

    // The goods record of the slot being set up (setupSlot, -1 none): returns its value and writes how it is used for
    // categories 0x17 (0), 0x1A (1), 0x1B (2) and 0x1C (3).
    uint32_t BagMenu_GetSetupKind(GuestPtr<Bag> bag, GuestPtr<uint32_t> kind)
    {
        const int32_t setup = bag->setupSlot;
        if (setup == -1)
            return 0xFFFFFFFFu;
        const GuestPtr<BagSlot> slot{slotAddress(bag, static_cast<uint32_t>(setup))};
        const GuestPtr<GoodsRecord> record = globals::goodsAt(slot->group, slot->index);
        switch (record->kind)
        {
        case 0x1C:
            *kind = 3;
            break;
        case 0x1B:
            *kind = 2;
            break;
        case 0x1A:
            *kind = 1;
            break;
        case 0x17:
            *kind = 0;
            break;
        default:
            break;
        }
        return record->value;
    }

    // The menu's texts for the slot under the cursor (cursor): the goods name (the record's, or the empty text) in the
    // text box nameText, and for usable goods the action in labels[0] with the usable flag (usable).
    void BagMenu_UpdateItemText(GuestPtr<Bag> bag)
    {
        const GuestPtr<BagSlot> slot{slotAddress(bag, static_cast<uint32_t>(bag->cursor))};
        const GuestPtr<TextBox> nameBox = bag->nameText;
        const uint16_t group = slot->group;
        if (group == 0)
        {
            TextBox_SetText(nameBox, GuestPtr<char>{globals::kBagTextEmpty}, 0);
            return;
        }
        const GuestPtr<GoodsRecord> record = globals::goodsAt(group, slot->index);
        TextBox_SetText(nameBox, GuestPtr<char>::of(record->text[0]), 0);
        uint32_t action;
        int32_t usable = 1;
        switch (record->kind)
        {
        case 0x1C:
        case 0x1B:
        case 0x1A:
        case 0x17:
            action = globals::kBagTextSetUp;
            break;
        case 0x15:
            action = globals::kBagTextClothes;
            break;
        case 0x13:
            action = globals::kBagTextDrink;
            break;
        case 0x11:
            action = globals::kBagTextEat;
            break;
        case 0x10:
            action = globals::kBagNoAction;
            usable = 0;
            break;
        default:
            return;
        }
        TextBox_SetText(bag->labels[0], GuestPtr<char>{action}, 0);
        bag->usable = usable;
    }

    // The bag in the city menu: the bag model's matrix (node 0) is copied to the frame node of the size (size + 5, or 6 for
    // no bag) of the shared bag-slot model, which is drawn. While the menu is in a state below 5 the list's backdrop (node 1
    // of the bag model, matrix reset, 4.4 away, with the Z buffer cleared first), its list and text, the selected slot's
    // packets and texts (the item name and, with the usable flag, its description) and the closing widget are drawn.
    void BagMenu_Draw(GuestPtr<Bag> bag)
    {
        const GuestPtr<A3DObject> frameModel = globals::menuWindowModel.get();
        A3DObject_UpdateMatrices(bag->model);
        int node = bag->size + 5;
        const GuestPtr<Vec4> source = worldMatrix(modelNode(bag->model, 0));
        if (node == 5)
            ++node;
        const GuestPtr<Vec4> dest = worldMatrix(modelNode(frameModel, node));
        for (int row = 0; row < 4; ++row)
            dest[row] = source[row];
        A3DObject_DrawNode(frameModel, node);
        if (static_cast<uint32_t>(bag->state) >= 5)
            return;
        // A frame's packet and a text box, when they are there.
        const auto packet = [](GuestPtr<Frame> frame) {
            if (frame)
                Dma_AppendCall(static_cast<int32_t>(frame.address));
        };
        const auto text = [](GuestPtr<TextBox> box) {
            if (box)
                TextBox_Draw(box);
        };
        if (bag->list.address != 0)
        {
            DmaList_QueueClearZ();
            const GuestPtr<Vec4> backdrop = worldMatrix(modelNode(bag->model, 1));
            Mat4_Copy(backdrop, GuestPtr<Vec4>{globals::kIdentityMatrix});
            backdrop[3].z = -4.4f;
            A3DObject_DrawNode(bag->model, 1);
        }
        if (bag->list.address != 0)
            ListMenu_Draw(bag->list);
        text(bag->nameText);
        if ((bag.field(&Bag::slots) + bag->cursor)->group != 0)
        {
            packet(bag->frames[2]);
            text(bag->labels[2]);
            if (bag->usable != 0)
            {
                packet(bag->frames[0]);
                text(bag->labels[0]);
            }
        }
        packet(bag->frames[1]);
        text(bag->labels[1]);
        const uint32_t closing = bag->question.address;
        if (closing != 0)
            port::callGuest<void>(widgetMethod(closing, &WidgetVtable::draw), closing, 2);
    }

    // Rebuilds the list menu (list) from the bag slots, up to the first empty one and within the slots its size gives: the goods'
    // name (the offset in the record, into the text at 0x1BDAA4), and for the goods of kinds 0x17, 0x1A, 0x1B and 0x1C that
    // stack, a count appended when there are two or more. The list is then updated against the selection (cursor) and
    // its result returned.
    int BagMenu_RefreshList(GuestPtr<Bag> bag)
    {
        port::GuestFrame<0x90> frame;
        const uint32_t line = frame.ptr().address + 0x50u;
        const auto list = [&] { return bag->list; };
        ListMenu_ClearItem(list(), -1);
        for (int i = 0; i < port::load<uint8_t>(globals::kBagSlotsBySize + bag->size); ++i)
        {
            const GuestPtr<BagSlot> slot{bag.address + 4u + 0x10u * static_cast<uint32_t>(i)};
            if (slot->group == 0)
                break;
            const GuestPtr<GoodsRecord> record = globals::goodsAt(slot->group, slot->index);
            sdk::strcpy(line, globals::goodsSectionC.get() + record->name);
            const uint32_t kind = record->kind;
            if (isToPlace(kind))
            {
                const uint32_t count = static_cast<uint8_t>(slot->count);
                if (static_cast<int32_t>(count) >= 2)
                    sdk::sprintf(line + static_cast<uint32_t>(sdk::strlen(line)), globals::kBagTextCount, count);
            }
            ListMenu_SetItemText(list(), GuestPtr<char>{line}, -1);
        }
        return ListMenu_HandleInput(list(), bag.field(&Bag::cursor));
    }

    // Ends the use of the selected slot (the bag comes back): when something was used up one is taken from
    // the slot's count, and an empty slot is removed; the selection is cleared and the list rebuilt.
    void BagMenu_FinishUse(GuestPtr<Bag> bag, int used)
    {
        bag->state = kComesBack;
        bag->slide = 0.0f;
        const GuestPtr<BagSlot> slot = bag.field(&Bag::slots) + bag->setupSlot;
        if (used != 0)
            slot->count = static_cast<int8_t>(slot->count - 1);
        if (slot->count == 0)
            Bag_RemoveSlot(bag, slot);
        bag->setupSlot = -1;
        BagMenu_RefreshList(bag);
    }

    // Uses the goods of the selected slot (cursor) by their kind: something to place puts the bag away and marks the slot as the
    // one in use (setupSlot); clothes swap the player's outfit for the record's value, take the slot out and put the old outfit
    // back into the bag (goods group 5 when it was the default 0, otherwise group 0xE5 with index old - 1); food is eaten
    // (mm_Stamina_Eat). The list is rebuilt. Other kinds do nothing.
    void BagMenu_UseSelected(GuestPtr<Bag> bag, GuestPtr<CityScene> city)
    {
        const GuestPtr<BagSlot> slot = bag.field(&Bag::slots) + bag->cursor;
        const GuestPtr<GoodsRecord> record = globals::goodsAt(slot->group, slot->index);
        switch (record->kind)
        {
        case goods::kToPlaceD:
        case goods::kToPlaceC:
        case goods::kToPlaceB:
        case goods::kToPlace:
            bag->state = kPutAway;
            bag->slide = 120.0f;
            Sound_PlaySe(se::kTakeOut, 0, 0x3C, ps2f(0.0f), ps2f(0.0f));
            bag->setupSlot = static_cast<int32_t>(static_cast<uint32_t>(bag->cursor));
            break;
        case 0x15:
        {
            const uint32_t previous = bag->outfit;
            bag->outfit = record->value;
            Bag_RemoveSlot(bag, slot);
            Bag_AddItem(bag, previous == 0 ? 5 : 0xE5, previous == 0 ? 0 : static_cast<int>(previous) - 1, static_cast<int16_t>(globals::stageState()->stage),
                        city->monthCount, 0, 0xFF, 0);
            BagMenu_RefreshList(bag);
            break;
        }
        case 0x13:
        case 0x11:
            Stamina_Eat(city->stamina, record);
            Bag_RemoveSlot(bag, slot);
            BagMenu_RefreshList(bag);
            Sound_PlaySe(se::kEat, 0, 0x3C, ps2f(0.0f), ps2f(0.0f));
            break;
        default:
            break;
        }
    }

    namespace
    {
        // A text box of `columns` by `rows` with the style given, or 0 when the allocation fails.
        uint32_t makeTextBox(int columns, int rows, int style)
        {
            const uint32_t memory = sdk::operator_new(0x40u);
            return memory != 0u ? TextBox_Init(GuestPtr<TextBox>{memory}, columns, rows, style).address : 0u;
        }

        // A frame of the given style, place, size and depth, or 0 when the allocation fails.
        uint32_t makeFrame(int style, int x, int y, int width, int height, uint32_t depth)
        {
            const uint32_t memory = sdk::operator_new(0xC0u);
            return memory != 0u ? Frame_ctor(GuestPtr<Frame>{memory}, style, x, y, width, height, depth).address : 0u;
        }

        // The bag model's place slides between two points by t = time / 120: the place is (1 - t) * from + t * to (the products added
        // as the FPU's accumulator does), and the model's animation is set to that time.
        void slideBag(GuestPtr<Bag> bag, ps2f time, uint32_t from)
        {
            const GuestPtr<Vec4> start{from}, end{globals::kApplicantsEnd};
            const ps2f t = time / ps2f(120.0f);
            const ps2f rest = ps2f(1.0f) - t;
            Vec4 &place = bag->matrix[3];
            place.x = (rest * start->x) + (t * end->x);
            place.y = (rest * start->y) + (t * end->y);
            place.z = (rest * start->z) + (t * end->z);
        }
    }

    // One frame of the bag menu. The bag model's slide (slide) counts in 10s up to 120. Opening hides the HUD, slides the bag in
    // and builds the list menu (4, 10 or 20 items by the bag size), the text boxes and frames. Open, the list takes the pad (the
    // choice is cursor) and the item text follows; Cross uses a filled slot (mm_BagMenu_UseSelected), Square asks whether to throw
    // it away and Triangle shuts it all, gives the HUD back and leaves the mode. For something to place the bag slides away, the
    // city and the player go to their placing modes with the item's name as a notice (and its count from two on), and the bag
    // comes back when it is placed or given up (mm_BagMenu_FinishUse).
    void BagMenu_Update(GuestPtr<Bag> bag, GuestPtr<CityScene> city)
    {
        struct Locals
        {
            uint8_t gap_00[0x40];
            char text[0x40];           // +0x40 the selected item's name for the notice
        };
        static_assert(offsetof(Locals, text) == 0x40 && sizeof(Locals) == 0x80);
        port::GuestFrameOf<Locals> frame;
        const auto setState = [&](int32_t state) { bag->state = state; };
        const auto selected = [&]() { return bag.field(&Bag::slots) + bag->cursor; };
        const auto model = [&]() { return bag->model; };
        const auto hudBack = [&]() {
            city->hudVisible[1] = 1;
            city->hudVisible[2] = 1;
            city->applicants->enabled = 1;
        };
        switch (static_cast<uint32_t>(bag->state))
        {
        case kShut:
            bag->slide = 0.0f;
            setState(kSlidesIn);
            city->hudVisible[1] = 0;
            city->hudVisible[2] = 0;
            city->applicants->enabled = 0;
            Sound_PlaySe(se::kOpen, 0, 0x3C, 0.0f, 0.0f);
            break;
        case kSlidesIn:
        {
            bag->slide = bag->slide + ps2f(10.0f);
            slideBag(bag, bag->slide, globals::kBagShown);
            A3D_Animate(model(), 0, bag->slide);
            if (bag->slide < ps2f(120.0f))
                break;
            setState(kOpen);
            uint32_t list = sdk::operator_new(0x2A0u);
            if (list != 0u)
                list = ListMenu_ctor(GuestPtr<ListMenu>{list}, 6, 0x10, 0x127, 0x5A, 0x3C, 0xFF0000).address;
            bag->list = GuestPtr<ListMenu>{list};
            bag->list->canSelect = 0;
            bag->list->canCancel = 0;
            for (int i = 0; i < port::load<uint8_t>(globals::kBagSlotsBySize + bag->size); ++i)
                ListMenu_AddItems(bag->list, 0xC, 1, 0, -1, 0, -1);
            BagMenu_RefreshList(bag);
            bag->nameText = GuestPtr<TextBox>{makeTextBox(7, 8, -1)};
            TextBox_SetPos(bag->nameText, 0x8640, 0x7C20, 0xFF0000);
            bag->frames[0] = GuestPtr<Frame>{makeFrame(0x14, 0x1A4, 0x90, 0x18, 0xC, 0xFF0000u)};
            bag->frames[2] = GuestPtr<Frame>{makeFrame(0x15, 0x1A4, 0x9C, 0x18, 0xC, 0xFF0000u)};
            bag->frames[1] = GuestPtr<Frame>{makeFrame(0x17, 0x1A4, 0xA8, 0x18, 0xC, 0xFF0000u)};
            bag->labels[0] = GuestPtr<TextBox>{makeTextBox(4, 1, -1)};
            bag->labels[1] = GuestPtr<TextBox>{makeTextBox(4, 1, -1)};
            bag->labels[2] = GuestPtr<TextBox>{makeTextBox(4, 1, -1)};
            TextBox_SetPos(bag->labels[0], 0x8820, 0x8200, 0xFF0000);
            TextBox_SetPos(bag->labels[2], 0x8820, 0x82C0, 0xFF0000);
            TextBox_SetPos(bag->labels[1], 0x8820, 0x8380, 0xFF0000);
            TextBox_SetText(bag->labels[0], GuestPtr<char>{globals::kBagTextSetUp}, 0);
            TextBox_SetText(bag->labels[1], GuestPtr<char>{globals::kBagTextClose}, 0);
            TextBox_SetText(bag->labels[2], GuestPtr<char>{globals::kBagTextDiscard}, 0);
            break;
        }
        case kOpen:
            ListMenu_HandleInput(bag->list, bag.field(&Bag::cursor));
            BagMenu_UpdateItemText(bag);
            if ((Pad_Pressed(0) & pad::kCross) != 0)
            {
                if (selected()->group != 0)
                    BagMenu_UseSelected(bag, city);
            }
            else if ((Pad_Pressed(0) & pad::kSquare) != 0)
            {
                if (selected()->group != 0)
                {
                    setState(kThrowAway);
                    uint32_t question = sdk::operator_new(0x20u);
                    if (question != 0u)
                        question = MenuWin_ctor(GuestPtr<MenuWin>{question}).address;
                    bag->question = GuestPtr<MenuWin>{question};
                    MenuWin_Open(bag->question, 0, 2);
                    MenuWin_FillItems(bag->question, GuestPtr<char>{globals::kBagTextDiscard});
                    MenuWin_FillItems(bag->question, GuestPtr<char>{globals::kBagTextKeep});
                }
            }
            else if ((Pad_Pressed(0) & pad::kTriangle) != 0)
            {
                setState(kSlidesOut);
                bag->slide = 120.0f;
                lifetime::deleteWith(bag.field(&Bag::list).address,
                                     [](uint32_t list) { ListMenu_dtor(GuestPtr<ListMenu>{list}, 1); });
                lifetime::deleteVirtual(bag.field(&Bag::question).address, offsetof(Widget, vtable));
                lifetime::deleteTextBox(bag.field(&Bag::nameText).address);
                for (int i = 0; i < 3; ++i)
                    lifetime::deleteFrame((bag.field(&Bag::frames) + i).address);
                for (int i = 0; i < 3; ++i)
                    lifetime::deleteTextBox((bag.field(&Bag::labels) + i).address);
                Sound_PlaySe(se::kClose, 0, 0x3C, 0.0f, 0.0f);
            }
            break;
        case kSlidesOut:
            bag->slide = bag->slide - ps2f(10.0f);
            A3D_Animate(model(), 0, bag->slide);
            slideBag(bag, bag->slide, globals::kBagShown);
            if (bag->slide <= ps2f(0.0f))
            {
                setState(kShut);
                CityScene_PopMode(city);
                hudBack();
            }
            break;
        case kThrowAway:
        {
            const uint32_t question = bag->question.address;
            port::callGuest<void>(widgetMethod(question, &WidgetVtable::update), question);
            if (port::callGuest<int>(widgetMethod(question, &WidgetVtable::isIdle), question) == 0)
                break;
            const int32_t answer = bag->question->choice;
            setState(kOpen);
            lifetime::deleteVirtual(bag.field(&Bag::question).address, offsetof(Widget, vtable));
            if (answer == 0)
            {
                Sound_PlaySe(se::kThrowAway, 0, 0x3C, 0.0f, 0.0f);
                Bag_RemoveSlot(bag, selected());
                BagMenu_RefreshList(bag);
            }
            break;
        }
        case kPlacing:
        {
            const uint32_t buffer = frame.at(&Locals::text).address;
            frame->text[0] = 0;
            const GuestPtr<BagSlot> slot = selected();
            const uint32_t item = slot->group;
            if (item != 0)
            {
                const GuestPtr<GoodsRecord> record = globals::goodsAt(item, slot->index);
                sdk::strcpy(buffer, globals::goodsSectionC.get() + record->name);
                const uint32_t kind = record->kind;
                if (isToPlace(kind))
                {
                    const uint32_t count = static_cast<uint8_t>(selected()->count);
                    if (static_cast<int32_t>(count) >= 2)
                        sdk::sprintf(buffer + static_cast<uint32_t>(sdk::strlen(buffer)), globals::kBagTextCount, count);
                }
            }
            Notice_ShowText(city->notice, GuestPtr<char>{buffer});
            break;
        }
        case kPutAway:
            bag->slide = bag->slide - ps2f(10.0f);
            slideBag(bag, bag->slide, globals::kBagAway);
            A3D_Animate(model(), 0, bag->slide);
            if (bag->slide <= ps2f(0.0f))
            {
                city->hudVisible[1] = 1;
                CityScene_PushMode(city, city_mode::kPlaceGoods);
                Player_SetMode(city->player, player_mode::kPlaceGoods);
                setState(kPlacing);
            }
            break;
        case kComesBack:
            bag->slide = bag->slide + ps2f(10.0f);
            slideBag(bag, bag->slide, globals::kBagAway);
            A3D_Animate(model(), 0, bag->slide);
            if (bag->slide < ps2f(120.0f))
                break;
            Notice_Clear(city->notice);
            city->hudVisible[1] = 0;
            CityScene_PopMode(city);
            setState(kOpen);
            break;
        default:
            break;
        }
    }

    // ---- goods records (GOODS.BIN)

    // Loads DATA\BIN\GOODS.BIN whole; its first words are offsets (in words) of the sections, kept as pointers.
    void Goods_Load()
    {
        port::GuestLocal<GameFile> file;
        File_ctor(file, 0);
        globals::goodsData.set(static_cast<uint32_t>(File_LoadWhole(file, GuestPtr<char>{globals::kPathGoodsBin},
                                                                    GuestPtr<int32_t>{0u})));
        const auto word = [](uint32_t index) { return port::load<int32_t>(globals::goodsData.get() + 4u * index); };
        const auto section = [&](uint32_t index) { return globals::goodsData.get() + static_cast<uint32_t>(word(index)) * 4u; };
        globals::goodsSectionA.set(globals::goodsData.get() + static_cast<uint32_t>(word(0)) * 4u);
        globals::goodsSectionB.set(section(1));
        globals::goodsSectionC.set(section(2));
        globals::goodsSectionD.set(section(3));
        globals::goodsSectionE.set(section(4));
        globals::goodsTextCount.set(port::load<int32_t>(globals::goodsData.get() + static_cast<uint32_t>(word(5)) * 4u));
        globals::shoppingTexts.set(globals::goodsData.get() + static_cast<uint32_t>(word(5)) * 4u + 4u);
        File_dtor(file, -1);
    }

    // The goods' price: its price digits (signed) times ten to the power of its exponent.
    int Goods_GetPrice(int item)
    {
        const GuestPtr<GoodsRecord> record{static_cast<uint32_t>(item)};
        const uint64_t exponent = sdk::d_utod(record->priceExponent);
        const int scale = sdk::dptoli(sdk::pow(0x4024000000000000ull, exponent)); // 10.0
        return static_cast<int>(static_cast<uint32_t>(record->priceDigits) * static_cast<uint32_t>(scale));
    }

    // The goods record of a group: the offset (in and out) advances by four records times the group's perVariant for
    // the shop's family (modulo the group's variants), and by four per season when perVariant is two or more.
    int Goods_GetRecordOffset(int group, int family, int season, GuestPtr<int32_t> offset)
    {
        const GuestPtr<GoodsGroup> goods = globals::goodsGroup(static_cast<uint32_t>(group));
        const uint32_t variants = goods->variants, perVariant = goods->perVariant;
        const uint32_t variant = static_cast<uint32_t>(remainder(family, static_cast<int32_t>(variants)));
        *offset = static_cast<int32_t>(static_cast<uint32_t>(*offset) + perVariant * (variant * 4u));
        if (goods->perVariant >= 2)
            *offset = static_cast<int32_t>(static_cast<uint32_t>(*offset) + static_cast<uint32_t>(season) * 4u);
        return static_cast<int>(globals::goodsSectionB.get() + 0x88u * (static_cast<uint32_t>(*offset) + goods->first));
    }

    PORT_FN(Bag_ctor);
    PORT_FN(Bag_CreateGlobal);
    PORT_FN(Bag_LoadState);
    PORT_FN(Bag_SaveState);
    PORT_FN(Bag_AddItem);
    PORT_FN(Bag_AddMusicTrack);
    PORT_FN(Bag_Clear);
    PORT_FN(Bag_FindItem);
    PORT_FN(Bag_RemoveSlot);
    PORT_FN(BagMenu_GetSetupKind);
    PORT_FN(BagMenu_UpdateItemText);
    PORT_FN(BagMenu_Draw);
    PORT_FN(BagMenu_RefreshList);
    PORT_FN(BagMenu_FinishUse);
    PORT_FN(BagMenu_UseSelected);
    PORT_FN(BagMenu_Update);
    PORT_FN(Goods_Load);
    PORT_FN(Goods_GetPrice);
    PORT_FN(Goods_GetRecordOffset);
}
