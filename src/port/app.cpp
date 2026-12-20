// The application roots: mm_Main builds the App on its stack and hands it to mm_MainLoop, which runs one frame after
// another (the pad, the queues, the display lists, the game update through the App's vtable, the vsync); mm_GameUpdate
// is the game's frame, a state machine that makes and runs one scene at a time; mm_App_ctor brings up the IOP, the
// modules, the display and the queues. All four are verified: App_ctor and GameUpdate from their own records, Main and
// MainLoop, whose loop never returns, over N frames from boot with the difftest's scripted vsync waits (difftest.cpp).

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "sdk.h"

namespace mm
{
    namespace
    {
        constexpr uint32_t kTimer0Mode = 0x10000010u;

        // Loads an IOP module from the disc, and again after a message until it has loaded.
        void loadModule(GuestPtr<char> path, GuestPtr<char> failureMessage)
        {
            while (sdk::sceSifLoadModule(path, 0, null) < 0)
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
    // displayBuffers is set up (640 x 224 a field, depth test 3, depth format 0x30), two words at clearRgbaq0 and clearRgbaq1 get 1.0 in their
    // high half, the caches are flushed, timer 0 is set to mode 0x82, the pad is initialised, the pad focus and repeat words are
    // cleared, and the font and the display lists are loaded. Returns the App.
    GuestPtr<App> App_ctor(GuestPtr<App> app)
    {
        port::GuestFrame<0x20> frame;
        app->vtable = globals::kAppVtable;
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
        Random_Seed(12345);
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
        sdk::sceGsSetDefDBuffDc(globals::displayBuffers, 0, 640, 224, 3, 0x30, 1);
        globals::clearRgbaq0 = 0x3F80000000000000ull; // black, Q 1.0
        globals::clearRgbaq1 = 0x3F80000000000000ull;
        sdk::FlushCache(0);
        port::writeHardware32(kTimer0Mode, 0x82);
        PadInit();
        globals::padFocusOwner = pad_focus::kNobody;
        globals::padFocusMask = 0;
        globals::padRepeatTimer = 0;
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
            app->vtable = globals::kAppVtable;
            Sound_Shutdown();
            DmaList_Free();
            Font_Free();
            if (0 < deleteFlag)
                sdk::operator_delete(app);
        }
        return app;
    }

    // The whole program: the heap is probed (all of it is allocated and freed once), the static constructors run, the App is
    // built in this function's stack frame (0x30 bytes, the App at +0x10), switched to the Game's vtable, run until the loop
    // ends, switched to the Game's vtable again for the destructor, and the global destructors run. Returns 0.
    int Main()
    {
        port::GuestFrame<0x30> frame;
        const GuestPtr<App> app = frame.local<App>(0x10);
        Heap_Probe();
        sdk::crt0_InitCpp();
        App_ctor(app);
        app->vtable = globals::kGameVtable;
        MainLoop(app);
        app->vtable = globals::kGameVtable;
        App_dtor(app, 0);
        sdk::destroy_global_chain();
        return 0;
    }

    namespace
    {
        // The App's virtual functions: slot +8 starts it, slot +0xC runs a frame.
        constexpr uint32_t kSlotStart = 8, kSlotFrame = 12;

        // The count of a timer as a float the way the compiler converts an unsigned word: a word with the top bit set is halved
        // (keeping the low bit so it rounds right), converted and doubled.
        ps2f floatOfUnsigned(uint32_t count)
        {
            if (static_cast<int32_t>(count) >= 0)
                return fromInt(count);
            const ps2f half = fromInt((count >> 1) | (count & 1));
            return half + half;
        }
    }

