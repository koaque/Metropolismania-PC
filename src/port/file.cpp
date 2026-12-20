// Disc file access and the functions that wait for it (plan P6 pilot): the file handle calls, the request queue's
// pump and waits, the font loader, the heap probe and the base destructor. All of them can reach a thread switch (the
// SDK calls under them are the recompiled libc and kernel code), so they run on fibers.

#include "game_functions.h"
#include "game_globals.h"
#include "request_queue.h"
#include "sdk.h"

namespace mm
{
    // ---- file handles

    // A closed handle.
    GuestPtr<GameFile> File_ctor(GuestPtr<GameFile> file, int async)
    {
        file->async = async;
        file->fd = -1;
        return file;
    }

    namespace
    {
        GuestPtr<FileRequest> requestAt(int32_t index)
        {
            return globals::fileRequests + index;
        }

        // Moves the tail on past a request just filled in, wrapping at 64, and counts it.
        int32_t finishRequest()
        {
            int32_t tail = globals::fileQueueTail + 1;
            globals::fileQueueTail = tail;
            if (tail >= 64)
            {
                tail = 0;
                globals::fileQueueTail = 0;
            }
            ++globals::fileQueueCount;
            return tail;
        }

        // What the synchronous calls start with: pump the queue until it is empty, telling the sound driver the disc is busy
        // while it does. The original calls atanf(1.0) between pumps, as a pause (a checkpoint here: the processor goes to the other threads).
        void drainQueue()
        {
            bool busy = false;
            while (globals::fileQueueHead != globals::fileQueueTail)
            {
                if (!busy)
                {
                    SoundCmd_SetLoadPause(1);
                    SoundCmd_Flush();
                    busy = true;
                }
                FileQueue_Pump();
                port::checkpoint();
            }
            if (busy)
                SoundCmd_SetLoadPause(0);
        }
    }

    // Seeks (synchronously, after the queue is empty) or queues a seek; returns the position, or the queue tail.
    int File_Seek(GuestPtr<GameFile> file, int offset, int whence, uint16_t readyMode)
    {
        if (file->fd < 0)
            return 0;
        if (file->async == 0)
        {
            drainQueue();
            int result;
            do
            {
                result = sdk::sceLseek(file->fd, offset, whence);
            } while (result == -1);
            return result;
        }
        const GuestPtr<FileRequest> request = requestAt(globals::fileQueueTail);
        request->op = 3;
        request->state = 0;
        request->readyMode = readyMode;
        request->fd = file->fd;
        request->offset = offset;
        request->whence = whence;
        return finishRequest();
    }

    // Reads `count` times `size` bytes into `buffer`. A synchronous file waits for the queue to run empty and reads until the drive gives
    // an answer; an asynchronous one queues the request and returns its place, to be asked for with FileQueue_IsDone. `readyMode` is how
    // the drive is waited for then (sceCdDiskReady).
    int File_Read(GuestPtr<GameFile> file, GuestPtr<void> buffer, int count, int size, uint16_t readyMode)
    {
        if (file->fd < 0)
            return 0;
        if (file->async == 0)
        {
            drainQueue();
            int result;
            do
            {
                result = sdk::sceRead(file->fd, buffer, count * size);
            } while (result < 0);
            return result;
        }
        const GuestPtr<FileRequest> request = requestAt(globals::fileQueueTail);
        request->op = 4;
        request->state = 0;
        request->readyMode = readyMode;
        request->fd = file->fd;
        request->buffer = buffer.address;
        request->bytes = count * size;
        return finishRequest();
    }

    // Closes the file: a synchronous one at once, after the queue, an asynchronous one through the queue.
    int File_Close(GuestPtr<GameFile> file)
    {
        if (file->async == 0)
        {
            drainQueue();
            if (file->fd >= 0)
                sdk::sceClose(file->fd);
            file->fd = -1;
            return 0;
        }
        if (file->fd < 0)
            return 0;
        const GuestPtr<FileRequest> request = requestAt(globals::fileQueueTail);
        request->op = 2;
        request->state = 0;
        request->readyMode = 0;
        request->fd = file->fd;
        return finishRequest();
    }

