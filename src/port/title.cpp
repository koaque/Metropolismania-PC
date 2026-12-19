// The title screen: its menu, the new game's introduction and names, and loading a save.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "sdk.h"
#include "vu0.h"

#include <cstddef>

namespace mm
{
    namespace
    {
        // TitleScene.mode
        enum : uint32_t
        {
            kLoads = 0,
            kCardCheck = 1,
            kLogo1 = 2,
            kLogo2 = 3,
            kLogo3 = 4,
            kIntro = 5,
            kMenu = 6,
            kOpeningMovie = 7,
            kLoadMenu = 8,
            kNewGame = 9,
            kLoadedGame = 10,
            kStartsNew = 11,    // answers once the card manager is idle
            kStartsLoaded = 12,
            kSoundTest = 0xFF,
        };

        // The title menu's results besides its two choices. Nothing returns the first in this release: the idle timer that would
        // is set and never counted, so the opening movie does not play again from a title left alone.
        enum : int32_t
        {
            kIdle = 2,
            kChoseSoundTest = 10,
        };

        // What Title_DrawCommon draws besides the fade: the even number fades in, the odd one (| 1) out.
        enum : int32_t
        {
            kLayersLogo = 0x0A,      // the publishers' logo sprite
            kLayersLogoModel = 0x14,
            kLayersTitle = 0x1E,
            kLayersMenu = 0x20,      // the title and the choices
            kLayersLoadMenu = 0x28,  // the title, the menu model and the list of saves
        };
    }

    // ---- the scene

    // The title scene: its stage object (`afterGame` kept), the stage reset, the menu list of 3 by 48 items (loadMenu)
    // with sixteen items of 19 columns, the memory card manager (mc), the lights and the camera, set to the eye and target at
    // 0x1B17C0 and 0x1B17D0; the scene's state cleared (layers -1, loadStep 1), a message box of 21 by 12 (messageBox) and a
    // line box of 30 by 15 (hintText) with their places.
    GuestPtr<TitleScene> TitleScene_ctor(GuestPtr<TitleScene> scene, int afterGame)
    {
        struct Locals
        {
            uint8_t gap_00[0x30];
            Vec4 eye;                  // +0x30 the camera's eye
            Vec4 target;               // +0x40 and target
        };
        static_assert(offsetof(Locals, eye) == 0x30 && offsetof(Locals, target) == 0x40 && sizeof(Locals) == 0x50);
        port::GuestFrameOf<Locals> frame;
        const uint32_t s = scene.address;
        Stage_ctor(static_cast<int>(s));
        scene->afterGame = afterGame;
        Stage_Reset();
        uint32_t list = sdk::operator_new(0x2A0u);
        if (list != 0u)
            list = ListMenu_ctor(GuestPtr<ListMenu>{list}, 3, 0x30, 0x1C2, 0x1A4, 0x3C, 0xFF0000).address;
        scene->loadMenu = GuestPtr<ListMenu>{list};
        for (int i = 0; i < 0x10; ++i)
            ListMenu_AddItems(scene->loadMenu, 0x13, 3, 0, -1, 0, -1);
        uint32_t mc = sdk::operator_new(0x28u);
        if (mc != 0u)
            mc = McManager_ctor(GuestPtr<McManager>{mc}).address;
        scene->mc = GuestPtr<McManager>{mc};
        uint32_t lights = sdk::operator_new(0x1B0u);
        if (lights != 0u)
            lights = static_cast<uint32_t>(LightSet_Init(GuestPtr<LightSet>{lights}));
        scene->lights = GuestPtr<LightSet>{lights};
        uint32_t camera = sdk::operator_new(0x310u);
        if (camera != 0u)
            camera = Camera_ctor(GuestPtr<Camera>{camera}).address;
        scene->camera = GuestPtr<Camera>{camera};
        frame->eye = *GuestPtr<Vec4>{globals::kTitleEye};
        frame->target = *GuestPtr<Vec4>{globals::kTitleTarget};
        Camera_SetEyeTarget(scene->camera, frame.at(&Locals::eye), frame.at(&Locals::target));
        Camera_UpdateMatrices(scene->camera);
        scene->mode = 0;
        scene->pressStep = 0;
        scene->waitFrames = 0;
        scene->introFrame = 0;
        scene->pulseFrame = 0;
        scene->choice = 0;
        scene->choicePulsing = 0;
        scene->loadProgress = 0;
        globals::loadGameFromTitle.set(0);
        scene->layers = -1;
        scene->loadStep = 1;
        scene->messageBox = GuestPtr<TextBox>{lifetime::newTextBox(0x15, 0xC, -1)};
        TextBox_SetPos(scene->messageBox, 0x72E0, 0x7C20, -0x100000);
        scene->logoSound = 0;
        scene->showHint = 0;
        scene->effect = 0;
        scene->song = 0;
        scene->pitch = static_cast<int16_t>(0);
        scene->note = 0x3C;
        scene->tempo = static_cast<int16_t>(0);
        scene->codeStep = 0;
        scene->hintText = GuestPtr<TextBox>{lifetime::newTextBox(0x1E, 0xF, -1)};
        TextBox_SetPos(scene->hintText, 0x74C0, 0x7AE0, -0x100000);
        scene->unk_AE = 0x3C;
        scene->previewModel = GuestPtr<A3DObject>{0u};
        return scene;
    }

    // The memory card check before the title, one step (pressStep) per call; returns 1 when the game may go
    // on. 0: on at once when the card manager reports a save or a slot is fine; waits while a card is still
    // being read; else places the warning box. 1: the warning: no card in either slot, or which slot lacks the
    // space (both, 1 or 2), and "press Cross". 2: moves on when a save or a fine card turns up, goes back to 1
    // when a slot's status changes (and is not being read), and moves on with Cross (sound 1) too. 3: after 40
    // more frames empties the box. 4: done. With `noPolling` set, step 0 waits and step 2 only takes Cross.
    int TitleScene_MemoryCardCheck(GuestPtr<TitleScene> scene, int noPolling)
    {
        const auto fine = [](int status) { return status == 0 || status == 3; };
        const auto text = [](uint32_t address) { return GuestPtr<char>{address}; };
        switch (scene->pressStep)
        {
        case 0:
            if (noPolling != 0)
                return 0;
            if (McManager_HasAnySave() != 0)
                return 1;
            globals::cardStatus0.set(McManager_GetCardStatus(scene->mc, 0));
            if (fine(globals::cardStatus0.get()))
                return 1;
            globals::cardStatus1.set(McManager_GetCardStatus(scene->mc, 1));
            if (fine(globals::cardStatus1.get()))
                return 1;
            if (globals::cardStatus0.get() == card_status::kChecking || globals::cardStatus1.get() == card_status::kChecking)
                return 0;
            TextBox_SetPos(scene->hintText, 0x6FC0, 0x7C20, static_cast<int>(0xFFF00000u));
            scene->pressStep = scene->pressStep + 1;
            return 0;
        case 1:
            TextBox_SetText(scene->hintText, text(globals::kCardTextHeading), 0);
            if (globals::cardStatus0.get() == 2 && globals::cardStatus1.get() == 2)
                TextBox_AppendText(scene->hintText, text(globals::kCardTextNoCard), 0);
            else
            {
                TextBox_AppendText(scene->hintText, text(globals::kCardTextSlot), 0);
                const int first = globals::cardStatus0.get();
                if (first == card_status::kFull && globals::cardStatus1.get() == card_status::kFull)
                    TextBox_AppendText(scene->hintText, text(globals::kCardTextBoth), 0);
                else if (first == card_status::kFull)
                    TextBox_AppendText(scene->hintText, text(globals::kCardTextSlot1), 0);
                else
                    TextBox_AppendText(scene->hintText, text(globals::kCardTextSlot2), 0);
                TextBox_AppendText(scene->hintText, text(globals::kCardTextNoSpace), 0);
            }
            TextBox_AppendText(scene->hintText, text(globals::kCardTextEnd), 0);
            TextBox_Draw(scene->hintText);
            scene->pressStep = scene->pressStep + 1;
            return 0;
        case 2:
            if (noPolling == 0)
            {
                const int first = McManager_GetCardStatus(scene->mc, 0);
                const int second = McManager_GetCardStatus(scene->mc, 1);
                if (McManager_HasAnySave() != 0 || fine(first) || fine(second))
                    scene->pressStep = scene->pressStep + 1;
                else if ((globals::cardStatus0.get() != first || globals::cardStatus1.get() != second) &&
                         first != card_status::kChecking && second != card_status::kChecking)
                {
                    globals::cardStatus0.set(first);
                    globals::cardStatus1.set(second);
                    scene->pressStep = scene->pressStep - 1;
                }
            }
            if (Pad_Pressed(0) == pad::kCross) // cross
            {
                Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
                scene->pressStep = scene->pressStep + 1;
                scene->waitFrames = 0;
            }
            TextBox_Draw(scene->hintText);
            return 0;
        case 3:
            scene->waitFrames = scene->waitFrames + 1;
            if (scene->waitFrames < 41)
                return 0;
            TextBox_SetText(scene->hintText, text(globals::kEmptyText), 0);
            TextBox_Draw(scene->hintText);
            scene->pressStep = scene->pressStep + 1;
            return 0;
        case 4:
            scene->waitFrames = 0;
            return 1;
        default:
            return 0;
        }
    }

