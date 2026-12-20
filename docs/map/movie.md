# movie

The PSS movie player (the opening, mission and ending movies), `src/port/movie.cpp`. The file is read from the disc into
the read ring (`MovieReadRing` at `0x00634C00`, 64 KB at a time) and demuxed by the MPEG library into the video ring
(`MovieVideoRing`, inside the decoder `MovieDecoder` at `0x00717C80`: coded pictures in 2 KB blocks chained for the IPU,
with their time stamps) and the audio stream (`MovieAudioStream` at `0x00717D40`: PCM collected in a ring and sent to a
buffer in IOP memory, which the sound driver plays round and round). The decode thread decodes into the picture queue
(`MoviePictureQueue` at `0x00717DA0`, two slots and their GIF packets), and the vblank handler shows each picture one field
at a time, with the fade overlay and mission 1's subtitles (MISSION1.BIN) on top. The types are in
`config/types/40_movie.h`, the flags and buffers in `src/port/game_globals.h` ("movie").

The movies' audio is 48 kHz stereo PCM (little-endian, interleaved in 512-byte blocks, an SShd/SSbd header first).
ENDING.PSS is cut at its picture 1716 of 1743 (`mm_PlayMissionMovie` passes it as the cut picture, with no fade speed,
which ends the movie at once). In the runtime the MPEG library is its own host code (demux, then FFmpeg), so the IPU
registers and DMA channels the player programs are plain registers.

<!-- Generated below by tools/map_docs.py from config/port_status.csv. Edit function notes there, not here. -->

## Functions

80 functions (ported 5, verified 75). Blocks: 49 can reach a thread switch, 0 make indirect calls that were not followed; both wait for native threading (P6) before porting.

