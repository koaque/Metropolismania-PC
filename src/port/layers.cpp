// The city's render layers: water and its bottom, the lit roads, the placement marks, the claims met, rain and snow. Each
// constructor sets the layer's parameters and builds its VU1 packet in the packet buffer, which then moves past it; the
// water, lit road and placement layers also get the city map's vertex buffers.

#include "enhance.h"
#include "game_functions.h"
#include "game_globals.h"
#include "render.h"
#include "sdk.h"
#include "vu0.h"

#include <cmath>
#include <cstddef>

namespace mm
{
    using packet::addressOf;
    using packet::putFloats;
    using packet::putHalvesStq;
    using packet::putWords;
    using packet::tagAddress;
    using packet::packTex0;
    using packet::kGsTex0_1;
    using packet::kPsmCt32;
    using packet::kPsmT4;

    // ---- the bottom of the water

    GuestPtr<WaterBottomLayer> WaterBottomLayer_ctor(GuestPtr<WaterBottomLayer> layer)
    {
        BaseObject_ctor(static_cast<int>(layer.address));
        WaterBottomLayer_InitParams(layer);
        PacketBuf_Seek(static_cast<int>(WaterBottomLayer_BuildPacket(layer, GuestPtr<uint32_t>{static_cast<uint32_t>(PacketBuf_Tell())}).address));
        return layer;
    }

    void WaterBottomLayer_Draw(GuestPtr<WaterBottomLayer> layer, int packet)
    {
        Dma_AppendCall(static_cast<int>(layer->seaPacket));
        Dma_AppendCall(packet);
        Dma_AppendCall(static_cast<int>(layer->lakePacket));
        Dma_AppendCall(packet);
    }

    // The water bottom's packets: the first calls the chain at 0x1AA340, uploads the layer's parameters (19 quadwords)
    // to VU1 0x1C, sets the VIF base and offset and starts the program (the sea); the second uploads the lakes' texture
    // and mask to 0x1D and 0x2D and starts the program again.
    GuestPtr<uint32_t> WaterBottomLayer_BuildPacket(GuestPtr<WaterBottomLayer> layer, GuestPtr<uint32_t> packet)
    {
        layer->seaPacket = packet.address;
        putWords(packet.address, {
            0x10000000u, 0, 0, 0x11000000u,                                  // cnt 0; VIF flush
            0x50000000u, globals::kVu1WaterBottomProgram, 0, 0,                                  // call
            0x30000013u, tagAddress(layer->params), 0x01000101u, 0x6C13001Cu, // ref 19 quadwords; unpack to 0x1C
            0x10000000u, 0, 0x03000056u, 0x020001D5u,                        // VIF base 0x56, offset 0x1D5
            0x10000000u, 0, 0x14000000u, 0x11000000u,                        // mscal; flush
            0x60000000u, 0, 0, 0,                                            // ret
        });
        layer->lakePacket = packet.address + 0x60u;
        putWords(packet.address + 0x60u, {
            0x10000000u, 0, 0, 0x11000000u,                                  // cnt 0; flush
            0x30000001u, tagAddress(layer->lakeTex0), 0x01000101u, 0x6C01001Du, // ref 1 quadword; unpack to 0x1D
            0x30000001u, tagAddress(layer->lakeMask), 0x01000101u, 0x6C01002Du, // ref 1 quadword; unpack to 0x2D
            0x10000000u, 0, 0x14000000u, 0x11000000u,                        // mscal; flush
            0x60000000u, 0, 0, 0,                                            // ret
        });
        return packet + 0x2C;
    }

    // The water bottom (layer B): its program draws each quad again with the corners' heights at 0.6 y + 0.08 (extra).
    // Heights grow downwards, so the copy lies above the ground only where that is deeper than 0.2: the sand or rock
    // covers the bottom and the low strip of shore, seen through the water. The first pass lays sand (GROUND.TEX part
    // 17) over the quads with flag 0x20 (the sea), the second rock (part 24, lakeTex0) over those with 0x40 (the
    // lakes).
    void WaterBottomLayer_InitParams(GuestPtr<WaterBottomLayer> layer)
    {
        packet::putPassParams(layer->params, {128.0f, 128.0f, 128.0f, 128.0f}, 0x9930a698u, 0x4004b085u, 0x3cu);
        putWords(layer->params.mask, {0x0u, 0x0u, 0x0u, 0x20u});
        putFloats(layer->extra, 0.6f, 0.08f, 0.0f, 0.0f);
        putWords(layer->lakeMask, {0x0u, 0x0u, 0x0u, 0x40u});
        putWords(layer->lakeTex0, {0x9930a708u, 0x4004b085u, 0x0u, 0x0u});
    }

    namespace
    {
        // The deleting destructor shared by the render layers: the base destructor, then the delete when the flag is positive.
        uint32_t layerDeletingDtor(uint32_t layer, int16_t deleteFlag)
        {
            if (layer != 0u)
            {
                BaseObject_dtor(static_cast<int>(layer), 0);
                if (0 < deleteFlag)
                    sdk::operator_delete(layer);
            }
            return layer;
        }
    }

    GuestPtr<WaterBottomLayer> WaterBottomLayer_DeletingDtor(GuestPtr<WaterBottomLayer> layer, int16_t deleteFlag)
    {
        return GuestPtr<WaterBottomLayer>{layerDeletingDtor(layer.address, deleteFlag)};
    }

    // ---- the water

    GuestPtr<WaterLayer> WaterLayer_ctor(GuestPtr<WaterLayer> layer, int buffers)
    {
        BaseObject_ctor(static_cast<int>(layer.address));
        WaterLayer_InitParams(layer);
        const GuestPtr<uint32_t> packet{static_cast<uint32_t>(PacketBuf_Tell())};
        PacketBuf_Seek(static_cast<int>(WaterLayer_BuildPacket(layer, packet, GuestPtr<int32_t>{static_cast<uint32_t>(buffers)}).address));
        return layer;
    }