    // One frame of a logo screen (steps in pressStep): 0 loads the logo sprite (logo 0, 1 or any other: three files) and places
    // it, 1 draws the title layers until they are done (then the logo shows for 140 frames), 2 draws the logo and counts the
    // frames down, 3 draws the layers again until done, 4 deletes the sprite and reports the screen finished (1); 0 until then.
    int TitleScene_LogoStep(GuestPtr<TitleScene> scene, char logo)
    {
        const int step = scene->pressStep;
        if (step == 4)
        {
            const uint32_t sprite = scene->logoSprite.address;
            if (sprite != 0u)
            {
                port::callGuest<void>(port::load<uint32_t>(port::load<uint32_t>(sprite) + 8u), sprite, 1);
                scene->logoSprite = GuestPtr<TexSprite>{0u};
            }
            return 1;
        }
        if (step == 3)
        {
            if (Title_DrawCommon(scene, kLayersLogo | 1) == 1)
                scene->pressStep = scene->pressStep + 1;
        }
        else if (step == 2)
        {
            TexSprite_Draw(scene->logoSprite);
            scene->introFrame = scene->introFrame - 1;
            if (!(scene->introFrame > 0))
                scene->pressStep = scene->pressStep + 1;
        }
        else if (step == 1)
        {
            if (Title_DrawCommon(scene, kLayersLogo) == 1)
            {
                scene->pressStep = scene->pressStep + 1;
                scene->introFrame = 0x8C;
            }
        }
        else if (step == 0)
        {
            const uint32_t path = logo == 1 ? globals::kPathMfUsTex : (logo == 0 ? globals::kPathNatsumeTex : globals::kPathLogoTex);
            const uint32_t memory = sdk::operator_new(0x38u);
            uint32_t sprite = 0u;
            if (memory != 0u)
                sprite = static_cast<uint32_t>(TexSprite_Load(GuestPtr<TexSprite>{memory}, static_cast<int>(path), 0));
            scene->logoSprite = GuestPtr<TexSprite>{sprite};
            TexSprite_SetPosScale(scene->logoSprite, 0, 0, 0x3E00, 1.0f, 1.0f);
            scene->pressStep = scene->pressStep + 1;
        }
        return 0;
    }

    // The title scene's start of a game (the step, pressStep; every call also steps the city's asset loader, whose result is kept
    // in loadStep and the progress in loadProgress, copied from assetLoadCount). `loaded` is 1 when the load menu chose a save,
    // 0 for a new game. 0 fades voice 15 out and draws the title (with the load menu when `loaded` is
    // set, else with the choices); 1 (once the draw reports 1) puts the camera at kNewGameEye and kNewGameTarget; 2 shows the loading bar (the
    // progress in 17ths of 10, at most 16 bars) and the intro text while the loading screen is up, and goes on when the loader is
    // done (loadStep 0); 3 fades the loading screen out; 4 and 5 stop the title music and wait for the sound driver; 6 sets the
    // game up: the first time since start-up (afterGame clear) the character types, families, claims, words, goods, stamina, bag
    // and event types are loaded, after a game (afterGame set) the stage, families, stamina and bag are reset, then the laptop
    // entries are made; the result is 1 for a new game (loadGameFromTitle = 0) or 2 for a loaded one (loadGameFromTitle = 1). 0
    // until then.
    int TitleScene_StartGame(GuestPtr<TitleScene> scene, int loaded)
    {
        struct Locals
        {
            uint8_t gap_00[0x30];
            Vec4 eye;                  // +0x30 the camera's eye
            Vec4 target;               // +0x40 and target
        };
        static_assert(offsetof(Locals, eye) == 0x30 && offsetof(Locals, target) == 0x40 && sizeof(Locals) == 0x50);
        port::GuestFrameOf<Locals> frame;
        const uint32_t s = scene.address;
        scene->loadProgress = globals::assetLoadCount.get();
        scene->loadStep = CityAssets_LoadStep();
        const auto next = [&]() { scene->pressStep = scene->pressStep + 1; };
        const auto draw = [&]() { return Title_DrawCommon(scene, (loaded != 0 ? kLayersLoadMenu : kLayersMenu) | 1); };
        switch (static_cast<uint32_t>(scene->pressStep))
        {
        case 0:
            SoundCmd_MidiFade(0xF, 0, 0x10, 0);
            draw();
            next();
            return 0;
        case 1:
        {
            if (draw() != 1)
                return 0;
            next();
            frame->eye = *GuestPtr<Vec4>{globals::kNewGameEye};
            frame->target = *GuestPtr<Vec4>{globals::kNewGameTarget};
            const GuestPtr<Camera> camera{scene->camera.address};
            Camera_SetEyeTarget(camera, frame.at(&Locals::eye), frame.at(&Locals::target));
            Camera_UpdateMatrices(camera);
            return 0;
        }
        case 2:
            if (LoadingScreen_Update(scene->loading, 0) == 1)
            {
                int bars = (10 * scene->loadProgress) / 70;
                if (bars > 16)
                    bars = 16;
                TexSprite_Draw(scene->loadingFrame);
                if (bars != 0)
                {
                    const GuestPtr<TexSprite> bar{scene->loadingBar.address};
                    TexSprite_SetFrame(bar, 0, 0);
                    TexSprite_SetClip(bar, static_cast<uint32_t>(bars), 1);
                    TexSprite_Draw(bar);
                }
                Title_NewGameIntro(scene);
            }
            if (scene->loadStep == 0)
                next();
            return 0;
        case 3:
            if (LoadingScreen_Update(scene->loading, 1) == 0)
                next();
            return 0;
        case 4:
            SoundCmd_MidiClose(7, 0);
            SoundCmd_WaveCloseBankSet();
            next();
            return 0;
        case 5:
            if (Sound_IsBusy() == 0)
                next();
            return 0;
        case 6:
            sdk::sceGsSyncPath(0, 0);
            if (scene->afterGame == 0)
            {
                CharType_LoadAll();
                Family_Init();
                Claim_Load();
                Words_Init();
                Goods_Load();
                Stamina_CreateGlobal();
                Bag_CreateGlobal();
                Event_LoadTypes();
            }
            else
            {
                Stage_Reset();
                Family_ResetState();
                Stamina_Init(GuestPtr<Stamina>{globals::staminaObject.get()});
                Bag_Clear(GuestPtr<Bag>{globals::bagObject.get()});
            }
            Laptop_InitEntries();
            if (loaded == 0)
            {
                globals::loadGameFromTitle.set(0);
                return 1;
            }
            globals::loadGameFromTitle.set(1);
            return 2;
        default:
            return 0;
        }
    }

