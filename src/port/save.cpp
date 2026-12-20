// Saving and loading: the open save file of the memory card manager, and the subsystems that read their
// state from it.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    namespace
    {
        constexpr int kIconBytes = 0x13968; // DATA\STATIC.ICO, the save's icon
    }

    // ---- the open save file

    namespace
    {
        GuestPtr<void> queueOf(GuestPtr<McManager> mc) { return mc->queue; }
    }

    int SaveFile_GetResult(GuestPtr<McManager> mc, int request) { return McQueue_GetResult(queueOf(mc), request); }

    int SaveFile_IsDone(GuestPtr<McManager> mc, int request) { return McQueue_IsDone(queueOf(mc), request); }

    int SaveFile_Close(GuestPtr<McManager> mc) { return McQueue_Close(queueOf(mc), mc->fd, null); }

    int SaveFile_Read(GuestPtr<McManager> mc, GuestPtr<void> buffer, int size)
    {
        return McQueue_Read(queueOf(mc), mc->fd, buffer, size, null);
    }

    // Opens the current save file (its card port and name are kept at 0x1BDB94/0x1BDB98) with `mode`; the
    // descriptor arrives in mc->fd.
    int SaveFile_Open(GuestPtr<McManager> mc, int mode)
    {
        return McQueue_Open(queueOf(mc), globals::saveFilePort, globals::saveFileName, mode,
                            GuestPtr<int32_t>::of(mc->fd));
    }

    // Writes a block to the open save file (a queued request without a result word).
    int SaveFile_Write(GuestPtr<McManager> mc, GuestPtr<void> buffer, int size)
    {
        return McQueue_Write(mc->queue, mc->fd, buffer, size, null);
    }

    int SaveFile_PollDone(GuestPtr<McManager> mc) { return McQueue_IsDone(mc->queue, mc->request); }

    void SaveFile_ResetState(GuestPtr<McManager> mc) { mc->state = 0; }

    // Deletes icon.sys from the directory; both card types are to be checked again (-1).
    void SaveFile_DeleteIconSys(GuestPtr<McManager> mc, int dir)
    {
        mc->request = McQueue_Delete(mc->queue, dir, globals::kIconSysName);
        globals::cardTypeChecked[0] = -1;
        globals::cardTypeChecked[1] = -1;
    }

    // Formatting in two steps: state 0 queues it (returning 0), state 1 polls: 0 while busy, then 1 for success or 2
    // when the result word (0x1BDBA8) is set.
    int SaveFile_Format(GuestPtr<McManager> mc, int port)
    {
        if (mc->state == 0)
        {
            mc->request = McQueue_Format(mc->queue, port,
                                         globals::formatResult.ptr());
            ++mc->state;
            return 0;
        }
        if (mc->state != 1 || McQueue_IsDone(mc->queue, mc->request) == 0)
            return 0;
        mc->state = 0;
        return globals::formatResult != 0 ? 2 : 1;
    }

    // Gets the save directory of card `port` ready, a step per call (the state is mc->state): ask for the card's type (2 is a PS2
    // card), change into the directory `name`, and when it is missing and `allowCreate` is set make it, change into it and write
    // the save's icon file (DATA\STATIC.ICO, 0x13968 bytes) into it. Returns 1 when done, 0 while working and 2 when the card
    // is not a PS2 card or the directory is missing and may not be made.
    int SaveFile_PrepareDir(GuestPtr<McManager> mc, int portNumber, GuestPtr<char> name, int allowCreate)
    {
        globals::saveFilePort = portNumber;
        globals::saveFileName = name;
        const GuestPtr<void> queue = mc->queue;
        const GuestPtr<int32_t> result = GuestPtr<int32_t>::of(mc->result);
        const auto advance = [&] { mc->state = mc->state + 1; };
        const auto isDone = [&] { return McQueue_IsDone(queue, mc->request) != 0; };
        switch (mc->state)
        {
        case 0:
        case 5:
            mc->request = McQueue_GetInfo(queue, portNumber, globals::cardType + portNumber, globals::cardFree + portNumber,
                                          globals::cardFormatted + portNumber, null);
            advance();
            break;
        case 1:
        case 6:
            if (isDone())
                advance();
            break;
        case 2:
            if (globals::cardType[portNumber] != 2)
            {
                mc->state = 0;
                return 2;
            }
            advance();
            break;
        case 3:
            mc->request = McQueue_Chdir(queue, portNumber, name, null, result);
            advance();
            break;
        case 4:
            if (isDone())
            {
                if (*result == 0)
                    mc->state = 0;
                else
                {
                    if (allowCreate == 0)
                    {
                        mc->state = 0;
                        return 2;
                    }
                    advance();
                }
            }
            break;
        case 7:
            if (globals::cardType[0] != globals::cardTypeChecked[0])
                globals::cardTypeChecked[0] = -1;
            if (globals::cardType[1] != globals::cardTypeChecked[1])
                globals::cardTypeChecked[1] = -1;
            if (globals::cardType[portNumber] != 2)
            {
                mc->state = 0;
                return 2;
            }
            mc->request = McQueue_Mkdir(queue, portNumber, name);
            mc->request = McQueue_Chdir(queue, portNumber, name, null, result);
            advance();
            break;
        case 8:
            if (isDone())
            {
                if (*result != 0)
                {
                    mc->state = 0;
                    return 2;
                }
                advance();
            }
            break;
        case 9:
            mc->iconBuffer = sdk::malloc(kIconBytes);
            mc->request = File_Open(mc->file, globals::kPathStaticIco);
            mc->request = File_Read(mc->file, mc->iconBuffer, 1, kIconBytes, 0);
            advance();
            break;
        case 10:
            if (FileQueue_IsDone(mc->file, mc->request) != 0)
                advance();
            break;
        case 11:
            mc->request = McQueue_Open(queue, portNumber, globals::kStaticIcoName, 0x202,
                                       GuestPtr<int32_t>::of(mc->fd));
            advance();
            [[fallthrough]];
        case 12:
            if (isDone())
                advance();
            break;
        case 13:
            mc->request = McQueue_Write(queue, mc->fd, mc->iconBuffer, kIconBytes, null);
            mc->request = McQueue_Close(queue, mc->fd, null);
            advance();
            break;
        case 14:
            if (isDone())
                advance();
            break;
        case 15:
            mc->request = File_Close(mc->file);
            advance();
            break;
        case 16:
            if (FileQueue_IsDone(mc->file, mc->request) != 0)
            {
                if (mc->iconBuffer)
                {
                    sdk::free(mc->iconBuffer);
                    mc->iconBuffer = null;
                }
                mc->state = 0;
            }
            break;
        default:
            break;
        }
        return mc->state != 0 ? 0 : 1;
    }

    // Starts writing the icon and the save description file (mm_McSave_WriteIconSys on the manager's queue with the three arguments
    // given): the request is kept in request and the two state words at 0x1BDB78 and 0x1BDB7C go back to -1.
    void SaveFile_WriteIconSys(GuestPtr<McManager> mc, int port, GuestPtr<void> title, GuestPtr<int32_t> result)
    {
        mc->request = McSave_WriteIconSys(mc->queue, port, title, result);
        globals::cardTypeChecked[0] = -1;
        globals::cardTypeChecked[1] = -1;
    }

    // ---- the memory card manager

    // Creates the request queue (1 byte) and the save file object (async 0), sets the slot tables up and clears the scan
    // state and the card type, free space and formatted flag of both ports.
    GuestPtr<McManager> McManager_ctor(GuestPtr<McManager> mc)
    {
        const GuestPtr<void> queue = sdk::operator_new(1u);
        mc->queue = queue ? McQueue_ctor(queue) : queue;
        mc->file = lifetime::create(File_ctor, 0);
        McManager_InitSlots();
        mc->scanState = 0;
        // Card type, free space and formatted flag of port 0, then of port 1.
        for (int i = 0; i < 2; ++i)
        {
            globals::cardType[i] = 0;
            globals::cardFree[i] = 0;
            globals::cardFormatted[i] = 0;
        }
        return mc;
    }

    void McManager_ResetState(GuestPtr<McManager> mc) { mc->state = 0; }

    // Whether any of the 16 save slots holds a save (a positive size and a name).
    int McManager_HasAnySave()
    {
        for (uint32_t i = 0; i < 16; ++i)
            if (globals::saveSlotUsed(i))
                return 1;
        return 0;
    }

    // The directory entry of the index-th save found over both cards (8 slots per card), and that save's card.
    GuestPtr<CardDirEntry> McManager_GetSaveEntry(GuestPtr<McManager>, int index, GuestPtr<int32_t> card)
    {
        int found = 0;
        for (int slot = 0; slot < 16; ++slot)
        {
            const uint32_t s = slot;
            if (!globals::saveSlotUsed(s))
                continue;
            if (found == index)
            {
                *card = slot / 8;
                return globals::saveSlotEntry(s);
            }
            ++found;
        }
        return null;
    }

    // The save's title for the memory card browser: the prefix, then the city name in full-width characters
    // (anything outside ASCII 0x20..0x7D as a stand-in) or a default when it has none; cut at 0x3C bytes,
    // followed by the months played, approval, population and stage as little-endian bytes.
    void McManager_BuildSaveTitle(GuestPtr<McManager>, GuestPtr<CityScene> city, GuestPtr<SaveTitle> title)
    {
        const GuestPtr<char> out = title.as<char>(), cityName = globals::stageName(0);
        sdk::strcpy(out, globals::kSaveTitlePrefix);
        if (*cityName == 0)
            sdk::strcat(out, globals::kSaveTitleDefault);
        else
        {
            GuestPtr<char> dst = out + sdk::strlen(out);
            for (GuestPtr<char> src = cityName; *src != 0; ++src, dst = dst + 2)
            {
                const char c = *src;
                const GuestPtr<uint16_t> glyph = c < 32 || c >= 126 ? globals::kFullWidthUnknown : globals::kFullWidthAscii + (c - 0x20);
                sdk::memcpy(dst, glyph, 2);
            }
            *dst = 0;
        }
        const auto putShort = [](uint8_t (&bytes)[2], int32_t value) {
            bytes[0] = static_cast<uint8_t>(value);
            bytes[1] = static_cast<uint8_t>(value / 256);
        };
        title->end = 0;
        putShort(title->months, city->monthCount);
        title->approval = static_cast<int8_t>(city->approval);
        putShort(title->population, city->map->population);
        putShort(title->stage, globals::stageState->stage);
    }

    // The directory entry of the save named `name` on a card (slots 0-7 for card 0, 8-15 for card 1), or 0.
    GuestPtr<CardDirEntry> McManager_FindSave(GuestPtr<McManager>, GuestPtr<char> name, int card)
    {
        const uint32_t first = card != 0 ? 8u : 0u, end = card != 0 ? 16u : 8u;
        for (uint32_t slot = first; slot < end; ++slot)
        {
            const GuestPtr<CardDirEntry> entry = globals::saveSlotEntry(slot);
            if (globals::saveSlotUsed(slot) && sdk::strcmp(GuestPtr<char>::of(entry->name[0]), name) == 0)
                return entry;
        }
        return null;
    }

    // The card's status for the menus: being checked while its type changed since the last check or the last result names a new
    // card, no card when there is no PS2 memory card in the slot, full with fewer than 0x3EE units free.
    uint8_t McManager_GetCardStatus(GuestPtr<McManager>, int card)
    {
        const int32_t type = globals::cardType[card];
        if (type != globals::cardTypeChecked[card])
            return card_status::kChecking;
        const int32_t result = globals::cardResult[card];
        if (result == -1 || result == -2)
            return card_status::kChecking;
        if (type != 2)
            return card_status::kNoCard;
        if (globals::cardFormatted[card] == 0)
            return card_status::kUnformatted;
        return globals::cardFree[card] < 1006 ? card_status::kFull : card_status::kReady;
    }

    // Forgets both cards and every save slot.
    void McManager_InitSlots()
    {
        for (uint32_t i = 0; i < 2; ++i)
        {
            globals::cardTypeChecked[i] = -1;
            globals::cardResult[i] = -4;
        }
        for (uint32_t slot = 0; slot < 16; ++slot)
        {
            *globals::saveSlotFound(slot) = -4;
            globals::saveSlotTitle(slot)->text[0] = '\0';
        }
    }

    void McManager_ClearSlots(GuestPtr<McManager> mc)
    {
        McManager_InitSlots();
        mc->scanState = 0;
        for (uint32_t i = 0; i < 2; ++i)
        {
            globals::cardType[i] = 0;
            globals::cardFree[i] = 0;
            globals::cardFormatted[i] = 0;
        }
    }

    // The save slot number `index` among those with entries and a title (16 slots, 8 per card): its folder name,
    // and its card.
    GuestPtr<char> McManager_GetSaveFolder(GuestPtr<McManager>, int index, GuestPtr<int32_t> card)
    {
        int found = 0;
        for (int i = 0; i < 16; ++i)
        {
            if (!globals::saveSlotUsed(i))
                continue;
            if (found != index)
            {
                ++found;
                continue;
            }
            *card = i / 8;
            return globals::saveSlotFolder(i);
        }
        return null;
    }

    // A card is usable when it is a PS2 memory card (type 2) and its word at kCardFormatted is 0.
    int McManager_IsCardUsable(GuestPtr<McManager>, int card)
    {
        if (globals::cardType[card] != 2)
            return 0;
        return globals::cardFormatted[card] != 0 ? 0 : 1;
    }

    namespace
    {
        // The padded number text uses the Shift-JIS full-width digits; the leading full-width zeros (0x82 0x4F) are meant to
        // become full-width spaces (0x81 0x40), at most `pairs` of them. The original compares the signed byte with +0x82, which
        // it can never equal, so the loop stops at once and the zeros stay; the port keeps the comparison as it is.
        void blankLeadingZeros(GuestPtr<char> text, int pairs)
        {
            for (int i = 0; i < pairs; ++i)
            {
                const GuestPtr<int8_t> digit = text.as<int8_t>() + 2 * i;
                if (static_cast<int32_t>(digit[0]) != 0x82 || digit[1] != 0x4F)
                    break;
                digit.as<uint8_t>()[0] = 0x81;
                digit.as<uint8_t>()[1] = 0x40;
            }
        }

        // The title's numbers as the original reads them back: the high byte signed, and for the stage the low byte too.
        int32_t titleStage(GuestPtr<SaveTitle> title)
        {
            return static_cast<int32_t>(static_cast<int8_t>(title->stage[0])) + (static_cast<int32_t>(static_cast<int8_t>(title->stage[1])) << 8);
        }

        int32_t titlePopulation(GuestPtr<SaveTitle> title)
        {
            return static_cast<int32_t>(title->population[0]) + (static_cast<int32_t>(static_cast<int8_t>(title->population[1])) << 8);
        }
    }

    namespace
    {
        // Appends the city's name from a title to `out`: the full-width characters past the title's prefix mapped back to ASCII by
        // their place in the full-width table.
        void appendCityName(GuestPtr<char> out, GuestPtr<SaveTitle> title)
        {
            GuestPtr<char> dst = out + sdk::strlen(out);
            const GuestPtr<char> name = title.as<char>() + sdk::strlen(globals::kSaveTitlePrefix);
            for (GuestPtr<uint16_t> src = name.as<uint16_t>(); *src.as<char>() != 0; ++src)
            {
                int code = 0;
                for (GuestPtr<uint16_t> table = globals::kFullWidthAscii; *table.as<char>() != 0 && *src != *table; ++table)
                    ++code;
                *dst = static_cast<char>(code + 0x20);
                ++dst;
            }
            *dst = 0;
        }
    }

    // Appends the line for save slot `slot` (none when its title is empty) to `out`: a header, the stage (shown from 1
    // and wrapped at 100) in two digits, the city's name (the full-width characters past the title's prefix mapped back
    // to ASCII by their place in the full-width table), the population (mod 10000) in four digits, the approval rate in
    // three (with its sign) and, with `marked`, a trailing mark.
    void McManager_FormatSlotLine(GuestPtr<McManager>, int slot, GuestPtr<char> out, int marked)
    {
        port::GuestFrame<0x70> frame;
        const GuestPtr<char> number = frame.local<char>(0x60);
        const GuestPtr<SaveTitle> title = globals::saveSlotTitle(slot);
        if (title->text[0] == 0)
            return;
        const auto append = [&](GuestPtr<char> format) {
            sdk::sprintf(out + sdk::strlen(out), format, number);
        };
        sdk::strcat(out, globals::kSlotLineStage);
        Text_FormatPadded(number, remainder(titleStage(title) + 1, 100), 2);
        blankLeadingZeros(number, 1);
        append(globals::kSlotLineName);
        appendCityName(out, title);
        append(globals::kSlotLinePopulation);
        Text_FormatPadded(number, remainder(titlePopulation(title), 10000), 4);
        blankLeadingZeros(number, 3);
        append(globals::kSlotLineApproval);
        const int32_t approval = title->approval;
        if (approval < 0)
        {
            const int32_t magnitude = -approval;
            Text_FormatPadded(number, magnitude, 3);
            blankLeadingZeros(number, 2);
            number[magnitude < 10 ? 1 : 0] = '-';
        }
        else
        {
            Text_FormatPadded(number, approval, 3);
            blankLeadingZeros(number, 2);
        }
        append(globals::kSlotLinePercent);
        if (marked != 0)
            sdk::strcat(out, globals::kSlotLineNewest);
    }

    // Makes the folder name for a new save in slot `card` (the slots' folder names): the game's id string (pointer at
    // 0x1BD9A0) followed by eight digits of the console clock in seconds (the day of the month and the month taken in
    // 31-day units), or of the timer mix when the clock cannot be read. The original then compares the name with the other
    // slots' of the same card group and returns without doing anything about a match, so the port leaves that out.
    void McManager_NewSaveName(GuestPtr<McManager>, uint32_t card)
    {
        port::GuestFrame<0x70> frame;
        const GuestPtr<uint8_t> clock = frame.local<uint8_t>(0x68);
        uint32_t value;
        if (sdk::sceCdReadClock(clock) == 0)
            value = Random_TimerMix();
        else
        {
            const auto decimal = [&](int at) {
                const uint32_t bcd = clock[at];
                return (bcd & 0xFu) + (bcd >> 4) * 10u;
            };
            value = decimal(6) * 0x28DE80u + decimal(5) * 0x15180u + decimal(3) * 0xE10u + decimal(2) * 0x3Cu + decimal(1);
        }
        const GuestPtr<char> name = globals::saveSlotFolder(card & 0xFFu), prefix = globals::saveFolderPrefix;
        sdk::strcpy(name, prefix);
        const GuestPtr<char> digits = name + sdk::strlen(prefix);
        for (int digit = 7; digit >= 0; --digit)
        {
            digits[digit] = static_cast<char>('0' + value % 10u);
            value /= 10u;
        }
        digits[8] = 0;
    }

    namespace
    {
        int32_t titleMonths(GuestPtr<SaveTitle> title)
        {
            return static_cast<int32_t>(title->months[0]) + (static_cast<int32_t>(static_cast<int8_t>(title->months[1])) << 8);
        }
    }

    // The text of the `index`th used save slot, for the load screen's description: a header, the stage, the month and year
    // (from the months played), the city's name, the population and the approval rate, with their separators. Empty `out`
    // when there is no such slot. The titles are the ones McManager_FormatSlotLine reads.
    void McManager_FormatSaveInfo(GuestPtr<McManager>, int index, GuestPtr<char> out)
    {
        port::GuestFrame<0x60> frame;
        const GuestPtr<char> number = frame.local<char>(0x50);
        int found = -1;
        int used = 0;
        for (int slot = 0; slot < 16; ++slot)
        {
            if (globals::saveSlotUsed(slot))
            {
                if (used == index)
                {
                    found = slot;
                    break;
                }
                ++used;
            }
        }
        if (found == -1)
        {
            *out = 0;
            return;
        }
        const GuestPtr<SaveTitle> title = globals::saveSlotTitle(found);
        const auto append = [&](GuestPtr<char> format) {
            sdk::sprintf(out + sdk::strlen(out), format, number);
        };
        sdk::strcpy(out, globals::kSaveInfoStage);
        Text_FormatPadded(number, remainder(titleStage(title) + 1, 100), 2);
        blankLeadingZeros(number, 1);
        sdk::strcat(out, number);
        sdk::strcat(out, globals::kSaveInfoIndent);
        const int32_t months = titleMonths(title);
        Text_FormatPadded(number, remainder(months, 12) + 1, 2);
        blankLeadingZeros(number, 1);
        append(globals::kSaveInfoMonth);
        Text_FormatPadded(number, remainder(divide(months, 12), 1000) + 1, 3);
        blankLeadingZeros(number, 2);
        append(globals::kSaveInfoYear);
        appendCityName(out, title);
        sdk::strcat(out, globals::kSaveInfoPopulation);
        Text_FormatPadded(number, remainder(titlePopulation(title), 10000), 4);
        blankLeadingZeros(number, 3);
        sdk::strcat(out, number);
        sdk::strcat(out, globals::kSaveInfoApproval);
        const int32_t approval = title->approval;
        if (approval < 0)
        {
            const int32_t magnitude = -approval;
            Text_FormatPadded(number, magnitude, 3);
            blankLeadingZeros(number, 2);
            number[magnitude < 10 ? 1 : 0] = '-';
        }
        else
        {
            Text_FormatPadded(number, approval, 3);
            blankLeadingZeros(number, 2);
        }
        sdk::strcat(out, number);
        sdk::strcat(out, globals::kSaveInfoPercent);
    }

    // The first free slot of the card (8 per card; a slot is free when the scan found no entry for it) gets a new folder name
    // (McManager_NewSaveName) and that name is the result; 0 when all are used. Both take the slot's number within the card,
    // so a slot on card 1 names the folder of the same number on card 0, as the original does.
    GuestPtr<char> McManager_PrepareNewSlot(GuestPtr<McManager> mc, int card)
    {
        for (int i = 0; i < 8; ++i)
        {
            if (*globals::saveSlotFound(card * 8 + i) <= 0)
            {
                McManager_NewSaveName(mc, i & 0xFF);
                return globals::saveSlotFolder(i);
            }
        }
        return null;
    }

    // The load screen's slot list, one slot per call. The newest of the 16 slots is found first (a slot counts when its size is
    // above 0 and it has a name; the saved time is compared by year, month, day, hour, minute, second). The slot at the cursor is
    // then taken, or the next one that counts (the cursor wraps to 0 with nothing written when none is left): its saved time
    // (a clock as the BIOS keeps it: the directory entry's modified second, minute, hour, day, month and year, each a plain number)
    // is turned into the console's local time (sceScfGetLocalTimefromRTC) and written as "Slot %d: %s %s%s, %s. %shrs %smins"
    // (the card number, the month name, the day with its ordinal suffix, the year, the hours and the minutes). The day suffix is
    // "th" except for the days ending in 1, 2 and 3, where 11 and 12 (but not 13) keep "th". *isNewest tells whether this is the
    // newest slot, and the short line for the slot is made as well (mm_McManager_FormatSlotLine). The cursor moves on (wrapping at
    // 16) and is the result.
    int McManager_FormatSlotText(GuestPtr<McManager> mc, GuestPtr<int32_t> cursor, GuestPtr<char> text, GuestPtr<uint32_t> isNewest)
    {
        // A clock as the real-time clock keeps it, every field in BCD.
        struct BcdClock
        {
            uint8_t status;
            uint8_t second;
            uint8_t minute;
            uint8_t hour;
            uint8_t pad;
            uint8_t day;
            uint8_t month;
            uint8_t year;              // since 2000
        };
        struct Locals
        {
            uint8_t gap_00[0xB0];
            BcdClock clock;            // +0xB0 the save's time, made local (mm_sceScfGetLocalTimefromRTC)
            char yearText[0xC];        // +0xB8
            char dayText[4];           // +0xC4
            char hourText[4];          // +0xC8
            char minuteText[4];        // +0xCC
        };
        static_assert(offsetof(Locals, clock) == 0xB0 && offsetof(Locals, yearText) == 0xB8 && offsetof(Locals, dayText) == 0xC4 &&
                      offsetof(Locals, minuteText) == 0xCC && sizeof(Locals) == 0xD0);
        port::GuestFrameOf<Locals> frame;
        int newest = -1;
        for (int slot = 0; slot < 16; ++slot)
        {
            const uint32_t index = slot;
            if (!globals::saveSlotUsed(index))
                continue;
            if (newest == -1)
            {
                newest = slot;
                continue;
            }
            const CardTime &best = globals::saveSlotEntry(newest)->modified;
            const CardTime &current = globals::saveSlotEntry(index)->modified;
            if (best.year != current.year)
            {
                if (best.year < current.year)
                    newest = slot;
                continue;
            }
            static constexpr uint8_t CardTime::*kOrder[] = {&CardTime::month, &CardTime::day, &CardTime::hour, &CardTime::minute,
                                                            &CardTime::second};
            for (const auto field : kOrder)
            {
                const uint8_t was = best.*field, now = current.*field;
                if (was != now)
                {
                    if (was < now)
                        newest = slot;
                    break;
                }
            }
        }
        int32_t slot;
        for (;;)
        {
            slot = *cursor;
            if (globals::saveSlotUsed(slot))
                break;
            ++*cursor;
            if (*cursor >= 16)
            {
                *cursor = 0;
                return *cursor;
            }
        }
        const CardTime &saved = globals::saveSlotEntry(slot)->modified;
        frame->clock = *GuestPtr<BcdClock>{globals::kSaveClock};
        const auto toBcd = [](uint32_t value) { return static_cast<uint8_t>((value / 10u) * 16u + value % 10u); };
        const auto fromBcd = [](uint8_t value) { return static_cast<int32_t>(value & 0xFu) + static_cast<int32_t>(value >> 4) * 10; };
        BcdClock &clock = frame->clock;
        clock.second = toBcd(saved.second);
        clock.minute = toBcd(saved.minute);
        clock.hour = toBcd(saved.hour);
        clock.day = toBcd(saved.day);
        clock.month = toBcd(saved.month);
        clock.year = toBcd(saved.year % 100u);
        sdk::sceScfGetLocalTimefromRTC(frame.at(&Locals::clock).as<uint8_t>());
        const int32_t year = 2000 + fromBcd(clock.year);
        const int32_t day = fromBcd(clock.day);
        const GuestPtr<char> yearText = GuestPtr<char>::of(frame->yearText[0]), dayText = GuestPtr<char>::of(frame->dayText[0]);
        const GuestPtr<char> hourText = GuestPtr<char>::of(frame->hourText[0]), minuteText = GuestPtr<char>::of(frame->minuteText[0]);
        Text_FormatPadded(yearText, year, 4);
        Text_FormatPadded(dayText, day, 2);
        Text_FormatPadded(hourText, fromBcd(clock.hour), 2);
        Text_FormatPadded(minuteText, fromBcd(clock.minute), 2);
        uint32_t suffix = 0;
        switch (day % 10)
        {
        case 1:
            suffix = day == 11 ? 0u : 1u;
            break;
        case 2:
            suffix = day == 12 ? 0u : 2u;
            break;
        case 3:
            suffix = 3;
            break;
        default:
            break;
        }
        const int32_t month = fromBcd(clock.month);
        sdk::sprintf(text, globals::kSlotTextFormat, *cursor < 8 ? 1 : 2,
                     globals::monthNames[month], dayText,
                     globals::numberSuffixes[suffix], yearText, hourText, minuteText);
        *isNewest = *cursor == newest ? 1u : 0u;
        McManager_FormatSlotLine(mc, *cursor, text, *cursor == newest ? 1 : 0);
        ++*cursor;
        if (*cursor >= 16)
            *cursor = 0;
        return *cursor;
    }

    // The request queue object (queue) and the file (file), each deleted with flag 1.
    GuestPtr<McManager> McManager_dtor(GuestPtr<McManager> mc, int16_t deleteFlag)
    {
        if (mc)
        {
            if (const GuestPtr<void> queue = mc->queue)
            {
                McQueue_DeletingDtor(queue, 1);
                mc->queue = null;
            }
            const GuestPtr<GameFile> file = mc->file;
            if (file)
            {
                File_dtor(file, 1);
                mc->file = null;
            }
            if (0 < deleteFlag)
                sdk::operator_delete(mc);
        }
        return mc;
    }

    // The memory card scan, one step a frame (scanState). 0 to 5: card info for both ports, asked a second time
    // when a PS2 card is unformatted (a port reporting a new card is marked unchecked). 6: a port whose card
    // is new or of another type forgets its 8 slots; if a port is unchecked and a PS2 card is in, the slot
    // scan starts, else the types count as checked. 10 to 13: each port with a PS2 card goes to its root.
    // 20 to 30: for the slot being filled (8 per port) the next directory entry whose name starts with the
    // save folder prefix; in that folder the file of the same name must be 0xE67E8 bytes and icon.sys 0x3C4,
    // and then the icon.sys title, the entry, the entry count and the folder name fill the slot. 50 to 52:
    // back to the root. 100: the next slot, or once all 16 are done 200 and 201: card info again; when no
    // card changed meanwhile the types count as checked, else it starts over at 2. A port without a PS2
    // card or out of entries moves on to the next port's slots. Returns 0 when idle, 2 from opening a save
    // folder until back at the root (states 23 to 99), else 1. The name check uses a 32-byte buffer at the
    // original's sp + 0x20.
    int McManagerUpdate(GuestPtr<McManager> mc)
    {
        port::GuestFrame<0x40> frame;
        const GuestPtr<char> nameBuffer = frame.local<char>(0x20);
        const GuestPtr<void> queue = mc->queue;
        const GuestPtr<int32_t> type = globals::cardType, formatted = globals::cardFormatted, result = globals::cardResult;
        const GuestPtr<int32_t> checked = globals::cardTypeChecked, scanned = globals::cardTypeScanned;
        const GuestPtr<int32_t> none = null;
        const GuestPtr<char> entryName = GuestPtr<char>::of(globals::scanDirEntry()->name[0]);
        int32_t &state = mc->scanState;
        const auto cardInfo = [&] {
            for (uint32_t p = 0; p < 2; ++p)
                mc->request = McQueue_GetInfo(queue, p, globals::cardType + p,
                                              globals::cardFree + p, globals::cardFormatted + p,
                                              result + static_cast<int32_t>(p));
        };
        const auto done = [&] { return McQueue_IsDone(queue, mc->request) != 0; };
        const auto lastResult = [&] { return McQueue_GetResult(queue, mc->request); };
        const auto cardPort = [&] { return mc->scanSlot / 8; };
        const auto isNewCard = [](int32_t r) { return r == -1 || r == -2; };
        const auto forgetSlots = [&](uint32_t p) {
            for (uint32_t slot = 8u * p; slot < 8u * p + 8u; ++slot)
                globals::saveSlotTitle(slot)->text[0] = '\0';
            for (uint32_t slot = 8u * p; slot < 8u * p + 8u; ++slot)
                *globals::saveSlotFound(slot) = -4;
            checked[p] = -1;
        };
        const auto nextPort = [&] {
            if (mc->scanSlot < 8)
            {
                mc->scanSlot = 8;
                mc->dirIndex = 0;
                return false;
            }
            state = 100;
            mc->scanSlot = 16;
            return true;
        };

        switch (state)
        {
        case 0:
        case 3:
        case 200:
            cardInfo();
            ++state;
            break;
        case 1:
        case 4:
        case 11:
        case 50:
            if (done())
                ++state;
            break;
        case 2:
        case 5:
            if ((type[0] == 2 && formatted[0] == 0) || (type[1] == 2 && formatted[1] == 0))
            {
                if (isNewCard(result[0]))
                    checked[0] = -1;
                if (isNewCard(result[1]))
                    checked[1] = -1;
                ++state;
            }
            else
                state = 6;
            break;
        case 6:
            if (isNewCard(result[0]) || type[0] != checked[0])
                forgetSlots(0);
            if (isNewCard(result[1]) || type[1] != checked[1])
                forgetSlots(1);
            if (checked[0] != -1 && checked[1] != -1)
                state = 0;
            else if (type[0] == 2 || type[1] == 2)
            {
                state = 10;
                mc->scanSlot = 0;
                mc->dirIndex = 0;
            }
            else
            {
                checked[0] = type[0];
                checked[1] = type[1];
                state = 0;
            }
            break;
        case 10:
            if (type[0] != 2)
            {
                state = 12;
                break;
            }
            mc->request = McQueue_Chdir(queue, 0, globals::kParentDirName, null, none);
            ++state;
            break;
        case 12:
            if (type[1] != 2)
            {
                state = 20;
                break;
            }
            mc->request = McQueue_Chdir(queue, 1, globals::kParentDirName, null, none);
            ++state;
            break;
        case 13:
            if (done())
                state = 20;
            break;
        case 20:
            if (type[cardPort()] == 2)
            {
                const int entry = mc->dirIndex;
                mc->dirIndex = entry + 1;
                mc->request = McQueue_GetDir(queue, cardPort(), globals::kAnyEntryName, entry, 1,
                                             globals::scanDirEntry(), globals::cardDirEntries.ptr());
                ++state;
            }
            else if (mc->scanSlot == 0)
            {
                mc->scanSlot = 8;
                mc->dirIndex = 0;
            }
            else
            {
                state = 100;
                mc->scanSlot = 16;
            }
            break;
        case 21:
            if (!done())
                break;
            if (globals::cardDirEntries <= 0)
            {
                if (!nextPort())
                    --state;
                break;
            }
            sdk::strcpy(nameBuffer, entryName);
            nameBuffer[sdk::strlen(globals::saveFolderPrefix)] = 0;
            if (sdk::strcmp(nameBuffer, globals::saveFolderPrefix) == 0)
                ++state;
            else
                --state;
            break;
        case 22:
            mc->request = McQueue_Chdir(queue, cardPort(), entryName, null, none);
            ++state;
            break;
        case 23:
        case 26:
            if (!done())
                break;
            if (lastResult() < 0)
                state = 51;
            else
            {
                const GuestPtr<char> file = state == 23 ? entryName : globals::kIconSysName;
                mc->request = McQueue_Open(queue, cardPort(), file, 1, GuestPtr<int32_t>::of(mc->fd));
                ++state;
            }
            break;
        case 24:
        case 27:
            if (!done())
                break;
            if (mc->fd < 0)
                state = 51;
            else
            {
                mc->request = McQueue_Seek(queue, mc->fd, 0, 2);
                ++state;
            }
            break;
        case 25:
            if (!done())
                break;
            if (lastResult() == 0xE67E8)
                ++state;
            else
                state = 50;
            mc->request = McQueue_Close(queue, mc->fd, none);
            break;
        case 28:
            if (!done())
                break;
            if (lastResult() == 0x3C4)
            {
                mc->request = McQueue_Seek(queue, mc->fd, 0, 0);
                ++state;
            }
            else
            {
                mc->request = McQueue_Close(queue, mc->fd, none);
                state = 50;
            }
            break;
        case 29:
            if (!done())
                break;
            mc->request = McQueue_Read(queue, mc->fd, globals::iconSysBuffer, 0x3C4, none);
            ++state;
            break;
        case 30:
            if (!done())
                break;
            if (lastResult() >= 0)
            {
                const auto slot = static_cast<uint32_t>(mc->scanSlot);
                sdk::memcpy(globals::saveSlotTitle(slot), globals::iconSysBuffer + 0xC0, sizeof(SaveTitle));
                const GuestPtr<CardDirEntry> entry = globals::saveSlotEntry(slot);
                *entry = *globals::scanDirEntry();
                *globals::saveSlotFound(slot) = globals::cardDirEntries;
                sdk::strcpy(globals::saveSlotFolder(slot), GuestPtr<char>::of(entry->name[0]));
                ++mc->scanSlot;
            }
            mc->request = McQueue_Close(queue, mc->fd, none);
            state = 50;
            break;
        case 51:
            mc->request = McQueue_Chdir(queue, cardPort(), globals::kParentDirName, null, none);
            ++state;
            break;
        case 52:
            if (done())
                state = 100;
            break;
        case 100:
            if (mc->scanSlot < 16)
                state = 20;
            else
            {
                state = 200;
                scanned[0] = type[0];
                scanned[1] = type[1];
            }
            break;
        case 201:
            if (!done())
                break;
            if (scanned[0] == type[0] && !isNewCard(result[0]) && scanned[1] == type[1] && !isNewCard(result[1]))
            {
                state = 0;
                checked[0] = type[0];
                checked[1] = type[1];
            }
            else
                state = 2;
            break;
        default:
            break;
        }
        if (state == 0)
            return 0;
        return state < 23 || state >= 100 ? 1 : 2;
    }

    namespace
    {
        // icon.sys, what the PS2's browser shows of a save folder.
        struct IconSys
        {
            char magic[6];             // +0x000 "PS2D"
            uint16_t lineBreak;        // +0x006 where the title's second line starts, in bytes
            uint8_t unk_008[4];
            uint32_t transparency;     // +0x00C of the background, 0x80 opaque
            uint8_t background[0x40];  // +0x010 its four corners' colours, left black
            Vec4 lightDirections[3];   // +0x050
            Vec4 lightColours[3];      // +0x080
            Vec4 ambient;              // +0x0B0
            char title[0x44];          // +0x0C0
            char iconFiles[3][0x40];   // +0x104 shown, while it is copied, while it is deleted
            uint8_t unk_1C4[0x200];
        };
        static_assert(offsetof(IconSys, transparency) == 0xC && offsetof(IconSys, lightDirections) == 0x50 && offsetof(IconSys, ambient) == 0xB0 &&
                      offsetof(IconSys, title) == 0xC0 && offsetof(IconSys, iconFiles) == 0x104 && sizeof(IconSys) == 0x3C4);
    }

    // Writes icon.sys of a save folder on the memory card: the PS2 icon description (the "PS2D" header, the title split at the line
    // break position, the background transparency, three light directions, three light colours and the ambient colour, the title
    // (0x44 bytes, `title`) and the three icon file names) is built in the static buffer at 0x1F65F0 (0x3C4 bytes) and queued as three
    // requests on the card queue: open icon.sys for writing (port `port`; the file number comes back at 0x1BDCDC), then, when that is
    // done (the queue is pumped meanwhile, with the original's atanf pause as a checkpoint), write the buffer and close the file with its result at
    // `result`. The result is the queue position after the close.
    int McSave_WriteIconSys(GuestPtr<void> queue, int port, GuestPtr<void> title, GuestPtr<int32_t> result)
    {
        const GuestPtr<IconSys> icon = globals::iconSysImage.as<IconSys>();
        sdk::memset(icon, 0, sizeof(IconSys));
        sdk::strcpy(GuestPtr<char>::of(icon->magic[0]), globals::kIconSysMagic);
        icon->lineBreak = static_cast<uint16_t>(sdk::strlen(globals::kIconSysTitle));
        icon->transparency = 0x80;
        icon->lightDirections[0] = Vec4{0.0f, 1.5f, 0.5f, 1.0f};
        icon->lightDirections[1] = Vec4{1.5f, -0.5f, 0.5f, 1.0f};
        icon->lightDirections[2] = Vec4{-1.5f, 0.5f, 0.5f, 1.0f};
        icon->lightColours[0] = Vec4{0.7f, 0.7f, 0.7f, 1.0f};
        icon->lightColours[1] = Vec4{0.2f, 0.2f, 0.2f, 1.0f};
        icon->lightColours[2] = Vec4{0.2f, 0.2f, 0.2f, 1.0f};
        icon->ambient = Vec4{0.45f, 0.45f, 0.45f, 1.0f};
        sdk::memcpy(GuestPtr<char>::of(icon->title[0]), title, sizeof(IconSys::title));
        for (int file = 0; file < 3; ++file)
            sdk::strcpy(GuestPtr<char>::of(icon->iconFiles[file][0]), globals::kIconSysIconName);
        const int opened = McQueue_Open(null, port, globals::kIconSysFileName, 0x203,
                                        globals::kIconSysFile);
        while (McQueue_IsDone(queue, opened) == 0)
        {
            McQueue_Pump();
            port::checkpoint();
        }
        const int fd = *globals::kIconSysFile;
        McQueue_Write(null, fd, icon, sizeof(IconSys), null);
        McQueue_Close(null, fd, result);
        return globals::mcQueueTail;
    }

    PORT_FN(SaveFile_GetResult);
    PORT_FN(SaveFile_IsDone);
    PORT_FN(SaveFile_Close);
    PORT_FN(SaveFile_Read);
    PORT_FN(SaveFile_Open);
    PORT_FN(SaveFile_Write);
    PORT_FN(SaveFile_PollDone);
    PORT_FN(SaveFile_ResetState);
    PORT_FN(SaveFile_DeleteIconSys);
    PORT_FN(SaveFile_Format);
    PORT_FN(SaveFile_PrepareDir);
    PORT_FN(SaveFile_WriteIconSys);
    PORT_FN(McManager_ctor);
    PORT_FN(McManager_ResetState);
    PORT_FN(McManager_HasAnySave);
    PORT_FN(McManager_GetSaveEntry);
    PORT_FN(McManager_BuildSaveTitle);
    PORT_FN(McManager_FindSave);
    PORT_FN(McManager_GetCardStatus);
    PORT_FN(McManager_InitSlots);
    PORT_FN(McManager_ClearSlots);
    PORT_FN(McManager_GetSaveFolder);
    PORT_FN(McManager_IsCardUsable);
    PORT_FN(McManager_FormatSlotLine);
    PORT_FN(McManager_NewSaveName);
    PORT_FN(McManager_FormatSaveInfo);
    PORT_FN(McManager_PrepareNewSlot);
    PORT_FN(McManager_FormatSlotText);
    PORT_FN(McManager_dtor);
    PORT_FN(McManagerUpdate);
    PORT_FN(McSave_WriteIconSys);
}