    // The water's waves (layer G). A phase runs from -pi/2 to pi/2 in steps of 0.05, then starts over with the
    // direction flipped. The program (0x1A6440) moves each corner of a quad under the water to the water level plus
    // 0.06 * direction * sin((|z| mod pi) + phase - pi/2), a wave along z (waveParams). sin(phase) and
    // sin(phase + pi/2) (wrapped, flipping its own direction) give two sway offsets of up to 0.05 for the two textures'
    // coordinates: the first set's s sways by one and its t scrolls forward 0.002 a frame, the second's (1.2 times
    // the sway, 0.7 to the side) by the other and scrolls back 0.001; corners at s 0.5 take the other offset. Both
    // scrolls wrap at 1.
    void WaterLayer_AnimateWaves(GuestPtr<WaterLayer> layer, ps2f waterLevel)
    {
        const auto initOnce = [](uint32_t address, uint32_t bits) {
            if (port::load<int8_t>(address + 4u) == 0)
            {
                port::store<uint32_t>(address, bits);
                port::store<int8_t>(address + 4u, 1);
            }
        };
        initOnce(globals::kWavePhase, 0xBFC90FDBu); // -pi/2
        initOnce(globals::kWaveDirection, 0x3F800000u); // 1
        initOnce(globals::kWaveScrollA, 0);
        initOnce(globals::kWaveScrollB, 0);
        ps2f &phase = *GuestPtr<ps2f>{globals::kWavePhase};
        ps2f &direction = *GuestPtr<ps2f>{globals::kWaveDirection};
        ps2f &scrollA = *GuestPtr<ps2f>{globals::kWaveScrollA};
        ps2f &scrollB = *GuestPtr<ps2f>{globals::kWaveScrollB};
        const ps2f halfPi = 1.57079637050628662109375f, pi = 3.1415927410125732421875f;
        phase = phase + ps2f(0.05f);
        if (!(phase < halfPi))
        {
            direction = direction * ps2f(-1.0f);
            phase = -halfPi;
        }
        layer->waveParamsA.w = pi;
        layer->waveParamsA.z = 0.3183098733425140380859375f; // 1/pi
        layer->waveParamsA.y = phase - halfPi;
        layer->waveParamsA.x = 1.0f;
        layer->waveParamsB.w = 0.0f;
        layer->waveParamsB.z = phase;
        layer->waveParamsB.y = waterLevel;
        layer->waveParamsB.x = ps2f(0.06f) * direction;
        ps2f angleB = halfPi + phase;
        ps2f directionB = direction;
        if (!(angleB < halfPi))
        {
            angleB = angleB - pi;
            directionB = directionB * ps2f(-1.0f);
        }
        const ps2f swayA = direction * (ps2f(0.05f) * sdk::sinf(phase));
        const ps2f swayB = directionB * (ps2f(0.05f) * sdk::sinf(angleB));
        scrollA = scrollA + ps2f(0.002f);
        if (!(scrollA < ps2f(1.0f)))
            scrollA = 0.0f;
        scrollB = scrollB - ps2f(0.001f);
        if (scrollB < ps2f(0.0f))
            scrollB = scrollB + ps2f(1.0f);
        for (int i = 0; i < 12; ++i)
        {
            layer->texCoordsA[i].y = layer->texCoordsRest[i].y + scrollA;
            const ps2f x = layer->texCoordsRest[i].x;
            layer->texCoordsA[i].x = ps2f(0.5f) == x ? x + swayB : x + swayA;
        }
        const ps2f swayA2 = ps2f(1.2f) * swayA, swayB2 = ps2f(1.2f) * swayB;
        for (int i = 0; i < 12; ++i)
        {
            layer->texCoordsB[i].y = layer->texCoordsRest[i].y + scrollB;
            const ps2f x = layer->texCoordsRest[i].x;
            layer->texCoordsB[i].x = ps2f(0.7f) + (x + (ps2f(0.5f) == x ? swayA2 : swayB2));
        }
    }

    // The water: the waves move on (around the water level), then this frame's packet (one per terrain buffer) is
    // queued.
    void WaterLayer_Draw(GuestPtr<WaterLayer> layer, int pass, ps2f waterLevel)
    {
        // Enhancement (extras.cpp): the extras pass draws its batches with the frame's waves, so they line up with the
        // game's own water instead of running a step ahead each batch (the pass is undone either way).
        if (!port::enhance::inSidePass())
            WaterLayer_AnimateWaves(layer, waterLevel);
        Dma_AppendCall(static_cast<int>(layer->packets[pass]));
    }

    // The water keeps its texture coordinates at rest (texCoordsRest) and copies them to both textures' sets.
    void WaterLayer_InitParams(GuestPtr<WaterLayer> layer)
    {
        putFloats(layer->colour, 128.0f, 128.0f, 128.0f, 60.0f);
        putWords(layer->outputOffsets, {0x40u, 0x10u, 0, 0});
        putWords(layer->gifTag, {0x8020u, 0xD0000000u, 0x24124120u, 0x00041241u}); // 32 loops of 13
        putWords(layer->primB, {0x27Cu, 0, 0, 0});
        putWords(layer->primA, {0x7Cu, 0, 0, 0});
        putWords(layer->mask, {0, 0, 0, 2u});
        putHalvesStq(layer->texCoordsRest);
        for (int i = 0; i < 12; ++i)
        {
            layer->texCoordsA[i] = layer->texCoordsRest[i];
            layer->texCoordsB[i] = layer->texCoordsRest[i];
        }
    }

    // The water: two sections, one per terrain buffer. Each starts with the GS state for both contexts (ALPHA_1 and
    // ALPHA_2, TEX0_1 and TEX0_2), the program 0x1A6440 and the layer's parameters, then the buffer's quads in 39
    // chunks of 0x400 bytes (4 groups of 8, then 7 singles) and a RET. Returns the end.
    GuestPtr<uint32_t> WaterLayer_BuildPacket(GuestPtr<WaterLayer> layer, GuestPtr<uint32_t> packet, GuestPtr<int32_t> buffers)
    {
        const uint32_t layerTag = tagAddress(*layer);
        const auto header = [&](uint32_t at) {
            putWords(at + 0x0u, {0x10000005u, 0x0u, 0x11000000u, 0x50000005u});
            putWords(at + 0x10u, {0x8004u, 0x10000000u, 0xEu, 0x0u});
            putWords(at + 0x20u, {0x48u, 0x50u, 0x42u, 0x0u});
            putWords(at + 0x30u, {0x64u, 0x50u, 0x43u, 0x0u});
            putWords(at + 0x40u, {0x9930A78Cu, 0x4004F105u, 0x6u, 0x0u});
            putWords(at + 0x50u, {0x9930A78Cu, 0x4004F105u, 0x7u, 0x0u});
            putWords(at + 0x60u, {0x50000000u, 0x1A6440u, 0x0u, 0x0u});
            putWords(at + 0x70u, {0x30000021u, layerTag, 0x1000101u, 0x6C21001Cu});
            putWords(at + 0x80u, {0x10000000u, 0x0u, 0x300003Eu, 0x20001E1u});
            putWords(at + 0x90u, {0x10000000u, 0x0u, 0x14000000u, 0x11000000u});
        };
        const auto chunk = [](uint32_t at, uint32_t source) {
            putWords(at + 0x0u, {0x30000040u, source & 0x7FFFFFFFu, 0x0u, 0x6C408000u});
            putWords(at + 0x10u, {0x10000000u, 0x0u, 0x0u, 0x17000000u});
        };
        uint32_t at = packet.address;
        layer->packets[0] = at;
        header(at);
        at += 0xA0u;
        for (int section = 0; section < 2; ++section)
        {
            uint32_t source = static_cast<uint32_t>(buffers[section]);
            uint32_t chunks = 0;
            for (; chunks < 0x1F; chunks += 8)
            {
                for (uint32_t k = 0; k < 8; ++k)
                    chunk(at + 0x20u * k, source + 0x400u * k);
                at += 0x100u;
                source += 0x2000u;
            }
            for (; chunks < 0x27; ++chunks)
            {
                chunk(at, source);
                at += 0x20u;
                source += 0x400u;
            }
            putWords(at + 0x0u, {0x60000000u, 0x0u, 0x0u, 0x0u});
            if (section == 1)
                return GuestPtr<uint32_t>{at + 0x10u};
            layer->packets[1] = at + 0x10u;
            header(at + 0x10u);
            at += 0xB0u;
        }
        return GuestPtr<uint32_t>{at};
    }

    GuestPtr<WaterLayer> WaterLayer_DeletingDtor(GuestPtr<WaterLayer> layer, int16_t deleteFlag)
    {
        return GuestPtr<WaterLayer>{layerDeletingDtor(layer.address, deleteFlag)};
    }

    // ---- the lit roads

    GuestPtr<LitRoadLayer> LitRoadLayer_ctor(GuestPtr<LitRoadLayer> layer)
    {
        BaseObject_ctor(static_cast<int>(layer.address));
        LitRoadLayer_InitParams(layer);
        PacketBuf_Seek(static_cast<int>(LitRoadLayer_BuildPacket(layer, GuestPtr<uint32_t>{static_cast<uint32_t>(PacketBuf_Tell())}).address));
        return layer;
    }