    // One frame of the title scene (by its mode): clears the screen and Z, draws the scene's packets and camera, steps the
    // memory card manager and then runs the mode: loading the scene's assets (TitleScene_Load), the memory card check, the three
    // logos (both skipped after a game), the title intro (Start skips into the title at once), and the title screen with its menu:
    // a new game, the load menu, or the sound test (which goes back to the intro when done). The city's assets load meanwhile. The
    // result is 0 until a game starts and the card is idle, then 1 for a new game or 2 for a loaded one.
    int TitleScene_Update(GuestPtr<TitleScene> scene)
    {
        // The original's frame: TitleScene_Load's image loaders live on the stack below it and their address goes into the DMA
        // kick chain (0x1F8100), so it must be where the original has it.
        port::GuestFrame<0x30> frame;
        const uint32_t s = scene.address;
        DmaList_QueueClearScreen();
        DmaList_QueueClearZ();
        LightSet_SelectProgram(scene->lights, 0);
        Packet_Draw(GuestPtr<uint32_t>{scene->camera.address});
        const int card = McManagerUpdate(scene->mc);
        const uint32_t mode = static_cast<uint32_t>(scene->mode);
        const auto setMode = [&](uint32_t value) { scene->mode = static_cast<int32_t>(value); };
        const auto next = [&]() { setMode(static_cast<uint32_t>(scene->mode) + 1u); };
        const auto stepLoader = [&]() {
            scene->loadProgress = globals::assetLoadCount.get();
            scene->loadStep = CityAssets_LoadStep();
        };
        switch (mode)
        {
        case kSoundTest:
            if (SoundTest_Update(scene) != 0)
            {
                setMode(kIntro);
                scene->pressStep = 0;
            }
            return 0;
        case kStartsLoaded:
        case kStartsNew:
            if (card >= 2)
                return 0;
            return mode == kStartsNew ? 1 : 2;
        case kLoadedGame:
        case kNewGame:
        {
            const int result = TitleScene_StartGame(scene, mode == kLoadedGame ? 1 : 0);
            if (result == 1)
                setMode(kStartsNew);
            else if (result == 2)
                setMode(kStartsLoaded);
            return 0;
        }
        case kLoadMenu:
        {
            stepLoader();
            const int result = Title_LoadMenu(scene);
            if (result == 1)
            {
                setMode(kLoadedGame);
                scene->pressStep = 0;
            }
            else if (result == 0)
            {
                setMode(kMenu);
                scene->pressStep = 0;
            }
            return 0;
        }
        case kOpeningMovie:
            if (Title_OpeningMovieStep(scene) != 0)
            {
                setMode(kIntro);
                scene->pressStep = 0;
                scene->logoSound = 0;
            }
            return 0;
        case kMenu:
        {
            stepLoader();
            const int result = Title_PressStart(scene);
            if (result == kChoseSoundTest)
            {
                scene->testPage = 100;
                setMode(kSoundTest);
            }
            else if (result == kIdle)
            {
                SoundCmd_WaveCloseBankSet();
                SoundCmd_MidiFade(0xF, 0, 0x10, 0);
                setMode(kOpeningMovie);
                scene->pressStep = 0;
            }
            else if (result == 1)
            {
                setMode(kLoadMenu);
                scene->pressStep = 0;
            }
            else if (result == 0)
            {
                setMode(kNewGame);
                scene->pressStep = 0;
            }
            return 0;
        }
        case kIntro:
            stepLoader();
            if (Title_Intro(scene) != 0)
            {
                scene->choicePulsing = 0;
                scene->pressStep = 0;
                next();
            }
            if (Pad_Pressed(0) == pad::kStart)
            {
                TexSprite_SetAlpha(scene->titleSprite, 0x80, 0);
                scene->choicePulsing = 0;
                scene->pressStep = 0;
                next();
            }
            return 0;
        case kLogo3:
        case kLogo2:
        case kLogo1:
            stepLoader();
            if (TitleScene_LogoStep(scene, static_cast<char>(mode - kLogo1)) != 0)
            {
                scene->pressStep = 0;
                next();
            }
            return 0;
        case kCardCheck:
            stepLoader();
            if (TitleScene_MemoryCardCheck(scene, card) != 0)
            {
                scene->pressStep = 0;
                scene->waitFrames = 0;
                next();
            }
            return 0;
        case kLoads:
            if (TitleScene_Load(scene, 0) == 0)
                return 0;
            scene->pressStep = 0;
            scene->waitFrames = 0;
            if (scene->afterGame != 0)
                setMode(kIntro);
            else
                next();
            return 0;
        default:
            return 0;
        }
    }

