// The game's strings and file paths that ported code uses, by address (SLUS_203.77, see AGENTS.md rule 4).
// Each function has its own copy of a string in the original's data, so a text used in two places can have two
// names. The comments quote only short words and file names.

#pragma once

#include "guest.h"

namespace mm::globals
{
    // Data files the game opens by name (DATA\..., through the file queue).
    inline constexpr GuestPtr<char> kPathCharTypeBin{0x001B5B90u}; // DATA\BIN\CHARTYPE.BIN
    inline constexpr GuestPtr<char> kPathClaimBin{0x001B5BB0u};    // DATA\BIN\CLAIM.BIN
    inline constexpr GuestPtr<char> kPathStageBin{0x001B5D50u};    // DATA\BIN\STAGE.BIN
    inline constexpr GuestPtr<char> kPathEventBin{0x001B6370u};    // DATA\BIN\EVENT.BIN
    inline constexpr GuestPtr<char> kPathFamilyBin{0x001B6390u};   // DATA\BIN\FAMILY.BIN
    inline constexpr GuestPtr<char> kPathEachStrBin{0x001B63B0u};  // DATA\BIN\EACHSTR.BIN
    inline constexpr GuestPtr<char> kPathGoodsBin{0x001B63D0u};    // DATA\BIN\GOODS.BIN
    inline constexpr GuestPtr<char> kPathScheduleBin{0x001B7F30u}; // DATA\BIN\SCHEDULE.BIN
    inline constexpr GuestPtr<char> kPathPostNameBin{0x001B8040u}; // DATA\BIN\POSTNAME.BIN
    inline constexpr GuestPtr<char> kPathStrTypeBin{0x001B8150u};  // DATA\BIN\STRTYPE.BIN
    inline constexpr GuestPtr<char> kPathWordsBin{0x001BAD90u};    // DATA\BIN\WORDS.BIN
    inline constexpr GuestPtr<char> kPathWordsEveBin{0x001BADB0u}; // DATA\BIN\WORDSEVE.BIN
    inline constexpr GuestPtr<char> kPathWordsComBin{0x001BADD0u}; // DATA\BIN\WORDSCOM.BIN
    inline constexpr GuestPtr<char> kPathWordsTenBin{0x001BADF0u}; // DATA\BIN\WORDSTEN.BIN
    inline constexpr GuestPtr<char> kPathDestructA3d{0x001B5EF0u}; // DATA\A3D\DESTRUCT.A3D
    inline constexpr GuestPtr<char> kPathCharA3d{0x001B7B50u};     // DATA\A3D\CHAR.A3D
    inline constexpr GuestPtr<char> kPathCharObjA3d{0x001B7B70u};  // DATA\A3D\CHAROBJ.A3D
    inline constexpr GuestPtr<char> kPathObjectA3d{0x001B7B90u};   // DATA\A3D\OBJECT.A3D
    inline constexpr GuestPtr<char> kPathSkyA3d{0x001B7F50u};      // DATA\A3D\SKY.A3D
    inline constexpr GuestPtr<char> kPathJunkA3d{0x001B8D00u};     // DATA\A3D\JUNK.A3D
    inline constexpr GuestPtr<char> kPathGroundTex{0x001B8D20u};   // DATA\GROUND.TEX
    inline constexpr GuestPtr<char> kPathWaterTex{0x001B8D30u};    // DATA\WATER.TEX
    inline constexpr GuestPtr<char> kPathSpotTex{0x001B8D40u};     // DATA\SPOT.TEX
    inline constexpr GuestPtr<char> kPathSplashTex{0x001B8D50u};   // DATA\SPLASH.TEX
    inline constexpr GuestPtr<char> kPathStaticIco{0x001B7E30u};   // DATA\STATIC.ICO (copied to the card as the save icon)