    void LitRoadLayer_Draw(GuestPtr<LitRoadLayer> layer, int packet)
    {
        Dma_AppendCall(static_cast<int>(layer->packet));
        Dma_AppendCall(packet);
    }

    // The lit roads' packet: ALPHA_1 (0x30_00000048) through the GIF, then like the water bottom's first packet with
    // the chain at 0x1A91C0.
    GuestPtr<uint32_t> LitRoadLayer_BuildPacket(GuestPtr<LitRoadLayer> layer, GuestPtr<uint32_t> packet)
    {
        layer->packet = packet.address;
        putWords(packet.address, {
            0x10000002u, 0, 0x11000000u, 0x50000002u,                        // cnt 2 quadwords; flush, direct 2
            0x8001u, 0x10000000u, 0xEu, 0,                                   // GIF tag: one A+D register
            0x48u, 0x30u, 0x42u, 0,                                          // ALPHA_1
            0x10000000u, 0, 0, 0x11000000u,                                  // cnt 0; flush
            0x50000000u, globals::kVu1LitRoadProgram, 0, 0,                                  // call
            0x30000013u, tagAddress(layer->params), 0x01000101u, 0x6C13001Cu, // ref 19 quadwords; unpack to 0x1C
            0x10000000u, 0, 0x03000056u, 0x020001D5u,                        // VIF base 0x56, offset 0x1D5
            0x10000000u, 0, 0x14000000u, 0x11000000u,                        // mscal; flush
            0x60000000u, 0, 0, 0,                                            // ret
        });
        return packet + 0x24;
    }

    void LitRoadLayer_InitParams(GuestPtr<LitRoadLayer> layer)
    {
        packet::putPassParams(layer->params, {128.0f, 128.0f, 128.0f, 128.0f}, 0x9930A7A4u, 0x4004F405u, 0x7Cu);
        putWords(layer->params.mask, {0, 0, 0, 0x10u});
    }

    GuestPtr<LitRoadLayer> LitRoadLayer_DeletingDtor(GuestPtr<LitRoadLayer> layer, int16_t deleteFlag)
    {
        return GuestPtr<LitRoadLayer>{layerDeletingDtor(layer.address, deleteFlag)};
    }

    // ---- the placement marks

    GuestPtr<PlacementLayer> PlacementLayer_ctor(GuestPtr<PlacementLayer> layer)
    {
        BaseObject_ctor(static_cast<int>(layer.address));
        PlacementLayer_InitParams(layer);
        PacketBuf_Seek(static_cast<int>(PlacementLayer_BuildPacket(layer, GuestPtr<uint32_t>{static_cast<uint32_t>(PacketBuf_Tell())}).address));
        layer->marker = globals::placementMarkerModel.get();
        return layer;
    }

    // Building layer: whether a tile lies in the layer's active rectangle.
    int PlacementLayer_InTileRect(GuestPtr<PlacementLayer> layer, int x, int z)
    {
        if (layer->rectActive != 1)
            return 0;
        return x >= layer->rect.x0 && x <= layer->rect.x1 && z >= layer->rect.z0 && z <= layer->rect.z1;
    }

    // The draw parameters of the placement highlight (VU1 0x1C..0x22: two colours, the output offset, a GIF tag of 26
    // loops of 14 registers, the fill and outline PRIMs and the mask 4) and of the marker (a colour table of ones, the
    // output offset 0x110 and the instance colour).
    void PlacementLayer_InitParams(GuestPtr<PlacementLayer> layer)
    {
        putFloats(layer->fillColour, 255.0f, 0, 0, 128.0f);
        putFloats(layer->outlineColour, 0, 0, 0, 128.0f);
        putWords(layer->outputOffset, {0x68u, 0, 0, 0});
        putWords(layer->gifTag, {0x801Au, 0xE0000000u, 0x04144410u, 0x00444441u});
        putWords(layer->primA, {0x44u, 0, 0, 0});
        putWords(layer->primB, {0x82u, 0, 0, 0});
        putWords(layer->mask, {0, 0, 0, 4u});
        layer->outputOffsets[0] = 0x110;
        for (Vec4 &colour : layer->colours)
            putFloats(colour, 1.0f, 1.0f, 1.0f, 1.0f);
        putFloats(layer->instanceColour, 1.0f, 1.0f, 1.0f, 1.0f);
    }

    // The placement layer's three packets, one after the other: the highlight (ALPHA_1 set to 0x30_00000048, the chain at 0x1A7B30
    // and the highlight's seven quadwords to VU1 0x1C with the program started); the end (ALPHA_1 back to
    // 0x20_00000044); the marker (the colour table and what follows, 26 quadwords, to VU1 0x12, ALPHA_1 0x30_00000048
    // and the chain at 0x1A8330). Returns the end of the packets.
    GuestPtr<uint32_t> PlacementLayer_BuildPacket(GuestPtr<PlacementLayer> layer, GuestPtr<uint32_t> packet)
    {
        const uint32_t p = packet.address;
        layer->highlightPacket = p;
        layer->markerPacket = p + 0xc0u;
        layer->endPacket = p + 0x80u;
        putWords(p + 0x0u, {0x10000000u, 0x0u, 0x0u, 0x11000000u});
        putWords(p + 0x10u, {0x10000002u, 0x0u, 0x11000000u, 0x50000002u});
        putWords(p + 0x20u, {0x8001u, 0x10000000u, 0xeu, 0x0u});
        putWords(p + 0x30u, {0x48u, 0x30u, 0x42u, 0x0u});
        putWords(p + 0x40u, {0x50000000u, 0x1a7b30u, 0x0u, 0x0u});
        putWords(p + 0x50u, {0x30000007u, tagAddress(layer->fillColour), 0x1000101u, 0x6c07001cu});
        putWords(p + 0x60u, {0x10000000u, 0x0u, 0x3000056u, 0x20001d5u});
        putWords(p + 0x70u, {0x60000000u, 0x0u, 0x14000000u, 0x11000000u});
        putWords(p + 0x80u, {0x10000002u, 0x0u, 0x11000000u, 0x50000002u});
        putWords(p + 0x90u, {0x8001u, 0x10000000u, 0xeu, 0x0u});
        putWords(p + 0xa0u, {0x44u, 0x20u, 0x42u, 0x0u});
        putWords(p + 0xb0u, {0x60000000u, 0x0u, 0x0u, 0x0u});
        putWords(p + 0xc0u, {0x3000001au, tagAddress(layer->colours), 0x1000101u, 0x6c1a0012u});
        putWords(p + 0xd0u, {0x10000000u, 0x0u, 0x0u, 0x11000000u});
        putWords(p + 0xe0u, {0x10000002u, 0x0u, 0x11000000u, 0x50000002u});
        putWords(p + 0xf0u, {0x8001u, 0x10000000u, 0xeu, 0x0u});
        putWords(p + 0x100u, {0x48u, 0x30u, 0x42u, 0x0u});
        putWords(p + 0x110u, {0x50000000u, 0x1a8330u, 0x0u, 0x0u});
        putWords(p + 0x120u, {0x60000000u, 0x0u, 0x3000042u, 0x20001dfu});
        return GuestPtr<uint32_t>{p + 0x130u};
    }