    // The title scene's asset loader, one step a call (the step, waitFrames; the loading text box, messageBox, is drawn every call). 0 shows the
    // loading text; 1 loads a model (0x1B8D00) and deletes it at once; 2 to 5 load the four texture images (0x1B8D20 to 0x1B8D50, each
    // through a 0x1010-byte loader on the stack); 6 and 7 load the two models (menuModel, which is also scaled, and logoModel); 8 to 0xB load
    // the sprites titleSprite and logoLetters; 0xC and 0xD load the two choices (green made alpha); 0xE makes the
    // loading screen (loading); 0xF and 0x10 load loadingFrame and loadingBar (the last goes to step 100). 100 skips to 104 unless afterGame
    // is set, which stops the sequences; 101 to 106 wait for the sounds to be idle and the disc ready, reset the voices (bank set 1),
    // zero a sound command and load the bank 7; 107 answers 1 once the sounds are idle (without drawing). 0 otherwise.
    int TitleScene_Load(GuestPtr<TitleScene> scene, int)
    {
        struct Locals
        {
            uint8_t gap_00[0x20];
            TexImage images[4];        // +0x20 the loaders of steps 2 to 5 (0x1010 bytes each)
        };
        static_assert(offsetof(Locals, images) == 0x20 && sizeof(Locals) == 0x4060);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<TexImage> images = frame.at(&Locals::images);
        const auto nextStep = [scene]() { scene->waitFrames = scene->waitFrames + 1; };
        // A sprite from the file `name` kept in the scene's field `field`.
        const auto loadSprite = [](GuestPtr<TexSprite> &field, uint32_t name) {
            uint32_t sprite = sdk::operator_new(0x38u);
            if (sprite != 0u)
                sprite = static_cast<uint32_t>(TexSprite_Load(GuestPtr<TexSprite>{sprite}, static_cast<int>(name), 1));
            field = GuestPtr<TexSprite>{sprite};
            return sprite;
        };
        const auto loadModel = [](uint32_t name) {
            uint32_t model = sdk::operator_new(0x60u);
            if (model != 0u)
                model = A3DObject_Load(GuestPtr<A3DObject>{model}, static_cast<int>(name), 1).address;
            return model;
        };
        // A texture image read, uploaded and freed again through the loader at `buffer`.
        const auto loadImage = [&](GuestPtr<TexImage> buffer, uint32_t name, int textureBlock, int clutBlock) {
            TexImage_Load(buffer, GuestPtr<char>{name}, textureBlock, clutBlock);
            TexImage_Upload(buffer);
            nextStep();
            TexImage_dtor(buffer, -1);
        };
        const auto place = [](uint32_t sprite, int x, int y, int z) {
            TexSprite_SetPosScale(GuestPtr<TexSprite>{sprite}, x, y, z, ps2f(1.0f), ps2f(1.0f));
        };
        const auto message = [scene]() { return scene->messageBox; };
        const int32_t step = scene->waitFrames;
        switch (step)
        {
        case 0:
            TextBox_SetText(message(), GuestPtr<char>{globals::kTitleTextLoading}, 0);
            nextStep();
            break;
        case 1:
            A3DObject_dtor(GuestPtr<A3DObject>{loadModel(globals::kPathJunkA3d)}, 1);
            nextStep();
            break;
        case 2:
            loadImage(images + 0, globals::kPathGroundTex, 0x2588, 0x2584);
            break;
        case 3:
            loadImage(images + 1, globals::kPathWaterTex, 0x278C, 0x2788);
            break;
        case 4:
            loadImage(images + 2, globals::kPathSpotTex, 0x27A4, 0x27A0);
            break;
        case 5:
            loadImage(images + 3, globals::kPathSplashTex, 0x27B8, 0x27B4);
            break;
        case 6:
        {
            const uint32_t model = loadModel(globals::kPathLoadA3d);
            scene->menuModel = GuestPtr<A3DObject>{model};
            A3DObject_UpdateMatrices(scene->menuModel);
            scene->menuModel->matrix[3].x = 2.3f;
            scene->menuModel->matrix[3].y = 0.3f;
            scene->menuModel->matrix[3].z = 3.3f;
            nextStep();
            break;
        }
        case 7:
            scene->logoModel = GuestPtr<A3DObject>{loadModel(globals::kPathTitleA3d)};
            A3DObject_UpdateMatrices(scene->logoModel);
            nextStep();
            break;
        case 8:
            place(loadSprite(scene->titleSprite, globals::kPathTitleTex), 0, 0, 0x3E00);
            nextStep();
            break;
        case 9:
            place(loadSprite(scene->logoLetters[0], globals::kPathTwinkleTex), 0, 0, 0x3F00);
            nextStep();
            break;
        case 10:
            place(loadSprite(scene->logoLetters[1], globals::kPathTwinkleTex), 0, 0, 0x3F00);
            nextStep();
            break;
        case 11:
            place(loadSprite(scene->logoLetters[2], globals::kPathTwinkleTex), 0, 0, 0x3F00);
            nextStep();
            break;
        case 12:
            TexSprite_GreenToAlpha(GuestPtr<TexSprite>{loadSprite(scene->choices[0], globals::kPathHajimeTex)});
            nextStep();
            break;
        case 13:
            TexSprite_GreenToAlpha(GuestPtr<TexSprite>{loadSprite(scene->choices[1], globals::kPathTuzukiTex)});
            nextStep();
            break;
        case 14:
        {
            uint32_t loading = sdk::operator_new(0x28u);
            if (loading != 0u)
                loading = LoadingScreen_ctor(GuestPtr<LoadingScreen>{loading},
                                             static_cast<int>(globals::kPathLoadingTex), 1).address;
            scene->loading = GuestPtr<LoadingScreen>{loading};
            const GuestPtr<LoadingScreen> screen{scene->loading.address};
            LoadingScreen_SetSpritePos(screen, 0x154, 0x168, 0x3F00);
            LoadingScreen_SetTextPos(screen, 0x108, 0x32);
            scene->loading->showText = 1;
            nextStep();
            break;
        }
        case 15:
            place(loadSprite(scene->loadingFrame, globals::kPathGaugeOffTex), 0x40, 0x154, 1);
            nextStep();
            break;
        case 16:
            place(loadSprite(scene->loadingBar, globals::kPathGaugeOnTex), 0x40, 0x154, 1);
            scene->waitFrames = 100;
            break;
        case 100:
            if (scene->afterGame == 0)
                scene->waitFrames = 0x68;
            else
            {
                Sound_StopAllSequences();
                nextStep();
            }
            break;
        case 101:
        case 103:
        case 105:
            if (Sound_IsBusy() == 0)
                nextStep();
            break;
        case 102:
            SoundCmd_WaveCloseBankSet();
            nextStep();
            break;
        case 104:
            if (sdk::sceCdDiskReady(0) == 2)
            {
                Sound_ResetVoices(1);
                nextStep();
            }
            break;
        case 106:
            if (sdk::sceCdDiskReady(0) == 2)
            {
                SoundCmd_MidiOpen(7, static_cast<int>(globals::kTitleBankSq), static_cast<int>(globals::kTitleBankHd),
                                  static_cast<int>(globals::kTitleBankBd), 0);
                nextStep();
            }
            break;
        case 107:
            if (Sound_IsBusy() == 0)
                return 1;
            break;
        default:
            break;
        }
        TextBox_Draw(message());
        return 0;
    }

    // The logo scene's children: the text boxes (hintText, messageBox), the sprites logoLetters, titleSprite, choices,
    // loadingFrame and loadingBar that delete themselves through their vtables, the models (menuModel, logoModel) and the
    // light set, the list menu (loadMenu), the save manager (mc), the camera and the loading screen; then the stage object base.
    GuestPtr<TitleScene> TitleScene_dtor(GuestPtr<TitleScene> scene, int16_t deleteFlag)
    {
        if (!scene)
            return scene;
        const uint32_t at = scene.address;
        lifetime::deleteTextBox(at + 0xB8u);
        for (uint32_t i = 0; i < 3u; ++i)
            lifetime::deleteVirtual(at + 0x10u + 4u * i, 0);
        lifetime::deleteVirtual(at + 0xCu, 0);
        lifetime::deleteWith(at + 0x24u, [](uint32_t o) { A3DObject_dtor(GuestPtr<A3DObject>{o}, 1); });
        lifetime::deleteWith(at + 0x28u, [](uint32_t o) { A3DObject_dtor(GuestPtr<A3DObject>{o}, 1); });
        lifetime::deleteWith(at + 0xB0u, [](uint32_t o) { ListMenu_dtor(GuestPtr<ListMenu>{o}, 1); });
        lifetime::deleteWith(at + 0xB4u, [](uint32_t o) { McManager_dtor(GuestPtr<McManager>{o}, 1); });
        lifetime::deleteWith(at + 4u, [](uint32_t o) { A3DObjectBase_DeletingDtor(GuestPtr<A3DObject>{o}, 1); });
        lifetime::deleteWith(at, [](uint32_t o) { Camera_DeletingDtor(GuestPtr<Camera>{o}, 1); });
        lifetime::deleteVirtual(at + 0x34u, 0);
        lifetime::deleteVirtual(at + 0x30u, 0);
        lifetime::deleteWith(at + 0x2Cu, [](uint32_t o) { LoadingScreen_dtor(GuestPtr<LoadingScreen>{o}, 1); });
        lifetime::deleteVirtual(at + 0x1Cu, 0);
        lifetime::deleteVirtual(at + 0x20u, 0);
        lifetime::deleteTextBox(at + 0xBCu);
        Stage_DeletingDtor(static_cast<int>(at), 0);
        if (0 < deleteFlag)
            sdk::operator_delete(at);
        return scene;
    }

