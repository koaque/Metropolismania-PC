// The memory card request queue: 64 slots of 0x24 bytes, filled at the tail and issued one at a time by
// mm_McQueue_Pump (sceMcOpen ... sceMcSeek). Each slot (McRequest): the command, its state, where to put the result
// (0: the slot's own result word), the arguments. The queue functions return the new tail.

#include "game_functions.h"
#include "game_globals.h"
#include "request_queue.h"
#include "sdk.h"

#include <initializer_list>

namespace mm
{
    GuestPtr<void> McQueue_ctor(GuestPtr<void> queue) { return queue; }

    // The result word of request slot `request` (1-based; 0 is the last of the 64 slots).
    int McQueue_GetResult(GuestPtr<void>, int request)
    {
        int slot = request - 1;
        if (slot < 0)
            slot = kRequestSlots - 1;
        return (globals::mcRequests + slot)->result;
    }

    int McQueue_IsDone(GuestPtr<void>, int request) { return requestDone(globals::mcQueueHead, globals::mcQueueTail, request); }

    namespace
    {
        // McRequest.command
        enum : int32_t
        {
            kFree = 0,
            kGetInfo = 1,
            kGetDir = 2,
            kFormat = 3,
            kMkdir = 4,
            kChdir = 5,
            kOpen = 6,
            kClose = 7,
            kDelete = 8,
            kRead = 9,
            kWrite = 10,
            kUnformat = 11,
            kSeek = 12,
        };

        // A pointer as one of a request's argument words.
        int32_t word(GuestPtr<void> pointer) { return pointer.address; }

        int queueRequest(int32_t command, uint32_t result, std::initializer_list<int32_t> args)
        {
            const int32_t tail = globals::mcQueueTail;
            const GuestPtr<McRequest> slot = globals::mcRequests + tail;
            slot->command = command;
            slot->state = kNotIssued;
            int32_t i = 0;
            for (int32_t arg : args)
                slot->args[i++] = arg;
            slot->result = result;
            const int32_t next = tail + 1;
            globals::mcQueueTail = next >= kRequestSlots ? 0 : next;
            return globals::mcQueueTail;
        }
    }

    int McQueue_GetInfo(GuestPtr<void>, int port, GuestPtr<int32_t> type, GuestPtr<int32_t> free, GuestPtr<int32_t> format, GuestPtr<int32_t> result)
    {
        return queueRequest(kGetInfo, result.address, {port, word(type), word(free), word(format)});
    }

    int McQueue_GetDir(GuestPtr<void>, int port, GuestPtr<char> name, int mode, int maxEntries, GuestPtr<void> table, GuestPtr<int32_t> result)
    {
        return queueRequest(kGetDir, result.address, {port, word(name), mode, maxEntries, word(table)});
    }

    int McQueue_Format(GuestPtr<void>, int port, GuestPtr<int32_t> result) { return queueRequest(kFormat, result.address, {port}); }

    int McQueue_Mkdir(GuestPtr<void>, int port, GuestPtr<char> name) { return queueRequest(kMkdir, 0, {port, word(name)}); }

    int McQueue_Chdir(GuestPtr<void>, int port, GuestPtr<char> newDir, GuestPtr<char> oldDir, GuestPtr<int32_t> result)
    {
        return queueRequest(kChdir, result.address, {port, word(newDir), word(oldDir)});
    }

    int McQueue_Open(GuestPtr<void>, int port, GuestPtr<char> name, int mode, GuestPtr<int32_t> result)
    {
        return queueRequest(kOpen, result.address, {port, word(name), mode});
    }

    int McQueue_Close(GuestPtr<void>, int fd, GuestPtr<int32_t> result) { return queueRequest(kClose, result.address, {fd}); }

    int McQueue_Delete(GuestPtr<void>, int port, GuestPtr<char> name) { return queueRequest(kDelete, 0, {port, word(name)}); }

    int McQueue_Read(GuestPtr<void>, int fd, GuestPtr<void> buffer, int size, GuestPtr<int32_t> result)
    {
        return queueRequest(kRead, result.address, {fd, word(buffer), size});
    }

    int McQueue_Write(GuestPtr<void>, int fd, GuestPtr<void> buffer, int size, GuestPtr<int32_t> result)
    {
        return queueRequest(kWrite, result.address, {fd, word(buffer), size});
    }