    // The placement layer draws the highlighted rectangle: in mode 1 (pass 0) its three packets around the map's own
    // for this frame; in mode 2 (pass 1) the placement marker, node 0 of the marker model (node 1 for a size 3
    // building) put at the middle of the footprint at (rect.x0, rect.z0), 0.8 above the tile for the ground and for
    // each object stacked on it (heights grow downwards).
    void PlacementLayer_Draw(GuestPtr<PlacementLayer> layer, int packet, GuestPtr<CityMap> map, int pass)
    {
        if (layer->rectActive == 1 && pass == 0)
        {
            Dma_AppendCall(static_cast<int>(layer->highlightPacket));
            Dma_AppendCall(packet);
            Dma_AppendCall(static_cast<int>(layer->endPacket));
        }
        else if (layer->rectActive == 2 && pass == 1)
        {
            ps2f height = Map_GetHeightAt(map, layer->rect.x0, layer->rect.z0) - ps2f(0.8f);
            GuestPtr<MapObject> obj = Map_GetTileObject(map, layer->rect.x0, layer->rect.z0);
            const GuestPtr<BuildingType> type = typeOf(obj);
            const int node = type->size == 3 ? 1 : 0;
            for (; obj->nextOnTile != kNoObject; obj = Map_GetRecord(map, obj->nextOnTile))
                height = height - ps2f(0.8f);
            const GuestPtr<A3DObject> model = layer->marker;
            const GuestPtr<A3DNode> markerNode = model->model->nodes + node;
            Mat4_Copy(worldMatrix(markerNode), GuestPtr<Vec4>{globals::kIdentityMatrix});
            Vec4 &position = markerNode->slot.matrix[3];
            position.x = fromInt(layer->rect.x0) - ps2f(64.0f) + fromInt(type->size) / ps2f(2.0f);
            position.y = height;
            position.z = fromInt(0x80 - layer->rect.z0) - ps2f(64.0f) - fromInt(type->size) / ps2f(2.0f);
            Dma_AppendCall(static_cast<int>(layer->markerPacket));
            A3DObject_DrawNode(model, node);
            Dma_AppendCall(static_cast<int>(layer->endPacket));
        }
    }

    // The placement highlight: its fill colour, its rectangle (x0, z0, x1, z1) and its mode (1 the highlight, 2 the
    // marker).
    void PlacementLayer_Set(GuestPtr<PlacementLayer> layer, int mode, GuestPtr<TileRect> rect, GuestPtr<Vec4> colour)
    {
        layer->fillColour = *colour;
        layer->rect = *rect;
        layer->rectActive = mode;
    }

    GuestPtr<PlacementLayer> PlacementLayer_DeletingDtor(GuestPtr<PlacementLayer> layer, int16_t deleteFlag)
    {
        return GuestPtr<PlacementLayer>{layerDeletingDtor(layer.address, deleteFlag)};
    }

    // ---- the claims met (layer A: instances over built objects whose claim was met)

    // The layer: its base object, its packets at the packet buffer (which then moves past them), its model (0x1F3B70), and
    // the two buffers of 32 instances, each instance's packet set up (a CNT tag with FLUSH and DIRECT 2, a GIF tag of one
    // A+D register, ALPHA_1 0x80_00000068, a RET); then the output offset and the colour the program gets.
    GuestPtr<ClaimMetLayer> ClaimMetLayer_ctor(GuestPtr<ClaimMetLayer> layer)
    {
        BaseObject_ctor(static_cast<int>(layer.address));
        const int packet = PacketBuf_Tell();
        PacketBuf_Seek(static_cast<int>(ClaimMetLayer_BuildPacket(layer, GuestPtr<uint32_t>{static_cast<uint32_t>(packet)}).address));
        layer->model = globals::claimMetModel.get();
        for (ClaimMetInstance &instance : layer->instances)
        {
            putWords(instance.packet, {0x10000002u, 0, 0x11000000u, 0x50000002u, 0x8001u, 0x10000000u, 0xEu, 0});
            instance.alpha = 0x68;
            instance.fade = 0x80;
            putWords(instance.alphaRegister, {0x42, 0});
            putWords(instance.ret, {0x60000000u, 0, 0, 0});
        }
        layer->outputOffset[0] = 0x110;
        putFloats(layer->colour, 1.0f, 1.0f, 1.0f, 1.0f);
        return layer;
    }

    // The buffer the claim-met layer fills this frame, empty.
    void ClaimMetLayer_BeginFrame(GuestPtr<ClaimMetLayer> layer, int buffer)
    {
        layer->buffer = buffer;
        layer->count = 0;
    }

    // The claim-met layer's packets: the start uploads the layer's output offset and colour to VU1 address 0x2A, flushes, calls
    // the chain at 0x1A8330 and sets the VIF base and offset; the end sets ALPHA_1 (0x20_00000044) through the GIF.
    GuestPtr<uint32_t> ClaimMetLayer_BuildPacket(GuestPtr<ClaimMetLayer> layer, GuestPtr<uint32_t> packet)
    {
        layer->startPacket = packet.address;
        putWords(packet.address, {
            0x30000002u, tagAddress(layer->outputOffset), 0x01000101u, 0x6C02002Au, // ref 2 quadwords; stcycl, unpack v4-32 to 0x2A
            0x10000000u, 0, 0, 0x11000000u,                                         // cnt 0; VIF flush
            0x50000000u, globals::kVu1UnlitProgram, 0, 0,                           // call
            0x60000000u, 0, 0x03000042u, 0x020001DFu,                               // ret; VIF base 0x42, offset 0x1DF
        });
        layer->endPacket = packet.address + 0x40u;
        putWords(packet.address + 0x40u, {
            0x10000002u, 0, 0x11000000u, 0x50000002u, // cnt 2 quadwords; flush, direct 2
            0x8001u, 0x10000000u, 0xEu, 0,            // GIF tag: one A+D register
            0x44u, 0x20u, 0x42u, 0,                   // ALPHA_1
            0x60000000u, 0, 0, 0,                     // ret
        });
        return packet + 0x20;
    }

    // The claim-met layer: the start packet, then for each of this frame's instances its packet (ALPHA_1 with its fade) and its
    // two meshes (2n and 2n + 1) under its matrix, then the end packet.
    void ClaimMetLayer_Draw(GuestPtr<ClaimMetLayer> layer)
    {
        if (layer->count == 0)
            return;
        Dma_AppendCall(static_cast<int>(layer->startPacket));
        for (int i = 0; i < layer->count; ++i)
        {
            // The buffer and the model are read again for every use, as in the original.
            const auto instance = [&] { return claimMetInstance(layer, i); };
            Dma_AppendCall(static_cast<int>(addressOf(instance()->packet)));
            const GuestPtr<Vec4> matrix = GuestPtr<Vec4>::of(instance()->matrix[0]);
            Instance_DrawMesh(layer->model, matrix, GuestPtr<Vec4>{globals::kDefaultColour}, instance()->meshPair * 2, 0);
            Instance_DrawMesh(layer->model, GuestPtr<Vec4>::of(instance()->matrix[0]), GuestPtr<Vec4>{globals::kDefaultColour},
                              instance()->meshPair * 2 + 1, 0);
        }
        Dma_AppendCall(static_cast<int>(layer->endPacket));
    }

