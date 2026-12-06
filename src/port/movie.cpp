// The movie player. A PSS file is read from the disc into the read ring, 64 KB at a time; the MPEG library demuxes it into
// the video ring (coded pictures, in 2 KB blocks chained for the IPU) and the audio stream (PCM, which goes on to a buffer in
// IOP memory that the sound driver plays round and round). The decode thread turns the coded pictures into RGBA pictures in
// the picture queue, and the vblank interrupt shows them one field at a time, with the fade overlay and mission 1's
// subtitles on top. The objects are in config/types/40_movie.h, their addresses and the player's flags in game_globals.h
// ("movie").
//
// The decoding itself is the runtime's: its MPEG library handlers (sceMpeg*) demux on the host and decode with FFmpeg
// straight into the picture slots. The IPU registers and DMA channels that the code below programs are plain registers
// there; the code makes the original's accesses all the same.

#include "game_functions.h"
#include "game_globals.h"
#include "sdk.h"

#include <bit>
#include <cstddef>
#include <initializer_list>

namespace mm
{
    namespace
    {
        // Sums and differences that wrap as the EE's addu and subu do.
        int32_t wrapAdd(int32_t a, int32_t b) { return static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b)); }
        int32_t wrapSub(int32_t a, int32_t b) { return static_cast<int32_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b)); }

        constexpr uint32_t kPictureBytes = 0x12C000u; // one slot of the picture queue (640 x 480 RGBA)
        constexpr uint32_t kBlockBytes = 0x800u;      // one block of the video ring
        constexpr uint32_t kUploadPacket = offsetof(MoviePicture, uploadPacket);
        constexpr uint32_t kDrawPacket = offsetof(MoviePicture, drawPacket);

        // The GS registers the player's packets write (A+D).
        constexpr int kGsPrim = 0x00, kGsRgbaq = 0x01, kGsUv = 0x03, kGsXyz2 = 0x05, kGsTex0 = 0x06, kGsTex1 = 0x14, kGsTexflush = 0x3F;
        constexpr int kGsAlpha = 0x42, kGsBitbltbuf = 0x50, kGsTrxpos = 0x51, kGsTrxreg = 0x52, kGsTrxdir = 0x53;
        constexpr uint32_t kGsCsr = 0x12001000u;

        // The decoder's coded video ring (the original reaches it from the decoder; the callbacks use its fixed address).
        GuestPtr<MovieVideoRing> inputOf(GuestPtr<MovieDecoder> decoder) { return decoder.field(&MovieDecoder::input); }

        // The decoder object as the MPEG library takes it.
        int mpegOf(GuestPtr<MovieDecoder> decoder) { return static_cast<int>(decoder.address); }

        // The player's state as Movie_Update returns it: playing, plus twice paused.
        int playerState()
        {
            return static_cast<int>(static_cast<uint32_t>(globals::moviePlaying.get()) + (static_cast<uint32_t>(globals::moviePaused.get()) << 1));
        }
    }

    // ---- the fade and the display flags

    void Movie_SetFadeSpeed(uint16_t speed) { globals::movieFadeSpeed.set(static_cast<int16_t>(speed)); }

    void Movie_DisplayStop()
    {
        globals::movieDisplayOn.set(0);
        globals::movieMisses.set(0);
    }

    // ---- the decoder's state

    int Movie_DecoderState(GuestPtr<MovieDecoder> decoder) { return decoder->state; }
    void Movie_DecoderStop(GuestPtr<MovieDecoder> decoder) { decoder->state = 1; }

    // ---- the read ring

    void Movie_ReadRingRelease() {}

    void Movie_ReadRingInit(GuestPtr<MovieReadRing> ring)
    {
        ring->fill = 0;
        ring->write = 0;
        ring->size = 0x50000;
    }

    // Takes `size` bytes (at most the fill) off the front.
    int Movie_ReadRingTake(GuestPtr<MovieReadRing> ring, int size)
    {
        if (ring->fill <= size)
            size = ring->fill;
        ring->fill = wrapSub(ring->fill, size);
        return size;
    }

    // Where the next bytes go (*where, unless the ring is full) and how much room there is.
    int Movie_ReadRingSpace(GuestPtr<MovieReadRing> ring, GuestPtr<int32_t> where)
    {
        const int32_t room = wrapSub(ring->size, ring->fill);
        if (room != 0)
            *where = static_cast<int32_t>(ring.address + static_cast<uint32_t>(ring->write));
        return room;
    }

    // Where the filled bytes start (*start, unless empty) and how many there are.
    int Movie_ReadRingData(GuestPtr<MovieReadRing> ring, GuestPtr<int32_t> start)
    {
        if (ring->fill != 0)
        {
            const int32_t size = ring->size;
            *start = static_cast<int32_t>(ring.address + static_cast<uint32_t>(remainder(wrapAdd(size, wrapSub(ring->write, ring->fill)), size)));
        }
        return ring->fill;
    }

    // The bytes written (at most the room): the write position moves on round the ring.
    int Movie_ReadRingAdd(GuestPtr<MovieReadRing> ring, int size)
    {
        const int32_t room = wrapSub(ring->size, ring->fill);
        if (room <= size)
            size = room;
        ring->write = remainder(wrapAdd(ring->write, size), ring->size);
        ring->fill = wrapAdd(ring->fill, size);
        return size;
    }

    // ---- the picture queue

    void Movie_PictureQueueRelease() {}

    void Movie_PictureQueueClear(GuestPtr<MoviePictureQueue> queue)
    {
        queue->count = 0;
        queue->write = 0;
    }

    int Movie_PictureQueueIsFull(GuestPtr<MoviePictureQueue> queue) { return queue->count == queue->slots ? 1 : 0; }

    // A shown picture leaves the queue.
    void Movie_PictureQueuePop(GuestPtr<MoviePictureQueue> queue)
    {
        if (queue->count > 0)
            queue->count = queue->count - 1;
    }

    // An empty queue of `slots` pictures; every record's state cleared.
    void Movie_PictureQueueInit(GuestPtr<MoviePictureQueue> queue, GuestPtr<uint8_t> pictures, GuestPtr<MoviePicture> records, int slots)
    {
        queue->pictures = pictures;
        queue->records = records;
        queue->slots = slots;
        queue->count = 0;
        queue->write = 0;
        for (int i = 0; i < slots; ++i)
            queue->records[i].state = 0;
    }

    // The slot the next picture is decoded into (0 when the queue is full).
    GuestPtr<uint8_t> Movie_PictureQueueFreeSlot(GuestPtr<MoviePictureQueue> queue)
    {
        GuestPtr<uint8_t> slot{0};
        if (queue->count != queue->slots)
            slot = GuestPtr<uint8_t>{queue->pictures.address + static_cast<uint32_t>(queue->write) * kPictureBytes};
        return slot;
    }

    // The oldest decoded picture's record (0 when none).
    GuestPtr<MoviePicture> Movie_PictureQueueFront(GuestPtr<MoviePictureQueue> queue)
    {
        GuestPtr<MoviePicture> front{0};
        if (queue->count != 0)
        {
            const int32_t slots = queue->slots;
            front = queue->records + remainder(wrapAdd(slots, wrapSub(queue->write, queue->count)), slots);
        }
        return front;
    }

    // ---- the movie's sound: the PCM ring

    // Whether the IOP buffer has been filled the first time.
    int Movie_AudioIsPrimed(GuestPtr<MovieAudioStream> audio) { return audio->sent < audio->iopSize ? 0 : 1; }

    // Where PCM can be put: while the header is read (state 0), the rest of the header and then the ring; else the free part of
    // the ring from the write position (in two pieces when it runs past the ring's end).
    void Movie_AudioSpace(GuestPtr<MovieAudioStream> audio, GuestPtr<int32_t> ptr0, GuestPtr<int32_t> len0, GuestPtr<int32_t> ptr1, GuestPtr<int32_t> len1)
    {
        if (audio->state == 0)
        {
            *ptr0 = static_cast<int32_t>(audio.address + static_cast<uint32_t>(audio->headerFill) + offsetof(MovieAudioStream, header));
            *len0 = 0x28 - audio->headerFill;
            *ptr1 = static_cast<int32_t>(audio->ring.address);
            *len1 = audio->size;
            return;
        }
        const int32_t write = audio->write;
        const int32_t room = audio->size - audio->fill;
        if (audio->size - write < room)
        {
            *ptr0 = static_cast<int32_t>(audio->ring.address + static_cast<uint32_t>(write));
            *len0 = audio->size - audio->write;
            *ptr1 = static_cast<int32_t>(audio->ring.address);
            *len1 = room - (audio->size - audio->write);
        }
        else
        {
            *ptr0 = static_cast<int32_t>(audio->ring.address + static_cast<uint32_t>(write));
            *len0 = room;
            *ptr1 = 0;
            *len1 = 0;
        }
    }

    // ---- the video ring's time stamps
    //
    // A new stamp is matched against the oldest records: each one its data overlaps is shortened from the front by what the new
    // one covers, and dropped once empty, until one does not overlap or the list runs out.
    int Movie_VideoRingTrimStamps(GuestPtr<MovieVideoRing> ring, GuestPtr<MovieStamp> stamp)
    {
        const int32_t slots = ring->stampSlots;
        int32_t index = remainder(wrapAdd(slots, wrapSub(ring->stampNext, ring->stampCount)), slots);
        const int32_t span = static_cast<int32_t>(static_cast<uint32_t>(ring->blocks) << 11);
        if (ring->stampCount <= 0)
            return 0;
        bool again = true;
        do
        {
            const GuestPtr<MovieStamp> record = ring->stamps + index;
            int32_t left = record->length;
            if (left == 0)
                return 0;
            const int32_t length = stamp->length;
            if (length == 0)
                return 0;
            const int32_t start = record->start, at = stamp->start;
            if (remainder(wrapSub(wrapAdd(start, span), at), span) < length)
            {
                const int32_t reach = wrapSub(wrapAdd(at, length), start);
                if (!(left <= reach))
                    left = reach;
                record->start = remainder(wrapAdd(start, left), span);
                record->length = wrapSub(record->length, left);
                if (record->length == 0)
                {
                    if (record->pts >= 0)
                    {
                        record->pts = -1;
                        record->dts = -1;
                        record->start = 0;
                        record->length = 0;
                    }
                    int32_t used = ring->stampCount - 1;
                    if (used < 0)
                        used = 0;
                    ring->stampCount = used;
                }
            }
            else
                again = false;
            index = remainder(index + 1, ring->stampSlots);
        } while (again);
        return 0; // every exit leaves v0 = 0
    }

    PORT_FN(Movie_SetFadeSpeed);
    PORT_FN(Movie_DisplayStop);
    PORT_FN(Movie_DecoderState);
    PORT_FN(Movie_DecoderStop);
    PORT_FN(Movie_ReadRingRelease);
    PORT_FN(Movie_ReadRingInit);
    PORT_FN(Movie_ReadRingTake);
    PORT_FN(Movie_ReadRingSpace);
    PORT_FN(Movie_ReadRingData);
    PORT_FN(Movie_ReadRingAdd);
    PORT_FN(Movie_PictureQueueRelease);
    PORT_FN(Movie_PictureQueueClear);
    PORT_FN(Movie_PictureQueueIsFull);
    PORT_FN(Movie_PictureQueuePop);
    PORT_FN(Movie_PictureQueueInit);
    PORT_FN(Movie_PictureQueueFreeSlot);
    PORT_FN(Movie_PictureQueueFront);
    PORT_FN(Movie_AudioIsPrimed);
    PORT_FN(Movie_AudioSpace);
    PORT_FN(Movie_VideoRingTrimStamps);

    // ---- the IPU's DMA channels

    namespace
    {
        // The memory-to-IPU DMA channel (channel 4) and the controller's enable words.
        constexpr uint32_t kIpuToChcr = 0x1000B400u, kIpuToMadr = 0x1000B410u, kIpuToQwc = 0x1000B420u, kIpuToTadr = 0x1000B430u;
        constexpr uint32_t kDmacEnabler = 0x1000F520u, kDmacEnablew = 0x1000F590u;
        // The IPU's registers and the IPU-to-memory DMA channel (channel 3).
        constexpr uint32_t kIpuCmd = 0x10002000u, kIpuCtrl = 0x10002010u, kIpuBp = 0x10002020u;
        constexpr uint32_t kIpuFromChcr = 0x1000B000u, kIpuFromMadr = 0x1000B010u, kIpuFromQwc = 0x1000B020u;

        // Writes a channel's control word with the whole controller held (bit 16 of the enable word), interrupts off around it.
        void writeChannelControl(uint32_t chcr, uint32_t value)
        {
            sdk::DIntr();
            port::writeHardware32(kDmacEnablew, port::readHardware32(kDmacEnabler) | 0x10000u);
            port::writeHardware32(chcr, value);
            port::writeHardware32(kDmacEnablew, port::readHardware32(kDmacEnabler) & 0xFFFEFFFFu);
            sdk::EIntr();
        }

        // Stops the IPU input channel (5: the direction and chain mode kept, the start bit off).
        void stopIpuDma() { writeChannelControl(kIpuToChcr, 5u); }

        // Unsigned remainder with the EE's rule for a zero divisor (the dividend itself).
        uint32_t remainderUnsigned(uint32_t dividend, uint32_t divisor) { return divisor == 0 ? dividend : dividend % divisor; }
    }

    // The DMA end interrupt of the GIF channel: when a picture's second field was being sent, the picture leaves the queue.
    // Interrupts back on; 0.
    int Movie_DmaEndHandler()
    {
        if (globals::movieSending.get() != 0)
        {
            Movie_PictureQueuePop(globals::moviePictures);
            globals::movieSending.set(0);
        }
        port::g_call.ctx->cop0_status |= 0x10000;
        return 0;
    }

    // Stops the IPU input channel, clears its registers and deletes the ring's semaphore.
    int Movie_VideoRingRelease(GuestPtr<MovieVideoRing> ring)
    {
        stopIpuDma();
        port::writeHardware32(kIpuToQwc, 0u);
        port::writeHardware32(kIpuToMadr, 0u);
        port::writeHardware32(kIpuToTadr, 0u);
        sdk::DeleteSema(ring->sema);
        return 1;
    }

    // Empties the ring and its stamp list (every record free), chains its blocks as REF tags (and a closing NEXT tag back to the
    // first), and points the IPU input channel at them, stopped.
    int Movie_VideoRingClear(GuestPtr<MovieVideoRing> ring)
    {
        ring->head = 0;
        ring->queued = 0;
        ring->pending = 0;
        ring->running = 1;
        ring->stampCount = 0;
        ring->stampNext = 0;
        for (int i = 0; i < ring->stampSlots; ++i)
        {
            const GuestPtr<MovieStamp> stamp = ring->stamps + i;
            stamp->pts = -1;
            stamp->dts = -1;
            stamp->start = 0;
            stamp->length = 0;
        }
        int blocks = 0;
        while (blocks < ring->blocks)
        {
            const uint64_t address = (ring->data.address + static_cast<uint32_t>(blocks) * kBlockBytes) & 0x0FFFFFFFu;
            ring->tags[blocks].tag = (address << 32) | 0x30000080ull;
            ++blocks;
        }
        ring->tags[blocks].tag = (static_cast<uint64_t>(ring->tags.address & 0x0FFFFFFFu) << 32) | 0x20000000ull;
        port::writeHardware32(kIpuToQwc, 0u);
        port::writeHardware32(kIpuToMadr, ring->data.address & 0x0FFFFFFFu);
        port::writeHardware32(kIpuToTadr, ring->tags.address & 0x0FFFFFFFu);
        stopIpuDma();
        return 1;
    }

    namespace
    {
        // A semaphore's parameters as CreateSema takes them.
        struct SemaParam
        {
            int32_t count;
            int32_t maxCount;
            int32_t initCount;
            int32_t waitThreads;
            uint32_t attr;
            uint32_t option;
        };
        static_assert(sizeof(SemaParam) == 0x18);
    }

    // Sets the ring up over `blocks` blocks of 2 KB at `data`, their DMA tags at `tags` (kept as an uncached view) and the
    // `stampSlots` time stamp records at `stamps`; makes its semaphore (one count, one at most) and empties it.
    int Movie_VideoRingInit(GuestPtr<MovieVideoRing> ring, GuestPtr<uint8_t> data, GuestPtr<MovieDmaTag> tags, int blocks, GuestPtr<MovieStamp> stamps,
                            int stampSlots)
    {
        struct Locals
        {
            uint8_t gap_00[0x20];
            SemaParam sema; // +0x20 its count is left as the stack had it, as in the original
            uint8_t gap_38[8];
        };
        static_assert(offsetof(Locals, sema) == 0x20 && sizeof(Locals) == 0x40);
        port::GuestFrameOf<Locals> frame;
        ring->data = data;
        ring->tags = GuestPtr<MovieDmaTag>{(tags.address & 0x0FFFFFFFu) | 0x20000000u};
        ring->blocks = blocks;
        ring->size = blocks << 11;
        ring->stamps = stamps;
        ring->stampSlots = stampSlots;
        frame->sema.initCount = 1;
        frame->sema.maxCount = 1;
        ring->sema = sdk::CreateSema(frame.at(&Locals::sema).address);
        Movie_VideoRingClear(ring);
        ring->total = 0;
        return 1;
    }

    // Marks the slot just decoded as ready to show (state 2), counts it and moves on round the queue.
    void Movie_PictureQueuePush(GuestPtr<MoviePictureQueue> queue)
    {
        sdk::DIntr();
        queue->records[queue->write].state = 2;
        queue->count = queue->count + 1;
        queue->write = remainder(queue->write + 1, queue->slots);
        sdk::EIntr();
    }

    int Movie_DecoderRelease(GuestPtr<MovieDecoder> decoder)
    {
        Movie_VideoRingRelease(inputOf(decoder));
        sdk::sceMpegDelete(mpegOf(decoder));
        return 1;
    }

    int Movie_DecoderAddStreamCallback(GuestPtr<MovieDecoder> decoder, int stream, int channel, int callback, int data)
    {
        sdk::sceMpegAddStrCallback(mpegOf(decoder), stream, channel, callback, data);
        return 1;
    }

    namespace
    {
        // The subtitle packet: a glyph cell per character (0x100 bytes each), 52 to a line, three lines. Each cell's REF tag at
        // +0x50 points (+0x54) at the glyph's own packet.
        constexpr int kSubtitleColumns = 0x34, kSubtitleRows = 3;
        constexpr uint32_t kCellBytes = 0x100u, kCellGlyph = 0x54u;
    }

    // Lays the subtitle `text` (a newline pads its line out with spaces to the next multiple of 52 columns) into the 3 x 52
    // characters at kMovieSubtitleText, and gives each of the 156 cells the glyph of its character (the empty glyph, 0, past the
    // text's end).
    void Movie_LayoutSubtitle(GuestPtr<char> text)
    {
        constexpr uint32_t kLine = globals::kMovieSubtitleText;
        port::store<uint8_t>(kLine, 0);
        int length = 0;
        for (; *text != 0; ++text)
        {
            if (*text != '\n')
            {
                port::store<uint8_t>(kLine + static_cast<uint32_t>(length), static_cast<uint8_t>(*text));
                ++length;
                continue;
            }
            const int next = (length / kSubtitleColumns + 1) * kSubtitleColumns;
            while (length < next)
            {
                port::store<uint8_t>(kLine + static_cast<uint32_t>(length), 0x20);
                ++length;
            }
        }
        port::store<uint8_t>(kLine + static_cast<uint32_t>(length), 0);
        uint32_t read = kLine;
        uint32_t cell = globals::movieSubtitleCells.get();
        for (int row = 0; row < kSubtitleRows; ++row)
            for (int column = 0; column < kSubtitleColumns; ++column)
            {
                const uint8_t c = port::load<uint8_t>(read);
                if (c != 0)
                    ++read;
                port::store<int32_t>(cell + kCellGlyph, Font_GetGlyph(c));
                cell += kCellBytes;
            }
    }

    namespace
    {
        // A SIF DMA transfer as sceSifSetDma takes it.
        struct SifTransfer
        {
            uint32_t data;
            uint32_t destination;
            uint32_t size;
            uint32_t mode;
        };

        // Starts one transfer from its slot in the caller's frame (after a cache flush) and waits until it is done.
        void sendToIop(GuestPtr<SifTransfer> slot, uint32_t data, uint32_t destination, uint32_t size)
        {
            *slot = SifTransfer{data, destination, size, 0u};
            sdk::FlushCache(0);
            const uint32_t id = sdk::sceSifSetDma(slot.address, 1);
            while (sdk::sceSifDmaStat(id) >= 0)
            {
            }
        }
    }

    // Copies the EE's data (two pieces: ee0 then ee1) into the IOP's area (two pieces: a ring's end and its start), one SIF
    // transfer at a time. The EE side is first cut down to what the IOP side holds; the pieces are then split where the IOP's
    // two parts meet. Returns how many bytes went.
    int Movie_CopyToIop(int iop0, int iopSize0, int iop1, int iopSize1, int ee0, int eeSize0, int ee1, int eeSize1)
    {
        struct Locals
        {
            uint8_t gap_00[0x90];
            SifTransfer transfers[8]; // +0x90 one slot per place a transfer can start from
        };
        static_assert(offsetof(Locals, transfers) == 0x90 && sizeof(Locals) == 0x110);
        port::GuestFrameOf<Locals> frame;
        const auto send = [&](int slot, int data, int destination, int size) {
            sendToIop(frame.at(&Locals::transfers) + slot, static_cast<uint32_t>(data), static_cast<uint32_t>(destination), static_cast<uint32_t>(size));
        };
        if (iopSize0 + iopSize1 < eeSize0 + eeSize1)
        {
            const int over = (eeSize0 + eeSize1) - (iopSize0 + iopSize1);
            if (over < eeSize1)
                eeSize1 -= over;
            else
            {
                eeSize0 -= over - eeSize1;
                eeSize1 = 0;
            }
        }
        const int rest = iopSize0 - eeSize0;
        if (eeSize0 >= iopSize0)
        {
            if (iopSize0 > 0)
                send(0, ee0, iop0, iopSize0);
            if (eeSize0 - iopSize0 > 0)
                send(1, ee0 + iopSize0, iop1, eeSize0 - iopSize0);
            if (eeSize1 > 0)
                send(2, ee1, (iop1 + eeSize0) - iopSize0, eeSize1);
        }
        else if (eeSize1 < rest)
        {
            if (eeSize0 > 0)
                send(6, ee0, iop0, eeSize0);
            if (eeSize1 > 0)
                send(7, ee1, iop0 + eeSize0, eeSize1);
        }
        else
        {
            if (eeSize0 > 0)
                send(3, ee0, iop0, eeSize0);
            if (rest > 0)
                send(4, ee1, iop0 + eeSize0, rest);
            if (eeSize1 - rest > 0)
                send(5, (ee1 + iopSize0) - eeSize0, iop1, eeSize1 - rest);
        }
        return eeSize0 + eeSize1;
    }

    namespace
    {
        // Where the picture's texture sits in GS memory and how wide its buffer is: it starts after the two display buffers (the
        // screen width rounded up to 64 pixels, times half the screen height rounded up to 32 lines, twice, in blocks of 64
        // words), and its buffer is the picture's width rounded up to 64 pixels. Each division rounds toward zero, as the
        // original's do.
        struct MovieTexture
        {
            int32_t base;  // the block address (BITBLTBUF.DBP, TEX0.TBP0)
            int64_t width; // in 64-pixel units (BITBLTBUF.DBW, TEX0.TBW)
        };

        MovieTexture movieTexture()
        {
            const int32_t screenWidth = globals::movieScreenWidth.get(), screenHeight = globals::movieScreenHeight.get();
            const int32_t lines = ((screenHeight / 2 + 0x1F) / 32) << 5;
            const int32_t columns = ((screenWidth + 0x3F) / 64) << 6;
            const int32_t product = static_cast<int32_t>(static_cast<uint32_t>(columns) * static_cast<uint32_t>(lines));
            const int32_t base = static_cast<int32_t>(static_cast<uint32_t>(product) << 1) / 64;
            const int32_t unit = (globals::moviePictureWidth.get() + 0x3F) / 64;
            int64_t width = (static_cast<int64_t>(unit) << 38) >> 38;
            const int32_t scaled = static_cast<int32_t>(static_cast<uint32_t>(unit) << 6);
            if (scaled < 0)
                width = (scaled + 0x3F) >> 6;
            return {base, width};
        }

        // A sprite corner at (x, y) in the GS's 12.4 fixed point (XYZ2: x in bits 0 to 15, y in 16 to 31).
        uint64_t corner(int32_t x, int32_t y) { return static_cast<uint64_t>(static_cast<int64_t>(x)) | (static_cast<uint64_t>(static_cast<int64_t>(y)) << 16); }

        // The screen's centre is at 0x800 in the GS's drawing space: the picture area's top left, in 1/16 pixels.
        int32_t screenLeft() { return (0x800 - globals::movieScreenWidth.get() / 2) * 16; }
        int32_t screenTop() { return (0x800 - (globals::movieScreenHeight.get() / 2) / 2) * 16; }

        port::Quad quadAt(uint32_t at) { return port::Quad{port::load<uint64_t>(at), port::load<uint64_t>(at + 8u)}; }
    }

    // Builds at `packet` the GIF packet that shows one decoded picture (`image`, in 16 x 16 macroblocks of 1 KB, a column of them
    // after another): unless `drawOnly`, the transfer set-up (BITBLTBUF, TRXREG) and per macroblock its position (TRXPOS, TRXDIR)
    // and a REF to its pixels; in every case the closing part that draws the texture as a sprite over the screen (TEX0, PRIM, the
    // texture's corners from `width` and `height`, the picture's own size).
    void Movie_BuildPicturePacket(uint32_t packet, uint32_t image, int drawOnly, int width, int height)
    {
        struct Locals
        {
            uint8_t gap_00[0xAC];
            int32_t height;       // +0xAC kept, as the original does
            GifPacket packet;     // +0xB0
            uint64_t uploadTag[2]; // +0xC0
            uint64_t drawTag[2];  // +0xD0
        };
        static_assert(offsetof(Locals, packet) == 0xB0 && offsetof(Locals, drawTag) == 0xD0 && sizeof(Locals) == 0xE0);
        port::GuestFrameOf<Locals> frame;
        const uint32_t pk = frame.at(&Locals::packet).address;
        frame->uploadTag[0] = port::load<uint64_t>(globals::kMovieUploadTag);
        frame->uploadTag[1] = port::load<uint64_t>(globals::kMovieUploadTag + 8u);
        frame->drawTag[0] = port::load<uint64_t>(globals::kMovieDrawTag);
        frame->drawTag[1] = port::load<uint64_t>(globals::kMovieDrawTag + 8u);
        frame->height = height;
        const int columns = width >> 4, rows = height >> 4;
        sdk::sceGifPkInit(pk, (packet & 0x0FFFFFFFu) | 0x20000000u);
        sdk::sceGifPkReset(pk);
        const uint32_t uploadTag = frame.at(&Locals::uploadTag).address, drawTag = frame.at(&Locals::drawTag).address;
        if (drawOnly == 0)
        {
            const MovieTexture texture = movieTexture();
            sdk::sceGifPkCnt(pk);
            sdk::sceGifPkOpenGifTag(pk, quadAt(uploadTag));
            sdk::sceGifPkAddGsAD(pk, kGsBitbltbuf, (static_cast<uint64_t>(static_cast<uint32_t>(texture.base)) << 32) |
                                                      (static_cast<uint64_t>(static_cast<uint32_t>(texture.width)) << 48));
            sdk::sceGifPkAddGsAD(pk, kGsTrxreg, 0x1000000010ull); // 16 x 16
            sdk::sceGifPkCloseGifTag(pk);
            uint32_t source = image;
            for (int column = 0; column < columns; ++column)
                for (int row = 0; row < rows; ++row)
                {
                    sdk::sceGifPkCnt(pk);
                    sdk::sceGifPkOpenGifTag(pk, quadAt(uploadTag));
                    sdk::sceGifPkAddGsAD(pk, kGsTrxpos, (static_cast<uint64_t>(static_cast<uint32_t>(column * 0x10)) << 32) |
                                                           (static_cast<uint64_t>(static_cast<uint32_t>(row * 0x10)) << 48));
                    sdk::sceGifPkAddGsAD(pk, kGsTrxdir, 0);
                    sdk::sceGifPkCloseGifTag(pk);
                    const uint32_t reserved = sdk::sceGifPkReserve(pk, 4);
                    port::store<uint64_t>(reserved, 0x0800000000000040ull); // an IMAGE GIF tag of 0x40 quadwords
                    port::store<uint64_t>(reserved + 8u, 0ull);
                    sdk::sceGifPkRef(pk, source & 0x0FFFFFFFu, 0x40);
                    source += 0x400u;
                }
        }
        const int32_t left = screenLeft();
        const int32_t halfHeight = globals::movieScreenHeight.get() / 2;
        const int32_t top = screenTop();
        const int32_t screenWidth = globals::movieScreenWidth.get();
        sdk::sceGifPkEnd(pk);
        sdk::sceGifPkOpenGifTag(pk, quadAt(drawTag));
        sdk::sceGifPkAddGsAD(pk, kGsTexflush, 0);
        sdk::sceGifPkAddGsAD(pk, kGsTex1, 0x60);
        const MovieTexture texture = movieTexture();
        sdk::sceGifPkAddGsAD(pk, kGsTex0, (static_cast<uint64_t>(texture.width) << 14) | static_cast<uint64_t>(static_cast<int64_t>(texture.base)) | 0xAA8000000ull);
        sdk::sceGifPkAddGsAD(pk, kGsPrim, 0x116); // a textured sprite, UV coordinates
        sdk::sceGifPkAddGsAD(pk, kGsUv, 0x80008);
        sdk::sceGifPkAddGsAD(pk, kGsXyz2, corner(left, top));
        sdk::sceGifPkAddGsAD(pk, kGsUv, static_cast<uint64_t>(static_cast<int64_t>(width * 16 + 8)) |
                                            (static_cast<uint64_t>(static_cast<int64_t>(height * 16 + 8)) << 16));
        sdk::sceGifPkAddGsAD(pk, kGsXyz2, corner(left + screenWidth * 16, top + halfHeight * 16 + 1));
        sdk::sceGifPkCloseGifTag(pk);
        sdk::sceGifPkTerminate(pk);
    }

    // Builds the subtitle's DMA packet once, at kMovieSubtitlePacket: a header (the glyph sheet's upload from kMovieGlyphSheet,
    // then the colour and texture state), the 3 x 52 glyph cells (an empty glyph each; its texture and the two corner vertices,
    // 0xC0 apart across from x 0x6CA0 and 0xB0 per line from y 0x8440), and a closing part. The first cell's address is kept in
    // movieSubtitleCells for mm_Movie_LayoutSubtitle, which fills the glyphs. The cell's TEX0 word is what the original's
    // field-by-field edits come to: 0x4004B005'55406581.
    void Movie_BuildSubtitlePacket()
    {
        constexpr uint32_t kHeader = globals::kMovieSubtitlePacket;
        const auto words = [](uint32_t at, std::initializer_list<uint32_t> list) {
            for (const uint32_t word : list)
            {
                port::store<uint32_t>(at, word);
                at += 4;
            }
        };
        words(kHeader + 0x00u, {0x10000008u, 0u, 0x11000000u, 0x50000008u});
        words(kHeader + 0x10u, {0x6u, 0x10000000u, 0xEu, 0u});
        words(kHeader + 0x20u, {0x44u, 0x10000020u, 0x42u, 0u});
        words(kHeader + 0x30u, {0xFu, 0x10000000u, 0x47u, 0u});
        words(kHeader + 0x40u, {0u, 0u, 0x51u, 0u});
        words(kHeader + 0x50u, {0x8u, 0x2u, 0x52u, 0u});
        words(kHeader + 0x60u, {0u, 0x12580u, 0x50u, 0u});
        words(kHeader + 0x70u, {0u, 0u, 0x53u, 0u});
        words(kHeader + 0x80u, {0x8004u, 0x8000000u, 0u, 0u});
        words(kHeader + 0x90u, {0x30000004u, globals::kMovieGlyphSheet & 0x7FFFFFFFu, 0u, 0x50000004u});
        words(kHeader + 0xA0u, {0x10000002u, 0u, 0x11000000u, 0x50000002u});
        words(kHeader + 0xB0u, {0x8001u, 0x10000000u, 0xEu, 0u});
        words(kHeader + 0xC0u, {0xCu, 0x16u, 0x52u, 0u});
        words(kHeader + 0xD0u, {0x10000003u, 0u, 0x11000000u, 0x50000003u});
        words(kHeader + 0xE0u, {0x8002u, 0x10000000u, 0xEu, 0u});
        words(kHeader + 0xF0u, {0x4C00Au, 0x54u, 0x8u, 0u});
        words(kHeader + 0x100u, {0x80808080u, 0x3F800000u, 0x1u, 0u});
        uint32_t cell = kHeader + 0x110u;
        globals::movieSubtitleCells.set(cell);
        const int32_t depth = sdk::fptosi(ps2f(std::bit_cast<float>(0x4B742400u)));
        int32_t top = 0x8440, bottom = 0x84F0;
        for (int row = 0; row < kSubtitleRows; ++row)
        {
            int32_t left = 0x6CA0;
            for (int column = 0; column < kSubtitleColumns; ++column)
            {
                words(cell + 0x00u, {0x10000004u, 0u, 0x11000000u, 0x50000004u});
                words(cell + 0x10u, {2u, 0x10000000u, 0xEu, 0u});
                words(cell + 0x20u, {0u, 0x14012581u, 0x50u, 0u});
                words(cell + 0x30u, {0u, 0u, 0x53u, 0u});
                words(cell + 0x40u, {0x8009u, 0x08000000u, 0u, 0u});
                words(cell + 0x50u, {0x30000009u, 0u, 0u, 0x50000009u});
                port::store<int32_t>(cell + kCellGlyph, Font_GetGlyph(0));
                words(cell + 0x60u, {0x10000002u, 0u, 0x11000000u, 0x50000002u});
                words(cell + 0x70u, {0x8001u, 0x10000000u, 0xEu, 0u});
                words(cell + 0x80u, {0u, 0u, 0x3Fu, 0u});
                words(cell + 0x90u, {0x10000006u, 0u, 0x11000000u, 0x50000006u});
                words(cell + 0xA0u, {0x8001u, 0x502B4000u, 0x52526u, 0u});
                if (left < 0 || left + 0xC0 >= 0x10000)
                    left = 0;
                words(cell + 0xB0u, {0x55406581u, 0x4004B005u, 6u, 0u}); // TEX0
                words(cell + 0xC0u, {0u, 0u, 0u, 0u});
                words(cell + 0xD0u, {static_cast<uint32_t>(left), static_cast<uint32_t>(top), static_cast<uint32_t>(depth), 0xFFu});
                words(cell + 0xE0u, {0x3EC00000u, 0x3F300000u, 0u, 0u});
                words(cell + 0xF0u, {static_cast<uint32_t>(left + 0xC0), static_cast<uint32_t>(bottom), static_cast<uint32_t>(depth), 0xFFu});
                cell += kCellBytes;
                left += 0xC0;
            }
            top += 0xB0;
            bottom += 0xB0;
        }
        words(cell + 0x00u, {0x10000002u, 0u, 0x11000000u, 0x50000002u});
        words(cell + 0x10u, {0x8001u, 0x10000000u, 0xEu, 0u});
        words(cell + 0x20u, {0u, 0u, 8u, 0u});
        words(cell + 0x30u, {0x60000000u, 0u, 0u, 0u});
        port::store<uint8_t>(globals::kMovieSubtitleText, 0);
    }

    PORT_FN(Movie_BuildPicturePacket);
    PORT_FN(Movie_BuildSubtitlePacket);
    PORT_FN(Movie_DmaEndHandler);
    PORT_FN(Movie_VideoRingRelease);
    PORT_FN(Movie_VideoRingClear);
    PORT_FN(Movie_VideoRingInit);
    PORT_FN(Movie_PictureQueuePush);
    PORT_FN(Movie_DecoderRelease);
    PORT_FN(Movie_DecoderAddStreamCallback);
    PORT_FN(Movie_LayoutSubtitle);
    PORT_FN(Movie_CopyToIop);

    // ---- the movie's threads, the sound driver and the file

    // The other threads of the same priority run.
    void Movie_Yield() { sdk::RotateThreadReadyQueue(1); }

    void Movie_Error(int message) { sdk::printf(globals::kMovieLogError, message); }

    // The MPEG library's error callback: the message is logged, the decoder goes on.
    int Movie_OnError(int, GuestPtr<MovieErrorData> error)
    {
        sdk::printf(globals::kMovieLogMessage, error->message.address);
        return 1;
    }

    // Frees the IOP buffer and the silence block.
    int Movie_AudioRelease(GuestPtr<MovieAudioStream> audio)
    {
        sdk::sceSifFreeSysMemory(audio->iopBuffer);
        sdk::sceSifFreeSysMemory(audio->iopSilence);
        return 1;
    }

    // Waits until the field shown is not `field`, then shows the movie (display on, no misses, the vblank count from 0).
    int Movie_DisplayStart(int field)
    {
        int64_t shown;
        do
            shown = sdk::sceGsSyncV(0);
        while (static_cast<int64_t>(field) == shown);
        globals::movieDisplayOn.set(1);
        globals::movieMisses.set(0);
        globals::movieVblanks.set(0);
        return static_cast<int>(shown);
    }

    // The sound driver's master volume: both cores, left and right.
    void Movie_SetVolume(int volume)
    {
        for (uint32_t core = 0; core < 2u; ++core)
        {
            sdk::sceSdRemote(1, 0x8010, core | 0x980u, volume);
            sdk::sceSdRemote(1, 0x8010, core | 0xA80u, volume);
        }
    }

    namespace
    {
        // Start and resume the same way: both cores' volume to full, then the stream over the IOP buffer (its size rounded down
        // to 1 KB) from the buffer plus resumeAt (always 0 by then: mm_Movie_AudioStop clears it); the state becomes 2 (playing).
        void startStream(GuestPtr<MovieAudioStream> audio)
        {
            sdk::sceSdRemote(1, 0x8010, 0xF80, 0x7FFF);
            sdk::sceSdRemote(1, 0x8010, 0x1080, 0x7FFF);
            const int32_t size = audio->iopSize;
            const int32_t kilobytes = (size >= 0 ? size : size + 0x3FF) >> 10;
            sdk::sceSdRemote(1, 0x80E0, 0, 0x13, audio->iopBuffer, static_cast<uint32_t>(kilobytes) << 10, audio->iopBuffer + static_cast<uint32_t>(audio->resumeAt));
            audio->state = 2;
        }
    }

    void Movie_AudioStart(GuestPtr<MovieAudioStream> audio) { startStream(audio); }
    void Movie_AudioResume(GuestPtr<MovieAudioStream> audio) { startStream(audio); }

    // Stops the stream: volume 0, the driver's position noted in resumeAt (24 bits, from the buffer's start; cleared again below
    // with the other counters), the silence block played, the state back to 0.
    void Movie_AudioStop(GuestPtr<MovieAudioStream> audio)
    {
        audio->state = 3;
        sdk::sceSdRemote(1, 0x8010, 0xF80, 0);
        sdk::sceSdRemote(1, 0x8010, 0x1080, 0);
        const int64_t position = sdk::sceSdRemote(1, 0x80E0, 0, 2, 0, 0);
        audio->resumeAt = static_cast<int32_t>(static_cast<uint32_t>(position & 0xFFFFFF) - audio->iopBuffer);
        sdk::sceSdRemote(1, 0x80D0, 0, 0, audio->iopSilence, 0x4000, 0x800);
        audio->state = 0;
        audio->headerFill = 0;
        audio->write = 0;
        audio->fill = 0;
        audio->total = 0;
        audio->sent = 0;
        audio->iopWrite = 0;
        audio->resumeAt = 0;
    }

    // The stream's data arrives as the 40-byte header (state 0, logged once complete) and then PCM, which the ring takes.
    void Movie_AudioAdd(GuestPtr<MovieAudioStream> audio, uint32_t size)
    {
        if (audio->state == 0)
        {
            uint32_t taken = 0x28u - static_cast<uint32_t>(audio->headerFill);
            if (!(taken < size))
                taken = size;
            audio->headerFill = static_cast<int32_t>(static_cast<uint32_t>(audio->headerFill) + taken);
            if (!(static_cast<uint32_t>(audio->headerFill) < 0x28u))
            {
                audio->state = 1;
                sdk::printf(globals::kMovieLogAudioTitle);
                const MovieAudioHeader &h = audio->header;
                const auto tag = [](const char *chars, int i) { return static_cast<int32_t>(static_cast<int8_t>(chars[i])); };
                sdk::printf(globals::kMovieLogAudioHeader, tag(h.tag, 0), tag(h.tag, 1), tag(h.tag, 2), tag(h.tag, 3), h.headerSize, h.format, h.rate,
                            h.channels, h.interleave, h.loopStart, h.loopEnd);
                sdk::printf(globals::kMovieLogAudioBody, tag(h.bodyTag, 0), tag(h.bodyTag, 1), tag(h.bodyTag, 2), tag(h.bodyTag, 3), h.bodySize);
            }
            size -= taken;
        }
        audio->write = remainder(static_cast<int32_t>(static_cast<uint32_t>(audio->write) + size), audio->size);
        audio->fill = static_cast<int32_t>(static_cast<uint32_t>(audio->fill) + size);
        audio->total = static_cast<int32_t>(static_cast<uint32_t>(audio->total) + size);
    }

    // Closes the file: the disc stream stopped and its buffer freed, or the ordinary file closed.
    int Movie_FileClose(GuestPtr<MovieFile> file)
    {
        if (file->fromDisc != 0)
        {
            sdk::sceCdStStop();
            sdk::sceSifFreeSysMemory(file->streamBuffer);
        }
        else
            sdk::sceClose(file->fd);
        return 1;
    }

    // Reads `size` bytes into `buffer`: from the disc stream in sectors (the result in bytes; an error sets movieReadError), or an
    // ordinary read.
    int Movie_FileRead(GuestPtr<MovieFile> file, int buffer, int size)
    {
        if (file->fromDisc == 0)
            return sdk::sceRead(file->fd, static_cast<uint32_t>(buffer), size);
        port::GuestLocal<int32_t> error;
        const int sectors = sdk::sceCdStRead(size >> 11, static_cast<uint32_t>(buffer), 1, error.ptr().address);
        if (*error != 0)
            globals::movieReadError.set(1);
        return static_cast<int>(static_cast<uint32_t>(sectors) << 11);
    }

    // ---- the video ring, under its semaphore

    // Rounds the pending bytes up to a whole block.
    void Movie_VideoRingPadBlock(GuestPtr<MovieVideoRing> ring)
    {
        sdk::WaitSema(ring->sema);
        const int32_t sum = ring->pending + 0x7FF;
        const int32_t blocks = (sum >= 0 ? sum : sum + 0x7FF) >> 11;
        ring->pending = static_cast<int32_t>(static_cast<uint32_t>(blocks) << 11);
        sdk::SignalSema(ring->sema);
    }

    // The bytes waiting for the decoder: the queued blocks and the pending bytes.
    int Movie_VideoRingBytes(GuestPtr<MovieVideoRing> ring)
    {
        sdk::WaitSema(ring->sema);
        const uint32_t count = static_cast<uint32_t>(ring->pending) + (static_cast<uint32_t>(ring->queued) << 11);
        sdk::SignalSema(ring->sema);
        return static_cast<int>(count);
    }

    // The bytes put: the pending bytes and the total grow.
    void Movie_VideoRingAdd(GuestPtr<MovieVideoRing> ring, int size)
    {
        sdk::WaitSema(ring->sema);
        ring->pending = wrapAdd(ring->pending, size);
        ring->total = ring->total + static_cast<uint64_t>(static_cast<int64_t>(size));
        sdk::SignalSema(ring->sema);
    }

    // Where the next bytes go: up to two pieces (pointer and length each) round the ring, the second used only when the free
    // space wraps. Two blocks are always left free.
    void Movie_VideoRingSpace(GuestPtr<MovieVideoRing> ring, GuestPtr<int32_t> ptr0, GuestPtr<int32_t> len0, GuestPtr<int32_t> ptr1, GuestPtr<int32_t> len1)
    {
        sdk::WaitSema(ring->sema);
        const int32_t used = ring->head + ring->queued;
        const int32_t position = remainder(static_cast<int32_t>((static_cast<uint32_t>(used) << 11) + static_cast<uint32_t>(ring->pending)), ring->size);
        const int32_t free =
            static_cast<int32_t>(((static_cast<uint32_t>(ring->blocks) - 2u - static_cast<uint32_t>(ring->queued)) << 11) - static_cast<uint32_t>(ring->pending));
        if (ring->size - position < free)
        {
            *ptr0 = static_cast<int32_t>(ring->data.address + static_cast<uint32_t>(position));
            *len0 = ring->size - position;
            *ptr1 = static_cast<int32_t>(ring->data.address);
            *len1 = free - (ring->size - position);
        }
        else
        {
            *ptr0 = static_cast<int32_t>(ring->data.address + static_cast<uint32_t>(position));
            *len0 = free;
            *ptr1 = 0;
            *len1 = 0;
        }
        sdk::SignalSema(ring->sema);
    }

    // Adds a time stamp record unless the list is full (1 when there was room). Older records it overlaps are trimmed first; a
    // record with neither stamp set is not kept.
    int Movie_VideoRingAddStamp(GuestPtr<MovieVideoRing> ring, GuestPtr<MovieStamp> stamp)
    {
        int result = 0;
        sdk::WaitSema(ring->sema);
        if (ring->stampCount < ring->stampSlots)
        {
            Movie_VideoRingTrimStamps(ring, stamp);
            const int64_t pts = stamp->pts;
            result = 1;
            if (pts >= 0 || stamp->dts >= 0)
            {
                const GuestPtr<MovieStamp> entry = ring->stamps + ring->stampNext;
                entry->pts = pts;
                entry->dts = stamp->dts;
                entry->start = stamp->start;
                entry->length = stamp->length;
                ring->stampCount = wrapAdd(ring->stampCount, 1);
                ring->stampNext = remainder(ring->stampNext + 1, ring->stampSlots);
            }
        }
        sdk::SignalSema(ring->sema);
        return result;
    }

    // Takes the oldest record whose data the IPU has reached (its position in the ring, from the input channel's address less
    // what the IPU holds); the stamps are all ones when there is none. Always 1.
    int Movie_VideoRingTakeStamp(GuestPtr<MovieVideoRing> ring, GuestPtr<MovieStamp> stamp)
    {
        const uint32_t madr = port::readHardware32(kIpuToMadr);
        const uint32_t bp = port::readHardware32(kIpuBp);
        bool found = false;
        sdk::WaitSema(ring->sema);
        const uint32_t saved = ring->ipuPosition;
        const int32_t size = static_cast<int32_t>(static_cast<uint32_t>(ring->blocks) << 11);
        stamp->pts = -1;
        stamp->dts = -1;
        const uint32_t held = ((bp >> 16) & 3u) + ((bp >> 8) & 0xFu);
        const int32_t where = static_cast<int32_t>(static_cast<uint32_t>(size) + (madr - (held << 4) + ((saved & 0x7Fu) >> 3)));
        const int32_t count = ring->stampCount;
        const int32_t next = ring->stampNext;
        const int32_t position = static_cast<int32_t>(remainderUnsigned(static_cast<uint32_t>(where) - ring->data.address, static_cast<uint32_t>(size)) + static_cast<uint32_t>(size));
        for (int32_t i = 0; i < count && !found; ++i)
        {
            const int32_t slots = ring->stampSlots;
            const GuestPtr<MovieStamp> entry = ring->stamps + remainder(slots + (next - count) + i, slots);
            const int32_t start = entry->start;
            const int32_t length = entry->length;
            if (remainder(position - start, size) < length)
            {
                stamp->pts = entry->pts;
                stamp->dts = entry->dts;
                entry->pts = -1;
                entry->dts = -1;
                found = true;
                const int32_t live = ring->stampCount;
                ring->stampCount = live - (live > 0 ? 1 : live);
            }
        }
        sdk::SignalSema(ring->sema);
        return 1;
    }

    // Stops both IPU channels and keeps what they had reached (the input channel's registers, the output channel's and the IPU's
    // own), so the transfer can go on from there. The IPU is waited on first.
    int Movie_VideoRingStopDma(GuestPtr<MovieVideoRing> ring)
    {
        sdk::WaitSema(ring->sema);
        ring->running = 0;
        stopIpuDma();
        ring->inputAddress = port::readHardware32(kIpuToMadr);
        ring->inputTag = port::readHardware32(kIpuToTadr);
        ring->inputCount = port::readHardware32(kIpuToQwc);
        ring->inputControl = port::readHardware32(kIpuToChcr);
        while ((port::readHardware32(kIpuCtrl) & 0xF0u) != 0)
        {
        }
        writeChannelControl(kIpuFromChcr, 0u);
        ring->outputAddress = port::readHardware32(kIpuFromMadr);
        ring->outputCount = port::readHardware32(kIpuFromQwc);
        ring->outputControl = port::readHardware32(kIpuFromChcr);
        ring->ipuPosition = port::readHardware32(kIpuBp);
        ring->ipuControl = port::readHardware32(kIpuCtrl);
        sdk::SignalSema(ring->sema);
        return 1;
    }

    // The decoder (at `decoder`, the MPEG library's object) with the five callbacks the game answers, state 0, and its video ring.
    int Movie_DecoderInit(GuestPtr<MovieDecoder> decoder, int work, int workSize, GuestPtr<uint8_t> data, GuestPtr<MovieDmaTag> tags, int blocks,
                          GuestPtr<MovieStamp> stamps, int stampSlots)
    {
        const int mpeg = mpegOf(decoder);
        sdk::sceMpegCreate(mpeg, work, workSize);
        sdk::sceMpegAddCallback(mpeg, 0, addr::Movie_OnError, 0);
        sdk::sceMpegAddCallback(mpeg, 1, addr::Movie_OnNoData, 0);
        sdk::sceMpegAddCallback(mpeg, 2, addr::Movie_OnStopDma, 0);
        sdk::sceMpegAddCallback(mpeg, 3, addr::Movie_OnRestartDma, 0);
        sdk::sceMpegAddCallback(mpeg, 5, addr::Movie_OnTimeStamp, 0);
        decoder->state = 0;
        Movie_VideoRingInit(inputOf(decoder), data, tags, blocks, stamps, stampSlots);
        return 1;
    }

    PORT_FN(Movie_Yield);
    PORT_FN(Movie_Error);
    PORT_FN(Movie_OnError);
    PORT_FN(Movie_AudioRelease);
    PORT_FN(Movie_DisplayStart);
    PORT_FN(Movie_SetVolume);
    PORT_FN(Movie_AudioStart);
    PORT_FN(Movie_AudioResume);
    PORT_FN(Movie_AudioStop);
    PORT_FN(Movie_AudioAdd);
    PORT_FN(Movie_FileClose);
    PORT_FN(Movie_FileRead);
    PORT_FN(Movie_VideoRingPadBlock);
    PORT_FN(Movie_VideoRingBytes);
    PORT_FN(Movie_VideoRingAdd);
    PORT_FN(Movie_VideoRingSpace);
    PORT_FN(Movie_VideoRingAddStamp);
    PORT_FN(Movie_VideoRingTakeStamp);
    PORT_FN(Movie_VideoRingStopDma);
    PORT_FN(Movie_DecoderInit);

    // ---- the sound's set-up and sending, the fade, the IPU's restart

    // Sets the movie's sound up: all counters zero, the PCM ring at `ring` (`ringSize` bytes), `iopSize` bytes of IOP memory for
    // the buffer the driver plays and 0x800 bytes of IOP heap for a block of silence (copied there from kMovieSilence); both
    // cores at a quarter volume. 0 when an allocation fails.
    int Movie_AudioInit(GuestPtr<MovieAudioStream> audio, GuestPtr<uint8_t> ring, int ringSize, int iopSize)
    {
        struct Locals
        {
            uint8_t gap_00[0x30];
            SifTransfer silence; // +0x30
        };
        static_assert(offsetof(Locals, silence) == 0x30 && sizeof(Locals) == 0x40);
        port::GuestFrameOf<Locals> frame;
        audio->state = 0;
        audio->headerFill = 0;
        audio->ring = ring;
        audio->write = 0;
        audio->fill = 0;
        audio->size = ringSize;
        audio->total = 0;
        audio->sent = 0;
        audio->iopSize = iopSize;
        audio->iopWrite = 0;
        audio->resumeAt = 0;
        audio->iopBuffer = sdk::sceSifAllocSysMemory(0, iopSize);
        if (audio->iopBuffer == 0)
        {
            sdk::printf(globals::kMovieLogNoIopMemory);
            return 0;
        }
        sdk::printf(globals::kMovieLogIopMemory, audio->iopBuffer, iopSize);
        audio->iopSilence = static_cast<uint32_t>(sdk::sceSifAllocIopHeap(0x800));
        if (static_cast<int32_t>(audio->iopSilence) < 0)
        {
            sdk::printf(globals::kMovieLogNoIopMemory);
            return 0;
        }
        sdk::printf(globals::kMovieLogIopMemory, audio->iopSilence, 0x800);
        sdk::memset(globals::kMovieSilence, 0, 0x800);
        sendToIop(frame.at(&Locals::silence), globals::kMovieSilence, audio->iopSilence, 0x800u);
        for (uint32_t core = 0; core < 2u; ++core)
        {
            sdk::sceSdRemote(1, 0x8010, core | 0x980u, 0x3FFF);
            sdk::sceSdRemote(1, 0x8010, core | 0xA80u, 0x3FFF);
        }
        return 1;
    }

    // Sends the IOP buffer as much PCM as it has room for. While it first fills (state 1) the room is what has not been sent yet;
    // while playing (state 2) it runs from where the last bytes went to 1 KB short of the driver's stream position, in whole KB,
    // in two pieces when it wraps; stopped (3) or still reading the header (0), nothing goes. The EE side is the ring's waiting
    // bytes in whole KB, in two pieces when they wrap. The three other arguments are only the original's working registers (a
    // state outside 0 to 3, which never comes, would pass them on). Returns how many bytes went.
    int Movie_AudioSendToIop(GuestPtr<MovieAudioStream> audio, int iopSize0, int iop1, int iopSize1)
    {
        const int32_t state = audio->state;
        int iop0;
        if (state == 3 || state == 0)
            return 0;
        if (state == 2)
        {
            const int64_t position = sdk::sceSdRemote(1, 0x8100, 0);
            iop1 = static_cast<int>(audio->iopBuffer);
            const int32_t size = audio->iopSize;
            const int32_t filled = audio->iopWrite;
            const int32_t free = remainder(static_cast<int32_t>(static_cast<uint32_t>(position & 0xFFFFFF) - static_cast<uint32_t>(iop1) +
                                                                static_cast<uint32_t>(size) - static_cast<uint32_t>(filled) - 0x400u),
                                           size);
            const int32_t kilobytes = (free >= 0 ? free : free + 0x3FF) >> 10;
            const int32_t room = kilobytes * 0x400;
            iop0 = iop1 + filled;
            iopSize0 = size - filled;
            if (iopSize0 < room)
                iopSize1 = room - iopSize0;
            else
            {
                iopSize0 = room;
                iop1 = 0;
                iopSize1 = 0;
            }
        }
        else if (state == 1)
        {
            const int32_t sent = audio->sent;
            const int32_t size = audio->iopSize;
            iop1 = 0;
            iopSize1 = 0;
            iopSize0 = size - sent;
            iop0 = static_cast<int>(audio->iopBuffer) + remainder(sent, size);
        }
        else
            iop0 = static_cast<int>(audio.address);
        const int32_t ringSize = audio->size;
        const int32_t fill = audio->fill;
        const int32_t ring = static_cast<int32_t>(audio->ring.address);
        const int32_t ee0 = ring + remainder(ringSize + (audio->write - fill), ringSize);
        const int32_t whole = ((fill >= 0 ? fill : fill + 0x3FF) >> 10) * 0x400;
        int32_t first = (ring + ringSize) - ee0;
        if (whole < first)
            first = whole;
        const int32_t second = whole - first;
        int sent = 0;
        if (!(iopSize0 + iopSize1 < 0x400) && !(first + second < 0x400))
            sent = Movie_CopyToIop(iop0, iopSize0, iop1, iopSize1, ee0, first, ring, second);
        audio->fill = wrapSub(audio->fill, sent);
        audio->sent = wrapAdd(audio->sent, sent);
        audio->iopWrite = remainder(wrapAdd(audio->iopWrite, sent), audio->iopSize);
        return sent;
    }

    // The fade overlay: unless there is no fade (speed 0) or it is to end at once (speed 0x4000: the step goes to the end, 0x7F0),
    // builds the packet at kMovieFadePacket that draws a sprite of the fade colour over the picture with the step (in 1/16) as its
    // alpha, moves the step on by the speed (kept within 0 to 0x7F0) and sends the packet on `channel`. -1 when nothing was drawn,
    // else the new step.
    int16_t Movie_SendFade(int channel)
    {
        struct Locals
        {
            uint8_t gap_00[0x70];
            GifPacket packet; // +0x70
            uint64_t tag[2];  // +0x80
        };
        static_assert(offsetof(Locals, packet) == 0x70 && sizeof(Locals) == 0x90);
        port::GuestFrameOf<Locals> frame;
        const uint32_t pk = frame.at(&Locals::packet).address;
        frame->tag[0] = port::load<uint64_t>(globals::kMovieFadeTag);
        frame->tag[1] = port::load<uint64_t>(globals::kMovieFadeTag + 8u);
        const int16_t speed = globals::movieFadeSpeed.get();
        if (speed == 0)
            return -1;
        if (speed == 0x4000)
        {
            globals::movieFadeStep.set(0x7F0);
            return -1;
        }
        sdk::sceGifPkInit(pk, (globals::kMovieFadePacket & 0x0FFFFFFFu) | 0x20000000u);
        sdk::sceGifPkReset(pk);
        sdk::sceGifPkEnd(pk);
        const int32_t width = globals::movieScreenWidth.get();
        const int32_t left = screenLeft();
        const int32_t halfHeight = globals::movieScreenHeight.get() / 2;
        const int32_t top = screenTop();
        const int32_t alpha = (globals::movieFadeStep.get() >> 4) & 0xFF;
        sdk::sceGifPkOpenGifTag(pk, port::Quad{frame->tag[0], frame->tag[1]});
        sdk::sceGifPkAddGsAD(pk, kGsAlpha, 0x2000000044ull);
        sdk::sceGifPkAddGsAD(pk, kGsPrim, 0x46); // a sprite, blended
        const uint64_t colour = port::load<uint8_t>(globals::kMovieFadeColour) | (static_cast<uint64_t>(port::load<uint8_t>(globals::kMovieFadeColour + 1u)) << 8) |
                                (static_cast<uint64_t>(port::load<uint8_t>(globals::kMovieFadeColour + 2u)) << 16);
        sdk::sceGifPkAddGsAD(pk, kGsRgbaq, (static_cast<uint64_t>(alpha & 0xFF) << 24) | colour | 0x100000000ull);
        sdk::sceGifPkAddGsAD(pk, kGsXyz2, corner(left, top));
        sdk::sceGifPkAddGsAD(pk, kGsXyz2, corner(left + width * 16, top + halfHeight * 16));
        sdk::sceGifPkCloseGifTag(pk);
        sdk::sceGifPkTerminate(pk);
        const int32_t next = static_cast<int32_t>(globals::movieFadeStep.get()) + static_cast<int32_t>(globals::movieFadeSpeed.get());
        globals::movieFadeStep.set(static_cast<int16_t>(next));
        if (!(next < 0x7F1))
            globals::movieFadeStep.set(0x7F0);
        if (globals::movieFadeStep.get() < 0)
            globals::movieFadeStep.set(0);
        if (globals::movieFadeStep.get() != -1)
            sdk::sceDmaSend(channel, globals::kMovieFadePacket);
        return globals::movieFadeStep.get();
    }

    // Starts the IPU again from where mm_Movie_VideoRingStopDma left it: the input channel is pointed at the part of the ring the
    // IPU has not taken yet (from the bytes it held: the data address, the tag chain from the block it is in, the quadword count),
    // the output channel goes on where it stood, and the IPU is told to skip the bits it had already used. The ring's head and
    // queued count follow when the IPU has moved on a block. Always 1.
    int Movie_VideoRingRestartDma(GuestPtr<MovieVideoRing> ring)
    {
        sdk::WaitSema(ring->sema);
        const uint32_t bp = ring->ipuPosition, chcr = ring->inputControl, madr = ring->inputAddress, base = ring->data.address;
        const uint32_t held = ((bp >> 16) & 3u) + ((bp >> 8) & 0xFu);
        uint32_t qwc = ring->inputCount + held;
        uint32_t address = madr - held * 16u;
        uint32_t tagAddress = ring->inputTag;
        uint32_t control = chcr | 0x100u;
        const uint32_t skipBits = bp & 0x7Fu;
        const uint32_t blocks = static_cast<uint32_t>(ring->blocks);
        const auto movedOn = [&](int32_t index) {
            const int32_t behind = remainder(index, static_cast<int32_t>(blocks));
            return behind < 0 || ring->queued <= behind;
        };
        if (address < base)
        {
            qwc = (base - address) >> 4;
            tagAddress = ring->tags.address & 0x0FFFFFFFu;
            address += blocks << 11;
            const uint32_t mode = madr == base ? 0u : (madr == base + (blocks << 11) ? 0u : 3u);
            control = (chcr & 0x0FFFFFFFu) | (mode << 28) | 0x100u;
            if (movedOn(static_cast<int32_t>(blocks - static_cast<uint32_t>(ring->head))))
            {
                ring->head = static_cast<int32_t>(blocks - 1u);
                ring->queued = wrapAdd(ring->queued, 1);
            }
        }
        else
        {
            const uint32_t tags = ring->tags.address;
            const uint32_t end = (tags + (blocks + 1u) * 16u) & 0x0FFFFFFFu;
            const uint32_t madrBlock = madr == end ? 0u : (madr - base) >> 11;
            const uint32_t addressBlock = address == end ? 0u : (address - base) >> 11;
            if (madrBlock != addressBlock)
            {
                qwc = (base + madrBlock * kBlockBytes - address) >> 4;
                tagAddress = (tags + madrBlock * 16u) & 0x0FFFFFFFu;
                const uint32_t position = base + remainderUnsigned(madr - base, blocks << 11);
                const uint32_t expected = base + static_cast<uint32_t>(remainder(wrapAdd(ring->head, ring->queued), static_cast<int32_t>(blocks))) * kBlockBytes;
                const uint32_t mode = position == expected ? 0u : 3u;
                control = (chcr & 0x0FFFFFFFu) | (mode << 28) | 0x100u;
                if (movedOn(static_cast<int32_t>(addressBlock + blocks - static_cast<uint32_t>(ring->head))))
                {
                    ring->head = static_cast<int32_t>(addressBlock);
                    ring->queued = wrapAdd(ring->queued, 1);
                }
            }
        }
        if (ring->outputAddress != 0 && ring->outputCount != 0)
        {
            port::writeHardware32(kIpuFromMadr, ring->outputAddress);
            port::writeHardware32(kIpuFromQwc, ring->outputCount);
            writeChannelControl(kIpuFromChcr, ring->outputControl | 0x100u);
        }
        if (ring->queued != 0)
        {
            while (static_cast<int32_t>(port::readHardware32(kIpuCtrl)) < 0)
            {
            }
            port::writeHardware32(kIpuCmd, skipBits);
            while (static_cast<int32_t>(port::readHardware32(kIpuCtrl)) < 0)
            {
            }
        }
        port::writeHardware32(kIpuToMadr, address);
        port::writeHardware32(kIpuToTadr, tagAddress);
        port::writeHardware32(kIpuToQwc, qwc);
        if (ring->queued != 0)
            writeChannelControl(kIpuToChcr, control);
        port::writeHardware32(kIpuCtrl, ring->ipuControl);
        ring->running = 1;
        sdk::SignalSema(ring->sema);
        return 1;
    }

    PORT_FN(Movie_AudioInit);
    PORT_FN(Movie_AudioSendToIop);
    PORT_FN(Movie_SendFade);
    PORT_FN(Movie_VideoRingRestartDma);

    namespace
    {
        // A thread's parameters as CreateThread takes them.
        struct ThreadParam
        {
            int32_t status;
            uint32_t entry;
            uint32_t stack;
            int32_t stackSize;
            uint32_t gp;
            int32_t priority;
            int32_t currentPriority;
            uint32_t attr;
            uint32_t option;
        };
        static_assert(sizeof(ThreadParam) == 0x24);
    }

    // Opens the movie file `name` ("device:path"). A name without a device is a host0 file. The cdrom0 device is streamed from
    // the disc (the path's slashes turned to backslashes, upper case, and ";1" added when there is no version); any other device
    // is an ordinary file. An ordinary file keeps its descriptor and size; a disc stream its IOP buffer, the disc's file record and
    // the size. 1 when opened, 0 on an error (logged).
    int Movie_FileOpen(GuestPtr<MovieFile> file, GuestPtr<char> name)
    {
        struct Locals
        {
            uint8_t gap_00[0x70];
            char path[0x100];  // +0x70
            char device[0x4C]; // +0x170
            uint8_t mode[4];   // +0x1BC the stream's read mode
        };
        static_assert(offsetof(Locals, device) == 0x170 && offsetof(Locals, mode) == 0x1BC && sizeof(Locals) == 0x1C0);
        port::GuestFrameOf<Locals> frame;
        const uint32_t path = frame.at(&Locals::path).address, device = frame.at(&Locals::device).address;
        const uint32_t colon = sdk::index(name.address, ':');
        if (colon == 0)
        {
            sdk::strcpy(device, globals::kMovieHostDevice);
            file->fromDisc = 0;
            sdk::sprintf(path, globals::kMovieDevicePath, device, name.address);
        }
        else
        {
            const int length = static_cast<int>(colon - name.address);
            sdk::strncpy(device, name.address, length);
            port::store<uint8_t>(device + static_cast<uint32_t>(length), 0);
            if (sdk::strcmp(device, globals::kMovieDiscDevice) == 0)
            {
                const int count = sdk::strlen(colon + 1u);
                file->fromDisc = 1;
                for (int i = 0; i < count; ++i)
                {
                    const uint32_t at = colon + 1u + static_cast<uint32_t>(i);
                    if (port::load<int8_t>(at) == '/')
                        port::store<uint8_t>(at, 0x5C);
                    port::store<uint8_t>(at, static_cast<uint8_t>(sdk::toupper(port::load<int8_t>(at))));
                }
                const uint32_t version = sdk::index(name.address, ';') != 0 ? globals::kMovieNoVersion : globals::kMovieVersion;
                sdk::sprintf(path, globals::kMovieDiscPath, colon + 1u, version);
            }
            else
            {
                file->fromDisc = 0;
                sdk::sprintf(path, globals::kMovieDevicePath, device, colon + 1u);
            }
        }
        sdk::printf(globals::kMovieLogFile, path);
        if (file->fromDisc == 0)
        {
            file->fd = sdk::sceOpen(path, 1);
            if (file->fd < 0)
            {
                sdk::printf(globals::kMovieLogOpenFailed, path);
                return 0;
            }
            file->size = static_cast<int32_t>(sdk::sceLseek(file->fd, 0, 2));
            if (file->size < 0)
            {
                sdk::printf(globals::kMovieLogSizeFailed, path);
                sdk::sceClose(file->fd);
                return 0;
            }
            if (sdk::sceLseek(file->fd, 0, 0) < 0)
            {
                sdk::printf(globals::kMovieLogSeekFailed, path);
                sdk::sceClose(file->fd);
                return 0;
            }
        }
        else
        {
            if (globals::movieDiscReady.get() == 0)
            {
                sdk::sceCdInit(0);
                sdk::sceCdMmode(1);
                sdk::sceCdDiskReady(0);
                globals::movieDiscReady.set(1);
            }
            file->streamBuffer = sdk::sceSifAllocSysMemory(0, 0x28010);
            sdk::sceCdStInit(0x50, 5, (file->streamBuffer + 0xFu) & 0xFFFFFFF0u);
            if (sdk::sceCdSearchFile(file.field(&MovieFile::sector).address, path) == 0)
            {
                sdk::printf(globals::kMovieLogNotOnDisc, path);
                return 0;
            }
            file->size = static_cast<int32_t>(file->discSize);
            frame->mode[0] = 0;
            frame->mode[1] = 0;
            frame->mode[2] = 0;
            sdk::sceCdStStart(file->sector, frame.at(&Locals::mode).address);
        }
        sdk::printf(globals::kMovieLogOpened);
        return 1;
    }

    PORT_FN(Movie_FileOpen);

    // ---- the decoder's wrappers and the MPEG library's callbacks

    void Movie_DecoderInputAdd(GuestPtr<MovieDecoder> decoder, int size) { Movie_VideoRingAdd(inputOf(decoder), size); }

    void Movie_DecoderInputSpace(GuestPtr<MovieDecoder> decoder, GuestPtr<int32_t> ptr0, GuestPtr<int32_t> len0, GuestPtr<int32_t> ptr1, GuestPtr<int32_t> len1)
    {
        Movie_VideoRingSpace(inputOf(decoder), ptr0, len0, ptr1, len1);
    }

    // Records a time stamp pair for the `length` bytes at `start` (an address; the record keeps it relative to the ring's
    // blocks); 1 when the list had room.
    int Movie_DecoderAddStamp(GuestPtr<MovieDecoder> decoder, int64_t pts, int64_t dts, int start, int length)
    {
        struct Locals
        {
            uint8_t gap_00[0x10];
            MovieStamp stamp; // +0x10
            uint8_t gap_28[8];
        };
        static_assert(offsetof(Locals, stamp) == 0x10 && sizeof(Locals) == 0x30);
        port::GuestFrameOf<Locals> frame;
        frame->stamp.pts = pts;
        frame->stamp.dts = dts;
        frame->stamp.start = start - static_cast<int32_t>(decoder->input.data.address);
        frame->stamp.length = length;
        return Movie_VideoRingAddStamp(globals::movieVideoRing, frame.at(&Locals::stamp));
    }

    // The library asks for the time stamps of the data it decodes: taken from the ring.
    int Movie_OnTimeStamp(int, GuestPtr<MovieStampRequest> request)
    {
        struct Locals
        {
            uint8_t gap_00[0x20];
            MovieStamp stamp; // +0x20
            uint8_t gap_38[8];
        };
        static_assert(offsetof(Locals, stamp) == 0x20 && sizeof(Locals) == 0x40);
        port::GuestFrameOf<Locals> frame;
        Movie_VideoRingTakeStamp(globals::movieVideoRing, frame.at(&Locals::stamp));
        request->pts = frame->stamp.pts;
        request->dts = frame->stamp.dts;
        return 1;
    }

    int Movie_OnRestartDma()
    {
        Movie_VideoRingRestartDma(globals::movieVideoRing);
        return 1;
    }

    int Movie_OnStopDma()
    {
        Movie_VideoRingStopDma(globals::movieVideoRing);
        return 1;
    }

    // Drained when the video ring is empty and the decoder holds no reference picture.
    int Movie_DecoderIsDrained(GuestPtr<MovieDecoder> decoder)
    {
        if (Movie_VideoRingBytes(inputOf(decoder)) != 0)
            return 0;
        return sdk::sceMpegIsRefBuffEmpty(mpegOf(decoder)) != 0 ? 1 : 0;
    }

    // After a pause: when a movie plays and was paused, the display goes on and, with sound, so does the stream.
    void Movie_Resume()
    {
        if (globals::moviePlaying.get() != 0 && globals::moviePaused.get() != 0)
        {
            Movie_DisplayStart(1);
            if (globals::movieSoundOn.get() != 0)
                Movie_AudioResume(globals::movieAudio);
            globals::moviePaused.set(0);
        }
    }

    PORT_FN(Movie_DecoderInputAdd);
    PORT_FN(Movie_DecoderInputSpace);
    PORT_FN(Movie_DecoderAddStamp);
    PORT_FN(Movie_OnTimeStamp);
    PORT_FN(Movie_OnRestartDma);
    PORT_FN(Movie_OnStopDma);
    PORT_FN(Movie_DecoderIsDrained);
    PORT_FN(Movie_Resume);

    // The MPEG library has no data left: the other threads run, then the video ring's new blocks are queued for the IPU.
    int Movie_OnNoData()
    {
        Movie_Yield();
        Movie_VideoRingQueueDma(globals::movieVideoRing);
        return 1;
    }

    PORT_FN(Movie_OnNoData);

    // One step of the player: nothing when no movie plays; while paused the state is returned as it is; otherwise the movie ends
    // (the flags cleared and everything closed) when fewer than five bytes are left to demux, the decoder has finished (state
    // 3), or the reading and demuxing stopped. The result is playing plus twice paused.
    int Movie_Update()
    {
        if (globals::moviePlaying.get() == 0)
            return 0;
        if (globals::moviePaused.get() != 0)
            return playerState();
        if (globals::movieBytesToDemux.get() < 5 || Movie_DecoderState(globals::movieDecoder) == 3 || Movie_ReadAndDemux() == 0)
        {
            globals::moviePlaying.set(0);
            globals::moviePaused.set(0);
            Movie_Close();
        }
        return playerState();
    }

    PORT_FN(Movie_Update);

    // ---- the decode thread, the stream callbacks and the end

    namespace
    {
        // A packet in the read ring (`first` bytes at `src`, then `wrapped` bytes from the ring's start) copied into the two areas
        // a ring offers (`len0` bytes at `area0`, then `len1` at `area1`); 0 when they do not hold it all.
        int copyPacket(uint32_t ring, uint32_t src, int first, int wrapped, uint32_t area0, int len0, uint32_t area1, int len1)
        {
            const int total = first + wrapped;
            if (len0 + len1 < total)
                return 0;
            if (!(first < len0))
            {
                sdk::memcpy(area0, src, len0);
                sdk::memcpy(area1, src + static_cast<uint32_t>(len0), first - len0);
                sdk::memcpy(area1 + static_cast<uint32_t>(first - len0), ring, wrapped);
                return total;
            }
            const int room = len0 - first;
            sdk::memcpy(area0, src, first);
            if (wrapped < room)
                sdk::memcpy(area0 + static_cast<uint32_t>(first), ring, wrapped);
            else
            {
                sdk::memcpy(area0 + static_cast<uint32_t>(first), ring, room);
                sdk::memcpy(area1, ring + static_cast<uint32_t>(room), wrapped - room);
            }
            return total;
        }

        // The uncached view of a RAM address (the DMA sees what the CPU wrote).
        uint32_t uncached(uint32_t address) { return (address & 0x0FFFFFFFu) | 0x20000000u; }

        // Where a ring offers room: two areas and their lengths, as the ring's Space function fills them.
        struct Areas
        {
            int32_t area0;
            int32_t area1;
            int32_t length0;
            int32_t length1;
        };
    }

    // The decode thread: both rings emptied, the pictures decoded until the stream ends, then (the vblank handler showing the
    // last ones meanwhile) the picture queue waited on until it is empty, and the decoder marked finished (state 3).
    void Movie_DecodeThread(GuestPtr<MovieDecoder> decoder)
    {
        Movie_VideoRingClear(inputOf(decoder));
        Movie_PictureQueueClear(globals::moviePictures);
        Movie_DecodeLoop(decoder);
        while (globals::moviePictures->count != 0)
            port::checkpoint(); // the original spins here (calling atanf); the checkpoint gives the other threads the processor
        decoder->state = 3;
    }

    // Puts the sequence end code into the video ring once there is room for its four bytes (across the two areas the ring
    // offers); 0 until then. The first time (state 0) the decoder goes to state 2.
    int Movie_DecoderEndStream(GuestPtr<MovieDecoder> decoder)
    {
        struct Locals
        {
            uint8_t gap_00[0x5C];
            int32_t area0;    // +0x5C
            int32_t area1;    // +0x60
            uint32_t endCode; // +0x64
            int32_t length0;  // +0x68
            int32_t length1;  // +0x6C
        };
        static_assert(offsetof(Locals, area0) == 0x5C && sizeof(Locals) == 0x70);
        port::GuestFrameOf<Locals> frame;
        frame->endCode = port::load<uint32_t>(globals::kMovieSequenceEnd);
        Movie_VideoRingSpace(inputOf(decoder), frame.at(&Locals::area0), frame.at(&Locals::length0), frame.at(&Locals::area1), frame.at(&Locals::length1));
        const int32_t first = frame->length0, second = frame->length1;
        if (first + second < 4)
            return 0;
        const uint32_t area0 = uncached(static_cast<uint32_t>(frame->area0)), area1 = uncached(static_cast<uint32_t>(frame->area1));
        const uint32_t endCode = frame.at(&Locals::endCode).address;
        if (first < 5)
        {
            sdk::memcpy(area0, endCode, first);
            sdk::memcpy(area1, endCode + static_cast<uint32_t>(first), 4 - first);
            sdk::memcpy(area1 + 4u - static_cast<uint32_t>(first), 0u, 0);
        }
        else
        {
            sdk::memcpy(area0, endCode, 4);
            sdk::memcpy(area0 + 4u, 0u, 0);
        }
        Movie_VideoRingAdd(globals::movieVideoRing, 4);
        Movie_VideoRingPadBlock(inputOf(decoder));
        if (decoder->state == 0)
            decoder->state = 2;
        return 1;
    }

    // The stream callback for audio: the packet (after its 4-byte sub-stream header) in the read ring goes to the PCM ring,
    // whichever way either wraps. 1 when it fitted.
    int Movie_OnAudioPacket(int, GuestPtr<MovieStreamData> packet, GuestPtr<MovieReadRing> ring)
    {
        struct Locals
        {
            uint8_t gap_00[0xA0];
            Areas room; // +0xA0
        };
        static_assert(offsetof(Locals, room) == 0xA0 && sizeof(Locals) == 0xB0);
        port::GuestFrameOf<Locals> frame;
        const int32_t ringSize = ring->size;
        const uint32_t ringEnd = ring.address + static_cast<uint32_t>(ringSize);
        uint32_t src = packet->data + 4u;
        if (!(src < ringEnd))
            src -= static_cast<uint32_t>(ringSize);
        const int32_t payload = packet->length - 4;
        int32_t first = static_cast<int32_t>(ringEnd - src);
        if (payload < first)
            first = payload;
        const int32_t wrapped = payload - first;
        const GuestPtr<Areas> room = frame.at(&Locals::room);
        Movie_AudioSpace(globals::movieAudio, room.field(&Areas::area0), room.field(&Areas::length0), room.field(&Areas::area1), room.field(&Areas::length1));
        const int total = copyPacket(ring.address, src, first, wrapped, static_cast<uint32_t>(room->area0), room->length0, static_cast<uint32_t>(room->area1),
                                     room->length1);
        Movie_AudioAdd(globals::movieAudio, static_cast<uint32_t>(total));
        return total > 0 ? 1 : 0;
    }

    // The stream callback for video: the same for the packet and the video ring (through the uncached view), then the packet's
    // time stamps are recorded for where it starts (an error is logged when the list is full).
    int Movie_OnVideoPacket(int, GuestPtr<MovieStreamData> packet, GuestPtr<MovieReadRing> ring)
    {
        struct Locals
        {
            uint8_t gap_00[0xB0];
            Areas room; // +0xB0
        };
        static_assert(offsetof(Locals, room) == 0xB0 && sizeof(Locals) == 0xC0);
        port::GuestFrameOf<Locals> frame;
        const int32_t ringSize = ring->size;
        const uint32_t src = packet->data;
        const uint32_t length = static_cast<uint32_t>(packet->length);
        uint32_t first = ring.address + static_cast<uint32_t>(ringSize) - src;
        if (length < first)
            first = length;
        const int32_t wrapped = static_cast<int32_t>(length - first);
        const GuestPtr<Areas> room = frame.at(&Locals::room);
        Movie_DecoderInputSpace(globals::movieDecoder, room.field(&Areas::area0), room.field(&Areas::length0), room.field(&Areas::area1), room.field(&Areas::length1));
        const int total = copyPacket(ring.address, src, static_cast<int32_t>(first), wrapped, uncached(static_cast<uint32_t>(room->area0)), room->length0,
                                     uncached(static_cast<uint32_t>(room->area1)), room->length1);
        if (total > 0 && Movie_DecoderAddStamp(globals::movieDecoder, packet->pts, packet->dts, room->area0, total) == 0)
            Movie_Error(static_cast<int>(globals::kMovieLogStampsFull));
        Movie_DecoderInputAdd(globals::movieDecoder, total);
        return total > 0 ? 1 : 0;
    }

    PORT_FN(Movie_DecodeThread);
    PORT_FN(Movie_DecoderEndStream);
    PORT_FN(Movie_OnAudioPacket);
    PORT_FN(Movie_OnVideoPacket);

    // Ends the movie: the decoder is given the sequence end code and, unless the read failed, waited on until it has finished
    // (the other threads run meanwhile); then the display and the sound stop, the two threads are ended and deleted, the vblank
    // and DMA end handlers removed, and the decoder, the sound and the file closed (and the text box deleted, when there is one).
    void Movie_Close()
    {
        while (Movie_DecoderEndStream(globals::movieDecoder) == 0)
            sdk::RotateThreadReadyQueue(1);
        if (globals::movieReadError.get() == 0)
            while (Movie_DecoderIsDrained(globals::movieDecoder) == 0 && Movie_DecoderState(globals::movieDecoder) != 3)
                sdk::RotateThreadReadyQueue(1);
        Movie_DisplayStop();
        if (globals::movieSoundOn.get() != 0)
            Movie_AudioStop(globals::movieAudio);
        Movie_ReadRingRelease();
        Movie_PictureQueueRelease();
        sdk::TerminateThread(globals::movieDecodeThread.get());
        sdk::DeleteThread(globals::movieDecodeThread.get());
        sdk::TerminateThread(globals::movieIdleThread.get());
        sdk::DeleteThread(globals::movieIdleThread.get());
        sdk::DisableDmac(2);
        sdk::RemoveDmacHandler(2, globals::movieDmaHandler.get());
        sdk::DisableIntc(2);
        sdk::RemoveIntcHandler(2, globals::movieVblankHandler.get());
        Movie_DecoderRelease(globals::movieDecoder);
        if (globals::movieSoundOn.get() != 0)
            Movie_AudioRelease(globals::movieAudio);
        Movie_FileClose(globals::movieFile);
        if (globals::movieTextBox.get())
        {
            const GuestPtr<TextBox> box = globals::movieTextBox.get();
            globals::movieTextBox.set(GuestPtr<TextBox>{0});
            TextBox_dtor(box, 1);
        }
    }

    // One step of reading and demuxing: unless the read failed (0), while the file has bytes left and the read ring has room for
    // 64 KB, the next 64 KB are read into it; the other threads then run; whatever the ring holds is demuxed into the stream
    // callbacks; the PCM goes on to the IOP; and once the picture queue is full (and, with sound, the IOP buffer filled) the
    // display and the sound start. 1 to go on.
    int Movie_ReadAndDemux()
    {
        struct Locals
        {
            uint8_t gap_00[0x28];
            int32_t writeAt; // +0x28 where the read goes
            int32_t readAt;  // +0x2C where the demux starts
        };
        static_assert(offsetof(Locals, writeAt) == 0x28 && sizeof(Locals) == 0x30);
        port::GuestFrameOf<Locals> frame;
        if (globals::movieReadError.get() != 0)
            return 0;
        const int room = Movie_ReadRingSpace(globals::movieReadRing, frame.at(&Locals::writeAt));
        if (globals::movieBytesToRead.get() > 0 && !(room < 0x10000))
        {
            const int got = Movie_FileRead(globals::movieFile, frame->writeAt, 0x10000);
            if (globals::movieReadError.get() != 0)
                return 0;
            Movie_ReadRingAdd(globals::movieReadRing, got);
            globals::movieBytesToRead.set(globals::movieBytesToRead.get() - got);
        }
        sdk::RotateThreadReadyQueue(1);
        const int ready = Movie_ReadRingData(globals::movieReadRing, frame.at(&Locals::readAt));
        if (ready > 0)
        {
            const int used = sdk::sceMpegDemuxPssRing(mpegOf(globals::movieDecoder), frame->readAt, ready, static_cast<int>(globals::movieReadRing.address),
                                                     globals::movieReadRing->size);
            Movie_ReadRingTake(globals::movieReadRing, used);
            globals::movieBytesToDemux.set(globals::movieBytesToDemux.get() - used);
        }
        if (globals::movieSoundOn.get() != 0)
            Movie_AudioSendToIop(globals::movieAudio, 0, 0, 0);
        if (globals::movieStarted.get() != 0)
            return 1;
        if (Movie_PictureQueueIsFull(globals::moviePictures) == 0)
            return 1;
        if (globals::movieSoundOn.get() != 0 && Movie_AudioIsPrimed(globals::movieAudio) == 0)
            return 1;
        Movie_DisplayStart(1);
        if (globals::movieSoundOn.get() != 0)
            Movie_AudioStart(globals::movieAudio);
        globals::movieStarted.set(1);
        return 1;
    }

    PORT_FN(Movie_Close);
    PORT_FN(Movie_ReadAndDemux);

    // The decode loop, until the library reports the stream's end (1) or the decoder is asked to stop (state 1: -1, logged): a
    // free slot of the picture queue (the other threads run until there is one); at the cut picture (movieCutAt) the fade
    // starts, at the speed set or, with none, to the end at once; a picture decoded into the slot (unless the read failed); on the
    // first picture every slot's packets built; every 30th picture, the next subtitle laid out when its second has come; and the
    // slot counted in. The decoder is reset at the end.
    int Movie_DecodeLoop(GuestPtr<MovieDecoder> decoder)
    {
        const int mpeg = mpegOf(decoder);
        int result = 1;
        int64_t ended = sdk::sceMpegIsEnd(mpeg);
        while (ended == 0)
        {
            if (decoder->state == 1)
            {
                result = -1;
                sdk::printf(globals::kMovieLogAborted);
                break;
            }
            GuestPtr<uint8_t> slot = Movie_PictureQueueFreeSlot(globals::moviePictures);
            while (!slot)
            {
                Movie_Yield();
                slot = Movie_PictureQueueFreeSlot(globals::moviePictures);
            }
            const int32_t cutAt = globals::movieCutAt.get();
            if (cutAt != 0 && cutAt == decoder->frame)
            {
                const int16_t speed = globals::movieFadeSpeedSet.get();
                Movie_SetFadeSpeed(speed == 0 ? 0x4000 : static_cast<uint16_t>(speed));
            }
            if (globals::movieReadError.get() == 0)
            {
                const int32_t columns = globals::moviePictureWidth.get() / 16, rows = globals::moviePictureHeight.get();
                sdk::sceMpegGetPicture(mpeg, static_cast<int>(slot.address), columns * rows / 16);
            }
            if (decoder->frame == 0)
            {
                const int width = decoder->width, height = decoder->height;
                const GuestPtr<MoviePictureQueue> queue = globals::moviePictures;
                for (int i = 0; i < queue->slots; ++i)
                {
                    const uint32_t record = (queue->records + i).address;
                    const uint32_t pixels = queue->pictures.address + static_cast<uint32_t>(i) * kPictureBytes;
                    Movie_BuildPicturePacket(record + kUploadPacket, pixels, 0, width, height);
                    Movie_BuildPicturePacket(record + kDrawPacket, pixels, 1, width, height);
                }
            }
            const int32_t next = globals::movieSubtitleNext.get();
            const int32_t frame = decoder->frame;
            const GuestPtr<MovieSubtitle> subtitles = globals::movieSubtitles.get();
            if (next >= 0 && frame % 30 == 0 && subtitles)
            {
                const GuestPtr<MovieSubtitle> entry = subtitles + next;
                if (frame / 30 == entry->second)
                {
                    Movie_LayoutSubtitle(GuestPtr<char>{subtitles.address + static_cast<uint32_t>(entry->text)});
                    globals::movieSubtitleNext.set(globals::movieSubtitleNext.get() + 1);
                }
            }
            Movie_PictureQueuePush(globals::moviePictures);
            Movie_Yield();
            ended = sdk::sceMpegIsEnd(mpeg);
        }
        sdk::sceMpegReset(mpeg);
        return result;
    }

    PORT_FN(Movie_DecodeLoop);

    // Puts the video ring's bytes written since the last call on the IPU input channel's chain (logged and 0 when the transfer
    // is stopped). The channel is stopped to read how far it got: the blocks it has taken leave the chain (head moves on, queued
    // goes down); the pending bytes go on as whole blocks, each given a tag (the old chain's last tag changed from an end to a REF
    // first), and the channel is started again, its chain mode refreshed when tags were added.
    int Movie_VideoRingQueueDma(GuestPtr<MovieVideoRing> ring)
    {
        sdk::WaitSema(ring->sema);
        if (ring->running == 0)
        {
            Movie_Error(static_cast<int>(globals::kMovieLogDmaStopped));
            sdk::SignalSema(ring->sema);
            return 0;
        }
        stopIpuDma();
        uint32_t chcr = port::readHardware32(kIpuToChcr);
        const int32_t count = ring->blocks;
        const uint32_t madr = port::readHardware32(kIpuToMadr);
        uint32_t reached = 0;
        if (madr != ((ring->tags.address + static_cast<uint32_t>(count + 1) * 0x10u) & 0x0FFFFFFFu))
            reached = (madr - ring->data.address) >> 11;
        const int32_t head = ring->head;
        const int32_t consumed = remainder(static_cast<int32_t>(reached + static_cast<uint32_t>(count) - static_cast<uint32_t>(head)), count);
        ring->head = remainder(head + consumed, count);
        ring->queued = wrapSub(ring->queued, consumed);
        const int32_t pending = ring->pending;
        int32_t tag = remainder(wrapAdd(ring->head, ring->queued), ring->blocks);
        const int32_t blocks = (pending < 0 ? pending + 0x7FF : pending) >> 11;
        int32_t left = pending & 0x7FF;
        if (pending < 0 && left != 0)
            left -= 0x800;
        ring->pending = left;
        bool added = false;
        if (blocks > 0)
        {
            const int32_t last = remainder(static_cast<int32_t>(static_cast<uint32_t>(ring->blocks) + (static_cast<uint32_t>(ring->head) + static_cast<uint32_t>(ring->queued) - 1u)),
                                           ring->blocks);
            const uint64_t address = ring->data.address + (static_cast<uint32_t>(last) << 11);
            ring->tags[last].tag = (address << 32) | 0x30000080ull;
            added = true;
        }
        for (int32_t k = 0; k < blocks; ++k)
        {
            const uint64_t address = ring->data.address + (static_cast<uint32_t>(tag) << 11);
            const uint64_t kind = k == blocks - 1 ? 0 : 3; // the new last block ends the chain, the others are REF
            ring->tags[tag].tag = (address << 32) | (kind << 28) | 0x80ull;
            tag = remainder(tag + 1, ring->blocks);
        }
        ring->queued = wrapAdd(ring->queued, blocks);
        if (ring->queued != 0)
        {
            if (added)
                chcr = (chcr & 0x0FFFFFFFu) | 0x30000000u;
            writeChannelControl(kIpuToChcr, chcr | 0x100u);
        }
        sdk::SignalSema(ring->sema);
        return 1;
    }

    PORT_FN(Movie_VideoRingQueueDma);

    // ---- the set-up, the vblank handler and the entry points

    namespace
    {
        // The draw environments' half-pixel offsets of a field: buffer 1's on odd fields, buffer 0's on even ones (uncached).
        uint32_t halfOffsetFor(bool odd, uint32_t whenOdd, uint32_t whenEven) { return uncached(odd ? whenOdd : whenEven); }

        // The clear colour's RGBAQ of each buffer's environment: Q = 1.0.
        constexpr uint32_t kMovieClearRgbaq0 = 0x00717F40u, kMovieClearRgbaq1 = 0x007180B0u;
        // The DMA controller's control and status words.
        constexpr uint32_t kDmacCtrl = 0x1000E000u, kDmacStat = 0x1000E010u;
    }

    // Clears both display buffers to black: a black sprite over the picture area is drawn into each buffer in turn (the pad is
    // read between, as the original does), the display swapped each time.
    void Movie_ClearScreen()
    {
        struct Locals
        {
            uint8_t gap_00[0x60];
            GifPacket packet; // +0x60
            uint64_t tag[2];  // +0x70
        };
        static_assert(offsetof(Locals, packet) == 0x60 && sizeof(Locals) == 0x80);
        port::GuestFrameOf<Locals> frame;
        const uint32_t pk = frame.at(&Locals::packet).address;
        frame->tag[0] = port::load<uint64_t>(globals::kMovieClearTag);
        frame->tag[1] = port::load<uint64_t>(globals::kMovieClearTag + 8u);
        const int channel = sdk::sceDmaGetChan(2);
        sdk::sceGifPkInit(pk, uncached(globals::kMovieClearPacket));
        sdk::sceGifPkReset(pk);
        sdk::sceGifPkEnd(pk);
        const int32_t width = globals::movieScreenWidth.get();
        const int32_t left = screenLeft();
        const int32_t halfHeight = globals::movieScreenHeight.get() / 2;
        const int32_t top = screenTop();
        sdk::sceGifPkOpenGifTag(pk, port::Quad{frame->tag[0], frame->tag[1]});
        sdk::sceGifPkAddGsAD(pk, kGsPrim, 6); // a sprite
        sdk::sceGifPkAddGsAD(pk, kGsRgbaq, 0x100000000ull);
        sdk::sceGifPkAddGsAD(pk, kGsXyz2, corner(left, top));
        sdk::sceGifPkAddGsAD(pk, kGsXyz2, corner(left + width * 16, top + halfHeight * 16));
        sdk::sceGifPkCloseGifTag(pk);
        sdk::sceGifPkTerminate(pk);
        for (int field = 0; field < 2; ++field)
        {
            Pad_Poll();
            Pad_GetData(0);
            sdk::sceGsSyncV(0);
            sdk::sceGsSetHalfOffset(uncached(field == 0 ? globals::kMovieHalfOffset1 : globals::kMovieHalfOffset0), 0x800, 0x800, field);
            sdk::sceGsSetHalfOffset2(uncached(field == 0 ? globals::kMovieHalfOffset1b : globals::kMovieHalfOffset0b), 0x800, 0x800, field);
            sdk::sceGsSwapDBuffDc(globals::kMovieDisplay, 0);
            sdk::sceGsSyncPath(0, 0);
            sdk::sceDmaSend(channel, globals::kMovieClearPacket);
        }
    }

    // The player's vertical blank interrupt. The GS field (CSR bit 13) is noted. While the display runs and the GIF path is idle:
    // with no picture decoded the miss is counted; on field 0 a decoded picture (state 2) has its upload packet sent, to the
    // display environment of the field, and goes to state 1; on field 1 a picture in state 1 has its draw packet sent and goes to
    // state 0, which tells the DMA end handler to release it. After each packet the fade overlay (mm_Movie_SendFade) and, when
    // there is no fade, subtitles are on and laid out, the subtitle packet are sent. With the display off and movieHandoff at 2
    // (which nothing sets), the oldest picture would be drawn again with the packet of the field's half. Interrupts are re-enabled
    // at the end.
    int Movie_VblankHandler()
    {
        const auto overlays = [&](int channel) {
            const int16_t step = static_cast<int16_t>(Movie_SendFade(channel));
            if (step == -1 && globals::movieSubtitleNext.get() != -1 && channel != 0 && static_cast<int8_t>(port::load<uint8_t>(globals::kMovieSubtitleText)) != 0)
                sdk::sceDmaSend(channel, globals::kMovieSubtitlePacket);
        };
        const auto interruptsOn = [] { port::g_call.ctx->cop0_status |= 0x10000; };
        int channel = sdk::sceDmaGetChan(2);
        globals::movieField.set(static_cast<int32_t>((port::readHardware64(kGsCsr) >> 13) & 1u));
        const uint32_t field = static_cast<uint32_t>(globals::movieField.get());
        if (globals::movieDisplayOn.get() != 0)
        {
            globals::movieVblanks.set(globals::movieVblanks.get() + 1);
            globals::moviePathBusy.set(sdk::sceGsSyncPath(1, 0));
            if (globals::moviePathBusy.get() == 0)
            {
                const GuestPtr<MoviePicture> picture = Movie_PictureQueueFront(globals::moviePictures);
                if (!picture)
                {
                    globals::movieMisses.set(globals::movieMisses.get() + 1);
                    interruptsOn();
                    return 0;
                }
                if (field == 0)
                {
                    if (picture->state == 2)
                    {
                        sdk::sceGsSetHalfOffset(halfOffsetFor(false, globals::kMovieHalfOffset1, globals::kMovieHalfOffset0), 0x800, 0x800, static_cast<int>(field ^ 1u));
                        sdk::sceGsSetHalfOffset2(halfOffsetFor(false, globals::kMovieHalfOffset1b, globals::kMovieHalfOffset0b), 0x800, 0x800, static_cast<int>(field ^ 1u));
                        sdk::sceGsSwapDBuffDc(globals::kMovieDisplay, 0);
                        sdk::sceGsSyncPath(0, 0);
                        sdk::sceDmaSend(channel, picture.address + kUploadPacket);
                        picture->state = 1;
                        overlays(channel);
                    }
                }
                else if (field == 1)
                {
                    if (picture->state == 1)
                    {
                        sdk::sceGsSetHalfOffset(halfOffsetFor(true, globals::kMovieHalfOffset1, globals::kMovieHalfOffset0), 0x800, 0x800, static_cast<int>(field ^ 1u));
                        sdk::sceGsSetHalfOffset2(halfOffsetFor(true, globals::kMovieHalfOffset1b, globals::kMovieHalfOffset0b), 0x800, 0x800, static_cast<int>(field ^ 1u));
                        sdk::sceGsSwapDBuffDc(globals::kMovieDisplay, 1);
                        sdk::sceGsSyncPath(0, 0);
                        sdk::sceDmaSend(channel, picture.address + kDrawPacket);
                        picture->state = 0;
                        overlays(channel);
                        globals::movieSending.set(1);
                    }
                }
            }
        }
        else if (globals::movieHandoff.get() == 2)
        {
            channel = sdk::sceDmaGetChan(2);
            globals::moviePathBusy.set(sdk::sceGsSyncPath(1, 0));
            if (globals::moviePathBusy.get() == 0)
            {
                const GuestPtr<MoviePicture> picture = Movie_PictureQueueFront(globals::moviePictures);
                if (!picture)
                {
                    globals::movieMisses.set(globals::movieMisses.get() + 1);
                    interruptsOn();
                    return 0;
                }
                const bool odd = (field & 1u) != 0;
                sdk::sceGsSetHalfOffset(halfOffsetFor(odd, globals::kMovieHalfOffset1, globals::kMovieHalfOffset0), 0x800, 0x800, static_cast<int16_t>(field ^ 1u));
                sdk::sceGsSetHalfOffset2(halfOffsetFor(odd, globals::kMovieHalfOffset1b, globals::kMovieHalfOffset0b), 0x800, 0x800, static_cast<int16_t>(field ^ 1u));
                sdk::sceGsSwapDBuffDc(globals::kMovieDisplay, static_cast<int>(field));
                sdk::sceGsSyncPath(0, 0);
                sdk::sceDmaSend(channel, picture.address + (odd ? 0x1C900u : 0u) + kUploadPacket);
                overlays(channel);
            }
        }
        interruptsOn();
        globals::movieHandoff.set(1);
        return 0;
    }

    // ---- playing a PSS file

    // Plays the movie `name` (a path on the disc: cdrom0:\ in front, ;1 behind, logged) until it ends. After the first six
    // passes, one of `skipButtons` pressed starts the fade out at `fadeSpeed` (as the decode loop does at picture `cutAt`), the
    // sound's volume going down by 0x100 a pass with `sound`; when the fade has run (step 0x7F0) the decoder is told to stop. The
    // picture's and the screen's sizes are the player's (mm_Movie_Open), and `clearAfter` clears the screen at the end. Nothing
    // happens while a movie plays.
    void Movie_Play(GuestPtr<char> name, int16_t pictureWidth, int16_t pictureHeight, int screenWidth, int16_t screenHeight, int sound, uint16_t skipButtons,
                    int16_t fadeSpeed, int cutAt, int clearAfter)
    {
        struct Locals
        {
            uint8_t gap_00[0xAC];
            int16_t fadeSpeed;    // +0xAC the arguments the original keeps on its stack
            int16_t screenHeight; // +0xAE
            char path[0x100];     // +0xB0
        };
        static_assert(offsetof(Locals, fadeSpeed) == 0xAC && offsetof(Locals, path) == 0xB0 && sizeof(Locals) == 0x1B0);
        port::GuestFrameOf<Locals> frame;
        frame->screenHeight = screenHeight;
        frame->fadeSpeed = fadeSpeed;
        const uint32_t path = frame.at(&Locals::path).address;
        uint32_t passes = 0;
        bool finished = false;
        int16_t volume = 0x3FFF;
        sdk::strcpy(path, globals::kMovieDiscRoot);
        sdk::strcat(path, name.address);
        sdk::strcat(path, globals::kMovieDiscVersion);
        port::store<uint8_t>(globals::kMovieFadeColour, 0);
        port::store<uint8_t>(globals::kMovieFadeColour + 1u, 0);
        globals::movieFadeStep.set(0);
        globals::movieFadeSpeedSet.set(frame->fadeSpeed);
        globals::movieCutAt.set(cutAt);
        port::store<uint8_t>(globals::kMovieFadeColour + 2u, 0);
        sdk::printf(globals::kMovieLogPlay, path);
        int result = 0;
        if (globals::moviePlaying.get() == 0)
        {
            globals::movieSoundOn.set(sound);
            globals::movieFadeSpeed.set(0);
            if (Movie_FileOpen(globals::movieFile, GuestPtr<char>{path}) == 0)
            {
                Movie_FileClose(globals::movieFile);
                result = -1;
            }
            else
            {
                Movie_Open(pictureWidth, pictureHeight, screenWidth, frame->screenHeight);
                result = 1;
                globals::movieStarted.set(0);
                globals::moviePaused.set(0);
                globals::moviePlaying.set(1);
                globals::movieBytesToRead.set(globals::movieFile->size);
                globals::movieBytesToDemux.set(globals::movieFile->size);
            }
        }
        if (result != 1)
            return;
        for (;;)
        {
            Pad_Poll();
            const uint32_t pad = static_cast<uint32_t>(Pad_GetData(0));
            uint32_t buttons = 0;
            if (pad != 0)
                buttons = ((static_cast<uint32_t>(port::load<uint8_t>(pad + 2u)) << 8) | port::load<uint8_t>(pad + 3u)) ^ 0xFFFFu;
            ++passes;
            if (Movie_Update() == 0)
                break;
            if (passes < 6 || finished)
                continue;
            if (globals::movieFadeSpeed.get() == 0)
            {
                if ((buttons & skipButtons) != 0)
                    globals::movieFadeSpeed.set(globals::movieFadeSpeedSet.get());
            }
            else if (sound != 0)
            {
                volume = static_cast<int16_t>(volume - 0x100);
                if (volume < 0)
                    volume = 0;
                Movie_SetVolume(volume);
            }
            if (globals::movieFadeStep.get() == 0x7F0)
            {
                if (globals::moviePlaying.get() != 0)
                {
                    Movie_Resume();
                    Movie_DecoderStop(globals::movieDecoder);
                    Movie_ReadAndDemux();
                }
                finished = true;
            }
        }
        if (sound != 0)
            Movie_SetVolume(0x3FFF);
        if (clearAfter != 0)
            Movie_ClearScreen();
    }

    // Sets the player up for a movie: this thread's priority (1), the picture's and the screen's sizes, the display and draw
    // buffers (half the screen's height: a field each), the DMA controller, the read ring, the MPEG library and the decoder, with
    // sound the sound driver's remote calls and the audio stream, the stream callbacks for video (stream 0) and audio (stream 2),
    // the picture queue (two slots), the idle thread and the decode thread, and the vblank (INTC 2) and DMA end (DMAC 2) handlers.
    void Movie_Open(int16_t pictureWidth, int16_t pictureHeight, int screenWidth, int16_t screenHeight)
    {
        struct Locals
        {
            uint8_t gap_00[0x70];
            ThreadParam thread; // +0x70
            uint8_t gap_94[0xC];
        };
        static_assert(offsetof(Locals, thread) == 0x70 && sizeof(Locals) == 0xA0);
        port::GuestFrameOf<Locals> frame;
        sdk::ChangeThreadPriority(sdk::GetThreadId(), 1);
        globals::moviePictureWidth.set(pictureWidth);
        globals::moviePictureHeight.set(pictureHeight);
        globals::movieScreenWidth.set(static_cast<int16_t>(screenWidth));
        globals::movieScreenHeight.set(screenHeight);
        globals::movieReadError.set(0);
        sdk::sceGsSetDefDBuffDc(globals::kMovieDisplay, 0, screenWidth, static_cast<int16_t>(screenHeight / 2), 0, 0, 1);
        port::store<uint64_t>(kMovieClearRgbaq0, 0x3F80000000000000ull);
        port::store<uint64_t>(kMovieClearRgbaq1, 0x3F80000000000000ull);
        sdk::FlushCache(0);
        port::writeHardware32(kDmacCtrl, port::readHardware32(kDmacCtrl) | 3u);
        port::writeHardware32(kDmacStat, 4u); // channel 2's interrupt status cleared
        Movie_ReadRingInit(globals::movieReadRing);
        sdk::sceMpegInit();
        const int32_t pixels = globals::movieScreenWidth.get() * globals::movieScreenHeight.get() * 9;
        Movie_DecoderInit(globals::movieDecoder, static_cast<int>(globals::kMovieDecoderWork), pixels / 2 + 0x1768, GuestPtr<uint8_t>{globals::kMovieVideoData},
                          GuestPtr<MovieDmaTag>{globals::kMovieVideoTags}, 0x100, GuestPtr<MovieStamp>{globals::kMovieStamps}, 0x200);
        if (globals::movieSoundOn.get() != 0)
        {
            sdk::sceSdRemoteInit();
            sdk::sceSdRemote(1, 0x8000, 0);
            Movie_AudioInit(globals::movieAudio, GuestPtr<uint8_t>{globals::kMovieAudioRing}, 0xC000, 0x6000);
        }
        const int readRing = static_cast<int>(globals::movieReadRing.address);
        Movie_DecoderAddStreamCallback(globals::movieDecoder, 0, 0, static_cast<int>(addr::Movie_OnVideoPacket), readRing);
        if (globals::movieSoundOn.get() != 0)
            Movie_DecoderAddStreamCallback(globals::movieDecoder, 2, 0, static_cast<int>(addr::Movie_OnAudioPacket), readRing);
        Movie_PictureQueueInit(globals::moviePictures, GuestPtr<uint8_t>{uncached(globals::kMoviePictureData)}, GuestPtr<MoviePicture>{globals::kMoviePictureRecords}, 2);
        const uint32_t gp = static_cast<uint32_t>(port::gpr64(port::g_call.ctx, 28));
        frame->thread.entry = addr::Movie_IdleThread;
        frame->thread.stack = globals::kMovieIdleStack;
        frame->thread.stackSize = 0x800;
        frame->thread.priority = 1;
        frame->thread.gp = gp;
        frame->thread.option = 0;
        const uint32_t param = frame.at(&Locals::thread).address;
        globals::movieIdleThread.set(sdk::CreateThread(param));
        sdk::StartThread(globals::movieIdleThread.get(), 0);
        frame->thread.entry = addr::Movie_DecodeThread;
        frame->thread.stack = globals::kMovieDecodeStack;
        frame->thread.stackSize = 0x4000;
        frame->thread.priority = 1;
        frame->thread.gp = gp;
        frame->thread.option = 0;
        globals::movieDecodeThread.set(sdk::CreateThread(param));
        sdk::StartThread(globals::movieDecodeThread.get(), mpegOf(globals::movieDecoder));
        globals::movieVblankHandler.set(sdk::AddIntcHandler(2, addr::Movie_VblankHandler, 0));
        sdk::EnableIntc(2);
        globals::movieDmaHandler.set(sdk::AddDmacHandler(2, addr::Movie_DmaEndHandler, 0));
        sdk::EnableDmac(2);
    }

    // The mission movies: nothing (0) while the sound driver is busy or says it is. Missions 1 to 5 play
    // DATA\MPEG\MISSION<n>.PSS at 640 x 448, skippable with Start or Cross (0x840), the sound faded out at the end and the screen
    // cleared; mission 1 first loads its subtitles (MISSION1.BIN, whole, and the subtitle packet built), the only movie with
    // them (the next subtitle starts at -1, none, and is 0 only for it). Mission 6 plays ENDING.PSS with no skipping and cut at
    // its picture 0x6B4 (1716 of its 1743: the fade speed 0 takes it to the end at once). Returns 1 once the movie has played.
    int PlayMissionMovie(char mission)
    {
        struct Locals
        {
            uint8_t gap_00[0x30];
            char subtitlePath[0x100]; // +0x30
            char moviePath[0x100];    // +0x130
            GameFile file;            // +0x230
            uint8_t gap_238[4];
            char digits[4];           // +0x23C
        };
        static_assert(offsetof(Locals, file) == 0x230 && offsetof(Locals, digits) == 0x23C && sizeof(Locals) == 0x240);
        port::GuestFrameOf<Locals> frame;
        if (Sound_IsBusy() != 0)
            return 0;
        if (Sound_IsDriverBusy() != 0)
            return 0;
        globals::movieSubtitleNext.set(-1);
        const uint32_t number = static_cast<uint8_t>(mission);
        if (number == 6)
        {
            if (Sound_IsBusy() != 0)
                return 0;
            if (Sound_IsDriverBusy() != 0)
                return 0;
            Movie_Play(GuestPtr<char>{globals::kPathEndingPss}, 0x280, 0x1C0, 0x280, 0x1C0, 1, 0, 0, 0x6B4, 0);
            return 1;
        }
        const uint32_t digits = frame.at(&Locals::digits).address, subtitlePath = frame.at(&Locals::subtitlePath).address,
                       moviePath = frame.at(&Locals::moviePath).address;
        sdk::sprintf(digits, globals::kMovieNumber, number);
        sdk::strcpy(subtitlePath, globals::kPathMissionMovie);
        sdk::strcat(subtitlePath, digits);
        sdk::strcpy(moviePath, subtitlePath);
        sdk::strcat(subtitlePath, globals::kMovieSubtitleExt);
        sdk::strcat(moviePath, globals::kMoviePssExt);
        if (number == 1)
        {
            const GuestPtr<GameFile> file = frame.at(&Locals::file);
            File_ctor(file, 0);
            globals::movieSubtitles.set(GuestPtr<MovieSubtitle>{static_cast<uint32_t>(File_LoadWhole(file, GuestPtr<char>{subtitlePath}, GuestPtr<int32_t>{0}))});
            globals::movieSubtitleNext.set(0);
            Movie_BuildSubtitlePacket();
            File_dtor(file, -1);
        }
        Movie_Play(GuestPtr<char>{moviePath}, 0x280, 0x1C0, 0x280, 0x1C0, 1, 0x840, 0x20, 0, 1);
        return 1;
    }

    // The opening movie, DATA\MPEG\OPENING.PSS at 640 x 448 (skippable with Start or Cross), once the sound driver is idle (0
    // otherwise).
    int PlayOpeningMovie()
    {
        if (Sound_IsBusy() != 0)
            return 0;
        if (Sound_IsDriverBusy() != 0)
            return 0;
        Movie_Play(GuestPtr<char>{globals::kPathOpeningPss}, 0x280, 0x1C0, 0x280, 0x1C0, 1, 0x840, 0x20, 0, 1);
        return 1;
    }

    // The idle thread (the first thread mm_Movie_Open starts, stack kMovieIdleStack): it gives the processor away for ever. The
    // recompiled loop counted 32 cycles at its back branch.
    void Movie_IdleThread()
    {
        for (;;)
        {
            sdk::RotateThreadReadyQueue(1);
            port::checkpoint();
        }
    }

    PORT_FN(Movie_ClearScreen);
    PORT_FN(Movie_IdleThread);
    PORT_FN(Movie_VblankHandler);
    PORT_FN(Movie_Play);
    PORT_FN(Movie_Open);
    PORT_FN(PlayMissionMovie);
    PORT_FN(PlayOpeningMovie);
}