    // ---- its states

    // Draws a layer set (0x0A/0x0B logo sprite, 0x14/0x15 logo model, 0x1E/0x1F title, 0x20/0x21 title and
    // menu choices, 0x28/0x29 title, model and load menu) and runs the screen fade. A new layer set restarts
    // the fade at -0x80 (even sets) or 0 (odd), then it moves by the set's step each frame (1, 2 or 4). Returns
    // 1 when the fade is through (parked at -1 or 0x7F), 2 in its first step from 0x40 on, else 0.
    int Title_DrawCommon(GuestPtr<TitleScene> scene, int layers)
    {
        if (scene->layers != layers)
        {
            scene->layers = layers;
            scene->fade = (scene->layers & 1) == 0 ? -0x80 : 0;
        }
        int step = 4;
        switch (scene->layers)
        {
        case kLayersLoadMenu | 1:
        case kLayersLoadMenu:
            step = 2;
            TexSprite_Draw(scene->titleSprite);
            A3DObject_Draw(scene->menuModel);
            ListMenu_Draw(scene->loadMenu);
            break;
        case kLayersMenu | 1:
        case kLayersMenu:
            step = 2;
            TexSprite_Draw(scene->titleSprite);
            Title_DrawChoices(scene);
            break;
        case kLayersTitle | 1:
        case kLayersTitle:
            TexSprite_Draw(scene->titleSprite);
            break;
        case kLayersLogoModel | 1:
        case kLayersLogoModel:
            step = 1;
            A3DObject_Draw(scene->logoModel);
            break;
        case kLayersLogo | 1:
        case kLayersLogo:
            TexSprite_Draw(scene->logoSprite);
            break;
        default:
            break;
        }
        if (layers != 0)
            scene->fade += step;
        DmaList_QueueClearZ();
        DmaList_QueueFade(scene->fade < 0 ? -scene->fade : scene->fade, 0);
        const int fade = scene->fade;
        if (fade == 0)
        {
            scene->fade = -1;
            return 1;
        }
        if (fade >= 0x80)
        {
            scene->fade = 0x7F;
            return 1;
        }
        if (fade < 0x40)
            return 0;
        return fade < step + 0x40 ? 2 : 0;
    }

    // The title screen waiting for input. The first frame sets up the "[SELECT]SoundTest" hint and the idle
    // timer; then the menu runs, with two choices once a save exists (the cursor moving to the second if only one
    // was shown before). Returns the menu input's result, its idle restart (-2) as -1 with the timer restarted.
    int Title_PressStart(GuestPtr<TitleScene> scene)
    {
        if (port::load<int8_t>(globals::kPressStartStatic + 4u) == 0)
        {
            port::store<int32_t>(globals::kPressStartStatic, 0);
            port::store<int8_t>(globals::kPressStartStatic + 4u, 1);
        }
        TexSprite_Draw(scene->titleSprite);
        if (scene->showHint != 0)
            TextBox_Draw(scene->hintText);
        if (scene->pressStep == 1)
        {
            if (McManager_HasAnySave() == 0)
                scene->choiceCount = 1;
            else
            {
                if (scene->choiceCount == 1)
                    scene->choice = 1;
                scene->choiceCount = 2;
            }
            int result = Title_MenuInput(scene);
            if (result == -2)
            {
                scene->idleTimer = 1800;
                result = -1;
            }
            return result;
        }
        if (scene->pressStep == 0)
        {
            scene->idleTimer = 1800;
            scene->choiceCount = 1;
            ++scene->pressStep;
            TextBox_SetText(scene->hintText, GuestPtr<char>{globals::kSoundTestHint}, 0);
        }
        return -1;
    }

    // The logo intro, one step (pressStep) per frame. 0 starts the intro music (sequence slot 15) and goes
    // straight on to 1: the logo model's animation under the title layers until mm_Title_DrawCommon reports
    // them done. 2 plays the rest of the animation; 3 fades the title sprite in (alpha 0 to 127, one a frame),
    // then plays sound 0x4F; 4 shows it while the logo letters bounce in; 5 holds it 50 frames and returns 1
    // (every other frame 0). In steps 1 and 2 each timed effect plays as the animation reaches its frame.
    int Title_Intro(GuestPtr<TitleScene> scene)
    {
        const auto playDueSound = [&] {
            const int next = scene->logoSound;
            if (scene->logoTime < ps2f(port::load<float>(globals::kIntroSoundFrames + 4u * static_cast<uint32_t>(next))))
                return;
            scene->logoSound = next + 1;
            Sound_PlaySe(port::load<uint8_t>(globals::kIntroSounds + static_cast<uint32_t>(next)), 0, 0x3C, 0.0f, 0.0f);
        };
        switch (scene->pressStep)
        {
        case 0:
            SoundCmd_MidiSetVolume(0xF, 0x1800, 0);
            SoundCmd_MidiPlay(0xF, 7, 0, 0, 0);
            scene->logoTime = 0.0f;
            scene->logoSound = 0;
            scene->pressStep = scene->pressStep + 1;
            [[fallthrough]];
        case 1:
            A3D_Animate(scene->logoModel, 0, scene->logoTime);
            playDueSound();
            scene->logoTime = scene->logoTime + ps2f(1.0f);
            if (Title_DrawCommon(scene, kLayersLogoModel) == 1)
                scene->pressStep = scene->pressStep + 1;
            return 0;
        case 2:
        {
            A3D_Animate(scene->logoModel, 0, scene->logoTime);
            A3DObject_Draw(scene->logoModel);
            playDueSound();
            scene->logoTime = scene->logoTime + ps2f(1.0f);
            const ps2f length = A3D_GetAnimLength(scene->logoModel, 0);
            if (scene->logoTime < length)
                return 0;
            scene->pressStep = scene->pressStep + 1;
            scene->introFrame = 0;
            return 0;
        }
        case 3:
        {
            A3D_Animate(scene->logoModel, 0, scene->logoTime);
            A3DObject_Draw(scene->logoModel);
            const int alpha = scene->introFrame;
            scene->introFrame = alpha + 1;
            TexSprite_SetAlpha(scene->titleSprite, static_cast<uint8_t>(alpha), 0);
            TexSprite_Draw(scene->titleSprite);
            if (scene->introFrame < 0x80)
                return 0;
            scene->pressStep = scene->pressStep + 1;
            scene->introFrame = 5;
            Sound_PlaySe(se::kTitleLogo, 0, 0x3C, 0.0f, 0.0f);
            return 0;
        }
        case 4:
            TexSprite_Draw(scene->titleSprite);
            if (Title_LogoLetters(scene) == 0)
                return 0;
            scene->pressStep = scene->pressStep + 1;
            scene->introFrame = 50;
            return 0;
        case 5:
            TexSprite_Draw(scene->titleSprite);
            scene->introFrame = scene->introFrame - 1;
            return scene->introFrame > 0 ? 0 : 1;
        default:
            return 0;
        }
    }

