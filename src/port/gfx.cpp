// Graphics: the DMA lists and the packet buffer, textures and sprites, models (.A3D) and their instances, the lights and the
// city renderer.

#include "enhance.h"
#include "extras.h"
#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace mm
{
    using packet::addressOf;
    using packet::putWords;
    using packet::tagAddress;

    // ---- the display

    // Sets up the display: the display environment (0x1F5B10, a frame 8 units on: its first fields as the flag bits below), the draw
    // environment (0x1F5B20) for the given width and a height worked out from the screen's, the double buffer (0x1F5AC0: width by
    // half the height, cleared) and a GIF packet made in a 0x60 byte block that sets five GS registers (the one tag at 0x1B2540
    // opens it; registers 6, 1, 5 and 5 again with 0x96002800) and is sent on DMA channel 2 before the block is freed.
    void Gs_InitDisplay(uint16_t width, int height)
    {
        port::GuestFrame<0x80> frame;
        const uint32_t sp = frame.ptr().address;
        const uint32_t tag = sp + 0x60u, packet = sp + 0x70u;
        port::store<uint64_t>(tag, port::load<uint64_t>(globals::kDisplayGifTagA));
        port::store<uint64_t>(tag + 8u, port::load<uint64_t>(globals::kDisplayGifTagB));
        const uint32_t block = sdk::memalign(0x10, 0x60);
        const int channel = sdk::sceDmaGetChan(2);
        port::store<uint64_t>(globals::kGsDisplaySetup, 0u);
        port::store<uint64_t>(globals::kGsDisplaySetup + 8u, 0u);
        port::store<uint16_t>(globals::kGsDisplaySetup,
                              static_cast<uint16_t>((port::load<uint16_t>(globals::kGsDisplaySetup) & 0x8000u) | 0x8u));
        port::store<uint8_t>(globals::kGsDisplaySetup + 1u,
                             static_cast<uint8_t>((port::load<uint8_t>(globals::kGsDisplaySetup + 1u) & ~0x80u) | 0x80u));
        port::store<uint8_t>(globals::kGsDisplaySetup + 7u,
                             static_cast<uint8_t>((port::load<uint8_t>(globals::kGsDisplaySetup + 7u) & 0x0Fu) | 0x10u));
        port::store<uint8_t>(globals::kGsDisplaySetup + 8u,
                             static_cast<uint8_t>((port::load<uint8_t>(globals::kGsDisplaySetup + 8u) & 0xF0u) | 0xEu));
        const int16_t wide = static_cast<int16_t>(width);
        const int half = height / 2;
        const int pages = ((half + 0x1F) / 32 + (height + 0x1F) / 32) << 6;
        sdk::sceGsSetDefDrawEnv(globals::kGsDrawEnv, 0, wide, static_cast<int16_t>(pages), 0, 0);
        port::store<uint64_t>(globals::kGsDisplaySetup + 0x30u, 0u);
        sdk::FlushCache(0);
        sdk::sceGsSyncPath(0, 0);
        sdk::sceGsPutDispEnv(globals::kGsDisplaySetup);
        sdk::sceGifPkInit(packet, block);
        sdk::sceGifPkReset(packet);
        sdk::sceGifPkEnd(packet);
        sdk::sceGifPkOpenGifTag(packet, port::Quad{port::load<uint64_t>(tag), port::load<uint64_t>(tag + 8u)});
        sdk::sceGifPkAddGsAD(packet, 0, 6);
        sdk::sceGifPkAddGsAD(packet, 1, 0);
        sdk::sceGifPkAddGsAD(packet, 5, 0);
        sdk::sceGifPkAddGsAD(packet, 5, 0x96002800u);
        sdk::sceGifPkCloseGifTag(packet);
        sdk::sceGifPkTerminate(packet);
        sdk::FlushCache(0);
        sdk::sceGsSyncPath(0, 0);
        sdk::sceDmaSend(channel, port::load<uint32_t>(packet + 4u));
        sdk::sceGsSyncPath(0, 0);
        sdk::free(block);
        sdk::sceGsSetDefDBuff(globals::kGsSetupBuffer, 0, wide, static_cast<int16_t>(half), 0, 0, 1);
        sdk::FlushCache(0);
    }

    // ---- DMA lists

    namespace
    {
        // Appends a DMA CALL tag to `target` to the current list when there is room (64 KB): the tag, then a
        // placeholder END tag in the next quadword, which the next append overwrites.
        void appendDmaCall(uint32_t target)
        {
            const uint32_t ptr = globals::dmaListPtr.get();
            const uint32_t base = port::load<uint32_t>(globals::kDmaLists + 4u * globals::dmaListIndex.get());
            int32_t used = static_cast<int32_t>(ptr - base);
            if (used < 0)
                used += 3;
            if ((used >> 2) >= 0x4000)
                return;
            packet::putCallThenEnd(ptr, target);
            globals::dmaListPtr.set(ptr + 16u);
        }
    }

    void Dma_AppendCall(int address) { appendDmaCall(static_cast<uint32_t>(address) & 0x7FFFFFFFu); }

    // Sends a DMA chain to VIF1 at once: a two-tag chain at 0x1F8100 (a call to the list at `address`, then the end tag), the
    // GS path waited for, the channel started (CHCR 0x145) and the GS path waited for again; returns that last wait.
    int Dma_KickVif1Now(uint32_t address)
    {
        constexpr uint32_t kQwc = 0x10009020u, kTadr = 0x10009030u, kChcr = 0x10009000u, kStat = 0x1000E010u;
        packet::putCallThenEnd(globals::kDmaKickChain, address & 0x7FFFFFFFu);
        sdk::sceGsSyncPath(0, 0);
        port::writeHardware32(kQwc, 0u);
        port::writeHardware32(kTadr, globals::kDmaKickChain & 0x7FFFFFFFu);
        port::writeHardware32(kStat, 2u);
        sdk::FlushCache(0);
        port::writeHardware32(kChcr, 0x145u);
        return sdk::sceGsSyncPath(0, 0);
    }

    // A DMA chain reader starts at `chain`. The ID is set to END so that the first DmaChain_Next stays on the first tag.
    int DmaChain_Begin(GuestPtr<DmaChainReader> reader, int chain)
    {
        reader->tag = static_cast<uint32_t>(chain);
        reader->id = packet::kEnd;
        return static_cast<int>(reader.address);
    }

    // Steps a DMA chain reader to the next tag: past a CNT tag's data, onto the next tag otherwise; stays
    // on END; returns 0 at a RET tag (0x6...). The reader keeps the tag's id, size, words and data address.
    int DmaChain_Next(GuestPtr<DmaChainReader> r)
    {
        const uint32_t id = r->id;
        if (id != packet::kEnd)
        {
            if (id == packet::kCnt)
                r->tag = r->tag + (r->qwc + 1u) * 16u; // past its data
            else if (id == packet::kRet)
                return 0;
            else
                r->tag = r->tag + 16u;
        }
        const GuestPtr<uint32_t> tag{r->tag};
        r->id = tag[0] & 0x70000000u;
        r->qwc = port::load<uint16_t>(tag.address);
        r->address = tag[1];
        r->vifCode0 = tag[2];
        r->vifCode1 = tag[3];
        r->vifCommand0 = tag[2] & 0x7F000000u;
        r->vifCommand1 = tag[3] & 0x7F000000u;
        r->data = tag.address + 16u;
        return 1;
    }

    // Full-screen black sprite with the given alpha (written into the static packet's colour first): the first fade
    // packet draws it at Z 0xFFFFF000, the second (`overAll`) at the top Z.
    void DmaList_QueueFade(int alpha, int overAll)
    {
        const uint32_t colour = static_cast<uint32_t>(alpha) << 24;
        if (overAll == 0)
        {
            port::store<uint32_t>(globals::kFadeColourA, colour);
            appendDmaCall(globals::kFadePacketA);
        }
        else
        {
            port::store<uint32_t>(globals::kFadeColourB, colour);
            appendDmaCall(globals::kFadePacketB);
        }
    }

    // Static GS packets queued as calls.
    void DmaList_QueueGsDefaults() { appendDmaCall(globals::kGsDefaultsPacket); }   // standard alpha blend, texture and test state

    void DmaList_QueueClearScreen() { appendDmaCall(globals::kClearScreenPacket); } // full-screen sprite writing colour 0

    void DmaList_QueueClearZ() { appendDmaCall(globals::kClearZPacket); }           // full-screen sprite writing only Z

    // Start of a frame's drawing: the packet buffer rewinds and the list begins with the GS defaults.
    void DmaList_BeginScene()
    {
        globals::packetBufPos.set(static_cast<int32_t>(globals::packetBufBase.get()));
        DmaList_QueueGsDefaults();
    }

    // Two static packets (at 0x1F69C0) that each draw one of the two 640 x 224 field buffers back over the frame as
    // 5 x 7 textured sprites of 128 x 32, each sprite one tile of the buffer at its own place: a GS state header (A+D:
    // TEST_1 0x5000F, TEX1_1 0 (nearest), ALPHA_1 (Cs - Cd) * FIX + Cd with FIX 0x50, colour 0x60808080, PRIM 0x56),
    // the 35 sprites (TEX0 128 x 32 CT32 with TBW 2 from the buffer's block 0, the second buffer's 0x8C0, two pages a
    // tile; then ST and XYZ2 of two corners) and a footer restoring the test and alpha state.
    void DmaList_InitPackets()
    {
        GuestPtr<uint32_t> p{globals::kFramePictures};
        for (uint32_t picture = 0; picture < 2; ++picture)
        {
            p = packet::emitWords(p, {0x100000B8, 0, 0x11000000, 0x500000B8,
                              0x80B7, 0x10000000, 0xE, 0,
                              0x5000F, 0, 0x47, 0,
                              0, 0, 0x14, 0,
                              100, 0x50, 0x42, 0,
                              0x60808080, 0x3F800000, 1, 0,
                              0x56, 0, 0, 0});
            for (uint32_t row = 0; row < 7; ++row)
                for (uint32_t column = 0; column < 5; ++column)
                {
                    const uint32_t block = picture * 0x8C0u + (row * 5 + column) * 0x40u;
                    const uint32_t top = 0x78FCu + row * 0x200u, left = 0x6BF8u + column * 0x800u;
                    p = packet::emitWords(p, {block + 0x5C008000u, 5, 6, 0,
                                      0, 0, 2, 0,
                                      (top << 16) | left, 0, 4, 0,
                                      0x3F800000, 0x3F800000, 2, 0,
                                      ((top + 0x200u) << 16) | (left + 0x800u), 0, 4, 0});
                }
            p = packet::emitWords(p, {0x60, 0, 0x14, 0,
                              0x5000F, 0, 0x47, 0,
                              0x44, 0x20, 0x42, 0,
                              0x60000000, 0, 0, 0});
        }
    }

    // Switches to the other of the two DMA lists.
    void DmaList_Flip()
    {
        const uint32_t index = globals::dmaListIndex.get() ^ 1u;
        globals::dmaListIndex.set(index);
        globals::dmaListPtr.set(port::load<uint32_t>(globals::kDmaLists + 4u * index));
    }

    // Ends the DMA list being built (a CALL of the GS defaults packet at 0x1B2760, then an END tag, unless it is already 0x4000
    // words long) and starts it on the VIF1 channel: QWC cleared, the tag address set to the list start, the DMA status
    // bit 1 acknowledged and the channel started in chain mode (0x145) after the cache is flushed.
    void DmaList_KickFrame()
    {
        constexpr uint32_t kQwc = 0x10009020u, kTadr = 0x10009030u, kChcr = 0x10009000u, kStat = 0x1000E010u;
        const uint32_t start = port::load<uint32_t>(globals::kDmaLists + 4u * globals::dmaListIndex.get());
        uint32_t cursor = globals::dmaListPtr.get();
        if (static_cast<int32_t>(cursor - start) / 4 < 0x4000)
        {
            packet::putCallThenEnd(cursor, globals::kGsDefaultsPacket & 0x7FFFFFFFu);
            cursor += 0x10u;
            globals::dmaListPtr.set(cursor);
        }
        sdk::FlushCache(0);
        Extras_Run(); // enhancement (extras.h): a wider or longer view drawn on the side and undone; nothing when off
        port::writeHardware32(kQwc, 0u);
        port::writeHardware32(kTadr, start & 0x7FFFFFFFu);
        port::writeHardware32(kStat, 2u);
        // MMPC_FRAME_STATS=1: every 2 seconds, frames drawn, the time the kick took (the runtime runs the whole VIF1 chain, VU1 and
        // GS submission inside this store), and how many frames came 33 ms, 50 ms or later after the one before.
        static const bool statsOn = [] {
            const char *value = std::getenv("MMPC_FRAME_STATS");
            return value != nullptr && value[0] == '1';
        }();
        if (!statsOn)
        {
            port::writeHardware32(kChcr, 0x145u);
            return;
        }
        struct FrameStats
        {
            std::chrono::steady_clock::time_point windowStart = std::chrono::steady_clock::now(), lastKick{};
            uint32_t frames = 0, within34 = 0, within51 = 0, later = 0;
            double kickSeconds = 0.0, worstKick = 0.0;
        };
        static FrameStats stats;
        const auto begin = std::chrono::steady_clock::now();
        if (stats.lastKick.time_since_epoch().count() != 0)
        {
            const double interval = std::chrono::duration<double>(begin - stats.lastKick).count();
            (interval <= 0.0345 ? stats.within34 : interval <= 0.0512 ? stats.within51 : stats.later)++;
        }
        stats.lastKick = begin;
        port::writeHardware32(kChcr, 0x145u);
        const auto end = std::chrono::steady_clock::now();
        const double kick = std::chrono::duration<double>(end - begin).count();
        ++stats.frames;
        stats.kickSeconds += kick;
        stats.worstKick = std::max(stats.worstKick, kick);
        if (end - stats.windowStart >= std::chrono::seconds(2))
        {
            std::fprintf(stderr, "[frames] %u in %.1f s (%.1f fps), kick %.1f ms average / %.1f ms worst; intervals <=34 ms: %u, <=51 ms: %u, later: %u\n",
                         stats.frames, std::chrono::duration<double>(end - stats.windowStart).count(),
                         stats.frames / std::chrono::duration<double>(end - stats.windowStart).count(), 1000.0 * stats.kickSeconds / stats.frames,
                         1000.0 * stats.worstKick, stats.within34, stats.within51, stats.later);
            stats = FrameStats{};
            stats.windowStart = end;
            stats.lastKick = end;
        }
    }

    // The other field buffer's picture packet (the one not drawn into this frame): the city queues it while a talk
    // overlay is up, so the previous field shows through at FIX 0x50 (62.5%).
    void DmaList_QueueOtherOverlay() { appendDmaCall(globals::kFramePictures + 0xBA0u * (globals::dmaListIndex.get() ^ 1u)); }

    // Waits for the GS and starts the current list again from its beginning.
    void DmaList_Rewind()
    {
        sdk::sceGsSyncPath(0, 0);
        globals::dmaListPtr.set(port::load<uint32_t>(globals::kDmaLists + 4u * static_cast<uint32_t>(globals::dmaListIndex.get())));
    }

    // Frees the two DMA lists and the packet buffer.
    void DmaList_Free()
    {
        for (const uint32_t slot : {globals::kDmaLists, globals::kDmaLists + 4u, globals::packetBufBase.address})
        {
            if (port::load<uint32_t>(slot) != 0u)
            {
                sdk::free(port::load<uint32_t>(slot));
                port::store<uint32_t>(slot, 0u);
            }
        }
    }

    // Allocates the two 64 KB DMA lists and the 32 KB packet buffer when they do not exist yet and starts both from their
    // beginning.
    void DmaList_Init()
    {
        if (port::load<uint32_t>(globals::kDmaLists) == 0u)
        {
            port::store<uint32_t>(globals::kDmaLists, sdk::malloc(0x10010u));
            port::store<uint32_t>(globals::kDmaLists + 4u, sdk::malloc(0x10010u));
        }
        if (globals::packetBufBase.get() == 0u)
            globals::packetBufBase.set(sdk::malloc(0x8000u));
        globals::packetBufPos.set(static_cast<int32_t>(globals::packetBufBase.get()));
        globals::dmaListPtr.set(port::load<uint32_t>(globals::kDmaLists));
        DmaList_InitPackets();
    }

    void Packet_Draw(GuestPtr<uint32_t> packets) { Dma_AppendCall(static_cast<int>(*packets)); }

    void PacketBuf_Seek(int address) { globals::packetBufPos.set(address); }

    int PacketBuf_Tell() { return globals::packetBufPos.get(); }

    // Once a frame: the second instance limit follows the frame load, dropping by 12 per percent above 95,
    // else rising by 1, within 255..935 (the second count restarts).
    void Perf_AdaptDrawRange()
    {
        globals::instanceLimitedCount.set(0);
        const ps2f load = globals::frameLoad.get();
        if (load <= ps2f(95.0f))
            globals::instanceLimit.set(globals::instanceLimit.get() + 1);
        else
            globals::instanceLimit.set(sdk::fptosi(fromInt(globals::instanceLimit.get()) - ps2f(12.0f) * (load - ps2f(95.0f))));
        const int limit = globals::instanceLimit.get();
        globals::instanceLimit.set(limit < 0xFF ? 0xFF : (limit < 0x3A8 ? limit : 0x3A7));
    }

    // ---- textures

    // The DMA packet (written over the start of `image`) that uploads a loaded texture file to the GS: its palette
    // (8 x 2 for 4-bit texels, else 16 x 16) to block `clutBlock`, then the texels (PSMT8 0x13, PSMT4 0x14,
    // else PSMCT32) as square images of the file's side, one transfer per part, to `textureBlock` onwards, and
    // a texture flush.
    void TexImage_Convert(GuestPtr<TexImage> image, uint32_t textureBlock, uint32_t clutBlock)
    {
        const GuestPtr<TexImageFile> file = image->file;
        const uint32_t palette = file.address + static_cast<uint32_t>(sizeof(TexImageFile)); // after the header
        uint32_t texels = palette + 4u * static_cast<uint32_t>(file->paletteEntries);
        GuestPtr<uint32_t> p{image.address};
        if (file->paletteEntries != 0)
        {
            const bool small = file->bitsPerPixel == 4;
            const uint32_t width = small ? 8 : 16, height = small ? 2 : 16, qwc = small ? 4 : 0x40;
            p = packet::emitWords(p, {0x10000005, 0, 0x11000000, 0x50000005,
                              3, 0x10000000, 0xE, 0,
                              width, height, 0x52, 0,
                              0, clutBlock | 0x10000u, 0x50, 0,
                              0, 0, 0x53, 0,
                              qwc + 0x8000u, 0x08000000, 0, 0,
                              qwc | 0x30000000u, palette & 0x7FFFFFFFu, 0, qwc | 0x50000000u});
        }
        if (file->hasTexels != 0)
        {
            const uint32_t side = file->side;
            const uint32_t psm = file->bitsPerPixel == 8 ? 0x13 : (file->bitsPerPixel == 4 ? 0x14 : 0);
            p = packet::emitWords(p, {0x10000002, 0, 0x11000000, 0x50000002,
                              0x8001, 0x10000000, 0xE, 0,
                              side, side, 0x52, 0});
            uint32_t words = side * side;
            if (file->bitsPerPixel == 8)
                words >>= 2;
            else if (file->bitsPerPixel == 4)
                words >>= 3;
            const uint32_t qwc = words >> 2;
            for (int32_t done = 0; done < file->uploadSpan; done += 0x40)
            {
                p = packet::emitWords(p, {0x10000004, 0, 0, 0x50000004,
                                  2, 0x10000000, 0xE, 0,
                                  0, (psm << 24) | textureBlock | ((side >> 6) << 16), 0x50, 0,
                                  0, 0, 0x53, 0,
                                  qwc | 0x8000u, 0x08000000, 0, 0,
                                  qwc | 0x30000000u, texels & 0x7FFFFFFFu, 0, qwc | 0x50000000u});
                texels += words * 4u;
                textureBlock += words >> 6;
            }
            p = packet::emitWords(p, {0x10000002, 0, 0, 0x50000002,
                              0x8001, 0x10000000, 0xE, 0,
                              0, 0, 0x3F, 0});
        }
        packet::emitWords(p, {0x60000000, 0, 0, 0});
    }

    // Loads the texture file `name` whole into the image and converts it for upload (the texels to `textureBlock`, the
    // palette to `clutBlock`).
    int TexImage_Load(GuestPtr<TexImage> image, GuestPtr<char> name, int textureBlock, int clutBlock)
    {
        port::GuestLocal<GameFile> file;
        File_ctor(file, 0);
        image->file = GuestPtr<TexImageFile>{static_cast<uint32_t>(File_LoadWhole(file, name, GuestPtr<int32_t>{0u}))};
        TexImage_Convert(image, textureBlock, clutBlock);
        File_dtor(file, -1);
        return static_cast<int>(image.address);
    }

    // Sends a converted image's upload packet (written over its start by mm_TexImage_Convert) at once: a jump to
    // mm_Dma_KickVif1Now.
    int TexImage_Upload(GuestPtr<TexImage> image) { return Dma_KickVif1Now(image.address); }

    GuestPtr<TexImage> TexImage_dtor(GuestPtr<TexImage> image, int16_t deleteFlag)
    {
        if (image)
        {
            if (image->file)
            {
                sdk::free(image->file.address);
                image->file = GuestPtr<TexImageFile>{0u};
            }
            if (0 < deleteFlag)
                sdk::operator_delete(image.address);
        }
        return image;
    }

    // ---- sprites

    int TexSprite_SetPosScale(GuestPtr<TexSprite> sprite, int x, int y, int z, ps2f scaleX, ps2f scaleY)
    {
        sprite->x = x;
        sprite->y = y;
        sprite->z = z;
        sprite->scaleX = scaleX;
        sprite->scaleY = scaleY;
        return TexSprite_BuildPacket(sprite);
    }

    namespace
    {
        // Texture colours (RGBA bytes): the palette, or every pixel of an image without one.
        uint32_t texColourCount(GuestPtr<TexFileHeader> image)
        {
            const uint16_t paletteSize = image->paletteSize;
            if (paletteSize != 0)
                return paletteSize;
            return static_cast<uint32_t>(image->tileWidth) * image->tileHeight;
        }
    }

    // Sets every colour's alpha; with `keepClear`, fully transparent colours stay so.
    void TexSprite_SetAlpha(GuestPtr<TexSprite> sprite, uint8_t alpha, int keepClear)
    {
        const GuestPtr<uint8_t> image{sprite->image.address};
        const uint32_t count = texColourCount(sprite->image);
        GuestPtr<uint8_t> colour = image + 0x20;
        for (uint32_t i = 0; i < count; ++i, colour = colour + 4)
            if (keepClear == 0 || colour[3] != 0)
                colour[3] = alpha;
    }

    // Turns the green-tinted grey colours (red = blue != green) translucent: alpha 0x80 - green / 2, then green
    // set to red. Transparent colours are left alone.
    void TexSprite_GreenToAlpha(GuestPtr<TexSprite> sprite)
    {
        const GuestPtr<uint8_t> image{sprite->image.address};
        const uint32_t count = texColourCount(sprite->image);
        GuestPtr<uint8_t> colour = image + 0x20;
        for (uint32_t i = 0; i < count; ++i, colour = colour + 4)
            if (colour[0] == colour[2] && colour[0] != colour[1] && colour[3] != 0)
            {
                colour[3] = static_cast<uint8_t>(0x80 - (colour[1] >> 1));
                colour[1] = colour[0];
            }
    }

    void TexSprite_Draw(GuestPtr<TexSprite> sprite) { Dma_AppendCall(static_cast<int>(sprite->packet)); }

    // The sprite's DMA packet, rebuilt after each change. With a palette (16 entries as 8 x 2, 256 as 16 x 16)
    // an image transfer of it to GS block 0x1E00 comes first, and the texels are 4- or 8-bit, else 32-bit. Then
    // for each tile from the first frame tile up to the clip tile (used as an end here), row by row: an image
    // transfer of its texels above the palette, a texture flush, and a sprite with TEX0 (the tile's size as
    // powers of two, the palette, CLUT load 2), ST from 0 to 1 and the tile's place: (x, y, z) plus the tile's
    // index times its scaled size (x and y in 1/16 and 1/8 units, from 0x6C00 and 0x7900). Tiles are clamped
    // while drawn and textures repeat again after; the sprite blends when +0x24 is set. The texel source
    // (+0x20) walks through the file as it goes. Returns the scaled tile height.
    int TexSprite_BuildPacket(GuestPtr<TexSprite> sprite)
    {
        GuestPtr<uint32_t> p{sprite->packet};
        const GuestPtr<TexFileHeader> image = sprite->image;
        uint32_t texelBase = 0x1E00;
        uint32_t tileQwords = static_cast<uint32_t>(static_cast<int32_t>(static_cast<uint32_t>(image->tileWidth) * image->tileHeight) / 4);
        const int log2Width = Math_Log2(image->tileWidth);
        const int log2Height = Math_Log2(image->tileHeight);
        const uint32_t palette = image.address + static_cast<uint32_t>(sizeof(TexFileHeader)); // after the header
        sprite->upload = palette;
        int bufferWidth = image->tileWidth / 64;
        if (bufferWidth == 0)
            bufferWidth = 1;
        const uint32_t drawWidth = sdk::fptoui(fromInt(image->tileWidth) * sprite->scaleX);
        const uint32_t drawHeight = sdk::fptoui(fromInt(image->tileHeight) * sprite->scaleY);

        uint32_t psm = 0;
        if (image->paletteSize != 0)
        {
            const uint32_t entries = image->paletteSize, quarter = entries / 4u;
            const bool small = entries == 16;
            p = packet::emitWords(p, {
                0x10000006u, 0, 0x11000000u, 0x50000006u,                     // cnt 6; VIF flush, direct 6
                0x00000004u, 0x10000000u, 0x0000000Eu, 0,                     // GIF tag: 4 loops, A+D
                0, 0, 0x51u, 0,                                                // TRXPOS 0
                small ? 8u : 16u, small ? 2u : 16u, 0x52u, 0,                  // TRXREG: the palette's size
                0, 0x00011E00u, 0x50u, 0,                                      // BITBLTBUF: block 0x1E00, width 1, 32-bit
                0, 0, 0x53u, 0,                                                // TRXDIR: host to local
                quarter + 0x8000u, 0x08000000u, 0, 0,                          // GIF tag: image, eop
                (entries >> 2) | 0x30000000u, palette & 0x7FFFFFFFu, 0, quarter | 0x50000000u, // ref the entries; direct
            });
            sprite->upload = sprite->upload + 4u * entries;
            texelBase += quarter;
            psm = small ? 0x14u : 0x13u;
            tileQwords >>= small ? 3 : 2;
        }
        p = packet::emitWords(p, {
            0x10000004u, 0, 0, 0x50000004u,                                    // cnt 4; VIF direct 4
            0x00008003u, 0x10000000u, 0x0000000Eu, 0,                          // GIF tag: 3 loops, eop, A+D
            image->tileWidth, image->tileHeight, 0x52u, 0,                     // TRXREG: one tile
            5, 0, 0x08u, 0,                                                    // CLAMP_1: clamp
            sprite->blend != 0 ? 0x56u : 0x16u, 0, 0, 0,                       // PRIM: textured sprite (blended)
        });
        sprite->upload = sprite->upload + image->tilesAcross * (image->tileWords * sprite->frameY) * 4u;

        const uint32_t bitblt = texelBase + (psm << 24) + (static_cast<uint32_t>(bufferWidth) << 16);
        const uint64_t tex0 = (texelBase & 0x3FFFu) | (static_cast<uint64_t>(bufferWidth & 0x3F) << 14) | (static_cast<uint64_t>(psm & 0x3Fu) << 20) |
                              (static_cast<uint64_t>(log2Width & 0xF) << 26) | (static_cast<uint64_t>(log2Height & 0xF) << 30) |
                              (1ull << 34) | (0x1E00ull << 37) | (2ull << 61); // TCC 1, CBP 0x1E00, CLD 2
        for (uint32_t row = sprite->frameY; row < sprite->clipHeight; ++row)
        {
            const uint32_t top = row * drawHeight;
            sprite->upload = sprite->upload + image->tileWords * sprite->frameX * 4u;
            for (uint32_t column = sprite->frameX; column < sprite->clipWidth; ++column)
            {
                const uint32_t left = static_cast<uint32_t>(sprite->x) + column * drawWidth;
                const uint32_t y0 = (static_cast<uint32_t>(sprite->y) + top) << 3, x0 = left << 4;
                const uint32_t y1 = y0 + (drawHeight << 3), x1 = x0 + (drawWidth << 4);
                p = packet::emitWords(p, {
                    0x10000004u, 0, 0x11000000u, 0x50000004u,                  // cnt 4; flush, direct 4
                    0x00000002u, 0x10000000u, 0x0000000Eu, 0,                  // GIF tag: 2 loops, A+D
                    0, bitblt, 0x50u, 0,                                        // BITBLTBUF: above the palette
                    0, 0, 0x53u, 0,                                             // TRXDIR
                    tileQwords + 0x8000u, 0x08000000u, 0, 0,                    // GIF tag: image, eop
                    tileQwords | 0x30000000u, sprite->upload & 0x7FFFFFFFu, 0, tileQwords | 0x50000000u, // ref the texels
                    0x10000002u, 0, 0, 0x50000002u,                             // cnt 2; direct 2
                    0x00008001u, 0x10000000u, 0x0000000Eu, 0,                   // GIF tag: 1 loop, eop, A+D
                    0, 0, 0x3Fu, 0,                                             // TEXFLUSH
                    0x10000008u, 0, 0x11000000u, 0x50000008u,                   // cnt 8; flush, direct 8
                    0x00008007u, 0x10000000u, 0x0000000Eu, 0,                   // GIF tag: 7 loops, eop, A+D
                    0, 0, 0x3Fu, 0,                                             // TEXFLUSH
                    0x80808080u, 0x3F800000u, 0x01u, 0,                         // RGBAQ: grey, Q 1
                    static_cast<uint32_t>(tex0), static_cast<uint32_t>(tex0 >> 32), 0x06u, 0, // TEX0_1
                    0, 0, 0x02u, 0,                                             // ST 0, 0
                    ((y0 + 0x7900u) << 16) | (x0 + 0x6C00u), static_cast<uint32_t>(sprite->z), 0x05u, 0, // XYZ2
                    0x3F800000u, 0x3F800000u, 0x02u, 0,                         // ST 1, 1
                    ((y1 + 0x7900u) << 16) | (x1 + 0x6C00u), static_cast<uint32_t>(sprite->z), 0x05u, 0, // XYZ2
                });
                sprite->upload = sprite->upload + image->tileWords * 4u;
            }
            sprite->upload = sprite->upload + image->tileWords * (image->tilesAcross - sprite->clipWidth) * 4u;
        }
        packet::emitWords(p, {
            0x10000002u, 0, 0x11000000u, 0x50000002u,                          // cnt 2; flush, direct 2
            0x00008001u, 0x10000000u, 0x0000000Eu, 0,                          // GIF tag: 1 loop, eop, A+D
            0, 0, 0x08u, 0,                                                    // CLAMP_1: repeat
            0x60000000u, 0, 0, 0,                                              // ret
        });
        return static_cast<int>(drawHeight);
    }

    // The first tile shown, kept within the image, with the shown tiles trimmed to fit past it; then the packet
    // is rebuilt (its result passed on).
    int TexSprite_SetFrame(GuestPtr<TexSprite> sprite, int frameX, int frameY)
    {
        const GuestPtr<TexFileHeader> image = sprite->image;
        sprite->frameX = static_cast<uint32_t>(frameX);
        sprite->frameY = static_cast<uint32_t>(frameY);
        if (!(sprite->frameX < image->tilesAcross))
            sprite->frameX = image->tilesAcross - 1u;
        if (!(sprite->frameY < image->tilesDown))
            sprite->frameY = image->tilesDown - 1u;
        if (image->tilesAcross < sprite->frameX + sprite->clipWidth)
            sprite->clipWidth = image->tilesAcross - sprite->frameX;
        if (image->tilesDown < sprite->frameY + sprite->clipHeight)
            sprite->clipHeight = image->tilesDown - sprite->frameY;
        return TexSprite_BuildPacket(sprite);
    }

    // The tiles shown: all past the first tile, or `width` and `height` when non-zero and fewer; then the packet
    // is rebuilt (its result passed on).
    int TexSprite_SetClip(GuestPtr<TexSprite> sprite, uint32_t width, uint32_t height)
    {
        const GuestPtr<TexFileHeader> image = sprite->image;
        sprite->clipWidth = image->tilesAcross - sprite->frameX;
        sprite->clipHeight = image->tilesDown - sprite->frameY;
        if (width != 0 && width < image->tilesAcross - sprite->frameX)
            sprite->clipWidth = width;
        if (height != 0 && height < image->tilesDown - sprite->frameY)
            sprite->clipHeight = height;
        return TexSprite_BuildPacket(sprite);
    }

    // Loads the .TEX file `file` whole, allocates the sprite's packet (18 quadwords per tile plus the palette upload),
    // shows the whole image from its origin and builds the packet; a2 nonzero: alpha blended.
    int TexSprite_Load(GuestPtr<TexSprite> sprite, int file, int blend)
    {
        port::store<uint32_t>(sprite.address, globals::kTexSpriteVtable);
        port::GuestLocal<GameFile> local;
        File_ctor(local, 0);
        sprite->image = GuestPtr<TexFileHeader>{static_cast<uint32_t>(File_LoadWhole(local, GuestPtr<char>{static_cast<uint32_t>(file)}, GuestPtr<int32_t>{0u}))};
        const GuestPtr<TexFileHeader> header = sprite->image;
        const uint32_t tileCount = static_cast<uint32_t>(header->tilesDown) * static_cast<uint32_t>(header->tilesAcross) * 0x12u;
        const uint32_t quadwords = header->paletteSize != 0 ? tileCount + 0x11u : tileCount + 9u;
        sprite->packet = sdk::malloc(quadwords << 4);
        sprite->x = 0;
        sprite->y = 0;
        sprite->z = -1;
        sprite->scaleX = ps2f(1.0f);
        sprite->scaleY = ps2f(1.0f);
        sprite->blend = blend;
        sprite->frameX = 0;
        sprite->frameY = 0;
        sprite->clipWidth = static_cast<uint32_t>(sprite->image->tilesAcross) - sprite->frameX;
        sprite->clipHeight = static_cast<uint32_t>(sprite->image->tilesDown) - sprite->frameY;
        TexSprite_BuildPacket(sprite);
        File_dtor(local, -1);
        return static_cast<int>(sprite.address);
    }

    GuestPtr<TexSprite> TexSprite_dtor(GuestPtr<TexSprite> sprite, int16_t deleteFlag)
    {
        if (sprite)
        {
            port::store<uint32_t>(sprite.address, globals::kTexSpriteVtable);
            if (sprite->packet != 0u)
            {
                sdk::free(sprite->packet);
                sprite->packet = 0u;
            }
            if (sprite->image)
            {
                sdk::free(sprite->image.address);
                sprite->image = GuestPtr<TexFileHeader>{0u};
            }
            if (0 < deleteFlag)
                sdk::operator_delete(sprite.address);
        }
        return sprite;
    }

    // ---- models (.A3D)

    // The length of animation `animation` of the model: its first track's length word.
    ps2f A3D_GetAnimLength(GuestPtr<A3DObject> model, int animation)
    {
        const GuestPtr<A3DTrack> tracks{model->animations[animation]};
        return tracks->length;
    }

    // Keyframe animation `anim` of a model at `time`: in each node track, the pair of keys around the time sets the
    // node's local matrix (rotation rows, then the position in the last row). The quaternions are taken the short way
    // round (the later key is negated in place when the dot product is below 0) and slerped, or blended linearly when
    // nearly equal (1 - dot <= 0.001); the position is blended linearly. A3D_AnimateCharacter is the same code, only
    // skipping tracks without keys a step earlier.
    void A3D_Animate(GuestPtr<A3DObject> model, int anim, ps2f time)
    {
        GuestPtr<A3DTrack> track{model->animations[anim]};
        for (int i = 0; i < model->trackCount; ++i, ++track)
        {
            const int keys = track->keyCount;
            const GuestPtr<ps2f> node{track->node.address}; // words 4..19: the node's local matrix
            GuestPtr<A3DKey> key = track->keys;
            for (int k = 0; k < keys - 1; ++k, ++key)
            {
                // a[0..2] the position, a[3] the time, a[4..7] the rotation
                const GuestPtr<ps2f> a{key.address}, b{(key + 1).address};
                if (!(time <= b[3]))
                    continue;
                const ps2f t = (time - a[3]) / (b[3] - a[3]);
                ps2f dot = (a[6] * b[6] + (a[4] * b[4] + a[5] * b[5])) + a[7] * b[7];
                if (dot < ps2f(0.0f))
                {
                    b[4] = -b[4];
                    dot = -dot;
                    b[5] = -b[5];
                    b[6] = -b[6];
                    b[7] = -b[7];
                }
                const ps2f rest = ps2f(1.0f) - t;
                ps2f weightA = rest, weightB = t;
                if (!(ps2f(1.0f) - dot <= ps2f(0.001f)))
                {
                    const ps2f angle = sdk::acosf(dot);
                    const ps2f partA = sdk::sinf(angle * weightA);
                    weightA = partA / sdk::sinf(angle);
                    const ps2f partB = sdk::sinf(angle * t);
                    weightB = partB / sdk::sinf(angle);
                }
                const ps2f x = weightA * a[4] + weightB * b[4];
                const ps2f y = weightA * a[5] + weightB * b[5];
                const ps2f z = weightA * a[6] + weightB * b[6];
                const ps2f w = weightA * a[7] + weightB * b[7];
                const ps2f yy = y * y, xy = x * y, yz = y * z, wy = w * y, zz = z * z, wx = w * x, wz = w * z, xx = x * x, xz = x * z;
                const ps2f two = 2.0f, one = 1.0f;
                node[4] = one - two * (yy + zz);
                node[5] = two * (xy - wz);
                node[6] = two * (xz + wy);
                node[8] = two * (xy + wz);
                node[9] = one - two * (xx + zz);
                node[10] = two * (yz - wx);
                node[12] = two * (xz - wy);
                node[13] = two * (yz + wx);
                node[14] = one - two * (xx + yy);
                node[15] = 0.0f;
                node[11] = 0.0f;
                node[7] = 0.0f;
                node[16] = rest * a[0] + t * b[0];
                node[17] = rest * a[1] + t * b[1];
                node[18] = rest * a[2] + t * b[2];
                node[19] = one;
                break;
            }
        }
    }

    void A3D_AnimateCharacter(GuestPtr<A3DObject> model, int anim, ps2f time) { A3D_Animate(model, anim, time); }

    // Animates a model only while its nodes still fit in this frame's instance slots.
    void A3D_AnimateIfRoom(GuestPtr<A3DObject> model, int anim, ps2f phase)
    {
        const int16_t nodes = model->model->nodeCount;
        if (nodes < 0x708 - globals::instanceCount.get())
            A3D_Animate(model, anim, phase);
    }

    namespace
    {
        // The mesh index a node of a table model holds in its mesh word.
        int32_t meshIndex(GuestPtr<A3DNode> node) { return static_cast<int32_t>(node->mesh.address); }

        // The tags of the DMA chain at `chain` that point at data (REF and CALL) hold a word offset from `base` in their address
        // word; this turns it into an address. `reader` is the chain reader's working memory.
        void relocateChain(GuestPtr<DmaChainReader> reader, uint32_t chain, uint32_t base)
        {
            DmaChain_Begin(reader, static_cast<int>(chain));
            int more;
            do
            {
                more = DmaChain_Next(reader);
                const uint32_t id = reader->id;
                if (id == packet::kRef || id == packet::kCall)
                {
                    const GuestPtr<uint32_t> tag{reader->tag};
                    tag[1] = base + 4u * tag[1];
                }
            } while (more != 0);
        }
    }

    // Turns the word offsets of a loaded .A3D image into addresses: the four tables of the header, each node's parent, the meshes
    // (when `indexed`, each node's mesh index becomes the mesh's address, null for -1, and the table keeps its offsets; when not,
    // the table's entries become addresses and the nodes keep their indexes), each mesh block's data word and the DMA tags of its
    // chain that point at data, the animations (the model keeps their addresses and the track count; each track's node and keys)
    // and the extra chain blocks. The texture packets (the model's texture block, `textureWords` words) are relocated against
    // that block and sent to the GS as they come.
    void A3D_Relocate(GuestPtr<A3DObject> model, int indexed)
    {
        port::GuestFrame<0xE0> frame;
        const uint32_t sp = frame.ptr().address;
        // The model's data and a word offset in it, both read again for every use, as in the original.
        const auto data = [&]() { return model->model; };
        const auto address = [&](uint32_t words) { return data().address + 4u * words; };
        data()->nodes = GuestPtr<A3DNode>{address(data()->nodes.address)};
        data()->meshes = GuestPtr<uint32_t>{address(data()->meshes.address)};
        data()->animations = GuestPtr<void>{address(data()->animations.address)};
        data()->chains = GuestPtr<void>{address(data()->chains.address)};
        GuestPtr<A3DNode> node = data()->nodes;
        for (int i = 0; i < data()->nodeCount; ++i, ++node)
            if (node->parent)
                node->parent = GuestPtr<A3DNode>{address(node->parent.address)};
        uint32_t block; // the first mesh block
        if (indexed != 0)
        {
            node = data()->nodes;
            for (int i = 0; i < data()->nodeCount; ++i, ++node)
            {
                const int32_t index = meshIndex(node);
                if (index == -1)
                    node->mesh = GuestPtr<A3DMesh>{0u};
                else
                    node->mesh = GuestPtr<A3DMesh>{address(data()->meshes[index])};
            }
            block = address(data()->meshes[0]);
        }
        else
        {
            for (int i = 0; i < data()->meshCount; ++i)
                data()->meshes[i] = address(data()->meshes[i]);
            block = data()->meshes[0];
        }
        // The mesh blocks lie one after the other.
        for (int i = 0; i < data()->meshCount; ++i)
        {
            const GuestPtr<A3DMesh> mesh{block};
            mesh->data = address(mesh->data);
            relocateChain(GuestPtr<DmaChainReader>{sp + 0x50u}, addressOf(mesh->chain), data().address);
            block += 4u * mesh->sizeWords;
        }
        if (data()->animationCount == 0)
            model->trackCount = 0;
        else
        {
            // A 0x10-byte header with the track count, then each animation's tracks, then their keys (0x20 bytes each).
            uint32_t cursor = data()->animations.address;
            model->trackCount = port::load<int32_t>(cursor);
            cursor += 0x10u;
            data()->animations = GuestPtr<void>{cursor};
            for (int animation = 0; animation < data()->animationCount; ++animation)
            {
                model->animations[animation] = cursor;
                uint32_t keys = 0;
                for (int t = 0; t < model->trackCount; ++t)
                {
                    const GuestPtr<A3DTrack> track{cursor};
                    const uint32_t count = static_cast<uint32_t>(track->keyCount);
                    track->node = GuestPtr<A3DNode>{address(track->node.address)};
                    keys += count;
                    track->keys = GuestPtr<A3DKey>{address(track->keys.address)};
                    cursor += 0x10u;
                }
                cursor += keys << 5;
            }
        }
        block = data()->chains.address;
        for (int i = 0; i < data()->chainCount; ++i)
        {
            const GuestPtr<A3DChainBlock> chain{block};
            relocateChain(GuestPtr<DmaChainReader>{sp + 0x80u}, addressOf(chain->chain), data().address);
            block += 4u * chain->sizeWords;
        }
        uint32_t remaining = data()->textureWords;
        if (remaining != 0)
        {
            uint32_t at = model->textures.address;
            do
            {
                const GuestPtr<A3DChainBlock> textures{at};
                relocateChain(GuestPtr<DmaChainReader>{sp + 0xB0u}, addressOf(textures->chain), model->textures.address);
                Dma_KickVif1Now(addressOf(textures->chain));
                const uint32_t size = textures->sizeWords;
                remaining -= size;
                at += 4u * size;
            } while (remaining != 0);
        }
    }

    GuestPtr<A3DObject> A3DObjectBase_DeletingDtor(GuestPtr<A3DObject> model, int16_t deleteFlag)
    {
        if (model)
        {
            BaseObject_dtor(static_cast<int>(model.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(model.address);
        }
        return model;
    }

    namespace
    {
        // A node's matrices; the world matrix's last word doubles as the "up to date" mark, cleared before an update.
        GuestPtr<Vec4> localMatrix(GuestPtr<A3DNode> node) { return GuestPtr<Vec4>::of(node->local[0]); }

        bool worldMatrixDone(GuestPtr<A3DNode> node) { return !(node->slot.matrix[3].w == ps2f(0.0f)); }
    }

    // A node's world matrix: its local matrix times its parent's world matrix, or the model's for a root. A parent whose
    // world matrix is not done yet is done first, its own parent recursively. (The original multiplies inline with the
    // same VU0 registers as Mat4_MulVu0.)
    void A3DObject_UpdateNodeMatrix(GuestPtr<A3DObject> model, GuestPtr<A3DNode> node)
    {
        const GuestPtr<A3DNode> parent = node->parent;
        if (!parent)
        {
            Mat4_MulVu0(worldMatrix(node), localMatrix(node), GuestPtr<Vec4>::of(model->matrix[0]));
            return;
        }
        if (!worldMatrixDone(parent))
        {
            const GuestPtr<A3DNode> grandparent = parent->parent;
            if (!grandparent)
                Mat4_MulVu0(worldMatrix(parent), localMatrix(parent), GuestPtr<Vec4>::of(model->matrix[0]));
            else
            {
                if (!worldMatrixDone(grandparent))
                    A3DObject_UpdateNodeMatrix(model, grandparent);
                Mat4_MulVu0(worldMatrix(parent), localMatrix(parent), worldMatrix(grandparent));
            }
        }
        Mat4_MulVu0(worldMatrix(node), localMatrix(node), worldMatrix(parent));
    }

    namespace
    {
        void clearWorldMatrixDone(GuestPtr<A3DNode> node) { port::store<int32_t>(addressOf(node->slot.matrix[3].w), 0); }
    }

    // Every node's world matrix: all marked not done, then each brought up to date after its parent.
    void A3DObject_UpdateMatrices(GuestPtr<A3DObject> model)
    {
        for (int i = 0; i < model->model->nodeCount; ++i)
            clearWorldMatrixDone(model->model->nodes + i);
        for (int i = 0; i < model->model->nodeCount; ++i)
        {
            const GuestPtr<A3DNode> node = model->model->nodes + i;
            const GuestPtr<A3DNode> parent = node->parent;
            if (!parent)
            {
                Mat4_MulVu0(worldMatrix(node), localMatrix(node), GuestPtr<Vec4>::of(model->matrix[0]));
                continue;
            }
            if (parent->slot.matrix[3].w == ps2f(0.0f))
                A3DObject_UpdateNodeMatrix(model, parent);
            Mat4_MulVu0(worldMatrix(node), localMatrix(node), worldMatrix(parent));
        }
    }

    namespace
    {
        // A node's DMA call target: its draw packet, or its mesh's chain.
        int packetOf(GuestPtr<A3DNode> node) { return static_cast<int>(addressOf(node->slot)); }

        int chainOf(GuestPtr<A3DMesh> mesh) { return static_cast<int>(addressOf(mesh->chain)); }
    }

    // A whole model: every node's world matrix is updated, then every node with a mesh is queued: its draw packet, then
    // its mesh. The node count is read again on every step, as in the original.
    void A3DObject_Draw(GuestPtr<A3DObject> model)
    {
        for (int i = 0; i < model->model->nodeCount; ++i)
            clearWorldMatrixDone(model->model->nodes + i);
        for (int i = 0; i < model->model->nodeCount; ++i)
            A3DObject_UpdateNodeMatrix(model, model->model->nodes + i);
        const GuestPtr<A3DNode> nodes = model->model->nodes;
        for (int i = 0; i < model->model->nodeCount; ++i)
        {
            const GuestPtr<A3DNode> node = nodes + i;
            if (node->mesh)
            {
                Dma_AppendCall(packetOf(node));
                Dma_AppendCall(chainOf(node->mesh));
            }
        }
    }

    // One node of a model: its draw packet, then its mesh if it has one.
    void A3DObject_DrawNode(GuestPtr<A3DObject> model, int index)
    {
        Dma_AppendCall(packetOf(model->model->nodes + index));
        const GuestPtr<A3DMesh> mesh = model->model->nodes[index].mesh;
        if (mesh)
            Dma_AppendCall(chainOf(mesh));
    }

    // Sets the colour of node `index`'s draw packet (InstanceSlot.colour; w the colour table entry) when the node has
    // a mesh; an index past the model's node count is reported with printf. The result is printf's, or all of what v0
    // held when the call was made.
    int64_t A3DObject_ChangeLuminosity(GuestPtr<A3DObject> model, GuestPtr<Vec4> colour, int index)
    {
        const int64_t entryV0 = port::guestV0Wide();
        const GuestPtr<A3DModel> data = model->model;
        const GuestPtr<A3DNode> nodes = data->nodes;
        if (!(index < static_cast<int>(data->nodeCount)))
            return port::callGuest<int64_t>(sdk::addr::printf, globals::kChangeLuminosityError);
        const GuestPtr<A3DNode> node = nodes + index;
        if (node->mesh)
            node->slot.colour = *colour;
        return entryV0;
    }

    // Loads a model (.A3D) from an open file, one step per call (the step is in 0x1BDA10, the request being waited for in 0x1BDA14,
    // and the file's 16-byte header lands in 0x1C5100): 0 queue the header read, 1 wait for it (an empty header, a size of 0, is the
    // end of the file: -1), 2 make the data block of the size and queue the rest of the file after a copy of the header, 3 wait, 4
    // make the table of the model's animations and the texture block and queue its read, 5 wait, 6 relocate the data
    // (mm_A3D_Relocate, which also sends the textures), free the texture block, reset the model's matrix and finish (1). 0 means
    // still busy.
    int A3DObject_LoadAsync(GuestPtr<A3DObject> model, GuestPtr<GameFile> file, int indexed)
    {
        const GuestPtr<A3DModel> header{globals::kAsyncModelHeader};
        const auto done = [&]() { return FileQueue_IsDone(static_cast<int>(file.address), globals::modelLoadRequest.get()) != 0; };
        switch (static_cast<uint32_t>(globals::modelLoadState.get()))
        {
        case 0:
            model->model = GuestPtr<A3DModel>{0u};
            model->textures = GuestPtr<void>{0u};
            model->animations = GuestPtr<uint32_t>{0u};
            globals::modelLoadRequest.set(File_Read(file, static_cast<int>(header.address), 1, 0x10, 0));
            globals::modelLoadState.set(globals::modelLoadState.get() + 1);
            return 0;
        case 1:
            if (!done())
                return 0;
            if (header->sizeWords == 0)
            {
                globals::modelLoadState.set(0);
                return -1;
            }
            globals::modelLoadState.set(globals::modelLoadState.get() + 1);
            return 0;
        case 2:
            model->model = GuestPtr<A3DModel>{sdk::malloc(header->sizeWords << 2)};
            sdk::memcpy(model->model.address, header.address, 0x10);
            globals::modelLoadRequest.set(File_Read(file, static_cast<int>(model->model.address) + 0x10,
                                                    static_cast<int32_t>(header->sizeWords) - 4, 4, 0));
            globals::modelLoadState.set(globals::modelLoadState.get() + 1);
            return 0;
        case 3:
        case 5:
            if (!done())
                return 0;
            globals::modelLoadState.set(globals::modelLoadState.get() + 1);
            return 0;
        case 4:
        {
            const int32_t animations = model->model->animationCount;
            if (animations != 0)
                model->animations = GuestPtr<uint32_t>{sdk::mw_NewArray(static_cast<uint32_t>(animations) << 2)};
            model->textures = GuestPtr<void>{sdk::malloc(header->textureWords << 2)};
            globals::modelLoadRequest.set(File_Read(file, static_cast<int>(model->textures.address),
                                                    static_cast<int32_t>(header->textureWords), 4, 0));
            globals::modelLoadState.set(globals::modelLoadState.get() + 1);
            return 0;
        }
        case 6:
        {
            A3D_Relocate(model, indexed);
            const uint32_t textures = model->textures.address;
            if (textures != 0u)
            {
                sdk::free(textures);
                model->textures = GuestPtr<void>{0u};
            }
            Mat4_Copy(GuestPtr<Vec4>::of(model->matrix[0]), GuestPtr<Vec4>{globals::kIdentityMatrix});
            globals::modelLoadState.set(0);
            return 1;
        }
        default:
            return 0;
        }
    }

    // Loads a model (.A3D) from a disc path in one go (the blocking counterpart of A3DObject_LoadAsync): the file's 16-byte header
    // is read and the file read again from its start into a block of its size; the table of the model's animations and the
    // texture block are made and the texture block read; the data is relocated (mm_A3D_Relocate), the texture block freed and the
    // model's matrix reset. The result is the model.
    GuestPtr<int32_t> A3DObject_Load(GuestPtr<A3DObject> model, int path, int indexed)
    {
        port::GuestFrame<0x60> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<GameFile> file{sp + 0x58u};
        const GuestPtr<A3DModel> header{sp + 0x40u};
        BaseObject_ctor(static_cast<int>(model.address));
        model->model = GuestPtr<A3DModel>{0u};
        model->textures = GuestPtr<void>{0u};
        model->animations = GuestPtr<uint32_t>{0u};
        File_ctor(file, 0);
        File_Open(file, GuestPtr<char>{static_cast<uint32_t>(path)});
        File_Read(file, static_cast<int>(header.address), 1, 0x10, 0);
        File_Seek(file, 0, 0, 0);
        model->model = GuestPtr<A3DModel>{sdk::malloc(header->sizeWords << 2)};
        File_Read(file, static_cast<int>(model->model.address), static_cast<int32_t>(header->sizeWords), 4, 0);
        const int32_t animations = model->model->animationCount;
        if (animations != 0)
            model->animations = GuestPtr<uint32_t>{sdk::mw_NewArray(static_cast<uint32_t>(animations) << 2)};
        model->textures = GuestPtr<void>{sdk::malloc(header->textureWords << 2)};
        File_Read(file, static_cast<int>(model->textures.address), static_cast<int32_t>(header->textureWords), 4, 0);
        File_Close(file);
        A3D_Relocate(model, indexed);
        if (model->textures)
        {
            sdk::free(model->textures.address);
            model->textures = GuestPtr<void>{0u};
        }
        Mat4_Copy(GuestPtr<Vec4>::of(model->matrix[0]), GuestPtr<Vec4>{globals::kIdentityMatrix});
        File_dtor(file, -1);
        return GuestPtr<int32_t>{model.address};
    }

    // Frees the model data and the mesh table, then the base object (and the object itself when the flag is positive).
    GuestPtr<A3DObject> A3DObject_dtor(GuestPtr<A3DObject> model, int16_t deleteFlag)
    {
        if (model)
        {
            if (model->model)
            {
                sdk::free(model->model.address);
                model->model = GuestPtr<A3DModel>{0u};
            }
            if (model->animations)
            {
                sdk::operator_delete(model->animations.address);
                model->animations = GuestPtr<uint32_t>{0u};
            }
            BaseObject_dtor(static_cast<int>(model.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(model.address);
        }
        return model;
    }

    // The constructor of the derived instance model: the base one, nothing more.
    GuestPtr<A3DObject> CharPartModel_ctor(GuestPtr<A3DObject> model)
    {
        InstanceModel_ctor(model);
        return model;
    }

    // The asynchronous model load; when it finished (1) for a model whose nodes keep mesh indexes (`indexed` 0), the
    // model's group size is node 0's mesh index divided by 13.
    int CharPartModel_LoadAsync(GuestPtr<A3DObject> model, GuestPtr<GameFile> file, int indexed)
    {
        const int result = A3DObject_LoadAsync(model, file, indexed);
        if (result == 1 && indexed == 0)
            GuestPtr<CharPartModel>{model.address}->groupSize = divide(meshIndex(model->model->nodes), 13);
        return result;
    }

    // ---- model instances

    GuestPtr<A3DObject> InstanceBase_ctor(GuestPtr<A3DObject> model)
    {
        BaseObject_ctor(static_cast<int>(model.address));
        globals::modelLoadState.set(0);
        return model;
    }

    // The instance base, then the shared draw buffers once for the first model of the run; the model count (0x1BDA2C) grows.
    GuestPtr<A3DObject> InstanceModel_ctor(GuestPtr<A3DObject> model)
    {
        InstanceBase_ctor(model);
        if (globals::modelCount.get() == 0)
            InstanceBuf_Init();
        globals::modelCount.set(globals::modelCount.get() + 1);
        return model;
    }

    // Two buffers of 1800 instance draw packets (0x70 bytes each), the one drawn while the other is filled. Every packet is
    // a 5-quadword DMA tag (0x10000005), a GIF tag with the PRIM state (0x01000101, 0x6C05002B), and at +0x60 the end tag
    // (0x60000000) and a VIF UNPACK header (0x14000000, 0x11000000).
    void InstanceBuf_Init()
    {
        const uint32_t first = sdk::mw_NewArray(0x31380u);
        port::store<uint32_t>(globals::kInstanceBuffers, first);
        const uint32_t second = sdk::mw_NewArray(0x31380u);
        port::store<uint32_t>(globals::kInstanceBuffers + 0x4u, second);
        for (int i = 0; i < 0x708; ++i)
            for (const uint32_t base : {first, second})
            {
                const GuestPtr<InstanceSlot> slot = GuestPtr<InstanceSlot>{base} + i;
                putWords(slot->header, {0x10000005u, 0u, 0x1000101u, 0x6C05002Bu}); // CNT 5; STCYCL, UNPACK to 0x2B
                putWords(slot->trailer, {0x60000000u, 0u, 0x14000000u, 0x11000000u}); // RET; MSCAL 0, FLUSH
            }
    }

    namespace
    {
        constexpr int kMaxInstances = 0x708;

        // Fills the next instance slot with a matrix, draw mode and colour and queues it. The mode goes in the matrix's
        // last word, where the model programs read it: 0x1A3C80 fogs each vertex for any non-zero mode;
        // 0x1A4780 fogs for 2, clips the triangles that cross the view volume for 1 (CityRender_CollectObjects).
        void queueSlot(GuestPtr<Vec4> matrix, GuestPtr<Vec4> colour, int mode)
        {
            const uint32_t buffer = port::load<uint32_t>(globals::kInstanceBuffers + 4u * static_cast<uint32_t>(globals::instanceBuffer.get()));
            const GuestPtr<InstanceSlot> slot = GuestPtr<InstanceSlot>{buffer} + globals::instanceCount.get();
            for (int row = 0; row < 4; ++row)
                slot->matrix[row] = matrix[row];
            port::store<int32_t>(addressOf(slot->matrix[3].w), mode);
            slot->colour = *colour;
            Dma_AppendCall(static_cast<int>(slot.address));
        }

        // An instance slot, then the mesh of node `node`, when it has one (models whose nodes hold mesh addresses).
        void queueInstance(GuestPtr<A3DObject> model, GuestPtr<Vec4> matrix, GuestPtr<Vec4> colour, int node, int mode)
        {
            queueSlot(matrix, colour, mode);
            const GuestPtr<A3DMesh> mesh = model->model->nodes[node].mesh;
            if (mesh)
                Dma_AppendCall(chainOf(mesh));
            globals::instanceCount.set(globals::instanceCount.get() + 1);
        }
    }

    void Instance_DrawMesh(GuestPtr<A3DObject> model, GuestPtr<Vec4> matrix, GuestPtr<Vec4> colour, int mesh, int mode)
    {
        if (globals::instanceCount.get() < kMaxInstances)
            queueInstance(model, matrix, colour, mesh, mode);
    }

    namespace
    {
        // A node's world matrix by index.
        GuestPtr<Vec4> nodeMatrix(GuestPtr<A3DObject> model, int node) { return worldMatrix(modelNode(model, node)); }
    }

    void Instance_DrawNode(GuestPtr<A3DObject> model, GuestPtr<Vec4> colour, int node, int mode)
    {
        if (globals::instanceCount.get() < kMaxInstances)
            queueInstance(model, nodeMatrix(model, node), colour, node, mode);
    }

    // A whole model as instances, when its nodes plus `reserve` still fit in this frame's slots: matrices
    // updated, then every node with a mesh queued with its world matrix, until the slots run out.
    void Instance_DrawModel(GuestPtr<A3DObject> model, GuestPtr<Vec4> colour, int reserve, int mode)
    {
        if (model->model->nodeCount + reserve >= kMaxInstances - globals::instanceCount.get())
            return;
        A3DObject_UpdateMatrices(model);
        const GuestPtr<A3DNode> nodes = model->model->nodes;
        for (int i = 0; i < model->model->nodeCount; ++i)
        {
            const GuestPtr<A3DNode> node = nodes + i;
            if (!node->mesh)
                continue;
            queueInstance(model, worldMatrix(node), colour, i, mode);
            if (globals::instanceCount.get() >= kMaxInstances)
                return;
        }
    }

    namespace
    {
        // For models whose nodes hold mesh indexes (-1 = none): an instance slot, then mesh `index` from the mesh table.
        void queueTableMesh(GuestPtr<A3DObject> model, GuestPtr<Vec4> matrix, GuestPtr<Vec4> colour, int index, int mode)
        {
            queueSlot(matrix, colour, mode);
            Dma_AppendCall(chainOf(GuestPtr<A3DMesh>{model->model->meshes[index]}));
            globals::instanceCount.set(globals::instanceCount.get() + 1);
        }
    }

    // A model whose nodes hold mesh indexes, with no room check (the callers make it): nodes 0 and 1, and node 2
    // for style 0, each with its own mesh, node 0's offset by `variant`; then each later node that has a mesh,
    // with the meshes of the style's group of 13 in turn. Draw mode 0. The second count rises by the node count.
    // Used for the player (mm_Player_Draw: variant = its mode, style = the bag's item).
    void Instance_DrawModelLit(GuestPtr<A3DObject> model, GuestPtr<Vec4> colour, int variant, int style)
    {
        const GuestPtr<A3DNode> nodes = model->model->nodes;
        const auto matrix = [&](int i) { return worldMatrix(nodes + i); };
        const auto meshOf = [&](int i) { return meshIndex(nodes + i); };
        const auto count = [&] { return model->model->nodeCount; };
        queueTableMesh(model, matrix(0), colour, meshOf(0) + variant, 0);
        queueTableMesh(model, matrix(1), colour, meshOf(1), 0);
        if (style == 0)
            queueTableMesh(model, matrix(2), colour, meshOf(2), 0);
        int mesh = style * 13;
        for (int i = 0; i < count() - 3; ++i)
        {
            if (meshOf(3 + i) == -1)
                continue;
            queueTableMesh(model, matrix(3 + i), colour, mesh, 0);
            ++mesh;
        }
        globals::instanceLimitedCount.set(globals::instanceLimitedCount.get() + count());
    }

    // The same kind of model with the offsets passed in, all with `mode`: node 0 with its mesh + `offset0`;
    // node 1, the umbrella, with its mesh + `umbrella` (0 open overhead, 1 as in animation 5) unless that is 4 or more; for a
    // recruit of the cult, the part they wear (0x1F3B80, also kept at 0x1BDA38) at node 2; node 3 with its mesh + `offset3`; then each later node that
    // has a mesh, with mesh (its place from node 4) + group x the model's group size (an CharPartModel's).
    // No room check; the second count rises by the node count.
    void Instance_DrawModelEx(GuestPtr<A3DObject> model, GuestPtr<Vec4> colour, int mode, int offset0, int group, int offset3,
                              int cult, int umbrella)
    {
        const GuestPtr<A3DNode> nodes = model->model->nodes;
        const auto matrix = [&](int i) { return worldMatrix(nodes + i); };
        const auto meshOf = [&](int i) { return meshIndex(nodes + i); };
        const auto count = [&] { return model->model->nodeCount; };
        queueTableMesh(model, matrix(0), colour, meshOf(0) + offset0, mode);
        if (umbrella < 4)
            queueTableMesh(model, matrix(1), colour, meshOf(1) + umbrella, mode);
        if (cult != 0)
        {
            const uint32_t part = globals::attachedPartModel.get().address;
            globals::lastAttachedPart.set(GuestPtr<A3DObject>{part});
            Instance_DrawMesh(GuestPtr<A3DObject>{part}, matrix(2), colour, 0, mode);
        }
        queueTableMesh(model, matrix(3), colour, meshOf(3) + offset3, mode);
        for (int i = 0; i < count() - 4; ++i)
        {
            if (meshOf(4 + i) == -1)
                continue;
            queueTableMesh(model, matrix(4 + i), colour, i + group * GuestPtr<CharPartModel>{model.address}->groupSize, mode);
        }
        globals::instanceLimitedCount.set(globals::instanceLimitedCount.get() + count());
    }

    // As Instance_DrawNode, also within a second count and limit.
    void Instance_DrawNodeLimited(GuestPtr<A3DObject> model, GuestPtr<Vec4> colour, int node, int mode)
    {
        if (globals::instanceCount.get() >= kMaxInstances || globals::instanceLimitedCount.get() >= globals::instanceLimit.get())
            return;
        queueInstance(model, nodeMatrix(model, node), colour, node, mode);
        globals::instanceLimitedCount.set(globals::instanceLimitedCount.get() + 1);
    }

    // ---- lights

    GuestPtr<LightSet> LightSet_ctor(GuestPtr<LightSet> lights)
    {
        LightSet_Init(lights);
        return lights;
    }

    // The model program for what follows: the light set's packet for 0x1A4780 (buildings and objects, `buildings` != 0)
    // or for 0x1A3C80 (people, the player, the menus' models).
    void LightSet_SelectProgram(GuestPtr<LightSet> lights, int buildings)
    {
        Dma_AppendCall(static_cast<int>(lights->packets[buildings == 0 ? 0 : 1]));
    }

    // The light set's two VU1 packets, one per model program: each uploads the colour table and what follows (26
    // quadwords) to VU1 address 0x12, calls the program's upload chain and sets the VIF double-buffer base and offset.
    void LightSet_BuildPackets(GuestPtr<LightSet> lights)
    {
        const uint32_t data = tagAddress(lights->groupA);
        const auto build = [&](uint32_t chain, uint32_t base, uint32_t offset) {
            const GuestPtr<uint32_t> p{static_cast<uint32_t>(PacketBuf_Tell())};
            const uint32_t words[20] = {
                0x10000000u, 0, 0, 0x11000000u,                   // cnt 0; VIF flush
                0x3000001Au, data, 0x01000101u, 0x6C1A0012u,      // ref 26 quadwords; stcycl, unpack v4-32 to 0x12
                0x10000000u, 0, 0, 0x11000000u,                   // cnt 0; flush
                0x50000000u, chain, 0, 0,                         // call the program's chain
                0x60000000u, 0, 0x03000000u | base, 0x02000000u | offset, // ret; VIF base, offset
            };
            for (uint32_t i = 0; i < 20; ++i)
                p[i] = words[i];
            PacketBuf_Seek(static_cast<int>((p + 20).address));
            return p.address;
        };
        lights->packets[0] = build(globals::kVu1PeopleProgram, 0x42, 0x1DF);
        lights->packets[1] = build(globals::kVu1BuildingProgram, 0xEA, 0x18B);
    }

    // Light set base setup: the two programs' output offsets (0x110 and 0xE0), every colour of both groups and the
    // instance colour set to 1, then its packets. Returns the set.
    int LightSet_Init(GuestPtr<LightSet> lights)
    {
        BaseObject_ctor(static_cast<int>(lights.address));
        lights->outputOffsets[0] = 0x110;
        lights->outputOffsets[1] = 0xE0;
        for (int i = 0; i < 12; ++i)
            for (Vec4 *colour : {&lights->groupA[i], &lights->groupB[i]})
            {
                colour->w = 1.0f;
                colour->z = 1.0f;
                colour->y = 1.0f;
                colour->x = 1.0f;
            }
        Vec4 &last = lights->instanceColour;
        last.w = 1.0f;
        last.z = 1.0f;
        last.y = 1.0f;
        last.x = 1.0f;
        LightSet_BuildPackets(lights);
        return static_cast<int>(lights.address);
    }

    // The light colours for the time of day: blended between the colours at the start of the current 2-hour
    // segment and the next (the second table set in rain or snow). Both groups get fixed parameters.
    void LightSet_UpdateByClock(GuestPtr<LightSet> lights, int clock, int weather)
    {
        const uint32_t set = weather != 0 ? 0x90u : 0u;
        const ps2f t = sdk::fmodf(fromInt(clock), 7200.0f);
        const int segment = clock / 7200;
        int next = segment + 1;
        if (next >= 12)
            next -= 12;
        const ps2f rest = ps2f(7200.0f) - t;
        const auto blend = [&](uint32_t table, uint32_t component) {
            const ps2f now = GuestPtr<ps2f>{table + set + 12u * static_cast<uint32_t>(segment) + 4u * component}[0];
            const ps2f then = GuestPtr<ps2f>{table + set + 12u * static_cast<uint32_t>(next) + 4u * component}[0];
            return (rest * now + t * then) / ps2f(7200.0f);
        };
        Vec4 &colourA = lights->groupA[1], &colourB = lights->groupB[1];
        colourA.x = blend(globals::kLightColoursA, 0);
        colourA.y = blend(globals::kLightColoursA, 1);
        colourA.z = blend(globals::kLightColoursA, 2);
        colourA.w = 1.0f;
        colourB.x = blend(globals::kLightColoursB, 0);
        colourB.y = blend(globals::kLightColoursB, 1);
        colourB.z = blend(globals::kLightColoursB, 2);
        colourB.w = 1.0f;
        lights->groupB[2] = colourB;
        for (Vec4 *params : {&lights->groupA[3], &lights->groupB[3]})
        {
            params->x = 4.0f;
            params->y = 1.0f;
            params->z = 1.0f;
            params->w = 2.0f;
        }
    }

    GuestPtr<LightSet> LightSet_DeletingDtor(GuestPtr<LightSet> lights, int16_t deleteFlag)
    {
        if (lights)
        {
            A3DObjectBase_DeletingDtor(GuestPtr<A3DObject>{lights.address}, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(lights.address);
        }
        return lights;
    }

    // ---- the city renderer

    // The map with people below it, then the buffers and the draw layers the renderer owns: the two cliff-side buffers
    // (0x8700 bytes each) and the two terrain buffers (0x9C00); the ground and side parameters; the two terrain packets
    // built at the packet buffer's position (which moves on past each); and the layers (rain, snow, F, water, placement, B
    // and A), the ones
    // that draw over the terrain quads getting the terrain buffers.
    GuestPtr<CityMap> CityRender_ctor(GuestPtr<CityMap> map)
    {
        MapPeople_ctor(map);
        map->vtable = globals::kCityRenderVtable;
        map->sideBuffers[0] = GuestPtr<void>{sdk::malloc(0x8700u)};
        map->sideBuffers[1] = GuestPtr<void>{sdk::malloc(0x8700u)};
        map->terrainBuffers[0] = GuestPtr<void>{sdk::malloc(0x9C00u)};
        map->terrainBuffers[1] = GuestPtr<void>{sdk::malloc(0x9C00u)};
        CityRender_InitParams(map);
        Terrain_InitParams(map);
        PacketBuf_Seek(static_cast<int>(Terrain_BuildGroundPackets(map, GuestPtr<uint32_t>{static_cast<uint32_t>(PacketBuf_Tell())}).address));
        PacketBuf_Seek(static_cast<int>(Terrain_BuildSidePackets(map, GuestPtr<uint32_t>{static_cast<uint32_t>(PacketBuf_Tell())}).address));
        const int buffers = static_cast<int>(addressOf(map->terrainBuffers));
        const auto make = [&](uint32_t size, auto &field, auto construct) {
            const uint32_t memory = sdk::operator_new(size);
            port::store<uint32_t>(addressOf(field), memory != 0u ? construct(memory) : 0u);
        };
        make(0x410, map->rain, [&](uint32_t o) { return RainLayer_ctor(GuestPtr<RainLayer>{o}, buffers).address; });
        make(0x6E0, map->snow, [&](uint32_t o) { return SnowLayer_ctor(GuestPtr<SnowLayer>{o}, buffers).address; });
        make(0x140, map->litRoads, [&](uint32_t o) { return LitRoadLayer_ctor(GuestPtr<LitRoadLayer>{o}).address; });
        make(0x2E0, map->water, [&](uint32_t o) { return WaterLayer_ctor(GuestPtr<WaterLayer>{o}, buffers).address; });
        make(0x240, map->placement, [&](uint32_t o) { return PlacementLayer_ctor(GuestPtr<PlacementLayer>{o}).address; });
        make(0x230, map->waterBottom, [&](uint32_t o) { return WaterBottomLayer_ctor(GuestPtr<WaterBottomLayer>{o}).address; });
        make(0x2440, map->claimMet, [&](uint32_t o) { return ClaimMetLayer_ctor(GuestPtr<ClaimMetLayer>{o}).address; });
        return map;
    }

    // City render passes; the frame parity (0x1BDCD0) picks one of two packet sets.
    void CityRender_DrawClaimMet(GuestPtr<CityMap> map) { ClaimMetLayer_Draw(map->claimMet); }

    void CityRender_DrawWater(GuestPtr<CityMap> map, GuestPtr<CityScene> city)
    {
        WaterLayer_Draw(map->water, static_cast<int>(globals::frameParity.get() & 1u), city->waterLevel);
    }

    void CityRender_DrawPlacement(GuestPtr<CityMap> map, int pass)
    {
        const uint32_t parity = globals::frameParity.get() & 1u;
        PlacementLayer_Draw(map->placement, static_cast<int>(map->chunkPackets[parity]), map, pass);
    }

    // The terrain: the base ground pass over this frame's chunk packet, the cliff sides, then the water bottom
    // (layer B) and the lit roads (layer F) over the same chunk packet.
    void CityRender_DrawTerrain(GuestPtr<CityMap> map, GuestPtr<CityScene>)
    {
        const uint32_t parity = globals::frameParity.get() & 1u;
        const int packet = static_cast<int>(map->chunkPackets[parity]);
        Dma_AppendCall(static_cast<int>(map->groundPacket));
        Dma_AppendCall(packet);
        Dma_AppendCall(static_cast<int>(map->sidePackets[parity]));
        WaterBottomLayer_Draw(map->waterBottom, packet);
        LitRoadLayer_Draw(map->litRoads, packet);
    }

    // The weather: pass 0 the rain, other passes the snow, each with this frame's chunk packet (by the parity of
    // 0x1BDCD0). The city calls it only in rain (2) or snow (3).
    void CityRender_DrawWeather(GuestPtr<CityMap> map, GuestPtr<CityScene> city, int pass, GuestPtr<Vec4> view)
    {
        const uint32_t parity = globals::frameParity.get() & 1u;
        const int packet = static_cast<int>(map->chunkPackets[parity]);
        if (pass != 0)
            SnowLayer_Draw(map->snow, static_cast<int>(parity), packet, city->clock, view);
        else
            RainLayer_Draw(map->rain, static_cast<int>(parity), packet, city->clock);
    }

    // The base ground pass's parameters: mask 1.
    void CityRender_InitParams(GuestPtr<CityMap> map)
    {
        packet::putPassParams(map->groundParams, {128.0f, 128.0f, 128.0f, 128.0f}, 0x99308000u, 0x4004B085u, 0x3Cu);
        putWords(map->groundParams.mask, {0, 0, 0, 1u});
    }

    namespace
    {
        // The camera's list of what is in view starts at the first distance bucket: nodes (TerrainEntry) with the next node,
        // the object index (0 for a bucket) and the camera distance; a second walk starts at the last bucket and follows
        // the prev links (mm_CityRender_CollectObjects). The objects drawn this frame
        // (map->sorted) lose their "drawn" flag 4 at the end.
        void clearDrawnFlags(GuestPtr<CityMap> map)
        {
            for (int i = 0; i < map->sortedCount; ++i)
            {
                const GuestPtr<MapObject> obj = map->objects + map->sorted[i].object;
                obj->flags = static_cast<uint16_t>(obj->flags & ~object_flag::kVisited);
            }
        }

        // The tile's centre of the object's footprint: x = tile x - 64 + size / 2, z = 64 - tile z' - size / 2 (z' counted
        // from the other side, 128 - z).
        ps2f footprintX(uint32_t tile, ps2f half) { return (fromInt(static_cast<int32_t>(tile & 0x7F)) - ps2f(64.0f)) + half; }

        ps2f footprintZ(uint32_t tile, ps2f half) { return (fromInt(0x80 - static_cast<int32_t>(tile >> 7)) - ps2f(64.0f)) - half; }
    }

    // Every object in view that is not drawn yet this frame (flag 4 marks it) has its type's drawPeople slot
    // called with the footprint's middle and the ground height, the facing, the city, the object, a part word
    // (0) and the draw mode (2, fog, when the camera distance + 1 is past the fog start, else 0).
    void CityRender_UpdatePeople(GuestPtr<CityMap> map, GuestPtr<CityScene> city)
    {
        port::GuestFrame<0x70> frame; // the flag word at +0x6C
        const uint32_t flagsAt = frame.ptr().address + 0x6Cu;
        const ps2f fogNear = city->cityCamera->base.fogNear;
        GuestPtr<TerrainEntry> node = GuestPtr<TerrainEntry>{addressOf(map->buckets[0])};
        do
        {
            const uint32_t index = node->object;
            if (index != 0)
            {
                const GuestPtr<MapObject> obj = map->objects + index;
                if ((obj->flags & object_flag::kVisited) == 0)
                {
                    obj->flags = static_cast<uint16_t>(obj->flags | object_flag::kVisited);
                    const int facing = Map_GetTileFacing(map, obj->tile);
                    const GuestPtr<BuildingType> btype = typeOf(obj);
                    const uint32_t tile = obj->tile;
                    const ps2f half = fromInt(btype->size) / ps2f(2.0f);
                    const ps2f x = footprintX(tile, half);
                    const ps2f y = map->tiles[tile].height;
                    const ps2f z = footprintZ(tile, half);
                    const int mode = ps2f(1.0f) + node->distance <= fogNear ? 0 : 2;
                    port::store<uint32_t>(flagsAt, 0);
                    const GuestPtr<MapObject> current = map->objects + node->object;
                    const GuestPtr<BuildingType> type = typeOf(current);
                    port::callGuest<void>(type->vtable->drawPeople,
                                          x, y, z, type, facing, city, current, flagsAt, mode, map->people);
                }
            }
            node = GuestPtr<TerrainEntry>{node->next};
        } while (node);
        clearDrawnFlags(map);
        // Enhancement (extras.cpp): the head-turn slot timers count down once a frame, not again for each extras batch
        // (the pass is undone either way)
        if (!port::enhance::inSidePass())
            CharType_TickSlots();
    }

    // The same walk for drawing the buildings: objects not marked yet and without flag 0x80 go through every object of
    // their stack (bottom up, 0.8 higher for each above the first; heights grow downwards) with the type's draw slot, the
    // part word as in the collision walks (1 for the first, then 2; 3 or 4 for the top one, 0 alone), and the draw mode
    // that each instance passes to the model program (0x1A4780 reads it from the instance matrix's last word): 2 (fog per
    // vertex) when the camera is more than 10 above the ground (y below -10) or the object is past the fog start, 1 (clip
    // the triangles that cross the view volume instead of dropping them) when the camera is within the footprint's reach,
    // else 0. A built object whose claim was met (flags 0x20 and 8) with a counting variant byte (up to 0x2D) also asks
    // ClaimMetLayer for an instance at the highest object that counts.
    void CityRender_CollectObjects(GuestPtr<CityMap> map, GuestPtr<CityScene> city)
    {
        port::GuestFrame<0xE0> frame; // the flag word at +0xDC
        const uint32_t flagsAt = frame.ptr().address + 0xDCu;
        const GuestPtr<CityCamera> camera = city->cityCamera;
        const ps2f fogNear = camera->base.fogNear;
        ClaimMetLayer_BeginFrame(map->claimMet, static_cast<int>(globals::frameParity.get() & 1u));
        GuestPtr<BuildingType> lastType;
        ps2f bestHeight = 0.0f;
        GuestPtr<TerrainEntry> node = GuestPtr<TerrainEntry>{addressOf(map->buckets[149])}; // the far end, walked back
        do
        {
            const uint32_t index = node->object;
            if (index != 0)
            {
                const GuestPtr<MapObject> obj = map->objects + index;
                if ((obj->flags & object_flag::kVisited) == 0)
                {
                    obj->flags = static_cast<uint16_t>(obj->flags | object_flag::kVisited);
                    if ((obj->flags & object_flag::kHidden) == 0)
                    {
                        const int facing = Map_GetTileFacing(map, obj->tile);
                        GuestPtr<BuildingType> btype = typeOf(obj);
                        const ps2f size = fromInt(btype->size);
                        const uint32_t tile = obj->tile;
                        const ps2f half = size / ps2f(2.0f);
                        ps2f y = map->tiles[tile].height;
                        const ps2f x = footprintX(tile, half);
                        const ps2f z = footprintZ(tile, half);
                        uint32_t reached = node->object;
                        port::store<uint32_t>(flagsAt, 1);
                        const ps2f distance = node->distance;
                        int mode;
                        if (camera->base.eye.y < ps2f(-10.0f) || fogNear < distance + half)
                            mode = 2;
                        else
                            mode = distance < size + half ? 1 : 0;
                        uint32_t depth = 0, best = 0;
                        lastType = btype;
                        while (reached != kNoObject)
                        {
                            ++depth;
                            const GuestPtr<MapObject> level = map->objects + reached;
                            if (level->nextOnTile == kNoObject)
                            {
                                const uint32_t flags = port::load<uint32_t>(flagsAt);
                                if ((flags & 7u) == 1)
                                    port::store<uint32_t>(flagsAt, flags & 8u);
                                else
                                    port::store<uint32_t>(flagsAt, (flags & 8u) | (depth == lastType->maxStack ? 3u : 4u));
                            }
                            lastType = typeOf(level);
                            port::callGuest<void>(lastType->vtable->draw, x, y, z, lastType, facing, city, level, flagsAt, mode);
                            const GuestPtr<MapObject> after = map->objects + reached;
                            if ((after->flags & object_flag::kClaimMet) != 0 && (after->flags & object_flag::kBuilt) != 0)
                            {
                                const uint32_t count = after->variant & 0xFFu;
                                if (count != 0)
                                {
                                    if (best < count)
                                    {
                                        best = count;
                                        bestHeight = y;
                                    }
                                    const uint32_t next = (count + 1u) & 0xFFu;
                                    port::store<uint8_t>(addressOf(after->variant), static_cast<uint8_t>(next)); // the low byte
                                    if (next >= 0x2E)
                                        port::store<uint8_t>(addressOf(after->variant), 0);
                                }
                            }
                            port::store<uint32_t>(flagsAt, (port::load<uint32_t>(flagsAt) & 8u) | 2u);
                            y = y - ps2f(0.8f);
                            reached = (map->objects + reached)->nextOnTile;
                        }
                        if (best != 0)
                            ClaimMetLayer_AddInstance(map->claimMet, lastType->size, static_cast<int>(best), x, bestHeight, z);
                    }
                }
            }
            node = GuestPtr<TerrainEntry>{node->prev};
        } while (node);
        clearDrawnFlags(map);
    }

    // The layers are deleted (A, D, E, F, G, C, B), then the four buffers, then the map below the renderer.
    GuestPtr<CityMap> CityRender_dtor(GuestPtr<CityMap> map, int16_t deleteFlag)
    {
        if (map)
        {
            map->vtable = globals::kCityRenderVtable;
            lifetime::deleteWith(addressOf(map->claimMet), [](uint32_t o) { ClaimMetLayer_DeletingDtor(GuestPtr<ClaimMetLayer>{o}, 1); });
            lifetime::deleteWith(addressOf(map->rain), [](uint32_t o) { RainLayer_DeletingDtor(GuestPtr<RainLayer>{o}, 1); });
            lifetime::deleteWith(addressOf(map->snow), [](uint32_t o) { SnowLayer_DeletingDtor(GuestPtr<SnowLayer>{o}, 1); });
            lifetime::deleteWith(addressOf(map->litRoads), [](uint32_t o) { LitRoadLayer_DeletingDtor(GuestPtr<LitRoadLayer>{o}, 1); });
            lifetime::deleteWith(addressOf(map->water), [](uint32_t o) { WaterLayer_DeletingDtor(GuestPtr<WaterLayer>{o}, 1); });
            lifetime::deleteWith(addressOf(map->placement), [](uint32_t o) { PlacementLayer_DeletingDtor(GuestPtr<PlacementLayer>{o}, 1); });
            lifetime::deleteWith(addressOf(map->waterBottom), [](uint32_t o) { WaterBottomLayer_DeletingDtor(GuestPtr<WaterBottomLayer>{o}, 1); });
            for (const uint32_t field : {addressOf(map->terrainBuffers[0]), addressOf(map->terrainBuffers[1]), addressOf(map->sideBuffers[0]),
                                         addressOf(map->sideBuffers[1])})
                lifetime::deleteWith(field, [](uint32_t o) { sdk::free(o); });
            MapPeople_dtor(map, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(map.address);
        }
        return map;
    }

    PORT_FN(Gs_InitDisplay);
    PORT_FN(Dma_AppendCall);
    PORT_FN(Dma_KickVif1Now);
    PORT_FN(DmaChain_Begin);
    PORT_FN(DmaChain_Next);
    PORT_FN(DmaList_QueueFade);
    PORT_FN(DmaList_QueueGsDefaults);
    PORT_FN(DmaList_QueueClearScreen);
    PORT_FN(DmaList_QueueClearZ);
    PORT_FN(DmaList_BeginScene);
    PORT_FN(DmaList_InitPackets);
    PORT_FN(DmaList_Flip);
    PORT_FN(DmaList_KickFrame);
    PORT_FN(DmaList_QueueOtherOverlay);
    PORT_FN(DmaList_Rewind);
    PORT_FN(DmaList_Free);
    PORT_FN(DmaList_Init);
    PORT_FN(Packet_Draw);
    PORT_FN(PacketBuf_Seek);
    PORT_FN(PacketBuf_Tell);
    PORT_FN(Perf_AdaptDrawRange);
    PORT_FN(TexImage_Convert);
    PORT_FN(TexImage_Load);
    PORT_FN(TexImage_Upload);
    PORT_FN(TexImage_dtor);
    PORT_FN(TexSprite_SetPosScale);
    PORT_FN(TexSprite_SetAlpha);
    PORT_FN(TexSprite_GreenToAlpha);
    PORT_FN(TexSprite_Draw);
    PORT_FN(TexSprite_BuildPacket);
    PORT_FN(TexSprite_SetFrame);
    PORT_FN(TexSprite_SetClip);
    PORT_FN(TexSprite_Load);
    PORT_FN(TexSprite_dtor);
    PORT_FN(A3D_GetAnimLength);
    PORT_FN(A3D_Animate);
    PORT_FN(A3D_AnimateCharacter);
    PORT_FN(A3D_AnimateIfRoom);
    PORT_FN(A3D_Relocate);
    PORT_FN(A3DObjectBase_DeletingDtor);
    PORT_FN(A3DObject_UpdateNodeMatrix);
    PORT_FN(A3DObject_UpdateMatrices);
    PORT_FN(A3DObject_Draw);
    PORT_FN(A3DObject_DrawNode);
    PORT_FN(A3DObject_ChangeLuminosity);
    PORT_FN(A3DObject_LoadAsync);
    PORT_FN(A3DObject_Load);
    PORT_FN(A3DObject_dtor);
    PORT_FN(CharPartModel_ctor);
    PORT_FN(CharPartModel_LoadAsync);
    PORT_FN(InstanceBase_ctor);
    PORT_FN(InstanceModel_ctor);
    PORT_FN(InstanceBuf_Init);
    PORT_FN(Instance_DrawMesh);
    PORT_FN(Instance_DrawNode);
    PORT_FN(Instance_DrawModel);
    PORT_FN(Instance_DrawModelLit);
    PORT_FN(Instance_DrawModelEx);
    PORT_FN(Instance_DrawNodeLimited);
    PORT_FN(LightSet_ctor);
    PORT_FN(LightSet_SelectProgram);
    PORT_FN(LightSet_BuildPackets);
    PORT_FN(LightSet_Init);
    PORT_FN(LightSet_UpdateByClock);
    PORT_FN(LightSet_DeletingDtor);
    PORT_FN(CityRender_ctor);
    PORT_FN(CityRender_DrawClaimMet);
    PORT_FN(CityRender_DrawWater);
    PORT_FN(CityRender_DrawPlacement);
    PORT_FN(CityRender_DrawTerrain);
    PORT_FN(CityRender_DrawWeather);
    PORT_FN(CityRender_InitParams);
    PORT_FN(CityRender_UpdatePeople);
    PORT_FN(CityRender_CollectObjects);
    PORT_FN(CityRender_dtor);
}