    // The title and stage scenes' pictures and models (DATA\A3D\INTRO\...).
    inline constexpr GuestPtr<char> kPathEndRollTex{0x001B7350u};  // END_ROLL.TEX
    inline constexpr GuestPtr<char> kPathLoadingTTex{0x001B7F70u}; // LOADINGT.TEX
    inline constexpr GuestPtr<char> kPathNatsumeTex{0x001B8C80u};  // NATSUME.TEX
    inline constexpr GuestPtr<char> kPathMfUsTex{0x001B8CA0u};     // MF_US.TEX
    inline constexpr GuestPtr<char> kPathLogoTex{0x001B8CC0u};     // LOGO.TEX
    inline constexpr GuestPtr<char> kPathLoadA3d{0x001B8D60u};     // LOAD.A3D
    inline constexpr GuestPtr<char> kPathTitleA3d{0x001B8D80u};    // TITLE.A3D
    inline constexpr GuestPtr<char> kPathTitleTex{0x001B8DA0u};    // TITLE.TEX
    inline constexpr GuestPtr<char> kPathTwinkleTex{0x001B8DC0u};  // TWINKLE.TEX
    inline constexpr GuestPtr<char> kPathHajimeTex{0x001B8DE0u};   // HAJIME.TEX
    inline constexpr GuestPtr<char> kPathTuzukiTex{0x001B8E00u};   // TUZUKI.TEX
    inline constexpr GuestPtr<char> kPathLoadingTex{0x001B8E20u};  // LOADING.TEX
    inline constexpr GuestPtr<char> kPathGaugeOffTex{0x001B8E40u}; // GAUGEOFF.TEX
    inline constexpr GuestPtr<char> kPathGaugeOnTex{0x001B8E60u};  // GAUGEON.TEX
    inline constexpr GuestPtr<char> kPathReportTex{0x001B9940u};   // REPORT.TEX

    // Disc paths: the device prefix and version suffix File_Open adds, the font file's parts (DATA\FONT, the size,
    // .GF).
    inline constexpr GuestPtr<char> kDiscPrefix{0x001B9AE8u};     // "cdrom0:\"
    inline constexpr GuestPtr<char> kDiscVersion{0x001B9AF8u};    // ;1
    inline constexpr GuestPtr<char> kFontPathStart{0x001B9B08u};  // DATA\FONT
    inline constexpr GuestPtr<char> kFontPathNumber{0x001B9B00u}; // %d
    inline constexpr GuestPtr<char> kFontPathEnd{0x001B9B18u};    // .GF

    // IOP modules loaded at start-up (App_ctor, Sound_LoadModules) and the messages printed when one fails.
    inline constexpr GuestPtr<char> kPathSio2manIrx{0x001B9B20u};    // SIO2MAN.IRX
    inline constexpr GuestPtr<char> kTextNoSio2man{0x001B9B40u};
    inline constexpr GuestPtr<char> kPathMcmanIrx{0x001B9B60u};      // MCMAN.IRX
    inline constexpr GuestPtr<char> kTextNoMcman{0x001B9B80u};
    inline constexpr GuestPtr<char> kPathMcservIrx{0x001B9BA0u};     // MCSERV.IRX
    inline constexpr GuestPtr<char> kTextNoMcserv{0x001B9BC0u};
    inline constexpr GuestPtr<char> kPathPadmanIrx{0x001B9BE0u};     // PADMAN.IRX
    inline constexpr GuestPtr<char> kTextNoPadman{0x001B9C00u};
    inline constexpr GuestPtr<char> kPathIoprpImg{0x001B9C20u};      // IOPRP243.IMG, the IOP replacement image
    inline constexpr GuestPtr<char> kPathLibsdIrx{0x001B9EC0u};      // LIBSD.IRX
    inline constexpr GuestPtr<char> kPathSdrdrvIrx{0x001B9F00u};     // SDRDRV.IRX
    inline constexpr GuestPtr<char> kPathModmidiIrx{0x001B9F40u};    // MODMIDI.IRX
    inline constexpr GuestPtr<char> kPathModhsynIrx{0x001B9F80u};    // MODHSYN.IRX
    inline constexpr GuestPtr<char> kPathModseinIrx{0x001B9FC0u};    // MODSEIN.IRX
    inline constexpr GuestPtr<char> kPathYysoundIrx{0x001BA000u};    // YYSOUND.IRX
    inline constexpr GuestPtr<char> kTextSifBindFailed{0x001B9EA0u}; // the sound RPC bind failed (Sound_Init)