    // Waits for the disc, builds "cdrom0:\" + path + ";1" in its frame and opens it; an asynchronous file also queues a
    // request that polls the open.
    int File_Open(GuestPtr<GameFile> file, GuestPtr<char> path)
    {
        port::GuestFrame<0xB0> frame;
        const GuestPtr<char> buffer = frame.local<char>(0x30);
        while (sdk::sceCdDiskReady(0) != 2)
        {
        }
        sdk::strcpy(buffer, globals::kDiscPrefix);
        sdk::strcat(buffer, path);
        sdk::strcat(buffer, globals::kDiscVersion);
        if (file->async == 0)
            drainQueue();
        file->fd = sdk::sceOpen(buffer, file->async | 1);
        if (file->async != 0)
        {
            const GuestPtr<FileRequest> request = requestAt(globals::fileQueueTail);
            request->op = 1;
            request->state = 1;
            request->readyMode = 0;
            request->fd = file->fd;
            finishRequest();
        }
        return file->fd;
    }

    // Opens a1, reads the whole file into a new block and closes it; the size goes to *a2 when given. Returns the block.
    GuestPtr<void> File_LoadWhole(GuestPtr<GameFile> file, GuestPtr<char> path, GuestPtr<int32_t> size)
    {
        file->fd = File_Open(file, path);
        if (file->fd < 0)
            return null;
        const int length = sdk::sceLseek(file->fd, 0, 2);
        const GuestPtr<void> block = sdk::malloc(length);
        sdk::sceLseek(file->fd, 0, 0);
        sdk::sceRead(file->fd, block, length);
        sdk::sceClose(file->fd);
        if (size)
            *size = length;
        return block;
    }

    // Closes a synchronous open file; deletes the object when the flag is positive.
    GuestPtr<GameFile> File_dtor(GuestPtr<GameFile> file, int16_t deleteFlag)
    {
        if (file)
        {
            if (file->async == 0 && file->fd != -1)
                File_Close(file);
            if (deleteFlag > 0)
                sdk::operator_delete(file);
        }
        return file;
    }

    // ---- the request queue

    int FileQueue_IsDone(GuestPtr<GameFile>, int request) { return requestDone(globals::fileQueueHead, globals::fileQueueTail, request); }

    // Empties the disc request queue.
    void FileQueue_Init()
    {
        for (uint32_t i = 0; i < 64; ++i)
            (globals::fileRequests + i)->op = 0;
        globals::fileQueueTail = 0;
        globals::fileQueueHead = 0;
        globals::fileQueueCount = 0;
    }

    // Pumps the queue until request a1 is no longer in it (a2 nonzero: without telling the sound driver). No caller uses
    // a result; the original leaves whatever its last call did in v0.
    void FileQueue_WaitFor(GuestPtr<GameFile>, int request, int quiet)
    {
        bool busy = false;
        for (;;)
        {
            // FileQueue_IsDone's walk: empty, or the request is between the head and the tail.
            bool done = globals::fileQueueHead == globals::fileQueueTail;
            for (int32_t at = globals::fileQueueHead; !done && at != globals::fileQueueTail;)
            {
                if (at == request)
                {
                    done = true;
                    break;
                }
                if (--at < 0)
                    at = 0x3F;
            }
            if (done)
                break;
            if (!busy && quiet == 0)
            {
                SoundCmd_SetLoadPause(1);
                SoundCmd_Flush();
                busy = true;
            }
            FileQueue_Pump();
            port::checkpoint();
        }
        if (busy)
            SoundCmd_SetLoadPause(0);
    }

    // Pumps the queue until it is empty (a0 nonzero: without telling the sound driver). No caller uses a result.
    void FileQueue_WaitAll(int quiet)
    {
        bool busy = false;
        while (globals::fileQueueHead != globals::fileQueueTail)
        {
            if (!busy && quiet == 0)
            {
                SoundCmd_SetLoadPause(1);
                SoundCmd_Flush();
                busy = true;
            }
            FileQueue_Pump();
            port::checkpoint();
        }
        if (busy)
            SoundCmd_SetLoadPause(0);
    }