    // One more instance in this frame's buffer (at most 32) for a building of `size`, `age` frames into its effect (1 to
    // 45, mm_CityRender_CollectObjects), its step being age - 1: meshes 2(size - 1) and the next; its matrix a turn
    // about y of step / 100 times a scale in y of 0.08 per step (growing from nothing, up to 24 steps), then x, y and z,
    // 0.12 higher for each step past 24 (heights grow downwards); its fade 0x40 less 1.5 per step, not below 0.
    void ClaimMetLayer_AddInstance(GuestPtr<ClaimMetLayer> layer, int size, int age, ps2f x, ps2f y, ps2f z)
    {
        using namespace vu0;
        port::GuestFrame<0x90> frame; // the scale matrix at +0x50
        const GuestPtr<Vec4> scale{frame.ptr().address + 0x50u};
        if (!(layer->count < 0x20))
            return;
        // The instance is looked up again for every use, as in the original.
        const auto instance = [&] { return claimMetInstance(layer, layer->count); };
        const ps2f step = fromInt(age - 1);
        instance()->meshPair = size - 1;
        sdk::sceVu0RotMatrixY(addressOf(instance()->matrix), globals::kIdentityMatrix, ps2f(0.01f) * step);
        ps2f capped = ps2f(24.0f);
        if (step <= capped)
            capped = step;
        Mat4_Copy(scale, GuestPtr<Vec4>{globals::kIdentityMatrix});
        scale[1].y = ps2f(0.08f) * capped;
        const GuestPtr<Vec4> turn = GuestPtr<Vec4>::of(instance()->matrix[0]);
        for (int row = 0; row < 4; ++row)
            vf(1 + row) = load(scale + row);
        for (int row = 0; row < 4; ++row)
            vf(5 + row) = load(turn + row);
        for (int row = 0; row < 4; ++row)
        {
            set(acc(), mul(vf(5), lane(vf(1 + row), 0)), XYZW);
            set(acc(), add(acc(), mul(vf(6), lane(vf(1 + row), 1))), XYZW);
            set(acc(), add(acc(), mul(vf(7), lane(vf(1 + row), 2))), XYZW);
            set(vf(9 + row), add(acc(), mul(vf(8), lane(vf(1 + row), 3))), XYZW);
        }
        for (int row = 0; row < 4; ++row)
            store(turn + row, vf(9 + row));
        instance()->matrix[3].x = x;
        const int32_t tens = static_cast<int32_t>(15 * static_cast<uint32_t>(age - 1)) / 10;
        instance()->matrix[3].y = y;
        instance()->matrix[3].z = z;
        int32_t fade = 0x40 - tens;
        port::store<uint32_t>(addressOf(instance()->matrix[3].w), 0);
        if (fade < 0)
            fade = 0;
        instance()->fade = fade;
        if (!(age - 1 < 0x19))
            instance()->matrix[3].y = instance()->matrix[3].y - ps2f(0.12f) * (step - ps2f(24.0f));
        layer->count = layer->count + 1;
    }

    GuestPtr<ClaimMetLayer> ClaimMetLayer_DeletingDtor(GuestPtr<ClaimMetLayer> layer, int16_t deleteFlag)
    {
        return GuestPtr<ClaimMetLayer>{layerDeletingDtor(layer.address, deleteFlag)};
    }

    // ---- rain

    GuestPtr<RainLayer> RainLayer_ctor(GuestPtr<RainLayer> layer, int buffers)
    {
        BaseObject_ctor(static_cast<int>(layer.address));
        RainLayer_InitParams(layer);
        const GuestPtr<uint32_t> packet{static_cast<uint32_t>(PacketBuf_Tell())};
        PacketBuf_Seek(static_cast<int>(RainLayer_BuildPacket(layer, packet, GuestPtr<int32_t>{static_cast<uint32_t>(buffers)}).address));
        return layer;
    }

    // The rain's parameters: the GIF tag of the streaks (96 loops of RGBAQ, XYZF2 twice, blended lines), the colours
    // of a streak's lower and upper end, the quad flag mask (8: every quad), 16 drop offsets and twelve streaks as pairs
    // of end points; then the wet ground pass (mask 1). Its program (0x1A8A00) draws the twelve streaks on every
    // quad, moved by one drop (picked by a hash of the quad's position) and wrapped into the 40 above the ground.
    void RainLayer_InitParams(GuestPtr<RainLayer> layer)
    {
        putWords(layer->gifTag, {0x8060u, 0x4034c000u, 0x4141u, 0x0u});
        putFloats(layer->lowerColour, 765.0f, 765.0f, 765.0f, 40.0f);
        putFloats(layer->upperColour, 765.0f, 765.0f, 765.0f, 0.0f);
        layer->mask[0] = 8;
        static constexpr float kDropY[16] = {0.1f, 35.4f, 9.6f, 15.8f, 1.3f, 24.6f, 13.3f, 8.7f,
                                             36.8f, 18.1f, 28.0f, 11.6f, 28.8f, 31.5f, 4.2f, 7.9f};
        for (int i = 0; i < 16; ++i)
            putFloats(layer->drops[i], 40.0f, kDropY[i], 0.0f, 0.0f);
        static constexpr float kStreaks[24][3] = {
            {-0.277647f, -36.85f, 0.186816f},     {-0.077647f, -38.449997f, 0.186816f},
            {0.278509f, -33.95f, 1.083412f},      {0.478509f, -35.55f, 1.083412f},
            {-0.702686f, -30.399998f, 0.219903f}, {-0.502686f, -31.999998f, 0.219903f},
            {0.823469f, -27.699999f, -0.033502f}, {1.023469f, -29.3f, -0.033502f},
            {-0.437529f, -24.25f, 0.511663f},     {-0.237529f, -25.849998f, 0.511663f},
            {0.617897f, -20.5f, -0.409993f},      {0.817897f, -22.099998f, -0.409993f},
            {0.373105f, -16.600002f, 0.141843f},  {0.573105f, -18.2f, 0.141843f},
            {0.179452f, -11.45f, -0.877998f},     {0.379452f, -13.049998f, -0.877998f},
            {0.8f, -7.15f, 1.0f},                 {1.0f, -8.75f, 1.0f},
            {-0.85f, -14.650001f, 0.7f},          {-0.65f, -16.25f, 0.7f},
            {-0.55f, -4.3f, -0.6f},               {-0.35f, -5.9f, -0.6f},
            {-0.2f, -0.6f, -0.25f},               {0.0f, -2.2f, -0.25f},
        };
        for (int i = 0; i < 24; ++i)
            putFloats(layer->streaks[i], kStreaks[i][0], kStreaks[i][1], kStreaks[i][2], 1.0f);
        packet::putPassParams(layer->ground, {128.0f, 128.0f, 128.0f, 128.0f}, 0x9930a7b8u, 0x4004f685u, 0x7cu);
        putWords(layer->ground.mask, {0x0u, 0x0u, 0x0u, 0x1u});
        putFloats(layer->groundExtra, 0.0f, -0.01f, 0.0f, 1.0f);
    }