    // sound: the bank folders on the disc (SQ, HD, BD, the root) and the version suffix SoundCmd_Flush builds paths
    // with, its two debug prints when the ring overflows, and the bank files the sound test and the stage scene open.
    inline constexpr GuestPtr<char> kSoundPathSq{0x001B9D50u}; // "cdrom0:\DATA\SOUND\SQ\"
    inline constexpr GuestPtr<char> kSoundPathHd{0x001B9D70u};
    inline constexpr GuestPtr<char> kSoundPathBd{0x001B9D90u};
    inline constexpr GuestPtr<char> kSoundPathRoot{0x001B9DB0u};
    inline constexpr GuestPtr<char> kSoundPathVersion{0x001B9D68u}; // ;1
    inline constexpr GuestPtr<char> kSoundTextUrgentCut{0x001B9DD0u};
    inline constexpr GuestPtr<char> kSoundTextNumber{0x001B9DF0u}; // %d and a newline
    inline constexpr GuestPtr<char> kSoundTextManyRequests{0x001B9E00u};
    inline constexpr GuestPtr<char> kPlaylandBankSq{0x001B2E20u}; // PLAYLAND.SQ (then .HD, .BD 0x10 apart)
    inline constexpr GuestPtr<char> kTitleBankSq{0x001B8728u}; // TITLE.SQ
    inline constexpr GuestPtr<char> kTitleBankHd{0x001B8738u}; // TITLE.HD
    inline constexpr GuestPtr<char> kTitleBankBd{0x001B8748u}; // TITLE.BD
    inline constexpr GuestPtr<char> kTelopBankName{0x001B72F0u}; // TELOP%d. (the telop's music bank; SQ, HD or BD added)
    inline constexpr GuestPtr<char> kTelopBankSq{0x001B7300u}; // SQ
    inline constexpr GuestPtr<char> kTelopBankHd{0x001B7308u}; // HD
    inline constexpr GuestPtr<char> kTelopBankBd{0x001B7310u}; // BD

    // bag menu (mm_BagMenu_*): the selected item's actions and the list line's count.
    inline constexpr GuestPtr<char> kBagTextEmpty{0x001B5B10u};   // Empty bag
    inline constexpr GuestPtr<char> kBagTextEat{0x001B5B20u};     // Eat
    inline constexpr GuestPtr<char> kBagTextDrink{0x001B5B28u};   // Drink
    inline constexpr GuestPtr<char> kBagTextClothes{0x001B5B30u}; // New clothes
    inline constexpr GuestPtr<char> kBagTextSetUp{0x001B5B40u};   // Set up
    inline constexpr GuestPtr<char> kBagTextCount{0x001B5B48u};   // " * %d"
    inline constexpr GuestPtr<char> kBagTextClose{0x001B5B50u};   // Close
    inline constexpr GuestPtr<char> kBagTextDiscard{0x001B5B58u}; // Discard
    inline constexpr GuestPtr<char> kBagTextKeep{0x001B5B60u};    // Keep it

    // stage goals (mm_Stage_FormatGoalText, mm_Stage_FormatTargetText): the town each mission theme asks for, the parts
    // of the goal and target lines.
    inline constexpr GuestPtr<char> kGoalTextRich{0x001B5C40u};         // high-class town with rich people
    inline constexpr GuestPtr<char> kGoalTextBusiness{0x001B5DB0u};
    inline constexpr GuestPtr<char> kGoalTextLeisure{0x001B5DD0u};
    inline constexpr GuestPtr<char> kGoalTextFishing{0x001B5E00u};
    inline constexpr GuestPtr<char> kGoalTextFarming{0x001B5E20u};
    inline constexpr GuestPtr<char> kGoalTextIndustry{0x001B5E40u};
    inline constexpr GuestPtr<char> kGoalTextPeople{0x001B5D68u};       // %d people
    inline constexpr GuestPtr<char> kGoalTextThemeShare{0x001B5D80u};
    inline constexpr GuestPtr<char> kGoalTextEnd{0x001B5E60u};          // .
    inline constexpr GuestPtr<char> kTargetTextPeople{0x001B5E70u};
    inline constexpr GuestPtr<char> kTargetTextThemeShare{0x001B5EB0u};