| Address | Function | Size | Blocks | Notes |
|---|---|---:|---|---|
| `0x0019B8D0` | `void mm_Movie_SetVolume(int volume)` | 100 | yes | the sound driver's master volume (remote SetParam 0x980 and 0xA80, left and right) of both cores to volume |
| `0x0019B940` | `int mm_Movie_CopyToIop(int iop0, int iopSize0, int iop1, int iopSize1, int ee0, int eeSize0, int ee1, int eeSize1)` | 840 | no | copies the EE's two pieces (ee0, ee1) into the IOP's two (iop0, iop1, a ring's two parts) with sceSifSetDma, one transfer at a time, waiting for each; returns the bytes sent |
| `0x0019BC90` | `int mm_Movie_AudioSendToIop(MovieAudioStream *audio, int iopSize0, int iop1, int iopSize1)` | 476 | yes | while filling or playing, sends as much PCM from the ring as the IOP buffer has room for (behind the driver's stream position, remote 0x8100) in 1 KB units; the three other arguments are only its working registers |
| `0x0019BE70` | `int mm_Movie_AudioIsPrimed(MovieAudioStream *audio)` | 20 | no | 1 once the IOP buffer has been filled the first time |
| `0x0019BE90` | `void mm_Movie_AudioAdd(MovieAudioStream *audio, uint32_t size)` | 292 | yes | counts size bytes put; while the header is read, its 0x28 bytes (SShd, SSbd) come first and are logged once complete |
| `0x0019BFC0` | `void mm_Movie_AudioSpace(MovieAudioStream *audio, int32_t *ptr0, int32_t *len0, int32_t *ptr1, int32_t *len1)` | 188 | no | where PCM can be put, as up to two areas: the rest of the header while it is read, else the ring's free part |
| `0x0019C080` | `void mm_Movie_AudioStop(MovieAudioStream *audio)` | 192 | yes | volume 0, the driver's position kept for a resume, the silence block played, the counters cleared |
| `0x0019C140` | `void mm_Movie_AudioStart(MovieAudioStream *audio)` | 136 | yes | full volume and the stream started over the IOP buffer, round and round; state 2 (playing) |
| `0x0019C1D0` | `void mm_Movie_AudioResume(MovieAudioStream *audio)` | 136 | yes | the same as mm_Movie_AudioStart, after a pause |
| `0x0019C260` | `int mm_Movie_AudioRelease(MovieAudioStream *audio)` | 52 | yes | frees the IOP buffer and the silence block |
| `0x0019C2A0` | `int mm_Movie_AudioInit(MovieAudioStream *audio, uint8_t *ring, int ringSize, int iopSize)` | 376 | yes | the PCM ring, an IOP buffer of iopSize bytes and a 0x800-byte silence block on the IOP heap; both cores at a quarter volume |
| `0x0019C420` | `void mm_Movie_DisplayStop(void)` | 12 | no | clears the display-running flags (0x1BDD68, 0x1BDD9C) |
| `0x0019C430` | `int mm_Movie_DisplayStart(int field)` | 76 | yes | waits for field to pass, then sets the display-running flag |
| `0x0019C480` | `int mm_Movie_DmaEndHandler(void)` | 56 | no | DMA end interrupt (channel 2): releases the picture whose second field was sent (mm_Movie_PictureQueuePop) |
| `0x0019C4C0` | `int mm_Movie_VblankHandler(void)` | 1328 | yes | vblank interrupt: by the GS field bit, sends the oldest decoded picture's packet for that field, then the fade overlay and the subtitles |
| `0x0019C9F0` | `void mm_Movie_LayoutSubtitle(char *text)` | 376 | no | lays text into the 3 x 52 characters at 0x215F00 and gives each glyph cell of the subtitle packet its glyph |
| `0x0019CB70` | `void mm_Movie_BuildSubtitlePacket(void)` | 1592 | no | builds the subtitle packet at 0x20C1A0 once: the glyph sheet's upload and set-up, 156 glyph cells, the closing part |
| `0x0019D1B0` | `int16_t mm_Movie_SendFade(int channel)` | 596 | yes | the fade overlay: moves the fade step by the fade speed and sends a black sprite over the picture with the step as its alpha (0x20C100); -1 with no fade, and with speed 0x4000, which ends the fade at once |
| `0x0019D410` | `void mm_Movie_BuildPicturePacket(uint32_t packet, uint32_t image, int drawOnly, int width, int height)` | 1240 | no | the GIF packet that uploads a decoded picture (16 x 16 macroblocks of 1 KB) as a texture and draws it as a sprite; drawOnly: the drawing part only |
| `0x0019D8F0` | `void mm_Movie_ClearScreen(void)` | 684 | yes | clears both display buffers to black, swapping on vsync, reading the pad meanwhile |
| `0x0019DBA0` | `void mm_Movie_Play(char *name, int16_t pictureWidth, int16_t pictureHeight, int screenWidth, int16_t screenHeight, int sound, uint16_t skipButtons, int16_t fadeSpeed, int cutAt, int clearAfter)` | 624 | yes | opens the PSS file (cdrom0:), sets the player up, then pumps the reading, the demux and the sound until the movie ends; one of skipButtons, or the decoder reaching picture cutAt, starts the fade out; live-checked, not replayable (two guest threads and the vblank interrupt interleave by time): every port off vs on decodes the same 11,608 pictures of the mission 1 movie (MMPC_MOVIE_CHECK=1, tools/movie_check_cmp.py) |
| `0x0019DE10` | `int mm_PlayMissionMovie(char mission)` | 400 | yes | plays DATA\MPEG\MISSION<n>.PSS with its .BIN subtitles (n = mission), or ENDING.PSS for 6 (no skipping, and cut at its picture 1716 of 1743), once the sound driver is idle |
| `0x0019DFA0` | `int mm_PlayOpeningMovie(void)` | 116 | yes | plays DATA\MPEG\OPENING.PSS at 640x448 once the sound driver is idle; unreachable in play (the title menu has at most two choices, so its third answer never comes); one Movie_Play call, as the verified PlayMissionMovie makes |
| `0x0019E020` | `void mm_Movie_SetFadeSpeed(uint16_t speed)` | 8 | no | the fade overlay's speed (0x1BDD80) = speed |
| `0x0019E030` | `void mm_Movie_Error(char *message)` | 16 | yes | logs an error message |
| `0x0019E060` | `void mm_Movie_Yield(void)` | 8 | yes | RotateThreadReadyQueue: the other threads of the same priority run |
| `0x0019E070` | `void mm_Movie_Close(void)` | 348 | yes | ends the movie: the sequence end code queued and the decoder waited on, display and sound stopped, the threads and the handlers removed, the decoder, the sound and the file closed |
| `0x0019E1D0` | `int mm_Movie_Update(void)` | 172 | yes | one step of playback: pumps the demux until the decoder reports the end, then terminates |
| `0x0019E280` | `int mm_Movie_ReadAndDemux(void)` | 380 | yes | reads disc data into the read buffer (sceCdStRead), demuxes it (sceMpegDemuxPssRing), sends audio to the IOP and starts display and audio once both are preloaded |
| `0x0019E400` | `void mm_Movie_Resume(void)` | 80 | yes | restarts the display and the sound after a pause |
| `0x0019E450` | `void mm_Movie_Open(int16_t pictureWidth, int16_t pictureHeight, int screenWidth, int16_t screenHeight)` | 816 | yes | sets the player up: display buffers, the MPEG library and decoder, the sound (when 0x1BD9E8 is set), the stream callbacks, the idle and decode threads, the vblank and DMA end handlers; live-checked, not replayable (two guest threads and the vblank interrupt interleave by time): every port off vs on decodes the same 11,608 pictures of the mission 1 movie (MMPC_MOVIE_CHECK=1, tools/movie_check_cmp.py) |
| `0x0019E780` | `int mm_Movie_OnAudioPacket(int mpeg, MovieStreamData *packet, MovieReadRing *ring)` | 432 | yes | stream callback for audio: skips the 4-byte sub-stream header and copies the packet into the audio ring (either may wrap); 0 when there is no room |
| `0x0019E930` | `int mm_Movie_OnVideoPacket(int mpeg, MovieStreamData *packet, MovieReadRing *ring)` | 504 | yes | stream callback for video: copies the packet into the video ring and records its time stamps (an error is logged when the stamp list is full); 0 when there is no room |
| `0x0019EB30` | `int mm_Movie_ReadRingTake(MovieReadRing *ring, int size)` | 60 | no | takes size bytes (at most the fill) off the front |
| `0x0019EB70` | `int mm_Movie_ReadRingData(MovieReadRing *ring, int32_t *start)` | 96 | no | where the filled bytes start and how many there are |
| `0x0019EBD0` | `int mm_Movie_ReadRingAdd(MovieReadRing *ring, int size)` | 112 | no | counts size bytes written (at most the room) |
| `0x0019EC40` | `int mm_Movie_ReadRingSpace(MovieReadRing *ring, int32_t *where)` | 60 | no | where the next bytes go (unless full) and the room |
| `0x0019EC80` | `void mm_Movie_ReadRingRelease(void)` | 8 | no | empty |
| `0x0019EC90` | `void mm_Movie_ReadRingInit(MovieReadRing *ring)` | 44 | no | an empty ring of 0x50000 bytes |
| `0x0019ECC0` | `int mm_Movie_FileRead(MovieFile *file, void *buffer, int size)` | 80 | yes | reads size bytes: from the disc stream in sectors (a read error flagged at 0x1BDDCC), or with sceRead |
| `0x0019ED10` | `int mm_Movie_FileClose(MovieFile *file)` | 76 | yes | stops the disc stream and frees its buffer, or sceClose |
| `0x0019ED60` | `int mm_Movie_FileOpen(MovieFile *file, char *name)` | 756 | yes | cdrom0: files through sceCdSearchFile and CD streaming, other devices through sceOpen (was mm_OpenDiscFile) |
| `0x0019F060` | `int mm_Movie_VideoRingTakeStamp(MovieVideoRing *ring, MovieStamp *stamp)` | 436 | yes | the time stamps of the data the IPU reads now (from its DMA position), taken off the list; all ones when none |
| `0x0019F220` | `int mm_Movie_VideoRingAddStamp(MovieVideoRing *ring, MovieStamp *stamp)` | 300 | yes | adds a time stamp record for data just put, unless the list is full |
| `0x0019F350` | `int mm_Movie_VideoRingTrimStamps(MovieVideoRing *ring, MovieStamp *stamp)` | 324 | no | shortens or drops the oldest records that the new stamp's data overlaps |
| `0x0019F4A0` | `void mm_Movie_VideoRingPadBlock(MovieVideoRing *ring)` | 80 | yes | rounds the pending bytes up to a whole 2 KB block |
| `0x0019F4F0` | `int mm_Movie_VideoRingBytes(MovieVideoRing *ring)` | 68 | yes | bytes waiting for the decoder |
| `0x0019F540` | `int mm_Movie_VideoRingRelease(MovieVideoRing *ring)` | 144 | no | stops the IPU input DMA, deletes the semaphore |
| `0x0019F5D0` | `int mm_Movie_VideoRingRestartDma(MovieVideoRing *ring)` | 944 | yes | restarts the IPU DMA channels where they stopped |
| `0x0019F980` | `int mm_Movie_VideoRingStopDma(MovieVideoRing *ring)` | 352 | yes | stops the IPU DMA channels and keeps their registers |
| `0x0019FAE0` | `int mm_Movie_VideoRingQueueDma(MovieVideoRing *ring)` | 756 | yes | puts the blocks written since the last call on the IPU input DMA chain (an error is logged when it is stopped) |
| `0x0019FDE0` | `void mm_Movie_VideoRingAdd(MovieVideoRing *ring, int size)` | 92 | yes | counts size bytes put |
| `0x0019FE40` | `void mm_Movie_VideoRingSpace(MovieVideoRing *ring, int32_t *ptr0, int32_t *len0, int32_t *ptr1, int32_t *len1)` | 244 | yes | the free space as up to two areas |
| `0x0019FF40` | `int mm_Movie_VideoRingClear(MovieVideoRing *ring)` | 404 | no | empties the ring and the stamp list, builds the DMA tags |
| `0x001A00E0` | `int mm_Movie_VideoRingInit(MovieVideoRing *ring, uint8_t *data, MovieDmaTag *tags, int blocks, MovieStamp *stamps, int stampSlots)` | 116 | no | the blocks, the DMA tag area, the stamp list, the semaphore |
| `0x001A0160` | `int mm_Movie_OnTimeStamp(int mpeg, MovieStampRequest *request)` | 68 | yes | MPEG library callback: the time stamps of the data being decoded (mm_Movie_VideoRingTakeStamp) |
| `0x001A01B0` | `int mm_Movie_OnRestartDma(void)` | 36 | yes | MPEG library callback: mm_Movie_VideoRingRestartDma |
| `0x001A01E0` | `int mm_Movie_OnStopDma(void)` | 36 | yes | MPEG library callback: mm_Movie_VideoRingStopDma |
| `0x001A0210` | `int mm_Movie_OnNoData(void)` | 44 | yes | MPEG library callback: the other threads run, then more input is queued |
| `0x001A0240` | `int mm_Movie_OnError(int mpeg, MovieErrorData *error)` | 40 | yes | MPEG library callback: logs the error |
| `0x001A0270` | `int mm_Movie_DecodeLoop(MovieDecoder *decoder)` | 692 | yes | decode thread loop: each picture into a free slot of the picture queue, the slots' packets built on the first, the subtitles laid out on time, the fade started at the cut picture; ends with the stream or when asked to stop; live-checked, not replayable (two guest threads and the vblank interrupt interleave by time): every port off vs on decodes the same 11,608 pictures of the mission 1 movie (MMPC_MOVIE_CHECK=1, tools/movie_check_cmp.py) |
| `0x001A0530` | `void mm_Movie_DecodeThread(MovieDecoder *decoder)` | 96 | yes | decode thread entry: empties the rings, runs the loop, waits for the queue to drain, state 3 (finished); live-checked, not replayable (two guest threads and the vblank interrupt interleave by time): every port off vs on decodes the same 11,608 pictures of the mission 1 movie (MMPC_MOVIE_CHECK=1, tools/movie_check_cmp.py) |
| `0x001A0590` | `int mm_Movie_DecoderIsDrained(MovieDecoder *decoder)` | 84 | yes | the video ring is empty and the decoder holds no reference picture |
| `0x001A05F0` | `int mm_Movie_DecoderEndStream(MovieDecoder *decoder)` | 400 | yes | appends a sequence end code (0x1BD9F0) to the input once there is room; 0 until then |
| `0x001A0780` | `int mm_Movie_DecoderAddStamp(MovieDecoder *decoder, int64_t pts, int64_t dts, int start, int length)` | 60 | yes | a time stamp record for length bytes at start |
| `0x001A07C0` | `int mm_Movie_DecoderState(MovieDecoder *decoder)` | 8 | no | +0xA8 |
| `0x001A07D0` | `void mm_Movie_DecoderStop(MovieDecoder *decoder)` | 12 | no | state 1: the decode loop stops at its next picture |
| `0x001A07E0` | `int mm_Movie_DecoderRelease(MovieDecoder *decoder)` | 52 | no | releases the video ring and the MPEG decoder (0x10BF60) |
| `0x001A0820` | `void mm_Movie_DecoderInputAdd(MovieDecoder *decoder, int size)` | 8 | yes | counts size bytes of input |
| `0x001A0830` | `void mm_Movie_DecoderInputSpace(MovieDecoder *decoder, int32_t *ptr0, int32_t *len0, int32_t *ptr1, int32_t *len1)` | 8 | yes | the input's free space as up to two areas |
| `0x001A0840` | `int mm_Movie_DecoderAddStreamCallback(MovieDecoder *decoder, int stream, int channel, int callback, int data)` | 32 | no | sceMpegAddStrCallback with the same arguments; returns 1 |
| `0x001A0860` | `int mm_Movie_DecoderInit(MovieDecoder *decoder, int work, int workSize, uint8_t *data, MovieDmaTag *tags, int blocks, MovieStamp *stamps, int stampSlots)` | 252 | yes | sceMpegCreate, the five MPEG library callbacks, state 0, the video ring |
| `0x001A0960` | `void mm_Movie_PictureQueuePop(MoviePictureQueue *queue)` | 32 | no | one shown picture released |
| `0x001A0980` | `MoviePicture *mm_Movie_PictureQueueFront(MoviePictureQueue *queue)` | 116 | no | the oldest decoded picture's record (0x39240 bytes each), 0 if none |
| `0x001A0A00` | `uint8_t *mm_Movie_PictureQueueFreeSlot(MoviePictureQueue *queue)` | 72 | no | the slot the next picture is decoded into (0x12C000 bytes each), 0 if full |
| `0x001A0A50` | `void mm_Movie_PictureQueuePush(MoviePictureQueue *queue)` | 140 | no | marks the slot decoded and moves on |
| `0x001A0AE0` | `int mm_Movie_PictureQueueIsFull(MoviePictureQueue *queue)` | 20 | no | count == slots |
| `0x001A0B00` | `void mm_Movie_PictureQueueClear(MoviePictureQueue *queue)` | 12 | no | empties the queue |
| `0x001A0B10` | `void mm_Movie_PictureQueueRelease(void)` | 8 | no | empty |
| `0x001A0B20` | `void mm_Movie_PictureQueueInit(MoviePictureQueue *queue, uint8_t *pictures, MoviePicture *records, int slots)` | 280 | no | the slots' pixels, their records, slots of them |