    // The logo's three letters bounce in turn (a size step every 5 frames from the 8-step table) and hop
    // to the next of five places every 40 frames. The third letter waits for frame 11 and stops at 185. Returns
    // 1 once 200 frames have passed.
    int Title_LogoLetters(GuestPtr<TitleScene> scene)
    {
        ++scene->introFrame;
        if (scene->introFrame >= 200)
            return 1;
        const int step = scene->introFrame % 40 / 5;
        for (uint32_t i = 0; i < 3; ++i)
        {
            if (i == 2 && scene->introFrame < 11)
                return 0;
            if (i == 2 && scene->introFrame >= 185)
                break;
            const uint16_t size = port::load<uint16_t>(globals::kLogoLetterSteps + 0x10u * i + 2u * static_cast<uint32_t>(step));
            if (size == 0)
                continue;
            const uint32_t place = globals::kLogoLetterPlaces + 0x14u * i + 4u * static_cast<uint32_t>(scene->introFrame / 40 % 5);
            int x = port::load<uint16_t>(place), y = port::load<uint16_t>(place + 2u);
            ps2f scale = 1.0f;
            if (size == 1)
            {
                scale = 0.6f;
                x += 4;
                y += 4;
            }
            else if (size == 2)
            {
                scale = 0.8f;
                x += 2;
                y += 2;
            }
            TexSprite_SetPosScale(scene->logoLetters[i], x, y, 0x3F00, scale, scale);
            TexSprite_Draw(scene->logoLetters[i]);
        }
        return 0;
    }

    // The menu choices at rest. The selected one, at full size, wobbles: its offset is the vectors
    // (0, -5) and (0, -10) turned about z (one turn per 62 and per 188 frames), the first giving y and both
    // adding up for x. The other is drawn at 0.6, and with a single choice only the first is shown, as in
    // mm_Title_DrawChoices; pulseFrame counts the frames. The original's frame is reserved whole and its two
    // vectors and two matrices kept at their offsets in it, as sceVu0RotMatrixZ runs as guest code.
    void Title_DrawChoicesIdle(GuestPtr<TitleScene> scene)
    {
        port::GuestFrame<0xF0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> small{sp + 0x50u}, large{sp + 0x60u}, turnSmall{sp + 0x70u}, turnLarge{sp + 0xB0u};
        scene->pulseFrame = scene->pulseFrame + 1;
        *small = *GuestPtr<Vec4>{globals::kChoiceWobbleSmall};
        *large = *GuestPtr<Vec4>{globals::kChoiceWobbleLarge};
        const int count = scene->pulseFrame;
        const ps2f pi = 3.14159265f;
        const ps2f angleSmall = fromInt(count % 62) / ps2f(10.0f) - pi;
        const ps2f angleLarge = fromInt(count % 188) / ps2f(30.0f) - pi;
        sdk::sceVu0RotMatrixZ(turnSmall.address, globals::kIdentityMatrix, angleSmall);
        sdk::sceVu0RotMatrixZ(turnLarge.address, globals::kIdentityMatrix, angleLarge);
        Math_MulMatVecVu0(small, turnSmall, small);
        Math_MulMatVecVu0(large, turnLarge, large);
        const int dx = sdk::fptosi(fromInt(sdk::fptosi(small->x)) + large->x);
        const int dy = sdk::fptosi(small->y);
        if (scene->choiceCount == 1)
        {
            TexSprite_SetPosScale(scene->choices[0], dx + 0xBE, dy + 0x154, 0x3F00, 1.0f, 1.0f);
            TexSprite_Draw(scene->choices[0]);
        }
        else if (scene->choice == 0)
        {
            TexSprite_SetPosScale(scene->choices[0], dx + 0xBE, dy + 0x13C, 0x3F00, 1.0f, 1.0f);
            TexSprite_SetPosScale(scene->choices[1], 0xF0, 0x178, 0x3F00, 0.6f, 0.6f);
            TexSprite_Draw(scene->choices[0]);
            TexSprite_Draw(scene->choices[1]);
        }
        else
        {
            TexSprite_SetPosScale(scene->choices[0], 0xF0, 0x146, 0x3F00, 0.6f, 0.6f);
            TexSprite_SetPosScale(scene->choices[1], dx + 0xBE, dy + 0x168, 0x3F00, 1.0f, 1.0f);
            TexSprite_Draw(scene->choices[0]);
            TexSprite_Draw(scene->choices[1]);
        }
    }

    // The menu's input. Entering the sound test code (kSoundTestCode; a wrong button starts it over)
    // shows the "[SELECT]SoundTest" line, with sound 0x50. While the selected choice pulses: -2, then the choice
    // once the pulse is over. Otherwise Up and Down move the cursor (sound 0) when there is more than one choice,
    // the choices are drawn at rest, and Cross or Start start the pulse (sound 1). Returns -2 after Up, Down,
    // Cross or Start, 10 for Select while the sound test line shows, else -1.
    int Title_MenuInput(GuestPtr<TitleScene> scene)
    {
        const uint32_t pressed = Pad_Pressed(0);
        const auto codeButton = [](int step) { return port::load<uint32_t>(globals::kSoundTestCode + 4u * static_cast<uint32_t>(step)); };
        int result = -1;
        if (pressed != 0)
        {
            const int step = scene->codeStep;
            if (pressed != codeButton(step))
                scene->codeStep = 0;
            else
            {
                scene->codeStep = static_cast<uint8_t>(step + 1);
                if (codeButton(scene->codeStep) == 0)
                {
                    scene->showHint = 1;
                    Sound_PlaySe(se::kCodeEntered, 0, 0x3C, 0.0f, 0.0f);
                }
            }
        }
        if (scene->choicePulsing != 0)
            return Title_DrawChoices(scene) == 0 ? -2 : scene->choice;
        const int count = scene->choiceCount;
        if (count >= 2)
        {
            if (pressed == pad::kUp) // up
            {
                if (scene->choice > 0)
                {
                    scene->choice = scene->choice - 1;
                    Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
                }
            }
            else if (pressed == pad::kDown) // down
            {
                if (scene->choice + 1 < count)
                {
                    scene->choice = scene->choice + 1;
                    Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
                }
            }
        }
        if (pressed == pad::kUp || pressed == pad::kDown)
            result = -2;
        if (!(scene->choice < scene->choiceCount))
            scene->choice = scene->choiceCount - 1;
        Title_DrawChoicesIdle(scene);
        if (pressed == pad::kCross || pressed == pad::kStart) // cross, start
        {
            Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
            scene->choicePulsing = 1;
            scene->pulseFrame = 0;
            result = -2;
        }
        if (scene->showHint != 0 && pressed == pad::kSelect) // select
            result = 10;
        return result;
    }