    // ui: the status panel's texts (mm_StatusPanel_*).
    inline constexpr GuestPtr<char> kStatusTextHeading{0x001B6490u};      // STATUS
    inline constexpr GuestPtr<char> kStatusTextReached{0x001B64B0u};      // the population has reached the target
    inline constexpr GuestPtr<char> kStatusTextPeopleNeeded{0x001B64E0u};
    inline constexpr GuestPtr<char> kStatusTextThemeShare{0x001B6510u};
    inline constexpr GuestPtr<char> kStatusTextSalary{0x001B6538u};       // Salary%s
    inline constexpr GuestPtr<char> kStatusTextMoney{0x001B6548u};        // Money%s
    inline constexpr GuestPtr<char> kStatusTextStrength{0x001B6550u};     // Strength

    // ui: the "please wait" text (mm_WaitText_Create), the empty texts some windows clear their boxes with (each
    // function its own copy), the message window's word breaks (space, newline, return).
    inline constexpr GuestPtr<char> kWaitText{0x001B65F0u};           // Please wait....
    inline constexpr GuestPtr<char> kListMenuEmptyText{0x001B6600u};
    inline constexpr GuestPtr<char> kMsgWinEmptyText{0x001B5A80u};
    inline constexpr GuestPtr<char> kCursorEmptyText{0x001B5ED8u};
    inline constexpr GuestPtr<char> kLaptopEmptyText{0x001B6560u};
    inline constexpr GuestPtr<char> kWantsEmptyText{0x001B73A8u};
    inline constexpr GuestPtr<char> kPauseEmptyText{0x001B73C0u};
    inline constexpr GuestPtr<char> kNameEntryEmptyText{0x001B7F90u};
    inline constexpr GuestPtr<char> kTownPagesEmptyText{0x001B8E80u};
    inline constexpr GuestPtr<char> kMsgWinWordBreaks{0x001B5A78u};

    // ui: the message window's bracket marks (mm_MsgWin_TypeNext): "<>()", read by character from each start.
    inline constexpr GuestPtr<char> kMsgWinOpenAngle{0x001B5A70u};  // "<" (with ">()" after it)
    inline constexpr GuestPtr<char> kMsgWinCloseAngle{0x001B5A71u}; // ">"
    inline constexpr GuestPtr<char> kMsgWinOpenParen{0x001B5A72u};  // "("
    inline constexpr GuestPtr<char> kMsgWinCloseParen{0x001B5A73u}; // ")"

    // ui: the stage scene: the stage title, the approval rate page, the mission briefing and the ending telop's thanks
    // ("Thanks to Mr. " and the mayor's names, then "'" and "s" unless the name ends in s).
    inline constexpr GuestPtr<char> kStageTextStage{0x001B7210u};       // STAGE
    inline constexpr GuestPtr<char> kStageTextApproval{0x001B7220u};
    inline constexpr GuestPtr<char> kStageTextIndent{0x001B7238u};      // a newline and two spaces
    inline constexpr GuestPtr<char> kBriefingTextMission{0x001B7270u};
    inline constexpr GuestPtr<char> kBriefingTextTarget{0x001B72A0u};
    inline constexpr GuestPtr<char> kBriefingTextGoodLuck{0x001B72D0u};
    inline constexpr GuestPtr<char> kTelopTextThanks{0x001B7318u};      // Thanks to
    inline constexpr GuestPtr<char> kTelopTextYour{0x001B7328u};        // your (no name entered)
    inline constexpr GuestPtr<char> kTelopTextMister{0x001B7330u};      // Mr.
    inline constexpr GuestPtr<char> kTelopTextApostrophe{0x001B7338u};  // '
    inline constexpr GuestPtr<char> kTelopTextS{0x001B7340u};           // s

