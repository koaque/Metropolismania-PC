// The application roots: mm_Main builds the App on its stack and hands it to mm_MainLoop, which runs one frame after
// another (the pad, the queues, the display lists, the game update through the App's vtable, the vsync); mm_GameUpdate
// is the game's frame, a state machine that makes and runs one scene at a time; mm_App_ctor brings up the IOP, the
// modules, the display and the queues. All four are verified: App_ctor and GameUpdate from their own records, Main and
// MainLoop, whose loop never returns, over N frames from boot with the difftest's scripted vsync waits (difftest.cpp).

#include "game_functions.h"
#include "game_globals.h"
#include "sdk.h"

namespace mm
{
    namespace
    {
        constexpr uint32_t kTimer0Mode = 0x10000010u;

        // Loads an IOP module from the disc, and again after a message until it has loaded.
        void loadModule(uint32_t path, uint32_t failureMessage)
        {
            while (sdk::sceSifLoadModule(path, 0, 0) < 0)
            {
                sdk::printf(failureMessage);
                port::checkpoint();
            }
        }
    }

    // Brings the machine up. The App's vtable is set, the disc library started, and the IOP restarted with
    // cdrom0:\SYS\IOPRP243.IMG (the request is repeated until it is accepted, then the restart is waited for). Then the SIF RPC
    // layer, the disc library (mode 1) and the file system library are started again, the IOP heap server is bound, the random
    // generator is seeded with 12345 and the file queue is started. The IRX modules SIO2MAN, MCMAN, MCSERV and PADMAN are loaded
    // from cdrom0:\SYS (a failure prints "Can't load module ..." and tries again). Then the memory card queue and the sound
    // driver start, the DMA and GS hardware are reset (the GS to interlaced NTSC, frame mode), the display environment at
    // 0x1F5790 is set up (640 x 224 a field, depth test 3, depth format 0x30), two words at 0x1F5910 and 0x1F5A80 get 1.0 in their
    // high half, the caches are flushed, timer 0 is set to mode 0x82, the pad is initialised, the pad focus and repeat words are
    // cleared, and the font and the display lists are loaded. Returns the App.
    GuestPtr<App> App_ctor(GuestPtr<App> app)
    {
        port::GuestFrame<0x20> frame;
        app->vtable = GuestPtr<void>{globals::kAppVtable};
        sdk::sceCdInit(0);
        sdk::sceCdMmode(1);
        while (sdk::sceSifRebootIop(globals::kPathIoprpImg) == 0)
            port::checkpoint();
        while (sdk::sceSifSyncIop() == 0)
            port::checkpoint();
        sdk::sceSifInitRpc(0);
        sdk::sceCdInit(0);
        sdk::sceCdMmode(1);
        sdk::sceFsReset();
        sdk::sceSifInitRpc(0);
        sdk::sceSifInitIopHeap();
        Random_Seed(0x3039);
        FileQueue_Init();
        loadModule(globals::kPathSio2manIrx, globals::kTextNoSio2man);
        loadModule(globals::kPathMcmanIrx, globals::kTextNoMcman);
        loadModule(globals::kPathMcservIrx, globals::kTextNoMcserv);
        loadModule(globals::kPathPadmanIrx, globals::kTextNoPadman);
        McQueue_Init();
        Sound_Init();
        sdk::sceGsResetPath();
        sdk::sceDmaReset(1);
        sdk::sceGsResetGraph(0, 1, 2, 1);
        sdk::sceGsSetDefDBuffDc(globals::kDisplayBuffers, 0, 0x280, 0xE0, 3, 0x30, 1);
        port::store<uint64_t>(globals::kClearQ0, 0x3F80000000000000ull);
        port::store<uint64_t>(globals::kClearQ1, 0x3F80000000000000ull);
        sdk::FlushCache(0);
        port::writeHardware32(kTimer0Mode, 0x82u);
        PadInit();
        globals::padFocusOwner.set(0);
        globals::padFocusMask.set(0u);
        globals::padRepeatTimer.set(0);
        Font_Load();
        DmaList_Init();
        return app;
    }

    void App_OnInit() {}

    // The application object: shuts down the sound driver, frees the display list and the font data.
    GuestPtr<App> App_dtor(GuestPtr<App> app, int16_t deleteFlag)
    {
        if (app)
        {
            app->vtable = GuestPtr<void>{globals::kAppVtable};
            Sound_Shutdown();
            DmaList_Free();
            Font_Free();
            if (0 < deleteFlag)
                sdk::operator_delete(app.address);
        }
        return app;
    }

