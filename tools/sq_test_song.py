"""Writes a test sequence for the paths of the Sony sequencer and synthesizer (MODMIDI, MODHSYN) that the game's own songs never take:
loop points (NRPN 99 with data entry 6 and 38), system exclusive blocks, portamento, reverb set by registered and non-registered
parameters, all sound off, and 48 notes at once (to run the SPU2 out of voices). Used with tools/iop_probe.py --voices.

usage: python tools/sq_test_song.py [SOURCE.SQ] [OUT.SQ]
       (defaults: original/DATA/SOUND/SQ/HEAVY.SQ, original/DATA/SOUND/SQ/MMTEST.SQ)

The output is the source file with a new song 0 appended (the source's chunks kept, its song table pointed at the new events), so it
plays with the source's bank (HEAVY.HD/BD). It is derived from the user's disc file: it stays in original/ (git-ignored) and is
deleted after the test. The event layout is the one MODMIDI reads (src/port/iop/modmidi.cpp, PlayEvents): a delta time before every
event, note off with one data byte, 0xF0 followed by a byte the sequencer skips, then the length and the bytes.
"""
import struct
import sys


def varlen(value):
    out = [value & 0x7F]
    value >>= 7
    while value:
        out.insert(0, 0x80 | (value & 0x7F))
        value >>= 7
    return bytes(out)


class Song:
    def __init__(self):
        self.data = bytearray(varlen(0))  # the delta time before the first event

    def event(self, delta_after, *data):
        self.data += bytes(data) + varlen(delta_after)

    def control(self, channel, number, value, delta=0):
        self.event(delta, 0xB0 | channel, number, value)

    def note_on(self, channel, note, velocity=100, delta=0):
        self.event(delta, 0x90 | channel, note, velocity)

    def note_off(self, channel, note, delta=0):
        self.event(delta, 0x80 | channel, note)


def song_events():
    s = Song()
    s.event(0, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20)  # tempo: 500,000 microseconds a quarter note
    programs = [0x22, 0x43, 0x12, 0x19, 0x1E, 0x1D, 0x22, 0x43]  # programs the source song uses
    for channel, program in enumerate(programs):
        s.event(0, 0xC0 | channel, program)
        s.control(channel, 0x07, 100)
    # portamento on channel 6: time, the note to glide from, on; two notes that glide
    s.control(6, 0x05, 0x10)
    s.control(6, 0x54, 60)
    s.control(6, 0x41, 0x7F)
    s.note_on(6, 64, delta=240)
    s.note_off(6, 64)
    s.note_on(6, 71, delta=240)
    s.note_off(6, 71)
    s.control(6, 0x41, 0)
    # reverb by registered parameter (99 = 2): core 0 mode 3; core 1 value 10 (out of range)
    for number, value in ((0x00, 3), (0x10, 10)):
        s.control(7, 0x63, 2)
        s.control(7, 0x62, number)
        s.control(7, 0x06, value)
    # by non-registered parameter (99 = 3): depth up and down, delay, feedback, and a number outside the range
    for number, value in ((0x00, 0x40), (0x11, 0x30), (0x02, 0x20), (0x13, 0x20), (0x20, 0x01)):
        s.control(7, 0x63, 3)
        s.control(7, 0x62, number)
        s.control(7, 0x06, value)
    # a system exclusive block (to the exclusive output ports) and a continued one
    s.event(0, 0xF0, 0x00, 0x05, 0x41, 0x10, 0x42, 0x12, 0xF7)
    s.event(0, 0xF7, 0x03, 0x01, 0x02, 0xF7)
    # loop point 5: 48 notes at once (8 a channel on 6 channels, sustained), released, twice more
    s.control(0, 0x63, 0)
    s.control(0, 0x06, 5)
    for channel in range(6):
        s.control(channel, 0x40, 0x7F)
    notes = [(channel, 40 + channel * 4 + i * 3) for channel in range(6) for i in range(8)]
    for n, (channel, note) in enumerate(notes):
        s.note_on(channel, note, 110, delta=480 if n == len(notes) - 1 else 0)  # the last one: the time the notes hold
    for channel, note in notes:
        s.note_off(channel, note)
    for channel in range(6):
        s.control(channel, 0x40, 0, delta=240 if channel == 5 else 0)
    s.control(0, 0x63, 1)
    s.control(0, 0x26, 2)
    # a second loop (id 6), once
    s.control(0, 0x63, 0)
    s.control(0, 0x06, 6)
    s.note_on(0, 60, delta=120)
    s.note_off(0, 60)
    s.control(0, 0x63, 1)
    s.control(0, 0x26, 1)
    # a loop end with no start
    s.control(0, 0x63, 1)
    s.control(0, 0x06, 9)
    s.control(0, 0x26, 1)
    # all sound off while notes play
    for i in range(6):
        s.note_on(1, 50 + i * 5)
    s.control(1, 0x78, 0, delta=240)
    s.event(0, 0xFF, 0x2F, 0x00)
    return bytes(s.data)


def build(source):
    b = bytearray(source)
    u32 = lambda o: struct.unpack_from("<I", b, o)[0]
    header = u32(8)
    midi = u32(header + 0x14)
    old = midi + u32(midi + 0x10)
    division = struct.unpack_from("<H", b, old + 4)[0]
    while len(b) % 4:
        b.append(0)
    block = len(b)
    b += struct.pack("<IH", 6, division) + song_events()
    struct.pack_into("<I", b, midi + 0x10, block - midi)
    return bytes(b)


def main():
    source = sys.argv[1] if len(sys.argv) > 1 else "original/DATA/SOUND/SQ/HEAVY.SQ"
    target = sys.argv[2] if len(sys.argv) > 2 else "original/DATA/SOUND/SQ/MMTEST.SQ"
    data = build(open(source, "rb").read())
    open(target, "wb").write(data)
    print("wrote %s (%d bytes)" % (target, len(data)))


if __name__ == "__main__":
    main()