    // ui: the city cursor's name line (mm_CityCursor_UpdateInfo).
    inline constexpr GuestPtr<char> kCursorTextName{0x001B5EE0u}; // %s %s

    // ui: the wants window's line (mm_WantsWin_FormatLine).
    inline constexpr GuestPtr<char> kWantsTextLine{0x001B73B0u}; // %s %s wants %s.

    // ui: the pause menu: the default save title (full-width), the menu words, the memory card messages.
    inline constexpr GuestPtr<char> kPauseSaveTitle{0x001B73D0u};        // Metropolismania in full-width letters
    inline constexpr GuestPtr<char> kPauseTextResume{0x001B73F0u};       // Resume
    inline constexpr GuestPtr<char> kPauseTextSave{0x001B73F8u};         // Save
    inline constexpr GuestPtr<char> kPauseTextQuit{0x001B7400u};         // Quit
    inline constexpr GuestPtr<char> kPauseTextQuitSure{0x001B7410u};
    inline constexpr GuestPtr<char> kPauseTextYes{0x001B7438u};          // Yes
    inline constexpr GuestPtr<char> kPauseTextNo{0x001B7440u};           // No
    inline constexpr GuestPtr<char> kPauseTextNoCard{0x001B7450u};
    inline constexpr GuestPtr<char> kPauseTextFormatted{0x001B74A0u};
    inline constexpr GuestPtr<char> kPauseTextSaveFailed{0x001B74F0u};
    inline constexpr GuestPtr<char> kPauseTextFormatFailed{0x001B7510u};
    inline constexpr GuestPtr<char> kPauseTextNoCardAgain{0x001B7530u};
    inline constexpr GuestPtr<char> kPauseTextDigit2{0x001B7580u};       // 2
    inline constexpr GuestPtr<char> kPauseTextDigit1{0x001B7588u};       // 1
    inline constexpr GuestPtr<char> kPauseTextPeriod{0x001B7590u};       // .
    inline constexpr GuestPtr<char> kPauseTextCardInSlot{0x001B75A0u};
    inline constexpr GuestPtr<char> kPauseTextSlot1{0x001B75E0u};        // " 1"
    inline constexpr GuestPtr<char> kPauseTextSlot2{0x001B75E8u};        // " 2"
    inline constexpr GuestPtr<char> kPauseTextPlural{0x001B75F0u};       // s
    inline constexpr GuestPtr<char> kPauseTextNoSpace{0x001B7600u};
    inline constexpr GuestPtr<char> kPauseTextDots{0x001B7688u};         // ..
    inline constexpr GuestPtr<char> kPauseTextSaving{0x001B7690u};
    inline constexpr GuestPtr<char> kPauseTextDoNotRemove{0x001B76E0u};
    inline constexpr GuestPtr<char> kPauseTextChecking{0x001B7750u};
    inline constexpr GuestPtr<char> kPauseTextFormatting{0x001B77A0u};
    inline constexpr GuestPtr<char> kPauseTextSlotNeeds{0x001B7810u};
    inline constexpr GuestPtr<char> kPauseTextNeedsFormat{0x001B7850u};
    inline constexpr GuestPtr<char> kPauseTextOverwrite{0x001B78B0u};
    inline constexpr GuestPtr<char> kPauseTextNewSave{0x001B78E0u};
    inline constexpr GuestPtr<char> kPauseTextNewSaveAgain{0x001B7960u};

    // ui: the applicant card (mm_Applicants_BuildInfo).
    inline constexpr GuestPtr<char> kApplicantTextPlayer{0x001B7A30u};   // Player
    inline constexpr GuestPtr<char> kApplicantTextName{0x001B7A38u};     // %s %s
    inline constexpr GuestPtr<char> kApplicantTextUnknown{0x001B7A40u};
    inline constexpr GuestPtr<char> kApplicantTextLines{0x001B7A60u};
    inline constexpr GuestPtr<char> kApplicantTextDate{0x001B7A80u};
    inline constexpr GuestPtr<char> kApplicantTextBuilding{0x001B7A98u}; // " (Bldg.)"
    inline constexpr GuestPtr<char> kApplicantTextUnit{0x001B7AA8u};     // " (Unit)"
    inline constexpr GuestPtr<char> kApplicantTextNewline{0x001B7AB0u};
    inline constexpr GuestPtr<char> kApplicantTextMetres{0x001B7AB8u};   // %sm

