// The stages (STAGE.BIN): the stage state saved with the city, the scene between two stages (the cleared stage's approval,
// the next one's briefing) and the loading screen.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <cstddef>

namespace mm
{
    namespace
    {
        // What the stage scene does, in the order of kStageSceneActions (up to eight steps for each stage, the last row for all
        // stages from 7 on): the approval rate, the music off, the mission's movie, the music on again and the stage's title, say.
        enum : uint32_t
        {
            kEnds = 0,
            kMusicOff = 1,
            kMissionMovie = 2,
            kTelop = 3,
            kBriefing = 4,
            kMusicOn = 5,
            kSilence = 8,
            kEnding = 9,        // the movie, then the picture behind the credits
            kApprovalRate = 10,
            kStageTitle = 11,
            kCityName = 12,
        };

        // StageScene.fadeMode: the music
        enum : uint8_t
        {
            kSettled = 0,
            kStarting = 1,
            kStopping = 2,
        };
    }

    // ---- the stage state

    // The empty Stage class: the base of the title, stage and city scenes and a member of the applicants window. Its data
    // is the static stage state (0x1C5380), and making one clears its first byte, the city's name (no city yet).
    int Stage_ctor(int stage)
    {
        port::store<uint8_t>(globals::kStageState, 0);
        return stage;
    }

    // No stage loaded, empty names, and the two starting values.
    void Stage_Reset()
    {
        const GuestPtr<StageState> stage = globals::stageState();
        stage->stage = -1;
        stage->money = 3000;
        stage->salary = 2500;
        stage->flags = 0;
        stage->scriptVar = 0;
        for (StageName &name : stage->names)
            name.text[0] = '\0';
    }

    void Stage_SaveState(int, GuestPtr<McManager> mc) { SaveFile_Write(mc, static_cast<int>(globals::kStageState), 0x284); }

    // Moves on to the next stage: resets the families, counts the stage up and reads its 0xB4-byte record from
    // DATA\BIN\STAGE.BIN (25 records, repeating) over the stage state from the quota on. Past the 24th stage the quota
    // grows by half and no families are introduced.
    void Stage_Load()
    {
        const GuestPtr<StageState> state = globals::stageState();
        const uint32_t kStageRecord = GuestPtr<int32_t>::of(state->quota).address;
        Family_ResetForStage();
        const int32_t stage = state->stage + 1;
        state->stage = stage;
        port::GuestLocal<GameFile> file;
        File_ctor(file, 0);
        File_Open(file, GuestPtr<char>{globals::kPathStageBin});
        File_Seek(file, (stage % 0x19) * 0xB4, 0, 0);
        File_Read(file, static_cast<int>(kStageRecord), 1, 0xB4, 0);
        File_Close(file);
        if (0x18 < stage)
        {
            int32_t target = static_cast<int32_t>(static_cast<uint32_t>(state->quota) * 3u);
            if (target < 0)
                target += 1;
            state->quota = target >> 1;
            for (uint16_t &family : state->introduced)
                family = 0;
        }
        File_dtor(file, -1);
    }

    // The stage's target text: the population goal, and when the stage has a theme (its mission kind, not 0) the theme's
    // target with the theme's name. The strings are in tables at 0x1B5C90 and 0x1B5D30.
    void Stage_FormatTargetText(int, GuestPtr<char> out)
    {
        const GuestPtr<StageState> state = globals::stageState();
        sdk::sprintf(out.address, globals::kTargetTextPeople,
                     GuestPtr<uint32_t>{globals::kGoalTowns}[state->missionKind], static_cast<uint32_t>(state->quota));
        const int32_t theme = state->missionKind;
        if (state->missionKind != 0)
        {
            const int length = sdk::strlen(out.address);
            sdk::sprintf(out.address + static_cast<uint32_t>(length), globals::kTargetTextThemeShare, static_cast<uint32_t>(state->missionTarget),
                         GuestPtr<uint32_t>{globals::kGoalThemes}[theme]);
        }
    }

    // The stage's goal text: the population goal, and for a themed stage the share with its closing words by theme.
    void Stage_FormatGoalText(int, GuestPtr<char> out)
    {
        const GuestPtr<StageState> state = globals::stageState();
        sdk::sprintf(out.address, globals::kGoalTextPeople, static_cast<uint32_t>(state->quota));
        if (state->missionKind != 0)
        {
            const int length = sdk::strlen(out.address);
            sdk::sprintf(out.address + static_cast<uint32_t>(length), globals::kGoalTextThemeShare,
                         static_cast<uint32_t>(state->missionTarget));
            const int32_t theme = state->missionKind;
            uint32_t ending;
            if (theme == 5)
                ending = globals::kGoalTextRich;
            else if (theme == 4)
                ending = globals::kGoalTextFarming;
            else if (theme == 3)
                ending = globals::kGoalTextFishing;
            else if (theme == 2)
                ending = globals::kGoalTextLeisure;
            else if (theme == 1)
                ending = globals::kGoalTextBusiness;
            else
                ending = globals::kGoalTextIndustry;
            sdk::strcat(out.address, ending);
        }
        sdk::strcat(out.address, globals::kGoalTextEnd);
    }