    // The rain layer: for each of the two terrain buffers, a packet that uploads the layer's streak parameters and
    // the first program (0x1A8A00); then the buffer's quads go to VU1 in 78 chunks of 0x200 bytes (9 groups of 8, each
    // chunk a REF tag, the UNPACK and a MSCNT, then 6 singles); then the ground pass: ALPHA_1, the second program
    // (0x1A8E20) with the ground parameters, and the packet ends. The layer keeps the start of each buffer's packet, its
    // ground pass and the shared end packet. Returns the end of the packets.
    GuestPtr<uint32_t> RainLayer_BuildPacket(GuestPtr<RainLayer> layer, GuestPtr<uint32_t> packet, GuestPtr<int32_t> buffers)
    {
        const uint32_t layerTag = tagAddress(*layer);
        const uint32_t paramsTag = tagAddress(layer->ground);
        const auto chunk = [](uint32_t at, uint32_t source) {
            putWords(at + 0x0u, {0x30000020u, source & 0x7FFFFFFFu, 0x0u, 0x6C208000u});
            putWords(at + 0x10u, {0x10000000u, 0x0u, 0x0u, 0x17000000u});
        };
        uint32_t at = packet.address;
        for (int buffer = 0; buffer < 2; ++buffer)
        {
            layer->startPackets[buffer] = at;
            putWords(at + 0x0u, {0x10000000u, 0x0u, 0x0u, 0x11000000u});
            putWords(at + 0x10u, {0x50000000u, 0x1A8A00u, 0x0u, 0x0u});
            putWords(at + 0x20u, {0x3000002Cu, layerTag, 0x1000101u, 0x6C2C0012u});
            putWords(at + 0x30u, {0x10000000u, 0x0u, 0x30000BEu, 0x20001A1u});
            putWords(at + 0x40u, {0x10000000u, 0x0u, 0x14000000u, 0x11000000u});
            uint32_t source = static_cast<uint32_t>(buffers[buffer]);
            at += 0x50u;
            uint32_t chunks = 0;
            for (; chunks < 0x46; chunks += 8)
            {
                for (uint32_t k = 0; k < 8; ++k)
                    chunk(at + 0x20u * k, source + 0x200u * k);
                at += 0x100u;
                source += 0x1000u;
            }
            for (; chunks < 0x4E; ++chunks)
            {
                chunk(at, source);
                at += 0x20u;
                source += 0x200u;
            }
            putWords(at + 0x0u, {0x60000000u, 0x0u, 0x0u, 0x0u});
            layer->groundPackets[buffer] = at + 0x10u;
            putWords(at + 0x10u, {0x10000002u, 0x0u, 0x11000000u, 0x50000002u});
            putWords(at + 0x20u, {0x8001u, 0x10000000u, 0xEu, 0x0u});
            putWords(at + 0x30u, {0x64u, 0xFFu, 0x42u, 0x0u});
            putWords(at + 0x40u, {0x10000000u, 0x0u, 0x0u, 0x11000000u});
            putWords(at + 0x50u, {0x50000000u, 0x1A8E20u, 0x0u, 0x0u});
            putWords(at + 0x60u, {0x30000013u, paramsTag, 0x1000101u, 0x6C13001Cu});
            putWords(at + 0x70u, {0x10000000u, 0x0u, 0x3000056u, 0x20001D5u});
            putWords(at + 0x80u, {0x10000000u, 0x0u, 0x14000000u, 0x11000000u});
            putWords(at + 0x90u, {0x60000000u, 0x0u, 0x0u, 0x0u});
            at += 0xA0u;
        }
        layer->endPacket = at;
        putWords(at + 0x0u, {0x10000002u, 0x0u, 0x11000000u, 0x50000002u});
        putWords(at + 0x10u, {0x8001u, 0x10000000u, 0xEu, 0x0u});
        putWords(at + 0x20u, {0x44u, 0x20u, 0x42u, 0x0u});
        putWords(at + 0x30u, {0x60000000u, 0x0u, 0x0u, 0x0u});
        return GuestPtr<uint32_t>{at + 0x40u};
    }

    // The rain for the time of day (clock in seconds; the seconds up to 5:00, 18000, and from 19:00 (0x10B30) the
    // distance from midnight, 0x15180 less the clock; between them the clock held at 18000): the lower end's colour
    // lanes set to 765 and its alpha to clock / 450, the ground pass's ALPHA_1 FIX to clock / 600; the sixteen drops
    // fall 0.4 a frame within 40; the ground pass's TEX0 steps through six texture pages, one every two frames (the
    // splashes); then the pass's ground packet, the frame's chunk packet, the end packet and the pass's streak packet
    // are queued.
    void RainLayer_Draw(GuestPtr<RainLayer> layer, int pass, int packet, int clock)
    {
        if (clock < clockTime(19))
        {
            if (clock > clockTime(5))
                clock = 18000;
        }
        else
            clock = std::abs(clock - kSecondsPerDay);
        layer->lowerColour.w = fromInt(clock) / ps2f(450.0f);
        port::store<uint32_t>(addressOf(layer->lowerColour.z), 0x443F4000u); // 765.0
        port::store<uint32_t>(addressOf(layer->lowerColour.y), 0x443F4000u);
        port::store<uint32_t>(addressOf(layer->lowerColour.x), 0x443F4000u);
        port::store<int32_t>(layer->groundPackets[pass] + 0x24u, clock / 600); // ALPHA_1's FIX in the packet
        // Enhancement (extras.cpp): the extras pass's batches take the frame's drops and splash page as they are, so they
        // match the game's own rain instead of running a step ahead each batch (the pass is undone either way).
        if (!port::enhance::inSidePass())
        {
            for (Vec4 &drop : layer->drops)
            {
                ps2f y = drop.y + ps2f(0.4f);
                drop.y = y;
                if (ps2f(40.0f) <= y)
                    drop.y = y - ps2f(40.0f);
            }
            if (globals::rainStarted.get() == 0)
            {
                globals::rainFrames.set(0);
                globals::rainStarted.set(1);
            }
            globals::rainFrames.set(globals::rainFrames.get() + 1);
        }
        int32_t cycle = ((globals::rainFrames.get() >> 1) % 6) * 0x40;
        if (cycle < 0)
            cycle += 3;
        uint32_t (&tex0)[4] = layer->ground.tex0;
        tex0[3] = 0;
        tex0[2] = 0;
        tex0[1] = 0x4004F685u;
        tex0[0] = static_cast<uint32_t>((cycle >> 2) + 0x27B8) | 0x99308000u; // TBP0 0x27B8 + 0x10 per step
        Dma_AppendCall(static_cast<int>(layer->groundPackets[pass]));
        Dma_AppendCall(packet);
        Dma_AppendCall(static_cast<int>(layer->endPacket));
        Dma_AppendCall(static_cast<int>(layer->startPackets[pass]));
    }

    GuestPtr<RainLayer> RainLayer_DeletingDtor(GuestPtr<RainLayer> layer, int16_t deleteFlag)
    {
        return GuestPtr<RainLayer>{layerDeletingDtor(layer.address, deleteFlag)};
    }

    // ---- snow

    GuestPtr<SnowLayer> SnowLayer_ctor(GuestPtr<SnowLayer> layer, int buffers)
    {
        BaseObject_ctor(static_cast<int>(layer.address));
        SnowLayer_InitParams(layer);
        const GuestPtr<uint32_t> packet{static_cast<uint32_t>(PacketBuf_Tell())};
        PacketBuf_Seek(static_cast<int>(SnowLayer_BuildPacket(layer, packet, GuestPtr<int32_t>{static_cast<uint32_t>(buffers)}).address));
        return layer;
    }

