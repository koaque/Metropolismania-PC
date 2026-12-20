/* The movie player (src/port/movie.cpp): the objects it keeps while a PSS file plays. One movie plays at a time, so each object
   has a fixed address (game_globals.h, "movie"). The file is read into a ring, demuxed by the MPEG library into the video ring
   (coded pictures for the decoder) and the audio stream (PCM for the sound driver); decoded pictures wait in the picture queue
   for the vblank handler. */

typedef struct MovieReadRing MovieReadRing;
typedef struct MoviePicture MoviePicture;
typedef struct MoviePictureQueue MoviePictureQueue;
typedef struct MovieDmaTag MovieDmaTag;
typedef struct MovieStamp MovieStamp;
typedef struct MovieVideoRing MovieVideoRing;
typedef struct MovieDecoder MovieDecoder;
typedef struct MovieAudioHeader MovieAudioHeader;
typedef struct MovieAudioStream MovieAudioStream;
typedef struct MovieFile MovieFile;
typedef struct MovieStreamData MovieStreamData;
typedef struct MovieStampRequest MovieStampRequest;
typedef struct MovieErrorData MovieErrorData;
typedef struct MovieSubtitle MovieSubtitle;

/* A character of the subtitle in its packet (0x100 bytes, mm_Movie_BuildSubtitlePacket): its glyph sent as a text box sends one, a
   texture flush, then the sprite. */
struct MovieSubtitleCell {
    TextBoxCell upload;        /* +0x00 */
    uint32_t flush[12];        /* +0x60 */
    uint32_t sprite[28];       /* +0x90 */
};
typedef struct MovieSubtitleCell MovieSubtitleCell;

/* The file's bytes as read, before the demux (0x5000C bytes, at 0x634C00): 64 KB are read at a time while there is room. */
struct MovieReadRing {
    uint8_t data[0x50000];     /* +0x00000 */
    int32_t write;             /* +0x50000 where the next bytes go, an offset into data */
    int32_t fill;              /* +0x50004 bytes read and not yet demuxed; they end at write */
    int32_t size;              /* +0x50008 the ring's size (0x50000) */
};

/* A decoded picture's record in the picture queue (0x39240 bytes): its state and the two GIF packets that show it, one per field.
   The vblank handler sends the first packet on field 0 and the second on field 1. */
struct MoviePicture {
    int32_t state;             /* +0x00 2 decoded, 1 its first field shown, 0 shown */
    uint8_t unk_04[0x3C];
    uint8_t uploadPacket[0x1C900]; /* +0x40 uploads the picture to the GS as a texture and draws it (mm_Movie_BuildPicturePacket) */
    uint8_t drawPacket[0x1C900];   /* +0x1C940 draws the uploaded texture again (the same packet's drawing part only) */
};

/* The decoded pictures waiting to be shown (0x14 bytes, at 0x717DA0): two slots of 640 x 480 RGBA (0x12C000 bytes each) and their
   records. The decode thread fills the slot at `write`; the vblank handler shows the oldest one. */
struct MoviePictureQueue {
    uint8_t *pictures;         /* +0x00 the slots' pixels (an uncached view) */
    MoviePicture *records;     /* +0x04 one record per slot */
    int32_t write;             /* +0x08 the slot the next picture is decoded into */
    int32_t count;             /* +0x0C pictures decoded and not yet shown */
    int32_t slots;             /* +0x10 */
};

/* A DMA tag of the video ring's chain (one quadword: the 64-bit tag, then nothing the transfer uses). */
struct MovieDmaTag {
    uint64_t tag;              /* +0x00 REF (0x30000080 | address << 32) to a 2 KB block, or the chain's last tag */
    uint64_t unused;           /* +0x08 */
};

/* The time stamps of a stretch of coded video in the video ring (0x18 bytes). */
struct MovieStamp {
    int64_t pts;               /* +0x00 presentation time; -1 when the record is free */
    int64_t dts;               /* +0x08 decoding time */
    int32_t start;             /* +0x10 where its data starts, bytes from the ring's buffer */
    int32_t length;            /* +0x14 how many of its bytes the decoder has still to take */
};

/* The coded video waiting for the decoder (0x60 bytes, inside the decoder at +0x48): blocks of 2 KB chained by DMA tags for the
   IPU's input channel, with the time stamps of what was put in. The fields from +0x1C keep the IPU channels' registers while the
   transfer is stopped. A semaphore (+0x40) guards it: the demux (read thread) puts, the MPEG library (decode thread) takes. */
struct MovieVideoRing {
    uint8_t *data;             /* +0x00 the blocks */
    MovieDmaTag *tags;         /* +0x04 one tag per block and a closing one (an uncached view) */
    int32_t blocks;            /* +0x08 how many blocks */
    int32_t head;              /* +0x0C the first block on the DMA chain */
    int32_t queued;            /* +0x10 blocks on the chain */
    int32_t pending;           /* +0x14 bytes put after the queued blocks, not yet on the chain */
    int32_t size;              /* +0x18 blocks * 2 KB */
    uint32_t inputAddress;     /* +0x1C the input channel's MADR, TADR, QWC and CHCR when stopped */
    uint32_t inputTag;         /* +0x20 */
    uint32_t inputCount;       /* +0x24 */
    uint32_t inputControl;     /* +0x28 */
    uint32_t outputAddress;    /* +0x2C the output channel's MADR, QWC and CHCR when stopped */
    uint32_t outputCount;      /* +0x30 */
    uint32_t outputControl;    /* +0x34 */
    uint32_t ipuPosition;      /* +0x38 the IPU's bit position register (IPU_BP) when stopped */
    uint32_t ipuControl;       /* +0x3C IPU_CTRL when stopped */
    int32_t sema;              /* +0x40 */
    int32_t running;           /* +0x44 the input transfer runs (0 between a stop and the restart) */
    uint64_t total;            /* +0x48 bytes put since the start */
    MovieStamp *stamps;        /* +0x50 a ring of time stamp records */
    int32_t stampSlots;        /* +0x54 */
    int32_t stampCount;        /* +0x58 records in use; they end before stampNext */
    int32_t stampNext;         /* +0x5C */
};