    void Stage_LoadState(int, GuestPtr<McManager> mc) { SaveFile_Read(mc, static_cast<int>(globals::kStageState), 0x284); }

    // An empty Stage has nothing to destroy: the object is deleted when the flag is above 0.
    int Stage_DeletingDtor(int stage, int16_t deleteFlag)
    {
        if (stage != 0 && 0 < deleteFlag)
            sdk::operator_delete(static_cast<uint32_t>(stage));
        return stage;
    }

    // ---- the scene between stages. Each caption is a text box (caption) over the scene's lights and camera, with the phase
    // (phase; 0 makes the box) and a fade (fade; 0x80 black, 0 clear) that is drawn over everything while it is at most 0x80.

    // The stage briefing scene: the stage object base and a widget (widget), the scene's own vtables (vtable and the widget's),
    // the fields cleared, and with `loadStage` the next stage read (stage number + 1 kept in stage); then its light set (lights)
    // and camera, the camera placed with the eye and target vectors at 0x1B08D0 and 0x1B08E0.
    GuestPtr<StageScene> StageScene_ctor(GuestPtr<StageScene> scene, int loadStage)
    {
        struct Locals
        {
            uint8_t gap_00[0x30];
            Vec4 target;               // +0x30 the camera's target
            Vec4 eye;                  // +0x40 and eye
        };
        static_assert(offsetof(Locals, target) == 0x30 && offsetof(Locals, eye) == 0x40 && sizeof(Locals) == 0x50);
        port::GuestFrameOf<Locals> frame;
        const uint32_t s = scene.address;
        Stage_ctor(static_cast<int>(s));
        Widget_ctor(GuestPtr<Widget>::of(scene->widget));
        scene->vtable = globals::kStageSceneVtable;
        scene->widget.vtable = globals::kStageSceneWidgetVtable;
        scene->stage = 0;
        scene->step = 0;
        scene->phase = 0;
        scene->unk_30 = 0;
        scene->fadeMode = 0;
        scene->picture = GuestPtr<TexSprite>{0u};
        if (loadStage != 0)
        {
            Stage_Load();
            scene->stage = static_cast<int32_t>(static_cast<uint32_t>(globals::stageState()->stage) + 1u);
        }
        uint32_t lights = sdk::operator_new(0x1B0u);
        if (lights != 0u)
            lights = LightSet_ctor(GuestPtr<LightSet>{lights}).address;
        scene->lights = GuestPtr<LightSet>{lights};
        uint32_t camera = sdk::operator_new(0x310u);
        if (camera != 0u)
            camera = Camera_ctor(GuestPtr<Camera>{camera}).address;
        scene->camera = GuestPtr<Camera>{camera};
        frame->eye = *GuestPtr<Vec4>{globals::kStageSceneEye};
        frame->target = *GuestPtr<Vec4>{globals::kStageSceneTarget};
        Camera_SetEyeTarget(scene->camera, frame.at(&Locals::eye), frame.at(&Locals::target));
        Camera_UpdateMatrices(scene->camera);
        return scene;
    }

    // Builds the stage briefing's next text into the scene's buffer (text) and returns 1 while there is more: phase 0 looks the
    // stage number up in the list at 0x1B71F0 (a stage can have several special messages, one per call), then phase 1 gives the
    // stage's general text, phase 2 the goal in two parts (the heading at 0x1B72A0 with the goal text, then 0x1B72D0); the last part
    // ends it with 0 and clears the phase.
    int StageScene_BuildBriefingText(GuestPtr<StageScene> scene)
    {
        port::GuestFrame<0x120> frame;
        const uint32_t s = scene.address;
        if (scene->briefingPhase == 2)
        {
            bool more;
            if (scene->briefingIndex == 1)
            {
                sdk::strcpy(port::guest(scene->text), globals::kBriefingTextGoodLuck);
                more = true;
                scene->briefingIndex = scene->briefingIndex + 1;
            }
            else if (scene->briefingIndex == 0)
            {
                const uint32_t goal = frame.ptr().address + 0x20u;
                sdk::strcpy(port::guest(scene->text), globals::kBriefingTextTarget);
                Stage_FormatGoalText(static_cast<int>(s), GuestPtr<char>{goal});
                sdk::strcat(port::guest(scene->text), goal);
                more = true;
                scene->briefingIndex = scene->briefingIndex + 1;
            }
            else
                more = false;
            if (!more)
            {
                scene->briefingPhase = 0;
                scene->briefingIndex = 0;
                return 0;
            }
            return 1;
        }
        if (scene->briefingPhase != 1)
        {
            if (scene->briefingPhase != 0)
                return 1;
            bool found = false;
            for (;;)
            {
                const int32_t at = scene->briefingIndex;
                const uint32_t stageId = port::load<uint16_t>(globals::kBriefingExtraStages + 2u * static_cast<uint32_t>(at));
                if (stageId == 0)
                {
                    scene->briefingIndex = 0;
                    break;
                }
                if (static_cast<uint16_t>(scene->stage) == stageId)
                {
                    scene->briefingIndex = at + 1;
                    sdk::strcpy(port::guest(scene->text),
                                port::load<uint32_t>(globals::kBriefingExtraTexts + 4u * static_cast<uint32_t>(at)));
                    found = true;
                    break;
                }
                scene->briefingIndex = at + 1;
            }
            if (found)
                return 1;
            scene->briefingPhase = scene->briefingPhase + 1;
            scene->briefingIndex = 0;
        }
        const int32_t stage = scene->stage;
        sdk::sprintf(port::guest(scene->text), globals::kBriefingTextMission, static_cast<uint32_t>(stage),
                     port::load<uint32_t>(globals::kBriefingStageTexts + 4u * static_cast<uint32_t>(remainder(stage - 1, 0x19))));
        scene->briefingPhase = scene->briefingPhase + 1;
        scene->briefingIndex = 0;
        scene->nextAnimation = 2;
        return 1;
    }