    // The whole program: the heap is probed (all of it is allocated and freed once), the static constructors run, the App is
    // built in this function's stack frame (0x30 bytes, the App at +0x10), switched to the Game's vtable, run until the loop
    // ends, switched to the Game's vtable again for the destructor, and the global destructors run. Returns 0.
    int Main()
    {
        port::GuestFrame<0x30> frame;
        const GuestPtr<App> app{frame.ptr().address + 0x10u};
        Heap_Probe();
        sdk::crt0_InitCpp();
        App_ctor(app);
        app->vtable = GuestPtr<void>{globals::kGameVtable};
        MainLoop(app);
        app->vtable = GuestPtr<void>{globals::kGameVtable};
        App_dtor(app, 0);
        sdk::destroy_global_chain();
        return 0;
    }

    namespace
    {
        constexpr uint32_t kTimer0Count = 0x10000000u;

        // The App's virtual functions: slot +8 starts it, slot +0xC runs a frame.
        constexpr uint32_t kSlotStart = 0x8u;

        constexpr uint32_t kSlotFrame = 0xCu;

        // The vtable slot of an object whose vtable pointer is its first word.
        uint32_t slotOf(GuestPtr<App> app, uint32_t offset) { return port::load<uint32_t>(port::load<uint32_t>(app.address) + offset); }

        // The count of a timer as a float the way the compiler converts an unsigned word: a word with the top bit set is halved
        // (keeping the low bit so it rounds right), converted and doubled.
        ps2f floatOfUnsigned(uint32_t count)
        {
            if (static_cast<int32_t>(count) >= 0)
                return fromInt(static_cast<int32_t>(count));
            const ps2f half = fromInt(static_cast<int32_t>((count >> 1) | (count & 1u)));
            return half + half;
        }
    }

    // The frame loop, which never ends. The App is started through slot +8 and the display set to 640 x 448. Each frame: timer 0
    // starts from 0, the frame counter (0x1BDCAC) goes up, then the pad, the file queue, the memory card queue and the sound
    // commands are serviced, the GS path is synced, the display list that was written is sent and the lists flip, the instance
    // buffer toggles and its count clears, and the App runs its frame through slot +0xC. After the cache flush and a GS path sync the
    // timer is sampled twice (0x1BDCB8, 0x1BDCBC) and the second sample gives the frame's load in percent against 9765.625
    // (0x1BD9B8). The vertical sync is waited for (it returns whether the field flag is clear), the two display environments take the
    // half-pixel offset (the pair picked by the low bit of the display frame count at 0x1BDCD0) and the double buffer is swapped to
    // that field; then the display frame count goes up.
    void MainLoop(GuestPtr<App> app)
    {
        port::GuestFrame<0x30> frame;
        port::callGuest<void>(slotOf(app, kSlotStart), app);
        Gs_InitDisplay(0x280, 0x1C0);
        globals::frameParity.set(0u);
        sdk::sceGsSyncV(0);
        for (;;)
        {
            port::writeHardware32(kTimer0Count, 0u);
            globals::frameCounter.set(globals::frameCounter.get() + 1);
            Pad_Update();
            FileQueue_Pump();
            McQueue_Pump();
            SoundCmd_Flush();
            sdk::sceGsSyncPath(0, 0);
            DmaList_KickFrame();
            DmaList_Flip();
            const int32_t buffer = globals::instanceBuffer.get();
            globals::instanceCount.set(0);
            globals::instanceBuffer.set(buffer ^ 1);
            port::callGuest<void>(slotOf(app, kSlotFrame), app);
            sdk::FlushCache(0);
            globals::timerAfterUpdate.set(port::readHardware32(kTimer0Count));
            sdk::sceGsSyncPath(0, 0);
            globals::timerAfterSync.set(port::readHardware32(kTimer0Count));
            globals::frameLoad.set(static_cast<float>(ps2f(100.0f) * floatOfUnsigned(globals::timerAfterSync.get()) / ps2f(9765.625f)));
            const int field = sdk::sceGsSyncV(0) == 0 ? 1 : 0;
            const auto parity = [] { return globals::frameParity.get() & 1u; };
            sdk::sceGsSetHalfOffset(parity() == 0u ? globals::kHalfOffsetA0 : globals::kHalfOffsetA1, 0x800, 0x800, field);
            sdk::sceGsSetHalfOffset2(parity() == 0u ? globals::kHalfOffsetB0 : globals::kHalfOffsetB1, 0x800, 0x800, field);
            sdk::sceGsSwapDBuffDc(globals::kDisplayBuffers, static_cast<int>(parity()));
            globals::frameParity.set(globals::frameParity.get() + 1u);
            port::checkpoint();
        }
    }

