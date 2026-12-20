// The pause menu: resume, save (with its memory card messages) and quit.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    namespace
    {
        // PauseMenu.state
        enum : int32_t
        {
            kStarts = 0,
            kSlidesIn = 1,
            kMainList = 2,
            kChecksCards = 3,
            kPicksSlot = 4,
            kFormats = 5,       // asks first
            kSaves = 6,
            kAsksOverwrite = 7,
            kAsksQuit = 8,
            kSlidesOut = 9,
            kCardMessage = 10,
            kFadesOut = 11,     // quitting
        };

        // PauseMenu.cardMessage
        enum : int32_t
        {
            kNoCards = 0,
            kAlreadyFormatted = 2,
            kSaveFailed = 3,
            kFormatFailed = 4,
            kCardGone = 5,      // the one in cardPort
            kSlot1Full = 6,
            kSlot2Full = 7,
            kBothFull = 8,
        };

        // The lists' choices: the main list's, a question's, and Triangle in any.
        enum : int32_t
        {
            kCancelled = -1,
            kResume = 0,
            kSave = 1,
            kQuit = 2,
            kYes = 0,
            kNo = 1,
        };
    }

    // The pause menu starts cleared, with the default save name from 0x1B73D0 (Shift-JIS).
    GuestPtr<PauseMenu> PauseMenu_ctor(GuestPtr<PauseMenu> pause)
    {
        sdk::memset(pause, 0, 20); // up to openTime
        pause->openTime = 0.0f;
        sdk::strcpy(pause.field(&PauseMenu::saveTitle).as<char>(), globals::kPauseSaveTitle);
        return pause;
    }

    // The pause menu: the window (node 0 of the shared window model, scaled by 4) slides from its closed to its
    // open position as the menu opens (openTime reaching 120), then the slot list while picking a slot
    // or else the main menu, then the message box.
    void PauseMenu_Draw(GuestPtr<PauseMenu> pause)
    {
        const GuestPtr<A3DObject> window = globals::menuWindowModel;
        const ps2f t = pause->openTime / ps2f(120.0f);
        const ps2f rest = ps2f(1.0f) - t;
        const GuestPtr<Vec4> open{globals::kPauseWindowOpen}, closed{globals::kPauseWindowClosed};
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(window, 0));
        matrix[3].x = rest * closed->x + t * open->x;
        matrix[3].y = rest * closed->y + t * open->y;
        matrix[3].z = rest * closed->z + t * open->z;
        matrix[3].w = 1.0f;
        matrix[2].z = 4.0f;
        matrix[1].y = 4.0f;
        matrix[0].x = 4.0f;
        port::enhance::markFrameList(port::enhance::Span::Backdrop); // enhancement (MMPC_WIDESCREEN): the window covers the screen
        A3DObject_DrawNode(window, 0);
        port::enhance::markFrameList(port::enhance::Span::Hud);
        if (pause->state == kPicksSlot && pause->slotMenu)
            ListMenu_Draw(pause->slotMenu);
        else if (pause->mainMenu)
            ListMenu_Draw(pause->mainMenu);
        if (pause->message)
            TextBox_Draw(pause->message);
    }

    // Shows a memory card message: the card manager and its slots are reset, the wait counter cleared, the main menu
    // emptied and the message box placed (moved left for the long "Memory card ... in slot 1/2 does not have enough space to
    // save").
    void PauseMenu_ShowCardMessage(GuestPtr<PauseMenu> pause, int message)
    {
        McManager_ResetState(pause->mc);
        McManager_ClearSlots(pause->mc);
        pause->waitFrames = 0;
        ListMenu_ClearItem(pause->mainMenu, -1);
        TextBox_SetPos(pause->message, screen::x(140), screen::y(80), -0x100000);
        TextBox_SetCharSize(pause->message, 0, screen::size(13), 0, screen::size(14));
        pause->cardMessage = message;
        const auto set = [&](GuestPtr<char> text) { TextBox_SetText(pause->message, text, 0); };
        const auto append = [&](GuestPtr<char> text) { TextBox_AppendText(pause->message, text, 0); };
        switch (message)
        {
        case kNoCards:
            set(globals::kPauseTextNoCard);
            break;
        case kAlreadyFormatted:
            set(globals::kPauseTextFormatted);
            break;
        case kSaveFailed:
            set(globals::kPauseTextSaveFailed); // "Failed to save."
            break;
        case kFormatFailed:
            set(globals::kPauseTextFormatFailed); // "Failed to format."
            break;
        case kCardGone:
            set(globals::kPauseTextNoCardAgain);
            append(pause->cardPort == 0 ? globals::kPauseTextDigit1 : globals::kPauseTextDigit2); // "1" or "2"
            append(globals::kPauseTextPeriod);                                                    // "."
            break;
        case kSlot1Full:
        case kSlot2Full:
        case kBothFull:
            TextBox_SetPos(pause->message, screen::x(100), screen::y(80), -0x100000);
            set(globals::kPauseTextCardInSlot);
            append(message == kSlot1Full ? globals::kPauseTextSlot1 : message == kSlot2Full ? globals::kPauseTextSlot2 : globals::kPauseTextPlural);
            append(globals::kPauseTextNoSpace); // "does not have enough space to save"
            break;
        default:
            break;
        }
        pause->state = kCardMessage;
    }

    // Waiting out a card message: after a pad press or 210 frames, or when the card status (mm_McManager_GetCardStatus)
    // shows that its reason is gone, the main menu comes back (Resume, Save, Quit, the cursor on Save).
    void PauseMenu_StateMain(GuestPtr<PauseMenu> pause)
    {
        pause->waitFrames = pause->waitFrames + 1;
        bool done = Pad_Pressed(0) != 0 || pause->waitFrames > 210;
        if (!done)
        {
            McManagerUpdate(pause->mc);
            const uint8_t card0 = McManager_GetCardStatus(pause->mc, 0), card1 = McManager_GetCardStatus(pause->mc, 1);
            switch (pause->cardMessage)
            {
            case kBothFull:
                done = card0 != card_status::kChecking && card1 != card_status::kChecking && (card0 != card_status::kFull || card1 != card_status::kFull);
                break;
            case kNoCards:
                done = card0 != card_status::kChecking && card1 != card_status::kChecking && (card0 != card_status::kNoCard || card1 != card_status::kNoCard);
                break;
            case kSlot2Full:
                done = card1 != card_status::kChecking && card1 != card_status::kFull;
                break;
            case kSlot1Full:
                done = card0 != card_status::kChecking && card0 != card_status::kFull;
                break;
            default:
                break;
            }
        }
        if (!done)
            return;
        TextBox_SetText(pause->message, globals::kPauseEmptyText, 0);
        ListMenu_ClearItem(pause->mainMenu, -1);
        ListMenu_Place(pause->mainMenu, 260, 60, 0xFF0000);
        ListMenu_SetItemText(pause->mainMenu, globals::kPauseTextResume, -1);
        ListMenu_SetItemText(pause->mainMenu, globals::kPauseTextSave, -1);
        ListMenu_SetItemText(pause->mainMenu, globals::kPauseTextQuit, -1);
        ListMenu_ScrollTo(pause->mainMenu, 1);
        McManager_ResetState(pause->mc);
        McManager_ClearSlots(pause->mc);
        pause->state = kMainList;
    }

    // Back to the pause menu's first page: the list cleared and its cursor put at (0x58, 0x31), the message text restored (0x1B73C0),
    // the Cross press consumed, the slot select state run once, the list scrolled to the item that was waiting (pendingChoice) or,
    // with none waiting, to the newest save (the slot select's result), and the 16 slot marks (one byte in each of slotTexts)
    // cleared.
    void PauseMenu_Reset(GuestPtr<PauseMenu> pause)
    {
        const auto list = [&] { return pause->slotMenu; };
        ListMenu_ClearItem(list(), -1);
        ListMenu_Place(list(), 88, 49, 0xFF0000);
        pause->itemsListed = 0;
        TextBox_SetText(pause->message, globals::kPauseEmptyText, 0);
        Pad_SwallowCross();
        const int newest = PauseMenu_StateSlotSelect(pause);
        const int32_t waiting = pause->pendingChoice;
        pause->pendingChoice = -1;
        ListMenu_ScrollTo(list(), waiting != -1 ? waiting : newest);
        for (uint32_t i = 0; i < 16u; ++i)
            pause->slotTexts[i].text[0] = 0;
    }

    // The overwrite question: when the card in the slot (cardPort) is gone the menu says so. No or Triangle gives the pad focus
    // back, resets the menu and goes back to the slots; Yes resets the manager, clears the list, shows the message box at its first
    // place, and saves.
    void PauseMenu_StateWait(GuestPtr<PauseMenu> pause)
    {
        port::GuestFrame<0x30> frame;
        const GuestPtr<int32_t> choiceAt = frame.local<int32_t>(0x2C);
        const GuestPtr<McManager> mc = pause->mc;
        McManagerUpdate(mc);
        if (McManager_GetCardStatus(pause->mc, pause->cardPort) == card_status::kNoCard)
        {
            PauseMenu_ShowCardMessage(pause, kCardGone);
            return;
        }
        if (ListMenu_HandleInput(pause->mainMenu, choiceAt) == 0)
            return;
        const int32_t choice = *choiceAt;
        const GuestPtr<TextBox> message = pause->message;
        if (choice == kNo || choice == kCancelled)
        {
            Pad_TakeFocus(1, 0x10);
            PauseMenu_Reset(pause);
            Pad_ReleaseFocus(1);
            TextBox_SetText(message, globals::kPauseEmptyText, 0);
            TextBox_SetPos(message, screen::x(160), screen::y(80), -0x100000);
            pause->state = kPicksSlot;
            return;
        }
        McManager_ResetState(pause->mc);
        pause->waitFrames = 0;
        pause->blink = 0;
        ListMenu_ClearItem(pause->mainMenu, -1);
        TextBox_SetPos(message, screen::x(160), screen::y(60), -0x100000);
        TextBox_SetCharSize(message, 0, screen::size(13), 0, screen::size(14));
        TextBox_SetText(message, globals::kPauseEmptyText, 0);
        TextBox_SetPos(message, screen::x(160), screen::y(80), -0x100000);
        pause->state = kSaves;
    }

    // The pause menu's save state, one step a frame on its step counter (waitFrames): 0 wait for the card manager to settle, 1 make the
    // slot's save folder (mm_SaveFile_PrepareDir), 2 queue the delete of its icon.sys, 3 wait for that, 4 write the city
    // (mm_CityScene_SaveStep, which answers 2 to give up), 5 write icon.sys with the save name (saveTitle), 6 wait for that, 7 step
    // back out of the folder (the ".." at 0x1B7688), 8 show the main menu again. Giving up (a result of 2) puts the
    // counter back to 0 and returns 1. In the steps before 8 the message alternates between the saving text and the do-not-remove
    // text every 16 frames (the blink counter).
    int PauseMenu_StateSave(GuestPtr<PauseMenu> pause, GuestPtr<CityScene> city)
    {
        const auto mc = [pause]() { return pause->mc; };
        const auto nextStep = [pause]() { pause->waitFrames = pause->waitFrames + 1; };
        // Steps 1 and 7: the folder is ready (1, on to the next step) or the attempt failed (2, start over and answer 1).
        const auto folderStep = [&](GuestPtr<char> name, int create) {
            const int result = SaveFile_PrepareDir(mc(), pause->cardPort, name, create);
            if (result == 2)
            {
                pause->waitFrames = 0;
                return true;
            }
            if (result == 1)
                nextStep();
            return false;
        };
        switch (static_cast<uint32_t>(pause->waitFrames))
        {
        case 0:
            if (McManagerUpdate(mc()) < 2)
                nextStep();
            break;
        case 1:
            if (folderStep(pause->saveSlot, 1))
                return 1;
            break;
        case 2:
            SaveFile_DeleteIconSys(mc(), pause->cardPort);
            nextStep();
            break;
        case 3:
        case 6:
            if (SaveFile_PollDone(mc()) != 0)
                nextStep();
            break;
        case 4:
        {
            const int result = CityScene_SaveStep(city, mc());
            if (result == 1)
                nextStep();
            else if (result == 2)
            {
                pause->waitFrames = 0;
                return 1;
            }
            break;
        }
        case 5:
            SaveFile_WriteIconSys(mc(), pause->cardPort, GuestPtr<SaveTitle>::of(pause->saveTitle), null);
            nextStep();
            break;
        case 7:
            if (folderStep(globals::kPauseTextDots, 0))
                return 1;
            break;
        case 8:
        {
            const GuestPtr<ListMenu> menu = pause->mainMenu;
            TextBox_SetText(pause->message, globals::kPauseEmptyText, 0);
            ListMenu_ClearItem(menu, -1);
            ListMenu_Place(menu, 260, 60, 0xFF0000);
            ListMenu_SetItemText(menu, globals::kPauseTextResume, -1);
            ListMenu_SetItemText(menu, globals::kPauseTextSave, -1);
            ListMenu_SetItemText(menu, globals::kPauseTextQuit, -1);
            McManager_ClearSlots(mc());
            pause->state = kMainList;
            break;
        }
        default:
            break;
        }
        if (pause->waitFrames == 8)
            return 0;
        const int32_t blink = pause->blink + 1;
        pause->blink = blink;
        if ((blink & 0xF) == 0)
            TextBox_SetText(pause->message,
                            GuestPtr<char>{(blink & 0x10) != 0 ? globals::kPauseTextSaving : globals::kPauseTextDoNotRemove}, 0);
        return 0;
    }

    // Formatting a card, a step machine on its step counter (waitFrames): 0 the question (as for overwriting), 1 look at the card's
    // status (it must still be unformatted), 2 wait for the card manager to settle, 3 format the card (mm_SaveFile_Format: 2
    // failed; 1 done, on to saving with the manager reset; 0 still running, and the "Formatting memory card" text alternates with
    // the do-not-remove text every 16 frames on the blink counter).
    void PauseMenu_StateFormat(GuestPtr<PauseMenu> pause)
    {
        port::GuestFrame<0x30> frame;
        const GuestPtr<int32_t> choiceAt = frame.local<int32_t>(0x2C);
        const auto mc = [pause]() { return pause->mc; };
        const auto menu = [pause]() { return pause->mainMenu; };
        const auto message = [pause]() { return pause->message; };
        const auto nextStep = [pause]() { pause->waitFrames = pause->waitFrames + 1; };
        switch (pause->waitFrames)
        {
        case 0:
        {
            McManagerUpdate(mc());
            if (McManager_GetCardStatus(mc(), pause->cardPort) == card_status::kNoCard)
            {
                PauseMenu_ShowCardMessage(pause, kCardGone);
                return;
            }
            if (ListMenu_HandleInput(menu(), choiceAt) == 0)
                return;
            const int32_t choice = *choiceAt;
            if (choice == kNo || choice == kCancelled)
            {
                Pad_TakeFocus(1, 0x10);
                PauseMenu_Reset(pause);
                Pad_ReleaseFocus(1);
                pause->state = kPicksSlot;
                return;
            }
            nextStep();
            return;
        }
        case 1:
            McManagerUpdate(mc());
            switch (McManager_GetCardStatus(mc(), pause->cardPort))
            {
            case card_status::kChecking:
                ListMenu_ClearItem(menu(), -1);
                TextBox_SetPos(message(), screen::x(160), screen::y(80), -0x100000);
                TextBox_SetCharSize(message(), 0, screen::size(13), 0, screen::size(14));
                TextBox_SetText(message(), globals::kPauseTextChecking, 0);
                return;
            case card_status::kUnformatted:
                SaveFile_ResetState(mc());
                ListMenu_ClearItem(menu(), -1);
                nextStep();
                return;
            case card_status::kNoCard:
                PauseMenu_ShowCardMessage(pause, kCardGone);
                return;
            default:
                PauseMenu_ShowCardMessage(pause, kAlreadyFormatted);
                return;
            }
        case 2:
            if (McManagerUpdate(mc()) < 2)
                nextStep();
            return;
        case 3:
        {
            const int result = SaveFile_Format(mc(), pause->cardPort);
            if (result == 2)
            {
                PauseMenu_ShowCardMessage(pause, kFormatFailed);
                return;
            }
            if (result == 1)
            {
                McManager_ResetState(mc());
                pause->waitFrames = 0;
                pause->blink = 0;
                ListMenu_ClearItem(menu(), -1);
                TextBox_SetPos(message(), screen::x(160), screen::y(60), -0x100000);
                TextBox_SetCharSize(message(), 0, screen::size(13), 0, screen::size(14));
                pause->state = kSaves;
                return;
            }
            if (result != 0)
                return;
            const int32_t blink = pause->blink + 1;
            pause->blink = blink;
            if ((blink & 0xF) != 0)
                return;
            TextBox_SetPos(message(), screen::x(160), screen::y(60), -0x100000);
            TextBox_SetText(message(),
                            GuestPtr<char>{(blink & 0x10) != 0 ? globals::kPauseTextFormatting : globals::kPauseTextDoNotRemove},
                            0);
            return;
        }
        default:
            return;
        }
    }

    // Picking a save slot: the two cards' statuses are read; while either is still being checked the "checking memory
    // card" text shows and nothing is listed. Otherwise the slot menu (slotMenu) lists the saves on the cards (their texts copied to
    // slotTexts, 0x92 bytes each; the count goes to savesListed, the newest save's index is the result) and, for a card that is unformatted
    // or has room, a "new save" line each; items left from a longer list are emptied. With nothing listed a card message says why.
    // Triangle goes back to the main menu; a new slot makes the save slot (saveSlot) and asks to format the card where it needs
    // it, else saves; an existing save is looked up (saveSlot, the card in cardPort) and shown with the overwrite question (the
    // choice kept in pendingChoice).
    int PauseMenu_StateSlotSelect(GuestPtr<PauseMenu> pause)
    {
        port::GuestFrame<0x110> frame;
        const GuestPtr<int32_t> cursorAt = frame.local<int32_t>(0x108);
        const GuestPtr<uint32_t> newestAt = frame.local<uint32_t>(0x10C);
        const GuestPtr<char> textAt = frame.local<char>(0x70);
        const auto mc = [pause]() { return pause->mc; };
        const auto slots = [pause]() { return pause->slotMenu; };
        const auto main = [pause]() { return pause->mainMenu; };
        const auto message = [pause]() { return pause->message; };
        *cursorAt = 0;
        int newest = 0, count = 0;
        const int first = McManager_GetCardStatus(mc(), 0);
        const int second = McManager_GetCardStatus(mc(), 1);
        if (first == card_status::kChecking || second == card_status::kChecking)
        {
            TextBox_SetPos(message(), screen::x(160), screen::y(80), -0x100000);
            TextBox_SetCharSize(message(), 0, screen::size(13), 0, screen::size(14));
            TextBox_SetText(message(), globals::kPauseTextChecking, 0);
            ListMenu_ClearItem(slots(), -1);
            return 0;
        }
        TextBox_SetText(message(), globals::kPauseEmptyText, 0);
        for (GuestPtr<PauseSlotText> slotText = pause.field(&PauseMenu::slotTexts);
             McManager_FormatSlotText(mc(), cursorAt, textAt, newestAt) != 0; ++slotText, ++count)
        {
            if (*newestAt != 0)
                newest = count;
            ListMenu_SetItemText(slots(), textAt, count);
            sdk::strcpy(slotText.as<char>(), textAt);
        }
        pause->savesListed = count;
        if ((first == card_status::kReady || first == card_status::kUnformatted) && McManager_PrepareNewSlot(mc(), 0))
            ListMenu_SetItemText(slots(), globals::kPauseTextNewSave, count++);
        if ((second == card_status::kReady || second == card_status::kUnformatted) && McManager_PrepareNewSlot(mc(), 1))
            ListMenu_SetItemText(slots(), globals::kPauseTextNewSaveAgain, count++);
        if (pause->itemsListed != 0)
            for (int stale = pause->itemsListed - 1; !(stale < count); --stale)
                ListMenu_ClearItem(slots(), stale);
        pause->itemsListed = count;
        if (pause->itemsListed == 0)
        {
            int reason;
            if (first == card_status::kNoCard && second == card_status::kNoCard)
                reason = kNoCards;
            else if (second == card_status::kNoCard)
                reason = kSlot1Full;
            else if (first == card_status::kNoCard)
                reason = kSlot2Full;
            else
                reason = kBothFull;
            PauseMenu_ShowCardMessage(pause, reason);
            return newest;
        }
        if (ListMenu_HandleInput(slots(), cursorAt) == 0)
            return newest;
        const int32_t choice = *cursorAt;
        if (choice == kCancelled)
        {
            ListMenu_ClearItem(main(), -1);
            ListMenu_Place(main(), 260, 60, 0xFF0000);
            ListMenu_SetItemText(main(), globals::kPauseTextResume, -1);
            ListMenu_SetItemText(main(), globals::kPauseTextSave, -1);
            ListMenu_SetItemText(main(), globals::kPauseTextQuit, -1);
            pause->state = kMainList;
            return newest;
        }
        const int32_t listed = pause->savesListed;
        if (!(choice < listed))
        {
            pause->cardPort = choice - listed;
            if (first != card_status::kReady && first != card_status::kUnformatted)
                pause->cardPort = 1;
            pause->saveSlot = McManager_PrepareNewSlot(mc(), pause->cardPort);
            if (McManager_IsCardUsable(mc(), pause->cardPort) != 0)
            {
                ListMenu_ClearItem(main(), -1);
                ListMenu_Place(main(), 280, 140, 0xFF0000);
                ListMenu_SetItemText(main(), globals::kPauseTextYes, -1);
                ListMenu_SetItemText(main(), globals::kPauseTextNo, -1);
                pause->waitFrames = 0;
                TextBox_SetText(message(), globals::kPauseTextSlotNeeds, 0);
                TextBox_AppendText(message(),
                                   GuestPtr<char>{pause->cardPort != 0 ? globals::kPauseTextDigit2 : globals::kPauseTextDigit1}, 0);
                TextBox_AppendText(message(), globals::kPauseTextNeedsFormat, 0);
                TextBox_SetPos(message(), screen::x(110), screen::y(60), -0x100000);
                TextBox_SetCharSize(message(), 0, screen::size(13), 0, screen::size(14));
                pause->blink = 0;
                pause->state = kFormats;
            }
            else
            {
                McManager_ResetState(mc());
                pause->waitFrames = 0;
                pause->blink = 0;
                ListMenu_ClearItem(main(), -1);
                TextBox_SetPos(message(), screen::x(160), screen::y(60), -0x100000);
                TextBox_SetCharSize(message(), 0, screen::size(13), 0, screen::size(14));
                pause->state = kSaves;
            }
        }
        else
        {
            pause->saveSlot = McManager_GetSaveFolder(mc(), choice, pause.field(&PauseMenu::cardPort));
            TextBox_SetPos(message(), screen::x(92), screen::y(50), -0x100000);
            TextBox_SetText(message(), GuestPtr<char>{(GuestPtr<PauseSlotText>::of(pause->slotTexts[0]) + choice).address}, 0);
            TextBox_AppendText(message(), globals::kPauseTextOverwrite, 0);
            ListMenu_ClearItem(main(), -1);
            ListMenu_ScrollTo(main(), 0);
            ListMenu_Place(main(), 280, 140, 0xFF0000);
            ListMenu_SetItemText(main(), globals::kPauseTextYes, -1);
            ListMenu_SetItemText(main(), globals::kPauseTextNo, -1);
            pause->pendingChoice = choice;
            pause->state = kAsksOverwrite;
        }
        return newest;
    }

    // One frame of the pause menu. The start makes its parts (the main list of three items, mainMenu, the slot list of sixteen
    // (slotMenu), the memory card manager (mc), the message box (message) and the save header (saveTitle)) and hides the city's HUD;
    // the window slides in (openTime up by 10 to 120) and the main list offers to resume, save or quit. Saving shows the "checking
    // memory card" text until the manager is idle, then the slots. Resuming slides out (openTime down by 10) and, with the manager
    // idle, frees the parts, shows the HUD again and pops the city mode. Quitting counts the city's fadeLevel up by 2 to 128 and then
    // does the same; the result is 1 then, else 0.
    int PauseMenu_Update(GuestPtr<PauseMenu> pause, GuestPtr<CityScene> city)
    {
        struct Locals
        {
            uint8_t gap_00[0x48];
            int32_t mainChoice;        // +0x48 the main list's choice
            int32_t closeChoice;       // +0x4C the closing question's
        };
        static_assert(offsetof(Locals, mainChoice) == 0x48 && offsetof(Locals, closeChoice) == 0x4C && sizeof(Locals) == 0x50);
        port::GuestFrameOf<Locals> frame;
        const auto mc = [pause]() { return pause->mc; };
        const auto main = [pause]() { return pause->mainMenu; };
        const auto slots = [pause]() { return pause->slotMenu; };
        const auto message = [pause]() { return pause->message; };
        const auto applicantsEnabled = [city](uint8_t value) { city->applicants->enabled = value; };
        const auto mainItems = [&]() {
            ListMenu_ClearItem(main(), -1);
            ListMenu_Place(main(), 260, 60, 0xFF0000);
            ListMenu_SetItemText(main(), globals::kPauseTextResume, -1);
            ListMenu_SetItemText(main(), globals::kPauseTextSave, -1);
            ListMenu_SetItemText(main(), globals::kPauseTextQuit, -1);
        };
        // Frees the four parts, shows the HUD again and pops the city's mode (sliding out also puts the state back to the start;
        // quitting leaves it).
        const auto close = [&](bool resetState) {
            if (main())
            {
                ListMenu_dtor(main(), 1);
                pause->mainMenu = null;
            }
            if (slots())
            {
                ListMenu_dtor(slots(), 1);
                pause->slotMenu = null;
            }
            if (mc())
            {
                McManager_dtor(mc(), 1);
                pause->mc = null;
            }
            if (message())
            {
                TextBox_dtor(message(), 1);
                pause->message = null;
            }
            city->hudVisible[1] = 1;
            city->hudVisible[2] = 1;
            applicantsEnabled(1);
            if (resetState)
                pause->state = kStarts;
            CityScene_PopMode(city);
        };
        switch (static_cast<uint32_t>(pause->state))
        {
        case kStarts:
        {
            pause->mainMenu = lifetime::create(ListMenu_ctor, 3, 16, 250, 240, 60, 0xFF0000);
            for (int i = 0; i < 3; ++i)
                ListMenu_AddItems(main(), 10, 1, 1, -1, 0, -1);
            pause->slotMenu = lifetime::create(ListMenu_ctor, 3, 44, 540, 420, 60, 0xFF0000);
            for (int i = 0; i < 16; ++i)
                ListMenu_AddItems(slots(), 19, 3, 0, -1, 0, -1);
            pause->mc = lifetime::create(McManager_ctor);
            McManager_ClearSlots(mc());
            pause->message = lifetime::newTextBox(20, 5, -1);
            city->hudVisible[1] = 0;
            city->hudVisible[2] = 0;
            applicantsEnabled(0);
            McManager_BuildSaveTitle(mc(), city, GuestPtr<SaveTitle>::of(pause->saveTitle));
            pause->state = kSlidesIn;
            pause->openTime = 0.0f;
            Sound_PlaySe(se::kOpen, 0, kOwnPitch, 0.0f, 0.0f);
            return 0;
        }
        case kSlidesIn:
        {
            McManagerUpdate(mc());
            const ps2f time = ps2f(static_cast<float>(pause->openTime)) + ps2f(10.0f);
            pause->openTime = static_cast<float>(time);
            if (time < ps2f(120.0f))
                return 0;
            mainItems();
            applicantsEnabled(0);
            pause->state = kMainList;
            return 0;
        }
        case kMainList:
        {
            McManagerUpdate(mc());
            if (ListMenu_HandleInput(main(), frame.at(&Locals::mainChoice)) == 0)
                return 0;
            const int32_t choice = frame->mainChoice;
            if (choice == kQuit)
            {
                TextBox_SetPos(message(), screen::x(100), screen::y(60), -0x100000);
                TextBox_SetCharSize(message(), 0, screen::size(13), 0, screen::size(14));
                TextBox_SetText(message(), globals::kPauseTextQuitSure, 0);
                ListMenu_ClearItem(main(), -1);
                ListMenu_Place(main(), 280, 80, 0xFF0000);
                ListMenu_SetItemText(main(), globals::kPauseTextYes, -1);
                ListMenu_SetItemText(main(), globals::kPauseTextNo, -1);
                ListMenu_ScrollTo(main(), 1);
                pause->state = kAsksQuit;
            }
            else if (choice == kSave)
                pause->state = kChecksCards;
            else if (choice == kResume || choice == kCancelled)
            {
                ListMenu_ClearItem(main(), -1);
                pause->state = kSlidesOut;
                pause->openTime = 120.0f;
                Sound_PlaySe(se::kClose, 0, kOwnPitch, 0.0f, 0.0f);
            }
            return 0;
        }
        case kChecksCards:
            ListMenu_ClearItem(main(), -1);
            TextBox_SetText(message(), globals::kPauseTextChecking, 0);
            TextBox_SetPos(message(), screen::x(160), screen::y(80), -0x100000);
            TextBox_SetCharSize(message(), 0, screen::size(13), 0, screen::size(14));
            if (McManagerUpdate(mc()) == 0)
            {
                pause->state = kPicksSlot;
                PauseMenu_Reset(pause);
            }
            pause->pendingChoice = -1;
            return 0;
        case kPicksSlot:
            McManagerUpdate(mc());
            PauseMenu_StateSlotSelect(pause);
            return 0;
        case kFormats:
            PauseMenu_StateFormat(pause);
            return 0;
        case kSaves:
            if (PauseMenu_StateSave(pause, city) != 0)
                PauseMenu_ShowCardMessage(pause, kSaveFailed);
            return 0;
        case kAsksOverwrite:
            PauseMenu_StateWait(pause);
            return 0;
        case kAsksQuit:
        {
            if (ListMenu_HandleInput(main(), frame.at(&Locals::closeChoice)) != 0)
            {
                if (frame->closeChoice == kYes)
                {
                    city->fadeOverAll = 1;
                    pause->state = kFadesOut;
                    Bgm_FadeOut(32);
                    TextBox_SetText(message(), globals::kPauseEmptyText, 0);
                    ListMenu_ClearItem(main(), -1);
                }
                else
                {
                    ListMenu_ScrollTo(main(), 0);
                    TextBox_SetText(message(), globals::kPauseEmptyText, 0);
                    mainItems();
                    pause->state = kMainList;
                }
            }
            McManagerUpdate(mc());
            return 0;
        }
        case kSlidesOut:
        {
            const ps2f time = ps2f(static_cast<float>(pause->openTime)) - ps2f(10.0f);
            pause->openTime = static_cast<float>(time);
            const int busy = McManagerUpdate(mc());
            if (!(time <= ps2f(0.0f)))
                return 0;
            if (busy == 2)
            {
                pause->openTime = 0.0f;
                return 0;
            }
            close(true);
            return 0;
        }
        case kCardMessage:
            PauseMenu_StateMain(pause);
            return 0;
        case kFadesOut:
        {
            const int busy = McManagerUpdate(mc());
            city->fadeLevel = city->fadeLevel + 2;
            bool done = false;
            if (!(city->fadeLevel < 129))
            {
                city->fadeLevel = 0x80;
                done = busy < 2;
            }
            if (!done)
                return 0;
            city->fadeLevel = 0;
            city->fadeOverAll = 0;
            close(false);
            return 1;
        }
        default:
            return 0;
        }
    }

    // The two list menus (mainMenu, slotMenu), the save manager (mc) and the text box (message).
    GuestPtr<PauseMenu> PauseMenu_dtor(GuestPtr<PauseMenu> pause, int16_t deleteFlag)
    {
        if (pause)
        {
            lifetime::destroy(pause->mainMenu, ListMenu_dtor);
            lifetime::destroy(pause->slotMenu, ListMenu_dtor);
            lifetime::destroy(pause->mc, McManager_dtor);
            lifetime::destroy(pause->message);
            if (0 < deleteFlag)
                sdk::operator_delete(pause);
        }
        return pause;
    }

    PORT_FN(PauseMenu_ctor);
    PORT_FN(PauseMenu_Draw);
    PORT_FN(PauseMenu_ShowCardMessage);
    PORT_FN(PauseMenu_StateMain);
    PORT_FN(PauseMenu_Reset);
    PORT_FN(PauseMenu_StateWait);
    PORT_FN(PauseMenu_StateSave);
    PORT_FN(PauseMenu_StateFormat);
    PORT_FN(PauseMenu_StateSlotSelect);
    PORT_FN(PauseMenu_Update);
    PORT_FN(PauseMenu_dtor);
}
