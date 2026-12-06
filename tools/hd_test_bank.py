"""Writes a test bank for the paths of the Sony synthesizer (MODHSYN) that the game's own banks never take: every velocity curve
(the sample sets' one-argument curves, the samples' two-argument curves), every LFO wave, the key follow of the envelope, and noise
(a sample without a waveform). Used with tools/sq_test_song.py and tools/iop_probe.py --voices.

usage: python tools/hd_test_bank.py [SOURCE.HD] [OUT.HD]
       (defaults: original/DATA/SOUND/HD/HEAVY.HD, original/DATA/SOUND/HD/MMTEST.HD)

The output is the source bank with those bytes changed (the layout MODHSYN reads, src/port/iop/modhsyn.cpp: sceHSyn_Load,
forEachSample, SetupVoice, SetupEnvelope, KeyOnVoice, EnvelopeAdsr1/2); it plays with the source's sample data (HEAVY.BD). It is
derived from the user's disc file: it stays in original/ (git-ignored) and is deleted after the test.
"""
import struct
import sys


def entries(b, base):
    count = struct.unpack_from("<I", b, base + 0xC)[0]
    out = []
    for i in range(count + 1):
        off = struct.unpack_from("<I", b, base + 0x10 + i * 4)[0]
        if off != 0xFFFFFFFF:
            out.append(base + off)
    return out


def build(source):
    b = bytearray(source)
    u32 = lambda o: struct.unpack_from("<I", b, o)[0]
    header = 0x10
    programs, sets, samples = u32(0x24), u32(header + 0x18), u32(header + 0x1C)
    for i, s in enumerate(entries(b, sets)):
        b[s] = i % 6  # one-argument curves 0 to 5 (6 to 10 repeat them)
    for i, s in enumerate(entries(b, samples)):
        b[s + 7] = i % 11  # two-argument curves 0 to 10 (velocity modulation of the pitch)
        b[s + 10] = (i + 5) % 11  # (of the pan)
        b[s + 0x28] = (b[s + 0x28] & ~0x77 & 0xFF) | 0x11  # both LFOs on
        for at, value in ((0x16, 4), (0x18, -3), (0x1E, 2), (0x1A, 5), (0x1C, -2)):
            struct.pack_into("<b", b, s + at, value)  # key follow of the envelope's fields
        if i % 7 == 3:
            struct.pack_into("<H", b, s, 0xFFFF)  # no waveform: noise
    for i, p in enumerate(entries(b, programs)):
        b[p + 0xE] = 1 + i % 6  # pitch LFO wave 1 to 6
        b[p + 0xF] = 1 + (i + 3) % 6  # amplitude LFO wave
    return bytes(b)


def main():
    source = sys.argv[1] if len(sys.argv) > 1 else "original/DATA/SOUND/HD/HEAVY.HD"
    target = sys.argv[2] if len(sys.argv) > 2 else "original/DATA/SOUND/HD/MMTEST.HD"
    data = build(open(source, "rb").read())
    open(target, "wb").write(data)
    print("wrote %s (%d bytes)" % (target, len(data)))


if __name__ == "__main__":
    main()
