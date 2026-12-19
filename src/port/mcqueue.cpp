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
    int McQueue_ctor(int queue) { return queue; }

    // The result word of request slot `request` (1-based; 0 is the last of the 64 slots).
    int McQueue_GetResult(int, int request)
    {
        int slot = request - 1;
        if (slot < 0)
            slot = 63;
        return static_cast<int32_t>((GuestPtr<McRequest>{globals::kMcRequests} + slot)->result);
    }

    int McQueue_IsDone(int, int request) { return requestDone(globals::mcQueueHead.get(), globals::mcQueueTail.get(), request); }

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
        int32_t word(GuestPtr<void> pointer) { return static_cast<int32_t>(pointer.address); }

        int queueRequest(int32_t command, uint32_t result, std::initializer_list<int32_t> args)
        {
            const int32_t tail = globals::mcQueueTail.get();
            const GuestPtr<McRequest> slot = GuestPtr<McRequest>{globals::kMcRequests} + tail;
            slot->command = command;
            slot->state = 0;
            int32_t i = 0;
            for (int32_t arg : args)
                slot->args[i++] = arg;
            slot->result = result;
            const int32_t next = tail + 1;
            globals::mcQueueTail.set(next > 63 ? 0 : next);
            return globals::mcQueueTail.get();
        }
    }

    int McQueue_GetInfo(int, int port, GuestPtr<int32_t> type, GuestPtr<int32_t> free, GuestPtr<int32_t> format, GuestPtr<int32_t> result)
    {
        return queueRequest(kGetInfo, result.address, {port, word(type), word(free), word(format)});
    }

    int McQueue_GetDir(int, int port, GuestPtr<char> name, int mode, int maxEntries, GuestPtr<void> table, GuestPtr<int32_t> result)
    {
        return queueRequest(kGetDir, result.address, {port, word(name), mode, maxEntries, word(table)});
    }

    int McQueue_Format(int, int port, GuestPtr<int32_t> result) { return queueRequest(kFormat, result.address, {port}); }

    int McQueue_Mkdir(int, int port, GuestPtr<char> name) { return queueRequest(kMkdir, 0, {port, word(name)}); }

    int McQueue_Chdir(int, int port, GuestPtr<char> newDir, GuestPtr<char> oldDir, GuestPtr<int32_t> result)
    {
        return queueRequest(kChdir, result.address, {port, word(newDir), word(oldDir)});
    }

    int McQueue_Open(int, int port, GuestPtr<char> name, int mode, GuestPtr<int32_t> result)
    {
        return queueRequest(kOpen, result.address, {port, word(name), mode});
    }

    int McQueue_Close(int, int fd, GuestPtr<int32_t> result) { return queueRequest(kClose, result.address, {fd}); }

    int McQueue_Delete(int, int port, GuestPtr<char> name) { return queueRequest(kDelete, 0, {port, word(name)}); }

    int McQueue_Read(int, int fd, GuestPtr<void> buffer, int size, GuestPtr<int32_t> result)
    {
        return queueRequest(kRead, result.address, {fd, word(buffer), size});
    }

    int McQueue_Write(int, int fd, GuestPtr<void> buffer, int size, GuestPtr<int32_t> result)
    {
        return queueRequest(kWrite, result.address, {fd, word(buffer), size});
    }

    int McQueue_Seek(int, int fd, int offset, int mode) { return queueRequest(kSeek, 0, {fd, offset, mode}); }

    // Starts the memory card library and clears the first word of each of the 64 request slots (0x24 bytes apart).
    void McQueue_Init()
    {
        sdk::sceMcInit();
        for (int32_t slot = 0; slot < 64; ++slot)
            (GuestPtr<McRequest>{globals::kMcRequests} + slot)->command = kFree;
        globals::mcQueueTail.set(0);
        globals::mcQueueHead.set(0);
    }

    // Issues the request at the head of the queue (once: the call is accepted when the SDK returns 0, which sets the slot's
    // state to 1) and, while it is in flight, polls sceMcSync for its end; on the end the slot is freed and the head moves on.
    void McQueue_Pump()
    {
        const int32_t head = globals::mcQueueHead.get();
        if (head == globals::mcQueueTail.get())
            return;
        const GuestPtr<McRequest> slot = GuestPtr<McRequest>{globals::kMcRequests} + head;
        const int32_t command = slot->command;
        if (command == kFree)
            return;
        const auto arg = [&](int32_t index) { return slot->args[index]; };
        if (slot->state == 0)
        {
            int64_t result = -1;
            switch (static_cast<uint32_t>(command))
            {
            case kGetInfo:
                result = sdk::sceMcGetInfo(arg(0), 0, arg(1), arg(2), arg(3));
                break;
            case kGetDir:
                result = sdk::sceMcGetDir(arg(0), 0, arg(1), arg(2), arg(3), arg(4));
                break;
            case kFormat:
                result = sdk::sceMcFormat(arg(0), 0);
                break;
            case kMkdir:
                result = sdk::sceMcMkdir(arg(0), 0, arg(1));
                break;
            case kChdir:
                result = sdk::sceMcChdir(arg(0), 0, arg(1), arg(2));
                break;
            case kOpen:
                result = sdk::sceMcOpen(arg(0), 0, arg(1), arg(2));
                break;
            case kClose:
                result = sdk::sceMcClose(arg(0));
                break;
            case kDelete:
                result = sdk::sceMcDelete(arg(0), 0, arg(1));
                break;
            case kRead:
                result = sdk::sceMcRead(arg(0), arg(1), arg(2));
                break;
            case kWrite:
                result = sdk::sceMcWrite(arg(0), arg(1), arg(2));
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
                slot->state = 1;
            return;
        }
        uint32_t resultAt = slot->result;
        if (resultAt == 0)
            resultAt = slot.field(&McRequest::result).address;
        if (sdk::sceMcSync(1, slot.field(&McRequest::syncCommand).address, resultAt) != 0)
        {
            slot->state = 0;
            slot->command = kFree;
            globals::mcQueueHead.set(globals::mcQueueHead.get() + 1);
            if (!(globals::mcQueueHead.get() < 0x40))
                globals::mcQueueHead.set(0);
        }
    }

    int McQueue_DeletingDtor(int queue, int16_t deleteFlag)
    {
        if (queue != 0 && 0 < deleteFlag)
            sdk::operator_delete(static_cast<uint32_t>(queue));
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