    namespace
    {
        // The frame the caption draws every call: the GS defaults, the lights, the camera, the clear of Z and the text.
        void drawCaptionScene(uint32_t scene)
        {
            DmaList_QueueGsDefaults();
            const GuestPtr<StageScene> stage{scene};
            LightSet_SelectProgram(stage->lights, 0);
            Packet_Draw(GuestPtr<uint32_t>{stage->camera.address});
            DmaList_QueueClearZ();
            TextBox_Draw(stage->caption);
        }

        // The caption's text box (caption), style -1; none when the allocation fails.
        GuestPtr<TextBox> makeCaptionBox(GuestPtr<StageScene> scene, int columns, int rows)
        {
            uint32_t box = sdk::operator_new(0x40u);
            if (box != 0u)
                box = TextBox_Init(GuestPtr<TextBox>{box}, columns, rows, -1).address;
            scene->caption = GuestPtr<TextBox>{box};
            return GuestPtr<TextBox>{box};
        }

        // The phase counts up by one and the fade is set to black.
        void nextCaptionPhase(uint32_t scene)
        {
            GuestPtr<StageScene>{scene}->phase = GuestPtr<StageScene>{scene}->phase + 1;
            GuestPtr<StageScene>{scene}->fade = 0x80;
        }
    }

    // The stage number (three digits from stage) under the stage title text.
    void StageScene_ShowStageTitle(GuestPtr<StageScene> scene)
    {
        port::GuestFrame<0x30> frame;
        const uint32_t s = scene.address;
        if (scene->phase == 0)
        {
            const uint32_t number = frame.ptr().address + 0x2Cu;
            Text_FormatPadded(GuestPtr<char>{number}, scene->stage, 3);
            makeCaptionBox(scene, 0xD, 1);
            TextBox_SetCharSize(scene->caption, 0x120, 0xD0, 0x150, 0x140);
            TextBox_SetPos(scene->caption, 0x7880, 0x7F40, -0x100000);
            TextBox_SetText(scene->caption, GuestPtr<char>{globals::kStageTextStage}, 0);
            TextBox_AppendText(scene->caption, GuestPtr<char>{number}, 0);
            nextCaptionPhase(s);
        }
        drawCaptionScene(s);
    }

    // The city's name (up to its first line break, from 0x1C5680) on two rows.
    void StageScene_ShowCityName(GuestPtr<StageScene> scene)
    {
        port::GuestFrame<0x120> frame;
        const uint32_t s = scene.address;
        if (scene->phase == 0)
        {
            const uint32_t name = frame.ptr().address + 0x20u;
            makeCaptionBox(scene, 0xD, 2);
            TextBox_SetCharSize(scene->caption, 0x120, 0xD0, 0x150, 0x140);
            TextBox_SetPos(scene->caption, 0x7880, 0x7F40, -0x100000);
            sdk::strcpy(name, globals::kLoadedSaveInfo);
            const uint32_t lineBreak = sdk::strchr(name, 0xA);
            if (lineBreak != 0u)
                port::store<uint8_t>(lineBreak, 0);
            TextBox_SetText(scene->caption, GuestPtr<char>{name}, 0);
            nextCaptionPhase(s);
        }
        drawCaptionScene(s);
    }