    // Runs the request at the head of the queue one step: when the disc is ready, issues it (read, seek or close; an open
    // was issued by File_Open); on the step after, polls it with sceIoctl and removes it from the queue when it is done.
    int FileQueue_Pump()
    {
        int32_t v0 = port::guestV0(); // the paths that call nothing leave v0 as it was
        const int32_t head = globals::fileQueueHead;
        if (head == globals::fileQueueTail)
            return v0;
        const GuestPtr<FileRequest> request = requestAt(head);
        if (request->op == 0)
            return v0;
        if (request->state == 0)
        {
            const int64_t ready = sdk::sceCdDiskReady(request->readyMode);
            if (ready != 2)
                return ready;
            v0 = 2;
            const int32_t op = request->op;
            if (op == 4)
            {
                do
                {
                    v0 = sdk::sceRead(request->fd, GuestPtr<void>{static_cast<uint32_t>(request->buffer)}, request->bytes);
                } while (v0 < 0);
            }
            else if (op == 3)
            {
                do
                {
                    v0 = sdk::sceLseek(request->fd, request->offset, request->whence);
                } while (v0 < 0);
            }
            else if (op == 2)
            {
                int attempts = 10;
                bool failed = true;
                while (failed && attempts != 0)
                {
                    v0 = sdk::sceClose(request->fd);
                    failed = v0 < 0;
                    --attempts;
                }
            }
            request->state = 1;
            return v0;
        }
        v0 = sdk::sceIoctl(request->fd, 1, globals::fileQueueIoctl.ptr());
        if (request->op == 2 || v0 >= 0)
        {
            if (globals::fileQueueIoctl == 0)
            {
                request->state = 0;
                request->op = 0;
                int32_t next = globals::fileQueueHead + 1;
                globals::fileQueueHead = next;
                if (next >= 64)
                    globals::fileQueueHead = 0;
                --globals::fileQueueCount;
            }
        }
        else
        {
            request->state = 0;
        }
        return v0;
    }

    // ---- the font

    // Glyph `ch` in the loaded font (0x90 bytes each).
    int Font_GetGlyph(uint32_t ch) { return globals::fontData.get().address + (ch & 0xFF) * 144; }

    // Frees the loaded font. The one caller ignores the result.
    void Font_Free()
    {
        if (globals::fontData)
        {
            sdk::free(globals::fontData.get());
            globals::fontData = null;
        }
    }

    // Loads DATA\FONT1222.GF: the path is "DATA\FONT" + sprintf("%d", 11222) without its first digit + ".GF".
    int Font_Load()
    {
        port::GuestFrame<0xC0> frame;
        const GuestPtr<GameFile> file = frame.local<GameFile>(0xB8);
        const GuestPtr<char> path = frame.local<char>(0x10), number = frame.local<char>(0x90);
        File_ctor(file, 0);
        sdk::sprintf(number, globals::kFontPathNumber, 11222);
        sdk::strcpy(path, globals::kFontPathStart);
        sdk::strcat(path, number + 1);
        sdk::strcat(path, globals::kFontPathEnd);
        globals::fontData = File_LoadWhole(file, path, null).as<uint8_t>();
        File_dtor(file, -1);
        return 1;
    }

    // Checks the heap can hold the game's largest allocation: allocates and frees 0x17E5D70 bytes.
    int Heap_Probe()
    {
        sdk::free(sdk::malloc(0x17E5D70u));
        return 0x17E5D70;
    }

    PORT_FN(File_ctor);
    PORT_FN(File_Seek);
    PORT_FN(File_Read);
    PORT_FN(File_Close);
    PORT_FN(File_Open);
    PORT_FN(File_LoadWhole);
    PORT_FN(File_dtor);
    PORT_FN(FileQueue_IsDone);
    PORT_FN(FileQueue_Init);
    PORT_FN(FileQueue_WaitFor);
    PORT_FN(FileQueue_WaitAll);
    PORT_FN(FileQueue_Pump);
    PORT_FN(Font_GetGlyph);
    PORT_FN(Font_Free);
    PORT_FN(Font_Load);
    PORT_FN(Heap_Probe);
}