    // save: the loaded save's description (mm_McManager_FormatSaveInfo), a slot's line (mm_McManager_FormatSlotLine,
    // mm_McManager_FormatSlotText), the card files (icon, icon.sys, its magic and title).
    inline constexpr GuestPtr<char> kSaveInfoStage{0x001B7D40u};      // Stage
    inline constexpr GuestPtr<char> kSaveInfoIndent{0x001B7D48u};
    inline constexpr GuestPtr<char> kSaveInfoMonth{0x001B7D50u};
    inline constexpr GuestPtr<char> kSaveInfoYear{0x001B7D60u};
    inline constexpr GuestPtr<char> kSaveInfoPopulation{0x001B7D70u};
    inline constexpr GuestPtr<char> kSaveInfoApproval{0x001B7D80u};
    inline constexpr GuestPtr<char> kSaveInfoPercent{0x001B7D98u};    // %
    inline constexpr GuestPtr<char> kSlotLineStage{0x001B7DA0u};
    inline constexpr GuestPtr<char> kSlotLineName{0x001B7DA8u};
    inline constexpr GuestPtr<char> kSlotLinePopulation{0x001B7DB0u};
    inline constexpr GuestPtr<char> kSlotLineApproval{0x001B7DC0u};
    inline constexpr GuestPtr<char> kSlotLinePercent{0x001B7DD0u};
    inline constexpr GuestPtr<char> kSlotLineNewest{0x001B7DE0u};     // *Newest*
    inline constexpr GuestPtr<char> kSlotTextFormat{0x001B7EA0u};
    inline constexpr GuestPtr<char> kStaticIcoName{0x001B7E40u};      // STATIC.ICO (mm_SaveFile_PrepareDir)
    // Metropolismania in full-width letters (mm_McSave_WriteIconSys)
    inline constexpr GuestPtr<char> kIconSysTitle{0x001B9C40u};
    inline constexpr GuestPtr<char> kIconSysMagic{0x001B9C60u};       // PS2D
    inline constexpr GuestPtr<char> kIconSysIconName{0x001B9C68u};    // STATIC.ICO
    inline constexpr GuestPtr<char> kIconSysFileName{0x001B9C78u};    // icon.sys

    // ui: the name entry's cursor mark (mm_NameEntry_Setup, mm_NameEntry_Draw).
    inline constexpr GuestPtr<char> kNameEntryMark{0x001B8038u}; // *

    // char: the phone call window (mm_PhoneCall_Update).
    inline constexpr GuestPtr<char> kPhoneTextButtons{0x001B8170u};
    inline constexpr GuestPtr<char> kPhoneTextBoss{0x001B8198u};     // Call from boss
    inline constexpr GuestPtr<char> kPhoneTextStranger{0x001B81B0u}; // Call from stranger
    inline constexpr GuestPtr<char> kPhoneTextCaller{0x001B81C8u};   // Call from %s

    // ui: the notices (mm_Notice_Show): 48 bytes per notice id, the first "A bit hungry.".
    inline constexpr GuestPtr<char> kNoticeTexts{0x001B81E0u};