    // The approval table: four rows of a name (padded to 16 characters, from the table at 0x1B0790 + 4) and a five-digit value
    // (from 0x1C5780). Phase 1 fades in (one step a frame), the phases up to 0x12C hold, and at 0x12C it fades out; when it is
    // dark the box goes, the phase restarts and the count of captions shown (step) grows. The fade is drawn while it is at
    // most 0x80.
    void StageScene_ShowApprovalRate(GuestPtr<StageScene> scene)
    {
        port::GuestFrame<0x80> frame;
        const uint32_t s = scene.address;
        const uint32_t line = frame.ptr().address + 0x60u;
        const auto phase = [&] { return scene->phase; };
        const auto fade = [&] { return scene->fade; };
        const auto text = [&] { return scene->caption; };
        const int32_t current = phase();
        if (current == 0x12C)
        {
            scene->fade = fade() + 1;
            if (fade() > 0x80)
            {
                lifetime::deleteTextBox(port::guest(&scene->caption));
                scene->phase = 0;
                scene->step = static_cast<uint8_t>(scene->step + 1u);
            }
        }
        else if (current == 1)
        {
            scene->fade = fade() - 1;
            if (fade() == 0)
                scene->phase = phase() + 1;
        }
        else if (current == 0)
        {
            makeCaptionBox(scene, 0xD, 6);
            TextBox_SetCharSize(text(), 0, 0xD0, 0, 0x140);
            TextBox_SetPos(text(), 0x7600, 0x7C20, -0x100000);
            TextBox_SetText(text(), GuestPtr<char>{globals::kStageTextApproval}, 0);
            for (uint32_t i = 0; i < 4u; ++i)
            {
                TextBox_AppendText(text(), GuestPtr<char>{globals::kStageTextIndent}, 0);
                sdk::strcpy(line, port::load<uint32_t>(globals::kFriendshipNames + 4u + 4u * i));
                uint32_t end = line + static_cast<uint32_t>(sdk::strlen(line));
                for (; end < line + 0x10u; ++end)
                    port::store<uint8_t>(end, 0x20);
                port::store<uint8_t>(end, 0);
                TextBox_AppendText(text(), GuestPtr<char>{line}, 1);
                Text_FormatPadded(GuestPtr<char>{line}, port::load<int32_t>(globals::kFriendshipCounts + 4u * i), 5);
                TextBox_AppendText(text(), GuestPtr<char>{line}, 1);
            }
            nextCaptionPhase(s);
        }
        else
            scene->phase = current + 1;
        if (fade() <= 0x80)
        {
            drawCaptionScene(s);
            DmaList_QueueClearZ();
            DmaList_QueueFade(fade(), 0);
        }
    }

    // The scrolling telop of the briefing. The kind of telop follows the stage: 0 for stage 1, 1 for stage 5, 2 for the
    // others (which also name the city and its mayor). Phase 0 loads the sound bank and writes the text into a box of 17 by 20,
    // 1 starts the music once the sound driver is idle, 2 scrolls the box up (scroll grows by 2 a frame; on stage 6 by 1, and by 2
    // every seventh frame) until Start or Cross is pressed (not on stage 6) or the scroll has gone far enough, then the fade
    // (fade, counting up from 1) takes the picture out, the music is stopped, the box and the picture are deleted and
    // the phase restarts with the step counted on (step).
    void StageScene_ShowTelop(GuestPtr<StageScene> scene)
    {
        const uint32_t s = scene.address;
        const int32_t stage = scene->stage;
        const uint32_t kind = stage == 1 ? 0u : (stage == 5 ? 1u : 2u);
        const auto text = [&] { return scene->caption; };
        const auto append = [&](uint32_t string) { TextBox_AppendText(text(), GuestPtr<char>{string}, 0); };
        const auto nextPhase = [&] { scene->phase = scene->phase + 1; };
        switch (scene->phase)
        {
        case 0:
        {
            sdk::sprintf(globals::kTelopBankSqName, globals::kTelopBankName, kind + 1u);
            sdk::strcpy(globals::kTelopBankHdName, globals::kTelopBankSqName);
            sdk::strcpy(globals::kTelopBankBdName, globals::kTelopBankSqName);
            sdk::strcat(globals::kTelopBankSqName, globals::kTelopBankSq);
            sdk::strcat(globals::kTelopBankHdName, globals::kTelopBankHd);
            sdk::strcat(globals::kTelopBankBdName, globals::kTelopBankBd);
            SoundCmd_MidiOpen(7, static_cast<int>(globals::kTelopBankSqName),
                              static_cast<int>(globals::kTelopBankHdName), static_cast<int>(globals::kTelopBankBdName),
                              0);
            makeCaptionBox(scene, 0x11, 0x14);
            TextBox_SetCharSize(text(), 0, 0xD0, 0, 0x140);
            if (kind != 2)
                TextBox_SetText(text(), GuestPtr<char>{port::load<uint32_t>(globals::kTelopTexts + 4u * kind)}, 0);
            else
            {
                TextBox_SetText(text(), GuestPtr<char>{globals::kTelopTextThanks}, 0);
                if (port::load<int8_t>(globals::kMayorGivenName) == 0 && port::load<int8_t>(globals::kMayorName) == 0)
                    append(globals::kTelopTextYour);
                else
                {
                    append(globals::kTelopTextMister);
                    append(globals::kMayorGivenName);
                    append(globals::kMayorName);
                    append(globals::kTelopTextApostrophe);
                    if (port::load<int8_t>(globals::kMayorName) == 0 ||
                        port::load<int8_t>(globals::kMayorName + static_cast<uint32_t>(sdk::strlen(globals::kMayorName)) - 1u) != 0x73)
                        append(globals::kTelopTextS);
                }
                append(port::load<uint32_t>(globals::kTelopTexts + 0x8u));
            }
            scene->scroll = 0;
            scene->fade = 0;
            nextPhase();
            break;
        }
        case 1:
            if (Sound_IsBusy() == 0)
            {
                SoundCmd_MidiSetVolume(0, port::load<int32_t>(globals::kTelopVolumes + 4u * kind), 0);
                SoundCmd_MidiPlay(0, 7, 0, 0, 0);
                nextPhase();
            }
            break;
        case 2:
        {
            const int32_t position = scene->scroll;
            scene->scroll = position + (stage == 6 && remainder(position, 7) != 0 ? 1 : 2);
            if (scene->fade != 0)
                scene->fade = scene->fade + 1;
            else
            {
                uint32_t buttons = Pad_Held(0);
                if (stage == 6)
                    buttons = 0;
                if (buttons == 0x800u || buttons == 0x40u || port::load<int32_t>(globals::kTelopScrollEnds + 4u * kind) < scene->scroll)
                {
                    scene->fade = 1;
                    SoundCmd_MidiFade(0, 0, 0x20, 0);
                }
            }
            if (scene->fade > 0x80)
            {
                SoundCmd_MidiClose(7, 0);
                lifetime::deleteTextBox(port::guest(&scene->caption));
                lifetime::deleteVirtual(port::guest(&scene->picture), 0);
                scene->phase = 0;
                scene->step = static_cast<uint8_t>(scene->step + 1u);
            }
            break;
        }
        default:
            break;
        }
        if (scene->fade <= 0x80)
        {
            DmaList_QueueGsDefaults();
            LightSet_SelectProgram(scene->lights, 0);
            Packet_Draw(GuestPtr<uint32_t>{scene->camera.address});
            DmaList_QueueClearZ();
            if (scene->picture.address != 0u)
                TexSprite_Draw(scene->picture);
            TextBox_SetPos(text(), 0x7380, 0x8700 - scene->scroll, 0xFF0000);
            TextBox_Draw(text());
            DmaList_QueueClearZ();
            DmaList_QueueFade(scene->fade, 0);
        }
    }