    // The menu choices. The selected one pulses (scale up to 1.09 over 10 frames and back, moving left
    // and up with it) and the other is drawn at 0.6; with a single choice only the first is shown. Returns 1
    // once the 20-frame pulse is over (then it rests at scale 1).
    int Title_DrawChoices(GuestPtr<TitleScene> scene)
    {
        const int frame = scene->pulseFrame;
        int dx;
        ps2f scale;
        if (frame < 10)
        {
            dx = -frame;
            scale = ps2f(1.0f) + fromInt(frame) / ps2f(100.0f);
        }
        else
        {
            dx = frame % 10 - 9;
            scale = ps2f(1.09f) - fromInt(frame % 10) / ps2f(100.0f);
        }
        const int dy = dx / 2;
        if (scene->choiceCount == 1 && scene->choice == 0)
        {
            TexSprite_SetPosScale(scene->choices[0], dx + 0xBE, dy + 0x154, 0x3F00, scale, scale);
            TexSprite_Draw(scene->choices[0]);
        }
        else if (scene->choice == 0)
        {
            TexSprite_SetPosScale(scene->choices[0], dx + 0xBE, dy + 0x13C, 0x3F00, scale, scale);
            TexSprite_SetPosScale(scene->choices[1], 0xF0, 0x178, 0x3F00, 0.6f, 0.6f);
            TexSprite_Draw(scene->choices[0]);
            TexSprite_Draw(scene->choices[1]);
        }
        else
        {
            TexSprite_SetPosScale(scene->choices[0], 0xF0, 0x146, 0x3F00, 0.6f, 0.6f);
            TexSprite_SetPosScale(scene->choices[1], dx + 0xBE, dy + 0x168, 0x3F00, scale, scale);
            TexSprite_Draw(scene->choices[0]);
            TexSprite_Draw(scene->choices[1]);
        }
        ++scene->pulseFrame;
        if (scene->pulseFrame < 20)
            return 0;
        scene->choicePulsing = 0;
        --scene->pulseFrame;
        return 1;
    }

    // The intro's character: while none is shown (previewModel), one of the loaded character parts (the 48 at 0x1F3B90,
    // up to the last one loaded) at random, in phase 0 (previewState), turned -1.4 (previewTurn), its time (previewTime)
    // cleared, its animation's length in previewEnd and the part's turn step and text from 0x1B1870 (a float) and 0x1B1930. 0 when no
    // part is loaded.
    int Title_RandomCharParts(GuestPtr<TitleScene> scene)
    {
        if (scene->previewModel.address != 0)
            return 1;
        int last = -1;
        for (int i = 0; i < 0x30; ++i)
            if (port::load<uint32_t>(globals::kCharParts + 4u * static_cast<uint32_t>(i)) != 0)
                last = i;
        if (last < 0)
            return 0;
        const uint32_t pick = static_cast<uint32_t>(Random_TimerMix()) % static_cast<uint32_t>(last + 1);
        scene->previewModel = GuestPtr<A3DObject>{port::load<uint32_t>(globals::kCharParts + 4u * pick)};
        scene->previewState = 0;
        scene->previewTurn = -1.4f;
        scene->previewTime = 0.0f;
        const ps2f meshValue = A3D_GetAnimLength(scene->previewModel, scene->previewState);
        scene->previewEnd = static_cast<float>(meshValue);
        scene->previewTurnStep = port::load<float>(globals::kPreviewTurnSteps + 4u * pick);
        scene->previewText = GuestPtr<char>{port::load<uint32_t>(globals::kPreviewTexts + 4u * pick)};
        return 1;
    }

