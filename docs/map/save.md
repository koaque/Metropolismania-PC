# save

Saving and loading on the memory card.

- `mm_McQueue_*`: a 64-entry asynchronous command queue at `0x001F5CF0`, pumped once per frame with non-blocking
  `sceMcSync`.
- `mm_McManager_*`: lists the cards (one directory entry per call) and finds the game's save directory and its
  `icon.sys` (964 bytes). Each of the 16 save slots (8 per card) keeps the directory entry (`CardDirEntry`, at
  `0x1F3F00`; its time stamps find the newest save) and the icon.sys title (`SaveTitle`, at `0x1F4340`): the city's
  name in full-width characters, then the months played, approval, population and stage that the load screen shows
  (`mm_McManager_BuildSaveTitle`, `mm_McManager_FormatSlotLine`).
- `mm_SaveFile_*` reads (`mm_SaveFile_Read`, `0x0015BA70`) and writes (`mm_SaveFile_Write`) blocks. Each subsystem has
  `*_LoadState` (reads) and `*_SaveState` (writes); `mm_CityScene_SaveGame` and `mm_CityScene_LoadGame` call them all.

<!-- Generated below by tools/map_docs.py from config/port_status.csv. Edit function notes there, not here. -->

## Functions

48 functions (verified 48). Blocks: 13 can reach a thread switch, 0 make indirect calls that were not followed; both wait for native threading (P6) before porting.