    // The stage briefing scene for one frame (nothing once fadeMode is set). The step (phase): 0 makes the message window (window) and
    // keeps the shared building model (0x1F3B2C) in office and the model at 0x1F3C68 in boss, with the fade at 128; 1 fades in (4 a
    // frame); 2 sets the window's first message (sound 0x3C); 3 and 8 wait for the window's slots 0x28 and 0x24 to say they are done;
    // 4 builds the next briefing text (StageScene_BuildBriefingText): with text it goes into the window (MsgWin_NextLine) and on to 5,
    // without the scene goes to 7; 5 waits out the typing (window state 6); 6 waits for Cross alone (sound 1, back to 4); 7 calls slot
    // 0x10 once; 9 fades out (4 a frame) and, at 128, deletes the window and starts over with the stage count (step) one up, drawing
    // nothing more this frame. Every other frame draws: the window (slot 0x14), the light set and camera, the building model with its
    // matrix moved to (0, -0.16, -3.84) and node 0x12, and the boss model put in place (translation row 0, 0.4, -3.65, 1) and
    // played (animTime grows by 2 a frame and wraps at the animation's length, where the next animation, if any (nextAnimation),
    // takes over),
    // then the window's slot 0x20 and the fade.
    void StageScene_MissionBriefing(GuestPtr<StageScene> scene)
    {
        struct Locals
        {
            uint8_t gap_00[0x40];
            Vec4 colour;               // +0x40 the boss's colour (that of the colour at 0x1B26C0)
            Vec4 matrix[4];            // +0x50 the boss's placement
        };
        static_assert(offsetof(Locals, colour) == 0x40 && offsetof(Locals, matrix) == 0x50 && sizeof(Locals) == 0x90);
        port::GuestFrameOf<Locals> frame;
        if (scene->fadeMode != 0)
            return;
        const auto window = [scene]() { return scene->window.address; };
        const auto vtable = [scene]() { return scene->window->base.vtable; };
        const auto nextStep = [scene]() { scene->phase = scene->phase + 1; };
        const uint32_t step = static_cast<uint32_t>(scene->phase);
        bool draw = true;
        if (step < 10u)
        {
            switch (step)
            {
            case 0:
            {
                scene->office = globals::talkSceneModel.get();
                uint32_t win = sdk::operator_new(0x2CCu);
                if (win != 0u)
                    win = MsgWin_ctor(GuestPtr<MsgWin>{win}).address;
                scene->window = GuestPtr<MsgWin>{win};
                scene->boss = globals::bossModel.get();
                scene->animTime = 0.0f;
                scene->animation = 7;
                scene->nextAnimation = -1;
                scene->fade = 0x80;
                scene->briefingIndex = 0;
                scene->briefingPhase = 0;
                nextStep();
                break;
            }
            case 1:
                scene->fade = scene->fade - 4;
                if (!(scene->fade > 0))
                    nextStep();
                break;
            case 2:
                MsgWin_SetMessage(GuestPtr<MsgWin>{window()}, 1, 0x3C);
                nextStep();
                break;
            case 3:
                if (port::callGuest<int64_t>(vtable()->isActive, window()) != 0)
                    nextStep();
                break;
            case 4:
                if (StageScene_BuildBriefingText(scene) != 0)
                {
                    MsgWin_NextLine(GuestPtr<MsgWin>{window()}, GuestPtr<char>{port::guest(scene->text)});
                    nextStep();
                }
                else
                    scene->phase = 7;
                break;
            case 5:
                if (port::load<int32_t>(window()) != 6)
                    scene->phase = static_cast<int32_t>(step) + 1;
                break;
            case 6:
                if (Pad_Pressed(0) == pad::kCross)
                {
                    Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
                    scene->phase = scene->phase - 2;
                }
                break;
            case 7:
                port::callGuest<int64_t>(vtable()->close, window());
                nextStep();
                break;
            case 8:
                if (port::callGuest<int64_t>(vtable()->isIdle, window()) != 0)
                    nextStep();
                break;
            case 9:
            {
                scene->fade = scene->fade + 4;
                if (scene->fade < 0x80)
                    break;
                const uint32_t win = window();
                if (win != 0u)
                    port::callGuest<void>(GuestPtr<MsgWin>{win}->base.vtable->dtor, win, 1);
                scene->window = GuestPtr<MsgWin>{0u};
                scene->phase = 0;
                scene->step = static_cast<uint8_t>(scene->step + 1);
                draw = false;
                break;
            }
            }
        }
        if (!draw)
            return;
        port::callGuest<int64_t>(vtable()->update, window());
        DmaList_QueueGsDefaults();
        LightSet_SelectProgram(scene->lights, 0);
        Packet_Draw(GuestPtr<uint32_t>{scene->camera.address});
        DmaList_QueueClearZ();
        const GuestPtr<A3DObject> building{scene->office.address};
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(building, 0x12));
        Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix});
        matrix[3].x = 0.0f;
        matrix[3].y = -0.16f;
        matrix[3].z = -3.84f;
        A3DObject_ChangeLuminosity(building, GuestPtr<Vec4>{globals::kDefaultColour}, 0);
        A3DObject_DrawNode(building, 0x12);
        frame->colour = *GuestPtr<Vec4>{globals::kDefaultColour};
        const GuestPtr<A3DObject> actor{scene->boss.address};
        const ps2f length = A3D_GetAnimLength(actor, scene->animation);
        Mat4_Copy(frame.at(&Locals::matrix), GuestPtr<Vec4>{globals::kIdentityMatrix});
        frame->matrix[3] = Vec4{0.0f, 0.4f, -3.65f, 1.0f}; // 0.4, -3.65
        for (uint32_t row = 0; row < 4u; ++row)
            actor->matrix[row] = frame->matrix[row];
        A3D_AnimateIfRoom(actor, scene->animation, ps2f(static_cast<float>(scene->animTime)));
        A3DObject_UpdateMatrices(actor);
        Instance_DrawModelEx(actor, frame.at(&Locals::colour), 0, 0, 0, 0, 0, 4);
        const ps2f time = ps2f(static_cast<float>(scene->animTime)) + ps2f(2.0f);
        scene->animTime = static_cast<float>(time);
        if (!(time <= length))
        {
            scene->animTime = 0.0f;
            const int32_t following = scene->nextAnimation;
            if (!(following < 0))
            {
                scene->animation = following;
                scene->nextAnimation = -1;
            }
        }
        port::callGuest<int64_t>(vtable()->draw, window(), 2);
        DmaList_QueueClearZ();
        DmaList_QueueFade(scene->fade, 0);
    }

    // The scene between two stages for one frame: the step (step, a byte) of the stage's row in kStageSceneActions, then the music.
    // Movies wait until the music has settled, and the titles stay while it changes. Stopping ends the sequences and waits for the
    // sounds; starting waits for the disc, resets the voices and loads the playland banks, then waits for the sounds too. The
    // result is 1 when the scene is over.
    int StageScene_Update(GuestPtr<StageScene> scene)
    {
        DmaList_QueueClearScreen();
        const int32_t stage = scene->stage;
        const uint32_t row = static_cast<uint32_t>(stage < 8 ? stage : 7);
        const uint32_t action = port::load<uint8_t>(globals::kStageSceneActions + (row << 3) + scene->step);
        const auto nextPhase = [scene]() { scene->step = static_cast<uint8_t>(scene->step + 1); };
        // The caption box (caption) is deleted once the scene moves on.
        const auto goOn = [&]() {
            scene->phase = 0;
            nextPhase();
            const uint32_t text = scene->caption.address;
            if (text != 0u)
            {
                TextBox_dtor(GuestPtr<TextBox>{text}, 1);
                scene->caption = GuestPtr<TextBox>{0u};
            }
        };
        switch (action)
        {
        case kEnds:
            if (scene->fadeMode == kSettled)
                return 1;
            break;
        case kMusicOff:
        case kMusicOn:
            scene->fadeMode = action == kMusicOff ? kStopping : kStarting;
            scene->fadeFrame = 0;
            nextPhase();
            break;
        case kMissionMovie:
            if (scene->fadeMode == kSettled && PlayMissionMovie(static_cast<char>(stage & 0xFF)) != 0)
            {
                DmaList_Flip();
                scene->phase = 0;
                nextPhase();
            }
            break;
        case kTelop:
            StageScene_ShowTelop(scene);
            break;
        case kBriefing:
            StageScene_MissionBriefing(scene);
            break;
        case 6: // unused
        case 7:
            nextPhase();
            break;
        case kSilence:
            Sound_StopAllPlaying();
            scene->phase = 0;
            nextPhase();
            break;
        case kEnding:
        {
            bool played = false;
            if (scene->fadeMode == kSettled && PlayMissionMovie(static_cast<char>(stage & 0xFF)) != 0)
            {
                DmaList_Flip();
                scene->phase = 0;
                nextPhase();
                played = true;
            }
            if (played && scene->picture.address == 0u)
            {
                uint32_t sprite = sdk::operator_new(0x38u);
                if (sprite != 0u)
                    sprite = static_cast<uint32_t>(TexSprite_Load(GuestPtr<TexSprite>{sprite},
                                                                  static_cast<int>(globals::kPathEndRollTex), 0));
                scene->picture = GuestPtr<TexSprite>{sprite};
                TexSprite_SetPosScale(scene->picture, 0, 0, 0x1000, ps2f(1.0f), ps2f(1.0f));
                TexSprite_Draw(scene->picture);
            }
            break;
        }
        case kApprovalRate:
            StageScene_ShowApprovalRate(scene);
            break;
        case kStageTitle:
            if (scene->fadeMode == kSettled)
                goOn();
            else
                StageScene_ShowStageTitle(scene);
            break;
        case kCityName:
            if (scene->fadeMode == kSettled)
                goOn();
            else
                StageScene_ShowCityName(scene);
            break;
        default:
            break;
        }
        if (scene->fadeMode == kStopping)
        {
            const int32_t phase = scene->fadeFrame;
            if (phase == 1)
            {
                if (Sound_IsBusy() == 0)
                {
                    scene->fadeFrame = 0;
                    scene->fadeMode = kSettled;
                }
            }
            else if (phase == 0)
            {
                Sound_StopAllSequences();
                SoundCmd_WaveCloseBankSet();
                scene->fadeFrame = scene->fadeFrame + 1;
            }
        }
        if (scene->fadeMode != kStarting)
            return 0;
        const int32_t phase = scene->fadeFrame;
        if (phase == 1)
        {
            if (Sound_IsBusy() == 0)
            {
                scene->fadeMode = kSettled;
                scene->fadeFrame = 0;
            }
        }
        else if (phase == 0 && sdk::sceCdDiskReady(0) == 2)
        {
            Sound_ResetVoices(0);
            Sound_LoadPlaylandBanks();
            scene->fadeFrame = scene->fadeFrame + 1;
        }
        return 0;
    }

    // The lights and the camera, then the widget and the stage object base.
    GuestPtr<StageScene> StageScene_dtor(GuestPtr<StageScene> scene, int16_t deleteFlag)
    {
        if (scene)
        {
            scene->vtable = globals::kStageSceneVtable;
            scene->widget.vtable = globals::kStageSceneWidgetVtable;
            lifetime::deleteWith(port::guest(&scene->lights), [](uint32_t o) { LightSet_DeletingDtor(GuestPtr<LightSet>{o}, 1); });
            lifetime::deleteWith(port::guest(&scene->camera), [](uint32_t o) { Camera_DeletingDtor(GuestPtr<Camera>{o}, 1); });
            Widget_dtor(GuestPtr<Widget>::of(scene->widget), 0);
            Stage_DeletingDtor(static_cast<int>(scene.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(scene.address);
        }
        return scene;
    }

    // ---- the loading screen

    // The loading screen: the background sprite (file at 0x1B7F70) and the sprite of file `file`, placed at (20, 20, 1) at full
    // scale, a text box of 24 by 4, a fade of 0x80 and the animation `style` of the sprite.
    GuestPtr<LoadingScreen> LoadingScreen_ctor(GuestPtr<LoadingScreen> loading, int file, uint8_t style)
    {
        uint32_t sprite = sdk::operator_new(0x38u);
        if (sprite != 0u)
            sprite = static_cast<uint32_t>(TexSprite_Load(GuestPtr<TexSprite>{sprite},
                                                          static_cast<int>(globals::kPathLoadingTTex), 1));
        loading->background = GuestPtr<TexSprite>{sprite};
        sprite = sdk::operator_new(0x38u);
        if (sprite != 0u)
            sprite = static_cast<uint32_t>(TexSprite_Load(GuestPtr<TexSprite>{sprite}, file, 1));
        loading->sprite = GuestPtr<TexSprite>{sprite};
        TexSprite_SetPosScale(loading->background, 0x14, 0x14, 1, ps2f(1.0f), ps2f(1.0f));
        loading->text = GuestPtr<TextBox>{lifetime::newTextBox(0x18, 4, -1)};
        loading->frame = 0;
        loading->fade = 0x80;
        loading->spriteX = 0;
        loading->spriteY = 0;
        loading->spriteZ = 1;
        loading->style = style;
        loading->showText = 0;
        return loading;
    }

    // Loading screen positions are in pixels; the text box takes GS units (offset 0x6C0, 0x790, 4 fraction bits).
    void LoadingScreen_SetTextPos(GuestPtr<LoadingScreen> loading, int x, int y)
    {
        TextBox_SetPos(loading->text, (x + 0x6C0) << 4, (y + 0x790) << 4, -0x100000);
    }

    void LoadingScreen_SetSpritePos(GuestPtr<LoadingScreen> loading, int x, int y, int z)
    {
        loading->spriteX = x;
        loading->spriteY = y;
        loading->spriteZ = z;
        TexSprite_SetPosScale(loading->sprite, loading->spriteX, loading->spriteY, loading->spriteZ, 1.0f, 1.0f);
    }

    // The loading screen each frame; for the first 20 frames nothing (0). Then the sprite moves by its style:
    // circling (the vector (0, -10) turned about z once per 188 frames, x tripled, around its place), pulsing
    // (alpha from 128 down to 64 and back up over 128 frames), or still; background and sprite are drawn.
    // With `fadeIn` the screen fade rises by 4 a frame to 128, else it falls by 4 to 0; while it is not 0 the
    // fade (after a z clear) is queued, else the text box is drawn when shown. Returns 2 while the fade moves,
    // otherwise 0 after fading in and 1 after fading out. The original's frame is reserved whole.
    int LoadingScreen_Update(GuestPtr<LoadingScreen> loading, int fadeIn)
    {
        port::GuestFrame<0xA0> frame;
        const uint32_t sp = frame.ptr().address;
        loading->frame = loading->frame + 1;
        if (loading->frame < 20)
            return 0;
        const int style = loading->style;
        if (style == 1)
        {
            int alpha = (loading->frame % 128) & 0xFF;
            if (alpha < 0x40)
                alpha = (0x80 - alpha) & 0xFF;
            TexSprite_SetAlpha(loading->sprite, static_cast<uint8_t>(alpha), 1);
        }
        else if (style == 0)
        {
            const ps2f pi = 3.1415927f;
            const GuestPtr<Vec4> offset{sp + 0x50u}, turn{sp + 0x60u};
            *offset = *GuestPtr<Vec4>{globals::kLoadingCircle};
            sdk::sceVu0RotMatrixZ(turn.address, globals::kIdentityMatrix, fromInt(loading->frame % 188) / ps2f(30.0f) - pi);
            Math_MulMatVecVu0(offset, turn, offset);
            const int x = sdk::fptosi(ps2f(3.0f) * offset->x);
            const int placeX = loading->spriteX + x;
            const int y = sdk::fptosi(offset->y);
            TexSprite_SetPosScale(loading->sprite, placeX, loading->spriteY + y, loading->spriteZ, 1.0f, 1.0f);
        }
        TexSprite_Draw(loading->background);
        TexSprite_Draw(loading->sprite);
        int result = 1;
        if (fadeIn != 0)
        {
            result = 0;
            if (loading->fade < 128)
            {
                loading->fade = loading->fade + 4;
                if (loading->fade < 129)
                    result = 2;
                else
                    loading->fade = 128;
            }
        }
        else if (loading->fade > 0)
        {
            loading->fade = loading->fade - 4;
            if (loading->fade >= 0)
                result = 2;
            else
                loading->fade = 0;
        }
        if (loading->fade != 0)
        {
            DmaList_QueueClearZ();
            DmaList_QueueFade(loading->fade, 0);
        }
        else if (loading->showText != 0)
            TextBox_Draw(loading->text);
        return result;
    }

    int LoadingScreen_SetText(GuestPtr<LoadingScreen> loading, GuestPtr<char> text)
    {
        TextBox_SetText(loading->text, text, 0);
        return port::guestV0();
    }

    // The text box at +8 and the two objects at +0 and +4, which delete themselves through their vtables.
    GuestPtr<LoadingScreen> LoadingScreen_dtor(GuestPtr<LoadingScreen> loading, int16_t deleteFlag)
    {
        if (loading)
        {
            lifetime::deleteTextBox(loading.address + 8u);
            lifetime::deleteVirtual(loading.address + 0u, 0);
            lifetime::deleteVirtual(loading.address + 4u, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(loading.address);
        }
        return loading;
    }

    PORT_FN(Stage_ctor);
    PORT_FN(Stage_Reset);
    PORT_FN(Stage_SaveState);
    PORT_FN(Stage_Load);
    PORT_FN(Stage_FormatTargetText);
    PORT_FN(Stage_FormatGoalText);
    PORT_FN(Stage_LoadState);
    PORT_FN(Stage_DeletingDtor);
    PORT_FN(StageScene_ctor);
    PORT_FN(StageScene_BuildBriefingText);
    PORT_FN(StageScene_ShowStageTitle);
    PORT_FN(StageScene_ShowCityName);
    PORT_FN(StageScene_ShowApprovalRate);
    PORT_FN(StageScene_ShowTelop);
    PORT_FN(StageScene_MissionBriefing);
    PORT_FN(StageScene_Update);
    PORT_FN(StageScene_dtor);
    PORT_FN(LoadingScreen_ctor);
    PORT_FN(LoadingScreen_SetTextPos);
    PORT_FN(LoadingScreen_SetSpritePos);
    PORT_FN(LoadingScreen_Update);
    PORT_FN(LoadingScreen_SetText);
    PORT_FN(LoadingScreen_dtor);
}