    int McQueue_Seek(GuestPtr<void>, int fd, int offset, int mode) { return queueRequest(kSeek, 0, {fd, offset, mode}); }

    // Starts the memory card library and clears the first word of each of the 64 request slots (0x24 bytes apart).
    void McQueue_Init()
    {
        sdk::sceMcInit();
        for (int32_t slot = 0; slot < kRequestSlots; ++slot)
            (globals::mcRequests + slot)->command = kFree;
        globals::mcQueueTail = 0;
        globals::mcQueueHead = 0;
    }

    // Issues the request at the head of the queue (once: the call is accepted when the SDK returns 0, which sets the slot's
    // state to 1) and, while it is in flight, polls sceMcSync for its end; on the end the slot is freed and the head moves on.
    void McQueue_Pump()
    {
        const int32_t head = globals::mcQueueHead;
        if (head == globals::mcQueueTail)
            return;
        const GuestPtr<McRequest> slot = globals::mcRequests + head;
        const int32_t command = slot->command;
        if (command == kFree)
            return;
        const auto arg = [&](int32_t index) { return slot->args[index]; };
        const auto buffer = [&](int32_t index) { return GuestPtr<void>{static_cast<uint32_t>(slot->args[index])}; };
        const auto name = [&](int32_t index) { return buffer(index).as<char>(); };
        const auto words = [&](int32_t index) { return buffer(index).as<int32_t>(); };
        if (slot->state == kNotIssued)
        {
            int64_t result = -1;
            switch (command)
            {
            case kGetInfo:
                result = sdk::sceMcGetInfo(arg(0), 0, words(1), words(2), words(3));
                break;
            case kGetDir:
                result = sdk::sceMcGetDir(arg(0), 0, name(1), arg(2), arg(3), buffer(4));
                break;
            case kFormat:
                result = sdk::sceMcFormat(arg(0), 0);
                break;
            case kMkdir:
                result = sdk::sceMcMkdir(arg(0), 0, name(1));
                break;
            case kChdir:
                result = sdk::sceMcChdir(arg(0), 0, name(1), name(2));
                break;
            case kOpen:
                result = sdk::sceMcOpen(arg(0), 0, name(1), arg(2));
                break;
            case kClose:
                result = sdk::sceMcClose(arg(0));
                break;
            case kDelete:
                result = sdk::sceMcDelete(arg(0), 0, name(1));
                break;
            case kRead:
                result = sdk::sceMcRead(arg(0), buffer(1), arg(2));
                break;
            case kWrite:
                result = sdk::sceMcWrite(arg(0), buffer(1), arg(2));
                break;
            case kUnformat:
                result = sdk::sceMcUnformat(arg(0), 0);
                break;
            case kSeek:
                result = sdk::sceMcSeek(arg(0), arg(1), arg(2));
                break;
            default:
                break;
            }
            if (result == 0)
                slot->state = kIssued;
            return;
        }
        GuestPtr<int32_t> resultAt{slot->result};
        if (!resultAt)
            resultAt = slot.field(&McRequest::result).as<int32_t>();
        if (sdk::sceMcSync(1, slot.field(&McRequest::syncCommand), resultAt) != 0)
        {
            slot->state = kNotIssued;
            slot->command = kFree;
            ++globals::mcQueueHead;
            if (globals::mcQueueHead >= kRequestSlots)
                globals::mcQueueHead = 0;
        }
    }

    GuestPtr<void> McQueue_DeletingDtor(GuestPtr<void> queue, int16_t deleteFlag)
    {
        if (queue && 0 < deleteFlag)
            sdk::operator_delete(queue);
        return queue;
    }

    PORT_FN(McQueue_ctor);
    PORT_FN(McQueue_GetResult);
    PORT_FN(McQueue_IsDone);
    PORT_FN(McQueue_GetInfo);
    PORT_FN(McQueue_GetDir);
    PORT_FN(McQueue_Format);
    PORT_FN(McQueue_Mkdir);
    PORT_FN(McQueue_Chdir);
    PORT_FN(McQueue_Open);
    PORT_FN(McQueue_Close);
    PORT_FN(McQueue_Delete);
    PORT_FN(McQueue_Read);
    PORT_FN(McQueue_Write);
    PORT_FN(McQueue_Seek);
    PORT_FN(McQueue_Init);
    PORT_FN(McQueue_Pump);
    PORT_FN(McQueue_DeletingDtor);
}