| Address | Function | Size | Blocks | Notes |
|---|---|---:|---|---|
| `0x0015AF80` | `CardDirEntry *mm_McManager_FindSave(McManager *mc, char *name, int card)` | 248 | no | the directory entry of the save named `name` on a card (slots 0-7 or 8-15), or 0 |
| `0x0015B080` | `void mm_McManager_FormatSaveInfo(McManager *mc, int index, char *out)` | 1208 | yes | "Stage n Month m Year y "name" Population ... / Approval Rate ..." |
| `0x0015B540` | `void mm_McManager_FormatSlotLine(McManager *mc, int slot, char *out, int marked)` | 848 | yes | short slot line " Stage n "name" Pop. ../A.R. ..%", "*Newest*" |
| `0x0015B890` | `void mm_McManager_BuildSaveTitle(McManager *mc, CityScene *city, SaveTitle *title)` | 428 | no | the save's icon.sys title: the prefix and the city's name in full-width characters, then the months played, approval, population and stage |
| `0x0015BA40` | `int mm_SaveFile_GetResult(McManager *mc, int request)` | 8 | no | result of the file's last memory card request |
| `0x0015BA50` | `int mm_SaveFile_IsDone(McManager *mc, int request)` | 8 | no | whether the file's last request is done |
| `0x0015BA60` | `int mm_SaveFile_Close(McManager *mc)` | 16 | no | queues close of the file's descriptor (fd) |
| `0x0015BA70` | `int mm_SaveFile_Read(McManager *mc, void *buffer, int size)` | 28 | no | (mc, buffer, size) queues sceMcRead of `size` bytes into `buffer` from the open save file |
| `0x0015BA90` | `int mm_SaveFile_Write(McManager *mc, void *buffer, int size)` | 28 | no | (mc, buffer, size) queues sceMcWrite of `size` bytes from `buffer` to the open save file |
| `0x0015BAB0` | `int mm_SaveFile_Open(McManager *mc, int mode)` | 24 | no | (mc, mode) queues sceMcOpen of `mode` on the current port/slot (gp), descriptor to fd |
| `0x0015BAD0` | `int mm_SaveFile_Format(McManager *mc, int port)` | 140 | no | format step machine; returns when done |
| `0x0015BB60` | `void mm_SaveFile_ResetState(McManager *mc)` | 8 | no | state +4 = 0 |
| `0x0015BB70` | `int mm_SaveFile_PollDone(McManager *mc)` | 12 | no | whether the queued request (request) is done |
| `0x0015BB80` | `void mm_SaveFile_DeleteIconSys(McManager *mc, int dir)` | 64 | no | (mc, dir) queues delete of icon.sys in directory `dir` |
| `0x0015BBC0` | `void mm_SaveFile_WriteIconSys(McManager *mc, int port, void *title, int32_t *result)` | 56 | yes | (mc, port, title, result) starts writing icon.sys and the save description (mm_McSave_WriteIconSys on the manager's queue); the request is kept in `request` |
| `0x0015BC00` | `int mm_SaveFile_PrepareDir(McManager *mc, int portNumber, char *name, int allowCreate)` | 1052 | yes | step machine: card info, mkdir/chdir, copies DATA\STATIC.ICO to STATIC.ICO |
| `0x0015C020` | `void mm_McManager_ResetState(McManager *mc)` | 8 | no | state +4 = 0 |
| `0x0015C030` | `char *mm_McManager_PrepareNewSlot(McManager *mc, int card)` | 108 | yes | the first free slot of the card (8 per card; a slot is free when the scan found no entry for it) gets a new folder name (McManager_NewSaveName) and that name is the result; 0 when all are used. Both take the slot's number within the card, so a slot on card 1 names the folder of the same number on card 0, as the original does |
| `0x0015C0A0` | `CardDirEntry *mm_McManager_GetSaveEntry(McManager *mc, int index, int32_t *card)` | 128 | no | the directory entry of the index-th save found over both cards (a slot with an entry and a title, 8 slots per card), and that save's card; 0 when there are fewer |
| `0x0015C120` | `char *mm_McManager_GetSaveFolder(McManager *mc, int index, int32_t *card)` | 128 | no | the folder name of the index-th save found over both cards (a slot with a size and a name, 8 slots per card), and that save's card; 0 when there are fewer |
| `0x0015C1A0` | `int mm_McManager_IsCardUsable(McManager *mc, int card)` | 68 | no | a card is usable when it is a PS2 memory card (type 2) and its word at kCardFormatted is 0 |
| `0x0015C1F0` | `uint8_t mm_McManager_GetCardStatus(McManager *mc, int card)` | 156 | no | (mc, card) card `card` status for the menus (formatted, unformatted, none, ...) |
| `0x0015C290` | `int mm_McManager_FormatSlotText(McManager *mc, int32_t *cursor, char *text, uint32_t *isNewest)` | 1588 | yes | "Slot %d: %s %s%s, %s. %shrs %smins" with the RTC time |
| `0x0015C8D0` | `int mm_McManager_HasAnySave(void)` | 84 | no | whether any slot holds a save |
| `0x0015C930` | `int mm_McManagerUpdate(McManager *mc)` | 3200 | no | memory card scan, a step a frame: card info, then each port's save folders (prefix, file sizes) into the 16 save slots; 0 idle, 1 busy, 2 inside a save folder |
| `0x0015D5B0` | `void mm_McManager_NewSaveName(McManager *mc, uint32_t card)` | 848 | yes | makes the folder name for a new save in slot `card` (the slots' folder names): the game's id string (pointer at 0x1BD9A0) followed by eight digits of the console clock in seconds (the day of the month and the month taken in 31-day units), or of the timer mix when the clock cannot be read |
| `0x0015D900` | `void mm_McManager_ClearSlots(McManager *mc)` | 160 | no | resets the slot tables |
| `0x0015D9A0` | `void mm_McManager_InitSlots(void)` | 136 | no | forgets both cards and every save slot |
| `0x0015DA30` | `McManager *mm_McManager_dtor(McManager *mc, int16_t deleteFlag)` | 124 | yes | deletes its sub-object and file |
| `0x0015DAB0` | `McManager *mm_McManager_ctor(McManager *mc)` | 128 | yes | sub-object, file, slot tables |
| `0x00185EB0` | `int mm_McSave_WriteIconSys(void *queue, int port, void *title, int32_t *result)` | 1120 | yes | builds the icon.sys header ('PS2D', title, STATIC.ICO icons) in 0x1F65F0 and writes it through the memory card queue |
| `0x00186310` | `int mm_McQueue_Seek(void *queue, int fd, int offset, int mode)` | 152 | no | queues sceMcSeek (command 12); returns the request id |
| `0x001863B0` | `int mm_McQueue_Write(void *queue, int fd, void *buffer, int size, int32_t *result)` | 152 | no | queues sceMcWrite (command 10) |
| `0x00186450` | `int mm_McQueue_Read(void *queue, int fd, void *buffer, int size, int32_t *result)` | 152 | no | queues sceMcRead (command 9) |
| `0x001864F0` | `int mm_McQueue_Delete(void *queue, int port, char *name)` | 136 | no | queues sceMcDelete (command 8) |
| `0x00186580` | `int mm_McQueue_Close(void *queue, int fd, int32_t *result)` | 120 | no | queues sceMcClose (command 7) |
| `0x00186600` | `int mm_McQueue_Open(void *queue, int port, char *name, int mode, int32_t *result)` | 152 | no | queues sceMcOpen (command 6) |
| `0x001866A0` | `int mm_McQueue_Chdir(void *queue, int port, char *newDir, char *oldDir, int32_t *result)` | 152 | no | queues sceMcChdir (command 5) |
| `0x00186740` | `int mm_McQueue_Mkdir(void *queue, int port, char *name)` | 136 | no | queues sceMcMkdir (command 4) |
| `0x001867D0` | `int mm_McQueue_Format(void *queue, int port, int32_t *result)` | 120 | no | queues sceMcFormat (command 3) |
| `0x00186850` | `int mm_McQueue_GetDir(void *queue, int port, char *name, int mode, int maxEntries, void *table, int32_t *result)` | 184 | no | queues sceMcGetDir (command 2) |
| `0x00186910` | `int mm_McQueue_GetInfo(void *queue, int port, int32_t *type, int32_t *free, int32_t *format, int32_t *result)` | 168 | no | queues sceMcGetInfo (command 1) |
| `0x001869C0` | `int mm_McQueue_GetResult(void *queue, int request)` | 48 | no | (queue, request) result word of request `request` (64 slots of 0x24 bytes at 0x1F5CF0, result at +0xC) |
| `0x001869F0` | `int mm_McQueue_IsDone(void *queue, int request)` | 72 | no | (queue, request) 1 when request `request` is no longer pending |
| `0x00186A40` | `void mm_McQueue_Init(void)` | 96 | yes | sceMcInit and clears the 64 request slots |
| `0x00186AA0` | `void mm_McQueue_Pump(void)` | 504 | yes | issues the request at the queue tail (sceMcGetInfo ... sceMcSeek by command 1-12), then polls sceMcSync for its result |
| `0x00186CA0` | `void *mm_McQueue_DeletingDtor(void *queue, int16_t deleteFlag)` | 68 | yes | deletes the request queue when the flag is > 0 |
| `0x00186CF0` | `void *mm_McQueue_ctor(void *queue)` | 8 | no | the card request queue object (1 byte): returns this |