    // The game object's sound state and scene pointers start empty.
    void GameInit(GuestPtr<Game> game)
    {
        Sound_InitState();
        game->state = 0;
        game->title = GuestPtr<TitleScene>{};
        game->unk_10 = 0;
        game->city = GuestPtr<CityScene>{};
    }

    // The game's frame. The sound is updated, then the state (+4) picks one step: 0 and 1 make the title scene (a 0x104 byte
    // object, the argument 0 or 1 for the constructor) and go to 2; 2 runs the title until it answers (1 goes on to the briefing
    // with state 3, anything else to state 7, the title scene is deleted); 3 and 7 make the briefing scene (0x104 bytes, loading
    // stage 1 from state 3, 0 from state 7) and go to 4; 4 runs it until it answers, deletes it through its vtable (vtable,
    // slot +0x4C) and goes to 5; 5 makes the city scene (0xD8 bytes) and goes to 6; 6 runs the city, which answers 2 (back to the
    // title, state 1) or 1 (the next briefing, state 3) when it ends, and deletes it. The display list is rewound whenever a
    // scene is deleted. Other states do nothing.
    void GameUpdate(GuestPtr<Game> game)
    {
        port::GuestFrame<0x30> frame; // the original's frame: what the scenes' callees read from unwritten stack depends on it
        Sound_Update();
        switch (static_cast<uint32_t>(game->state))
        {
        case 0:
        case 1:
        {
            const uint32_t memory = sdk::operator_new(0x104u);
            game->title = memory != 0u ? TitleScene_ctor(GuestPtr<TitleScene>{memory}, game->state == 1 ? 1 : 0) : GuestPtr<TitleScene>{};
            game->state = 2;
            break;
        }
        case 2:
        {
            const int result = TitleScene_Update(game->title);
            if (result == 0)
                break;
            DmaList_Rewind();
            if (game->title)
            {
                TitleScene_dtor(game->title, 1);
                game->title = GuestPtr<TitleScene>{};
            }
            game->state = result == 1 ? 3 : 7;
            break;
        }
        case 3:
        case 7:
        {
            const uint32_t memory = sdk::operator_new(0x104u);
            game->briefing = memory != 0u ? StageScene_ctor(GuestPtr<StageScene>{memory}, game->state == 3 ? 1 : 0) : GuestPtr<StageScene>{};
            game->state = 4;
            break;
        }
        case 4:
        {
            if (StageScene_Update(game->briefing) == 0)
                break;
            DmaList_Rewind();
            const uint32_t briefing = game->briefing.address;
            if (briefing != 0u)
            {
                port::callGuest<void>(game->briefing->vtable->dtor, briefing, 1); // mm_StageScene_dtor, deleting
                game->briefing = GuestPtr<StageScene>{};
            }
            game->state = 5;
            break;
        }
        case 5:
        {
            DmaList_BeginScene();
            const uint32_t memory = sdk::operator_new(0xD8u);
            game->city = memory != 0u ? CityScene_ctor(GuestPtr<CityScene>{memory}) : GuestPtr<CityScene>{};
            game->state = 6;
            break;
        }
        case 6:
        {
            const uint32_t result = CityScene_Update(game->city);
            if (result != 1u && result != 2u)
                break;
            DmaList_Rewind();
            if (game->city)
            {
                CityScene_dtor(game->city, 1);
                game->city = GuestPtr<CityScene>{};
            }
            game->state = result == 2u ? 1 : 3;
            break;
        }
        default:
            break;
        }
    }

    // ---- the common base object, and the constructor of two-byte array elements

    // Constructors of the common base object and of two-byte array elements.
    GuestPtr<void> BaseObject_ctor(GuestPtr<void> object) { return object; }

    GuestPtr<void> BaseObject_dtor(GuestPtr<void> object, int16_t deleteFlag)
    {
        if (object && deleteFlag > 0)
            sdk::operator_delete(object.address);
        return object;
    }

    int Pair_ctor(int pair)
    {
        port::store<uint8_t>(static_cast<uint32_t>(pair), 0);
        port::store<uint8_t>(static_cast<uint32_t>(pair) + 1u, 0);
        return pair;
    }

    PORT_FN(App_ctor);
    PORT_FN(App_OnInit);
    PORT_FN(App_dtor);
    PORT_FN(Main);
    PORT_FN(MainLoop);
    PORT_FN(GameInit);
    PORT_FN(GameUpdate);
    PORT_FN(BaseObject_ctor);
    PORT_FN(BaseObject_dtor);
    PORT_FN(Pair_ctor);
}