    // The new-game screen's character preview (picked by mm_Title_RandomCharParts), drawn every frame at (turn, 0.94, 0.36)
    // in three phases (previewState). 0: it slides in from the left, turned a quarter away and swinging round as turn passes
    // -0.1, until turn reaches 0, when it waits (8) with the part's own loading text. 8: its animation plays once
    // through (time +2 a frame), then it turns out (1) under the empty text: the quarter turn comes back while turn
    // (stepping twice as fast) passes 0.2, and at 1.4 the model is dropped. Phases 0 and 1 keep the animation looping
    // from a fifth of its length. The turn is a Y rotation of -90 degrees times a ramp, multiplied into an identity matrix on
    // VU0 (vf1 to vf12); the original returns the last call's v0, which its caller overwrites.
    void Title_NewGameIntro(GuestPtr<TitleScene> scene)
    {
        using namespace vu0;
        if (Title_RandomCharParts(scene) == 0)
            return;
        port::GuestFrame<0xB0> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<Vec4> colour{sp + 0x20u}, matrix{sp + 0x30u}, turnMatrix{sp + 0x70u};
        const auto rowOf = [](GuestPtr<Vec4> base, int i) { return base + i; };
        *colour = *GuestPtr<Vec4>{globals::kDefaultColour};
        Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix});
        const int state = scene->previewState;
        if (state != 0 && state != 1 && state != 8)
            return;
        if (state != 8)
        {
            ps2f angle = ps2f(-1.5707964f);
            if (state == 1)
            {
                if (scene->previewTurn < ps2f(0.2f))
                    angle = angle * (ps2f(5.0f) * ps2f(scene->previewTurn));
            }
            else if (!(scene->previewTurn < ps2f(-0.1f)))
                angle = angle * (ps2f(-10.0f) * ps2f(scene->previewTurn));
            sdk::sceVu0RotMatrixY(turnMatrix.address, globals::kIdentityMatrix, angle);
            for (int i = 0; i < 4; ++i)
                vf(1 + i) = load(rowOf(matrix, i));
            for (int i = 0; i < 4; ++i)
                vf(5 + i) = load(rowOf(turnMatrix, i));
            for (int i = 0; i < 4; ++i)
            {
                set(acc(), mul(vf(5), lane(vf(1 + i), 0)), XYZW);
                set(acc(), add(acc(), mul(vf(6), lane(vf(1 + i), 1))), XYZW);
                set(acc(), add(acc(), mul(vf(7), lane(vf(1 + i), 2))), XYZW);
                set(vf(9 + i), add(acc(), mul(vf(8), lane(vf(1 + i), 3))), XYZW);
            }
            for (int i = 0; i < 4; ++i)
                store(rowOf(matrix, i), vf(9 + i));
        }
        const GuestPtr<Vec4> position = rowOf(matrix, 3);
        position->x = scene->previewTurn;
        position->y = ps2f(0.94f);
        position->z = ps2f(0.36f);
        position->w = ps2f(1.0f);
        const GuestPtr<A3DObject> model = scene->previewModel;
        for (int i = 0; i < 4; ++i)
            model->matrix[i] = *rowOf(matrix, i);
        A3D_AnimateIfRoom(model, scene->previewState, scene->previewTime);
        A3DObject_UpdateMatrices(model);
        Instance_DrawModelEx(model, colour, 0, 0, 0, 0, 0, 4);
        scene->previewTime = ps2f(scene->previewTime) + ps2f(2.0f);
        if (state == 8)
        {
            if (ps2f(scene->previewTime) <= ps2f(scene->previewEnd))
                return;
            scene->previewState = 1;
            scene->previewTime = ps2f(scene->previewEnd) / ps2f(5.0f);
            scene->previewEnd = A3D_GetAnimLength(model, scene->previewState);
            LoadingScreen_SetText(scene->loading, GuestPtr<char>{globals::kEmptyText});
            return;
        }
        if (!(ps2f(scene->previewTime) <= ps2f(scene->previewEnd)))
            scene->previewTime = ps2f(scene->previewEnd) / ps2f(5.0f);
        if (state == 1)
        {
            scene->previewTurn = ps2f(scene->previewTurn) + ps2f(2.0f) * ps2f(scene->previewTurnStep);
            if (!(scene->previewTurn < ps2f(1.4f)))
                scene->previewModel = GuestPtr<A3DObject>{0};
            return;
        }
        scene->previewTurn = ps2f(scene->previewTurn) + ps2f(scene->previewTurnStep);
        if (scene->previewTurn < ps2f(0.0f))
            return;
        scene->previewState = 8;
        scene->previewTime = ps2f(0.0f);
        scene->previewEnd = A3D_GetAnimLength(model, scene->previewState);
        LoadingScreen_SetText(scene->loading, GuestPtr<char>{scene->previewText.address});
    }

    // The title scene's steps around the opening movie (the step, pressStep; the title is drawn with all five layers first on every
    // call): 0 fades voice 15 out; 1 (once the draw reports 1) stops sound sequence 7; 2 and 3 wait for the sound driver (2 also
    // sends command 2); 4 plays the opening movie; 5 (the disc ready, 2) resets the voices; 6 waits for the driver; 7 (the disc
    // ready) loads the title sound bank into slot 7; 8 returns 1 once the driver is idle. 0 until then.
    int Title_OpeningMovieStep(GuestPtr<TitleScene> scene)
    {
        const int drawn = Title_DrawCommon(scene, kLayersTitle | 1);
        const auto next = [&]() { scene->pressStep = scene->pressStep + 1; };
        switch (static_cast<uint32_t>(scene->pressStep))
        {
        case 0:
            SoundCmd_MidiFade(0xF, 0, 0x10, 0);
            next();
            return 0;
        case 1:
            if (drawn != 1)
                return 0;
            SoundCmd_MidiClose(7, 0);
            next();
            return 0;
        case 2:
            if (Sound_IsBusy() != 0)
                return 0;
            SoundCmd_WaveCloseBankSet();
            next();
            return 0;
        case 3:
        case 6:
            if (Sound_IsBusy() != 0)
                return 0;
            next();
            return 0;
        case 4:
            PlayOpeningMovie();
            next();
            return 0;
        case 5:
            if (sdk::sceCdDiskReady(0) != 2)
                return 0;
            Sound_ResetVoices(1);
            next();
            return 0;
        case 7:
            if (sdk::sceCdDiskReady(0) != 2)
                return 0;
            SoundCmd_MidiOpen(7, static_cast<int>(globals::kTitleBankSq), static_cast<int>(globals::kTitleBankHd),
                              static_cast<int>(globals::kTitleBankBd), 0);
            next();
            return 0;
        case 8:
            return Sound_IsBusy() != 0 ? 0 : 1;
        default:
            return 0;
        }
    }

    // The title's load game screen for one frame: the title sprite and the menu model are drawn, then by the
    // step (pressStep): 0 empties the slot list (loadMenu), puts its cursor at (0x62, 0x2C) and goes on to 1. While
    // either memory card is still being checked (status 4) the "checking" text shows, the list is emptied and the
    // answer is -1. Otherwise the saves on the cards are listed (one line each, from McManager_FormatSlotText; the
    // newest save's line is scrolled to once, in step 1, which goes on to 2), lines left from a longer list are emptied
    // and the count is kept in savesListed. With saves the "choose" text shows and the list takes input: Triangle
    // answers 0 (back), Cross copies the chosen save's 0x40-byte header to 0x1C5640 and its description
    // (McManager_FormatSaveInfo) to 0x1C5680 and answers 1. With no save the "no data" text shows for 300 frames
    // (introFrame, which the cursor restarts) and the answer is 0. -1 otherwise.
    int Title_LoadMenu(GuestPtr<TitleScene> scene)
    {
        port::GuestFrame<0x100> frame;
        const uint32_t sp = frame.ptr().address;
        const uint32_t cursorAt = sp + 0xF8u, newestAt = sp + 0xFCu, textAt = sp + 0x60u;
        const uint32_t s = scene.address;
        const auto menu = [scene]() { return scene->loadMenu; };
        const auto mc = [scene]() { return scene->mc; };
        const auto message = [scene]() { return scene->messageBox; };
        TexSprite_Draw(scene->titleSprite);
        A3DObject_Draw(scene->menuModel);
        const int32_t step = scene->pressStep;
        if (step == 0)
        {
            scene->savesListed = 0;
            ListMenu_ClearItem(menu(), -1);
            ListMenu_Place(menu(), 0x62, 0x2C, 0xFF0000);
            scene->pressStep = scene->pressStep + 1;
        }
        else if (step != 1 && step != 2)
            return -1;
        port::store<int32_t>(cursorAt, 0);
        int count = 0, newest = 0;
        const int first = McManager_GetCardStatus(mc(), 0);
        const int second = McManager_GetCardStatus(mc(), 1);
        if (first == card_status::kChecking || second == card_status::kChecking)
        {
            TextBox_SetPos(message(), 0x7600, 0x7F40, -0x100000);
            TextBox_SetCharSize(message(), 0, 0xD0, 0, 0xE0);
            TextBox_SetText(message(), GuestPtr<char>{globals::kLoadMenuTextChecking}, 0);
            TextBox_Draw(message());
            ListMenu_ClearItem(menu(), -1);
            return -1;
        }
        while (McManager_FormatSlotText(mc(), GuestPtr<int32_t>{cursorAt}, GuestPtr<char>{textAt}, GuestPtr<uint32_t>{newestAt}) != 0)
        {
            if (port::load<int32_t>(newestAt) != 0)
                newest = count;
            ListMenu_SetItemText(menu(), GuestPtr<char>{textAt}, count);
            ++count;
        }
        if (scene->pressStep == 1)
        {
            ListMenu_ScrollTo(menu(), newest);
            scene->pressStep = scene->pressStep + 1;
        }
        const int32_t listed = scene->savesListed;
        if (listed != 0)
            for (int stale = listed - 1; !(stale < count); --stale)
                ListMenu_ClearItem(menu(), stale);
        scene->savesListed = count;
        if (count == 0)
        {
            if (scene->introFrame == 0)
                ListMenu_ClearItem(menu(), -1);
            TextBox_SetPos(message(), 0x7560, 0x7F40, -0x100000);
            TextBox_SetCharSize(message(), 0, 0xD0, 0, 0xE0);
            TextBox_SetText(message(), GuestPtr<char>{globals::kLoadMenuTextNoSave}, 0);
            TextBox_Draw(message());
            const int32_t frames = scene->introFrame + 1;
            scene->introFrame = frames;
            return frames < 0x12D ? -1 : 0;
        }
        TextBox_SetText(message(), GuestPtr<char>{globals::kEmptyText}, 0);
        ListMenu_Draw(menu());
        scene->introFrame = 0;
        if (ListMenu_HandleInput(menu(), GuestPtr<int32_t>{cursorAt}) == 0)
            return -1;
        const int32_t choice = port::load<int32_t>(cursorAt);
        if (choice == -1)
            return 0;
        const GuestPtr<CardDirEntry> entry = McManager_GetSaveEntry(mc(), choice, GuestPtr<int32_t>{globals::loadGameCard.address});
        if (entry.address == 0u)
            return -1;
        *globals::loadedSaveEntry() = *entry;
        McManager_FormatSaveInfo(mc(), choice, GuestPtr<char>{globals::kLoadedSaveInfo});
        return 1;
    }

    PORT_FN(TitleScene_ctor);
    PORT_FN(TitleScene_MemoryCardCheck);
    PORT_FN(TitleScene_LogoStep);
    PORT_FN(TitleScene_StartGame);
    PORT_FN(TitleScene_Update);
    PORT_FN(TitleScene_Load);
    PORT_FN(TitleScene_dtor);
    PORT_FN(Title_DrawCommon);
    PORT_FN(Title_PressStart);
    PORT_FN(Title_Intro);
    PORT_FN(Title_LogoLetters);
    PORT_FN(Title_DrawChoicesIdle);
    PORT_FN(Title_MenuInput);
    PORT_FN(Title_DrawChoices);
    PORT_FN(Title_RandomCharParts);
    PORT_FN(Title_NewGameIntro);
    PORT_FN(Title_OpeningMovieStep);
    PORT_FN(Title_LoadMenu);
}