    // The snow layer: like the rain layer, for each of the two terrain buffers a packet that sets the GS state of the flakes
    // (RGBAQ, ALPHA_1 and TEX0_1, the TEX0 of the flake built field by field: base 0x3F70, width 1, format 0x14, 2^5 by
    // 2^5, colour with alpha, its palette at 0x3F72), uploads the layer's flake parameters and the program 0x1A9A90, then
    // the buffer's quads in chunks and the ground pass (the program 0x1A9F10 with the ground parameters). The layer keeps
    // each buffer's start and ground pass and the shared end packet. Returns the end of the packets.
    GuestPtr<uint32_t> SnowLayer_BuildPacket(GuestPtr<SnowLayer> layer, GuestPtr<uint32_t> packet, GuestPtr<int32_t> buffers)
    {
        const uint32_t layerTag = tagAddress(*layer);
        const uint32_t paramsTag = tagAddress(layer->ground);
        const auto chunk = [](uint32_t at, uint32_t source) {
            putWords(at + 0x0u, {0x30000020u, source & 0x7FFFFFFFu, 0x0u, 0x6C208000u});
            putWords(at + 0x10u, {0x10000000u, 0x0u, 0x0u, 0x17000000u});
        };
        uint32_t at = packet.address;
        for (int buffer = 0; buffer < 2; ++buffer)
        {
            layer->startPackets[buffer] = at;
            putWords(at + 0x0u, {0x10000004u, 0x0u, 0x11000000u, 0x50000004u});
            putWords(at + 0x10u, {0x8003u, 0x10000000u, 0xEu, 0x0u});
            putWords(at + 0x20u, {0x80808080u, 0x3F800000u, 0x1u, 0x0u});
            putWords(at + 0x30u, {0x48u, 0x30u, 0x42u, 0x0u});
            // TEX0_1 of the flake: 32 by 32, 4-bit with a 32-bit palette.
            const uint32_t width = static_cast<uint32_t>(Math_Log2(0x20)), height = static_cast<uint32_t>(Math_Log2(0x20));
            const uint64_t tex0 = packTex0({.tbp0 = 0x3F70u, .tbw = 1u, .psm = kPsmT4, .tw = width, .th = height, .tcc = 1u, .tfx = 0u,
                                            .cbp = 0x3F72u, .cpsm = kPsmCt32, .csm = 0u, .csa = 0u, .cld = 1u});
            putWords(at + 0x40u, {static_cast<uint32_t>(tex0), static_cast<uint32_t>(tex0 >> 32), kGsTex0_1, 0x0u});
            putWords(at + 0x50u, {0x50000000u, 0x1A9A90u, 0x0u, 0x0u});
            putWords(at + 0x60u, {0x30000056u, layerTag, 0x1000101u, 0x6C560012u});
            putWords(at + 0x70u, {0x10000000u, 0x0u, 0x300007Cu, 0x20001C2u});
            putWords(at + 0x80u, {0x10000000u, 0x0u, 0x14000000u, 0x11000000u});
            uint32_t source = static_cast<uint32_t>(buffers[buffer]);
            at += 0x90u;
            uint32_t chunks = 0;
            for (; chunks < 0x46; chunks += 8)
            {
                for (uint32_t k = 0; k < 8; ++k)
                    chunk(at + 0x20u * k, source + 0x200u * k);
                at += 0x100u;
                source += 0x1000u;
            }
            for (; chunks < 0x4E; ++chunks)
            {
                chunk(at, source);
                at += 0x20u;
                source += 0x200u;
            }
            layer->groundPackets[buffer] = at + 0x10u;
            putWords(at + 0x0u, {0x60000000u, 0x0u, 0x0u, 0x0u});
            putWords(at + 0x10u, {0x10000002u, 0x0u, 0x11000000u, 0x50000002u});
            putWords(at + 0x20u, {0x8001u, 0x10000000u, 0xEu, 0x0u});
            putWords(at + 0x30u, {0x64u, 0x60u, 0x42u, 0x0u});
            putWords(at + 0x40u, {0x10000000u, 0x0u, 0x0u, 0x11000000u});
            putWords(at + 0x50u, {0x50000000u, 0x1A9F10u, 0x0u, 0x0u});
            putWords(at + 0x60u, {0x30000013u, paramsTag, 0x1000101u, 0x6C13001Cu});
            putWords(at + 0x70u, {0x10000000u, 0x0u, 0x3000056u, 0x20001D5u});
            putWords(at + 0x80u, {0x10000000u, 0x0u, 0x14000000u, 0x11000000u});
            putWords(at + 0x90u, {0x60000000u, 0x0u, 0x0u, 0x0u});
            at += 0xA0u;
        }
        layer->endPacket = at;
        putWords(at + 0x0u, {0x10000002u, 0x0u, 0x11000000u, 0x50000002u});
        putWords(at + 0x10u, {0x8001u, 0x10000000u, 0xEu, 0x0u});
        putWords(at + 0x20u, {0x44u, 0x20u, 0x42u, 0x0u});
        putWords(at + 0x30u, {0x60000000u, 0x0u, 0x0u, 0x0u});
        return GuestPtr<uint32_t>{at + 0x40u};
    }

    // The snow's parameters: the flake sprite's corner ST and size, thirteen points (the flakes of a quad), eight turns
    // about y (an angle each, random, with its rotation matrix), 32 random flake offsets (x and z within half, y up to 40
    // higher) and the quad flag mask (8: every quad); then the snowy ground pass (mask x 8). Its program (0x1A9A90) draws
    // the first flakesPerQuad points on every quad, turned by one turn and moved by one offset (both picked by a hash of
    // the quad's position), wrapped into the 40 above the ground.
    void SnowLayer_InitParams(GuestPtr<SnowLayer> layer)
    {
        port::GuestFrame<0x50> frame; // spills only: the callees' frames start where they did
        const auto randomScale = [] { return fromInt(sdk::abs(static_cast<int32_t>(Random_Next()))) / ps2f(10000.0f); };
        putWords(addressOf(layer->spriteST[0]), {0x0u, 0x0u, 0x3F800000u, 0x0u});
        putWords(addressOf(layer->spriteST[1]), {0x3F800000u, 0x3F800000u, 0x3F800000u, 0x0u});
        putWords(addressOf(layer->spriteSize), {0x41200000u, 0x40A00000u, 0x0u, 0x0u});
        static constexpr uint32_t kPoints[13][4] = {
            {0xBF75C28Fu, 0x42080000u, 0xBDD2F1AAu, 0x3F800000u}, {0x0u, 0x42180000u, 0x3ED0624Eu, 0x3F800000u},
            {0xBEF5C28Fu, 0x41D00000u, 0xBF5E353Fu, 0x3F800000u}, {0x3EF5C28Fu, 0x41E80000u, 0xBDD2F1AAu, 0x3F800000u},
            {0xBEF5C28Fu, 0x418C0000u, 0xBEB74BC7u, 0x3F800000u}, {0x3F75C28Fu, 0x41C40000u, 0x3E1BA5E3u, 0x3F800000u},
            {0x0u, 0x41600000u, 0xBF1CED91u, 0x3F800000u},        {0xBE75C28Fu, 0x41A00000u, 0x3F6AC083u, 0x3F800000u},
            {0xBEF5C28Fu, 0x40F00000u, 0x3E1BA5E3u, 0x3F800000u}, {0x3EF5C28Fu, 0x41300000u, 0x3F2978D5u, 0x3F800000u},
            {0x0u, 0x3F800000u, 0xBEB74BC7u, 0x3F800000u},        {0x3F3851ECu, 0x40800000u, 0xBEB74BC7u, 0x3F800000u},
            {0x3EF5C28Fu, 0x41B00000u, 0xBF5E353Fu, 0x3F800000u},
        };
        for (int i = 0; i < 13; ++i)
            putWords(addressOf(layer->points[i]), {kPoints[i][0], kPoints[i][1], kPoints[i][2], kPoints[i][3]});
        layer->mask = 8;
        for (int i = 0; i < 8; ++i)
        {
            const ps2f angle = sdk::fmodf(randomScale(), ps2f(6.2831855f)) - ps2f(3.1415927f);
            layer->angles[i] = angle;
            sdk::sceVu0RotMatrixY(addressOf(layer->turns[4 * i]), globals::kIdentityMatrix, angle);
        }
        for (Vec4 &flake : layer->flakes)
        {
            flake.x = sdk::fmodf(randomScale(), ps2f(1.0f)) - ps2f(0.5f);
            flake.y = -sdk::fmodf(randomScale(), ps2f(40.0f));
            flake.z = sdk::fmodf(randomScale(), ps2f(1.0f)) - ps2f(0.5f);
        }
        packet::putPassParams(layer->ground, {255.0f, 255.0f, 255.0f, 64.0f}, 0x9930A8F8u, 0x4004F685u, 0x6Cu);
        layer->ground.mask[0] = 0x8u;
        putWords(addressOf(layer->groundExtra), {0x0u, 0xBC23D70Au, 0x0u, 0x3F800000u}); // (0, -0.01, 0, 1)
    }