    // The frame loop, which never ends. The App is started through slot +8 and the display set to 640 x 448. Each frame: timer 0
    // starts from 0, the frame counter (frameCounter) goes up, then the pad, the file queue, the memory card queue and the sound
    // commands are serviced, the GS path is synced, the display list that was written is sent and the lists flip, the instance
    // buffer toggles and its count clears, and the App runs its frame through slot +0xC. After the cache flush and a GS path sync the
    // timer is sampled twice (timerAfterUpdate, timerAfterSync) and the second sample gives the frame's load in percent against 9765.625
    // (frameLoad). The vertical sync is waited for (it returns whether the field flag is clear), the two display environments take the
    // half-pixel offset (the pair picked by the low bit of the display frame count at frameParity) and the double buffer is swapped to
    // that field; then the display frame count goes up.
    void MainLoop(GuestPtr<App> app)
    {
        port::GuestFrame<0x30> frame;
        port::callGuest<void>(virtualSlot(app, kSlotStart), app);
        Gs_InitDisplay(640, 448);
        globals::frameParity = 0;
        sdk::sceGsSyncV(0);
        for (;;)
        {
            port::writeHardware32(kTimer0Count, 0);
            ++globals::frameCounter;
            Pad_Update();
            FileQueue_Pump();
            McQueue_Pump();
            SoundCmd_Flush();
            sdk::sceGsSyncPath(0, 0);
            DmaList_KickFrame();
            DmaList_Flip();
            const int32_t buffer = globals::instanceBuffer;
            globals::instanceCount = 0;
            globals::instanceBuffer = buffer ^ 1;
            port::callGuest<void>(virtualSlot(app, kSlotFrame), app);
            sdk::FlushCache(0);
            globals::timerAfterUpdate = port::readHardware32(kTimer0Count);
            sdk::sceGsSyncPath(0, 0);
            globals::timerAfterSync = port::readHardware32(kTimer0Count);
            globals::frameLoad = 100.0f * floatOfUnsigned(globals::timerAfterSync) / 9765.625f;
            const int field = sdk::sceGsSyncV(0) == 0 ? 1 : 0;
            const auto parity = [] { return globals::frameParity.get() & 1; };
            sdk::sceGsSetHalfOffset(parity() == 0 ? globals::kHalfOffsetA0 : globals::kHalfOffsetA1, 0x800, 0x800, field);
            sdk::sceGsSetHalfOffset2(parity() == 0 ? globals::kHalfOffsetB0 : globals::kHalfOffsetB1, 0x800, 0x800, field);
            sdk::sceGsSwapDBuffDc(globals::displayBuffers, parity());
            ++globals::frameParity;
            port::checkpoint();
        }
    }

    namespace
    {
        // The scenes, one after another (Game.state).
        enum : int32_t
        {
            kTitle = 0,
            kTitleAgain = 1,   // after a game
            kTitleRuns = 2,    // a new game goes on to the next stage, a loaded one to its own
            kNextStage = 3,    // its briefing
            kBriefingRuns = 4,
            kCity = 5,
            kCityRuns = 6,     // ends with the next stage or back at the title
            kLoadedStage = 7,  // its briefing
        };
    }

    // The game object's sound state and scene pointers start empty.
    void GameInit(GuestPtr<Game> game)
    {
        Sound_InitState();
        game->state = kTitle;
        game->title = null;
        game->unk_10 = 0;
        game->city = null;
    }

    // The game's frame: the sound, then the scene that is on, made in one step and run in the next. The display list is rewound whenever a
    // scene is deleted.
    void GameUpdate(GuestPtr<Game> game)
    {
        port::GuestFrame<0x30> frame; // the original's frame: what the scenes' callees read from unwritten stack depends on it
        Sound_Update();
        switch (game->state)
        {
        case kTitle:
        case kTitleAgain:
        {
            game->title = lifetime::create(TitleScene_ctor, game->state == kTitleAgain ? 1 : 0);
            game->state = kTitleRuns;
            break;
        }
        case kTitleRuns:
        {
            const int result = TitleScene_Update(game->title);
            if (result == 0)
                break;
            DmaList_Rewind();
            lifetime::destroy(game->title, TitleScene_dtor);
            game->state = result == 1 ? kNextStage : kLoadedStage;
            break;
        }
        case kNextStage:
        case kLoadedStage:
        {
            game->briefing = lifetime::create(StageScene_ctor, game->state == kNextStage ? 1 : 0);
            game->state = kBriefingRuns;
            break;
        }
        case kBriefingRuns:
        {
            if (StageScene_Update(game->briefing) == 0)
                break;
            DmaList_Rewind();
            lifetime::destroyVirtual(game->briefing);
            game->state = kCity;
            break;
        }
        case kCity:
        {
            DmaList_BeginScene();
            game->city = lifetime::create(CityScene_ctor);
            game->state = kCityRuns;
            break;
        }
        case kCityRuns:
        {
            const uint32_t result = CityScene_Update(game->city);
            if (result != 1 && result != 2)
                break;
            DmaList_Rewind();
            lifetime::destroy(game->city, CityScene_dtor);
            game->state = result == 2 ? kTitleAgain : kNextStage;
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
            sdk::operator_delete(object);
        return object;
    }

    GuestPtr<EventTypeId> Pair_ctor(GuestPtr<EventTypeId> pair)
    {
        pair->group = 0;
        pair->number = 0;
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