    // ui: the sound test's pages (mm_SoundTest_*).
    inline constexpr GuestPtr<char> kSoundTestHeading{0x001B86F0u};
    inline constexpr GuestPtr<char> kSoundTestWait{0x001B8710u};
    inline constexpr GuestPtr<char> kSoundTestBgmText{0x001B8760u};
    inline constexpr GuestPtr<char> kSoundTestTempo{0x001B87E0u};
    inline constexpr GuestPtr<char> kSoundTestPlus{0x001B87F8u};      // " " (before a value that is not negative)
    inline constexpr GuestPtr<char> kSoundTestMinus{0x001B8800u};     // -
    inline constexpr GuestPtr<char> kSoundTestBgmNumber{0x001B8808u};
    inline constexpr GuestPtr<char> kSoundTestSeText{0x001B8820u};
    inline constexpr GuestPtr<char> kSoundTestRight{0x001B88A8u};     // R
    inline constexpr GuestPtr<char> kSoundTestLeft{0x001B88B0u};      // L
    inline constexpr GuestPtr<char> kSoundTestCentre{0x001B88B8u};    // Center
    inline constexpr GuestPtr<char> kSoundTestDistance{0x001B88C0u};
    inline constexpr GuestPtr<char> kSoundTestNote{0x001B88E0u};
    inline constexpr GuestPtr<char> kSoundTestPitch{0x001B8900u};
    inline constexpr GuestPtr<char> kSoundTestSeNumber{0x001B8918u};

    // title: the load menu's card messages (mm_Title_LoadMenu) and the loading text (mm_TitleScene_Load).
    inline constexpr GuestPtr<char> kLoadMenuTextChecking{0x001B8930u};
    inline constexpr GuestPtr<char> kLoadMenuTextNoSave{0x001B8980u};
    inline constexpr GuestPtr<char> kTitleTextLoading{0x001B8CE0u};

    // ui: the Town's Pages entries (mm_TownPages_FillPage): two marks, the index heading and a family's lines.
    inline constexpr GuestPtr<char> kTownPagesMarkName{0x001B8F98u};
    inline constexpr GuestPtr<char> kTownPagesMark{0x001B8FA0u};
    inline constexpr GuestPtr<char> kTownPagesIndex{0x001B8FA8u};
    inline constexpr GuestPtr<char> kTownPagesEntry{0x001B8FB0u};

    // talk: the separator between people's names (mm_TalkView_DrawPeople), the talk card's lines (mm_TalkCard_FillText:
    // the name and age, a line, when the player last met the person) and the blank a name entry starts from.
    inline constexpr GuestPtr<char> kTalkTextSeparator{0x001B8FF8u};      // " "
    inline constexpr GuestPtr<char> kTalkCardName{0x001B9048u};
    inline constexpr GuestPtr<char> kTalkCardLine{0x001B9058u};           // %s and a newline
    inline constexpr GuestPtr<char> kTalkCardNextTown{0x001B9060u};
    inline constexpr GuestPtr<char> kTalkCardJustIntroduced{0x001B9080u};
    inline constexpr GuestPtr<char> kTalkCardMetMomentAgo{0x001B90A0u};
    inline constexpr GuestPtr<char> kTalkCardMetToday{0x001B90B8u};
    inline constexpr GuestPtr<char> kTalkCardFirstToday{0x001B90D0u};
    inline constexpr GuestPtr<char> kTalkCardBeenAwhile{0x001B90E8u};
    inline constexpr GuestPtr<char> kTalkTextBlank{0x001B90F8u};          // *

    // city: loading a save (mm_CityScene_LoadGame): its messages and the slot digits.
    inline constexpr GuestPtr<char> kLoadTextLoading{0x001B98E0u};
    inline constexpr GuestPtr<char> kLoadTextNoCard{0x001B9960u};
    inline constexpr GuestPtr<char> kLoadTextSlot2{0x001B99B8u};    // 2.
    inline constexpr GuestPtr<char> kLoadTextSlot1{0x001B99C0u};    // 1.
    inline constexpr GuestPtr<char> kLoadTextDots{0x001B99C8u};     // ..
    inline constexpr GuestPtr<char> kLoadTextRetry{0x001B99D0u};
    inline constexpr GuestPtr<char> kLoadTextFailed{0x001B9A10u};
    inline constexpr GuestPtr<char> kLoadTextChecking{0x001B9A30u};

    // text: the dash between two times (mm_Text_FormatTimeRange; a glyph of the game's font).
    inline constexpr GuestPtr<char> kTimeRangeDash{0x001B9AD8u};