    // The snow drawn for the clock (seconds): the time t from midnight (the clock, at most 5 hours, before 19:00
    // (0x10B30), else the distance to midnight) sets the flakes per quad (t / 1500 + 1, so 1 to 13; the GIF tag loops 8
    // per flake, one per quad of a chunk's eight), the flakes' alpha (t / 144, in the RGBAQ of the pass's start packet)
    // and the ground pass's ALPHA_1 FIX (t / 180); the eight turn angles advance by 0.03 (wrapping above pi) with their
    // matrices rebuilt, the 32 flakes move 0.03 in y (back to -40 once they reach 0); the projection (800 by 800, 768
    // away, 1 to 50) is multiplied by the view matrix; then the pass's ground packet, the frame's chunk packet, the
    // pass's flake packet and the end packet are queued.
    void SnowLayer_Draw(GuestPtr<SnowLayer> layer, int pass, int packet, int clock, GuestPtr<Vec4> view)
    {
        using namespace vu0;
        struct Locals
        {
            uint8_t gap_00[0x90];
            Vec4 screen;               // +0x90 mm_Math_ProjectionMatrix's screen: half-size 800 by 800 (then 1 and 10)
        };
        static_assert(offsetof(Locals, screen) == 0x90 && sizeof(Locals) == 0xA0);
        port::GuestFrameOf<Locals> frame;
        int32_t t;
        if (clock < clockTime(19))
            t = clock < clockTime(5) + 1 ? clock : 0x4650;
        else
            t = sdk::abs(clock - kSecondsPerDay);
        layer->flakesPerQuad = t / 1500 + 1;
        const uint32_t start = layer->startPackets[pass];
        port::store<uint32_t>(start + 0x20u, (port::load<uint32_t>(start + 0x20u) & 0x00FFFFFFu) | (static_cast<uint32_t>(t / 144) << 24)); // RGBAQ's A
        port::store<int32_t>(layer->groundPackets[pass] + 0x24u, t / 180); // ALPHA_1's FIX
        layer->gifTag[3] = 0;
        layer->gifTag[2] = 0x4242;
        layer->gifTag[1] = 0x403B4000u;
        layer->gifTag[0] = (static_cast<uint32_t>(layer->flakesPerQuad) << 3) | 0x8000u;
        // Enhancement (extras.cpp): the extras pass's batches take the frame's flakes and turns as they are, so they match
        // the game's own snow instead of running a step ahead each batch (the pass is undone either way).
        if (!port::enhance::inSidePass())
        {
            for (int i = 0; i < 8; ++i)
            {
                ps2f angle = layer->angles[i] + ps2f(0.03f);
                layer->angles[i] = angle;
                if (!(angle <= ps2f(3.1415927f)))
                    layer->angles[i] = angle - ps2f(6.2831855f);
                sdk::sceVu0RotMatrixY(addressOf(layer->turns[4 * i]), globals::kIdentityMatrix, layer->angles[i]);
            }
            for (Vec4 &flake : layer->flakes)
            {
                ps2f y = flake.y + ps2f(0.03f);
                if (!(y < ps2f(0.0f)))
                    y = ps2f(-40.0f);
                flake.y = y;
            }
        }
        // the snow's clip frustum; with widescreen (enhance.h) wider only in the extras pass, which draws the sides (the game's
        // own pass stays the original's)
        frame->screen = Vec4{800.0f * (port::enhance::inSidePass() ? port::enhance::widescreen() : 1.0f), 800.0f, 1.0f, 10.0f};
        const GuestPtr<Vec4> projection = GuestPtr<Vec4>::of(layer->projection[0]);
        Math_ProjectionMatrix(GuestPtr<ps2f>{projection.address}, frame.at(&Locals::screen).as<ps2f>(), ps2f(768.0f),
                              ps2f(1.0f), ps2f(50.0f));
        for (int row = 0; row < 4; ++row)
            vf(1 + row) = load(view + row);
        for (int row = 0; row < 4; ++row)
            vf(5 + row) = load(projection + row);
        for (int row = 0; row < 4; ++row)
        {
            set(acc(), mul(vf(5), lane(vf(1 + row), 0)), XYZW);
            set(acc(), add(acc(), mul(vf(6), lane(vf(1 + row), 1))), XYZW);
            set(acc(), add(acc(), mul(vf(7), lane(vf(1 + row), 2))), XYZW);
            set(vf(9 + row), add(acc(), mul(vf(8), lane(vf(1 + row), 3))), XYZW);
        }
        for (int row = 0; row < 4; ++row)
            store(projection + row, vf(9 + row));
        Dma_AppendCall(static_cast<int>(layer->groundPackets[pass]));
        Dma_AppendCall(packet);
        Dma_AppendCall(static_cast<int>(layer->startPackets[pass]));
        Dma_AppendCall(static_cast<int>(layer->endPacket));
    }

    GuestPtr<SnowLayer> SnowLayer_DeletingDtor(GuestPtr<SnowLayer> layer, int16_t deleteFlag)
    {
        return GuestPtr<SnowLayer>{layerDeletingDtor(layer.address, deleteFlag)};
    }

    PORT_FN(WaterBottomLayer_ctor);
    PORT_FN(WaterBottomLayer_Draw);
    PORT_FN(WaterBottomLayer_BuildPacket);
    PORT_FN(WaterBottomLayer_InitParams);
    PORT_FN(WaterBottomLayer_DeletingDtor);
    PORT_FN(WaterLayer_ctor);
    PORT_FN(WaterLayer_AnimateWaves);
    PORT_FN(WaterLayer_Draw);
    PORT_FN(WaterLayer_InitParams);
    PORT_FN(WaterLayer_BuildPacket);
    PORT_FN(WaterLayer_DeletingDtor);
    PORT_FN(LitRoadLayer_ctor);
    PORT_FN(LitRoadLayer_Draw);
    PORT_FN(LitRoadLayer_BuildPacket);
    PORT_FN(LitRoadLayer_InitParams);
    PORT_FN(LitRoadLayer_DeletingDtor);
    PORT_FN(PlacementLayer_ctor);
    PORT_FN(PlacementLayer_InTileRect);
    PORT_FN(PlacementLayer_InitParams);
    PORT_FN(PlacementLayer_BuildPacket);
    PORT_FN(PlacementLayer_Draw);
    PORT_FN(PlacementLayer_Set);
    PORT_FN(PlacementLayer_DeletingDtor);
    PORT_FN(ClaimMetLayer_ctor);
    PORT_FN(ClaimMetLayer_BeginFrame);
    PORT_FN(ClaimMetLayer_BuildPacket);
    PORT_FN(ClaimMetLayer_Draw);
    PORT_FN(ClaimMetLayer_AddInstance);
    PORT_FN(ClaimMetLayer_DeletingDtor);
    PORT_FN(RainLayer_ctor);
    PORT_FN(RainLayer_InitParams);
    PORT_FN(RainLayer_BuildPacket);
    PORT_FN(RainLayer_Draw);
    PORT_FN(RainLayer_DeletingDtor);
    PORT_FN(SnowLayer_ctor);
    PORT_FN(SnowLayer_BuildPacket);
    PORT_FN(SnowLayer_InitParams);
    PORT_FN(SnowLayer_Draw);
    PORT_FN(SnowLayer_DeletingDtor);
}