/* The video decoder (0xB0 bytes, at 0x717C80): the MPEG library's decoder object, then the coded video ring and the decoder's state. */
struct MovieDecoder {
    int32_t width;             /* +0x00 the library's object starts here: the picture's width */
    int32_t height;            /* +0x04 */
    int32_t frame;             /* +0x08 pictures decoded so far */
    uint8_t library[0x3C];     /* +0x0C the rest of the library's object */
    MovieVideoRing input;      /* +0x48 */
    int32_t state;             /* +0xA8 0 decoding, 1 asked to stop, 2 the sequence end code queued, 3 finished */
    uint8_t unk_AC[4];
};

/* The header the movie's audio stream starts with (0x28 bytes). In this game's movies: PCM, 48000 Hz, two channels, interleaved in
   512-byte blocks, no loop. */
struct MovieAudioHeader {
    char tag[4];               /* +0x00 "SShd" */
    int32_t headerSize;        /* +0x04 the bytes that follow, to the body tag (24) */
    int32_t format;            /* +0x08 1: PCM, little-endian (0 big-endian, 2 ADPCM) */
    int32_t rate;              /* +0x0C 48000 */
    int32_t channels;          /* +0x10 2 */
    int32_t interleave;        /* +0x14 512 */
    int32_t loopStart;         /* +0x18 -1 */
    int32_t loopEnd;           /* +0x1C -1 */
    char bodyTag[4];           /* +0x20 "SSbd" */
    int32_t bodySize;          /* +0x24 the PCM bytes that follow */
};

/* The movie's sound (0x5C bytes, at 0x717D40): PCM from the demux collects in a ring here (0xC000 bytes) and goes to a buffer in IOP
   memory (0x6000 bytes) that the sound driver plays as a stream on its own, round and round. */
struct MovieAudioStream {
    int32_t state;             /* +0x00 0 reading the header, 1 filling the IOP buffer the first time, 2 playing, 3 stopped */
    MovieAudioHeader header;   /* +0x04 */
    int32_t headerFill;        /* +0x2C header bytes received */
    uint8_t *ring;             /* +0x30 */
    int32_t write;             /* +0x34 where the next PCM goes, an offset into the ring */
    int32_t fill;              /* +0x38 PCM bytes waiting to be sent; they end at write */
    int32_t size;              /* +0x3C the ring's size */
    int32_t total;             /* +0x40 PCM bytes received */
    uint32_t iopBuffer;        /* +0x44 the IOP buffer (an IOP address) */
    int32_t iopSize;           /* +0x48 */
    int32_t iopWrite;          /* +0x4C where the next bytes go in it */
    int32_t resumeAt;          /* +0x50 where the driver had got to when stopped, from the buffer's start */
    int32_t sent;              /* +0x54 bytes sent to the IOP while it first filled */
    uint32_t iopSilence;       /* +0x58 0x800 bytes of silence on the IOP heap, played while stopped */
};

/* The movie file (0x34 bytes, at 0x717C40): streamed from the disc, or read as an ordinary file (a host path). */
struct MovieFile {
    int32_t fromDisc;          /* +0x00 1 streamed from the disc, 0 an ordinary file */
    int32_t size;              /* +0x04 bytes */
    uint32_t sector;           /* +0x08 the disc's file record (sceCdSearchFile fills +0x08..+0x27): its first sector */
    uint32_t discSize;         /* +0x0C its size */
    char discName[0x10];       /* +0x10 */
    uint8_t discDate[8];       /* +0x20 */
    uint32_t unk_28;
    uint32_t streamBuffer;     /* +0x2C the disc stream's buffer in IOP memory */
    int32_t fd;                /* +0x30 the ordinary file's descriptor */
};

/* What the MPEG library passes a stream callback (0x20 bytes): one packet of the demuxed stream, still in the read ring. */
struct MovieStreamData {
    int32_t type;              /* +0x00 */
    int32_t unk_04;
    uint32_t data;             /* +0x08 where the packet starts in the read ring */
    int32_t length;            /* +0x0C */
    int64_t pts;               /* +0x10 */
    int64_t dts;               /* +0x18 */
};

/* What the MPEG library passes its time stamp callback (0x18 bytes): the callback fills in the stamps of the data the decoder reads. */
struct MovieStampRequest {
    int32_t type;              /* +0x00 */
    int32_t unk_04;
    int64_t pts;               /* +0x08 */
    int64_t dts;               /* +0x10 */
};

/* What the MPEG library passes its error callback (8 bytes). */
struct MovieErrorData {
    int32_t type;              /* +0x00 */
    char *message;             /* +0x04 */
};

/* One subtitle of MISSION1.BIN (8 bytes): the table of them starts the file, the texts follow. */
struct MovieSubtitle {
    int32_t second;            /* +0x00 shown from this second of the movie (30 pictures a second) */
    int32_t text;              /* +0x04 where its text starts, bytes from the table's start */
};