    // words: the choice "Don't buy" (mm_Words_GetChoiceText), a space and an apostrophe (mm_Words_AppendClipped), a
    // newline (mm_Words_StepImpl).
    inline constexpr GuestPtr<char> kWordsTextDontBuy{0x001BAD68u};    // Don't buy
    inline constexpr GuestPtr<char> kWordsTextSpace{0x001BAD78u};
    inline constexpr GuestPtr<char> kWordsTextApostrophe{0x001BAD80u};
    inline constexpr GuestPtr<char> kWordsTextNewline{0x001BAD88u};

    // gfx: the error mm_A3DObject_ChangeLuminosity prints for a node it cannot find.
    inline constexpr GuestPtr<char> kChangeLuminosityError{0x001B5A90u};

    // movie: the movie files and the pieces their paths are built from.
    inline constexpr GuestPtr<char> kPathMissionMovie{0x001BABA0u};  // DATA\MPEG\MISSION (then the number)
    inline constexpr GuestPtr<char> kPathEndingPss{0x001BABD0u};     // DATA\MPEG\ENDING.PSS
    inline constexpr GuestPtr<char> kPathOpeningPss{0x001BABF0u};    // DATA\MPEG\OPENING.PSS
    inline constexpr GuestPtr<char> kMovieNumber{0x001BAB98u};       // %d
    inline constexpr GuestPtr<char> kMovieSubtitleExt{0x001BABB8u};  // .BIN
    inline constexpr GuestPtr<char> kMoviePssExt{0x001BABC0u};       // .PSS
    inline constexpr GuestPtr<char> kMovieDiscRoot{0x001BAB70u};     // cdrom0: and a backslash
    inline constexpr GuestPtr<char> kMovieDiscVersion{0x001BAB80u};  // ;1
    inline constexpr GuestPtr<char> kMovieDiscDevice{0x001BAC38u};   // cdrom0
    inline constexpr GuestPtr<char> kMovieHostDevice{0x001BAC60u};   // host0
    inline constexpr GuestPtr<char> kMovieNoVersion{0x001BAC40u};    // (empty)
    inline constexpr GuestPtr<char> kMovieVersion{0x001BAC48u};      // ;1
    inline constexpr GuestPtr<char> kMovieDiscPath{0x001BAC50u};     // %s%s
    inline constexpr GuestPtr<char> kMovieDevicePath{0x001BAC58u};   // %s:%s
    // movie: what the player logs: the movie played, the file opened and its failures, an error, a full stamp list, a stopped
    // transfer, an aborted decode, the audio header (title, header and body lines) and the IOP allocations.
    inline constexpr GuestPtr<char> kMovieLogPlay{0x001BAB88u};
    inline constexpr GuestPtr<char> kMovieLogFile{0x001BAC68u};
    inline constexpr GuestPtr<char> kMovieLogNotOnDisc{0x001BAC80u};
    inline constexpr GuestPtr<char> kMovieLogOpenFailed{0x001BACB0u};
    inline constexpr GuestPtr<char> kMovieLogSizeFailed{0x001BACD0u};
    inline constexpr GuestPtr<char> kMovieLogSeekFailed{0x001BACF0u};
    inline constexpr GuestPtr<char> kMovieLogOpened{0x001BAD10u};
    inline constexpr GuestPtr<char> kMovieLogError{0x001BAC08u};
    inline constexpr GuestPtr<char> kMovieLogMessage{0x001BAD48u};
    inline constexpr GuestPtr<char> kMovieLogStampsFull{0x001BAC20u};
    inline constexpr GuestPtr<char> kMovieLogDmaStopped{0x001BAD30u};
    inline constexpr GuestPtr<char> kMovieLogAborted{0x001BAD50u};
    inline constexpr GuestPtr<char> kMovieLogAudioTitle{0x001BA960u};
    inline constexpr GuestPtr<char> kMovieLogAudioHeader{0x001BA9A0u};
    inline constexpr GuestPtr<char> kMovieLogAudioBody{0x001BAAE0u};
    inline constexpr GuestPtr<char> kMovieLogNoIopMemory{0x001BAB20u};
    inline constexpr GuestPtr<char> kMovieLogIopMemory{0x001BAB40u};
}
