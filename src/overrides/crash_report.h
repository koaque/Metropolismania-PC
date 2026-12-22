#pragma once

// What a crash leaves behind for a bug report (Windows): logs/crash-<date-time>.txt, which says what happened, where (as places
// in our own programs, which tools/crash_lookup.py turns into function names and source lines), on what PC and with which
// settings, and a small debug dump beside it. The text goes to the log too. Nothing is sent anywhere, no folder is named in it
// and nothing of the game's data is in it. Elsewhere these do nothing.

#include <cstdint>

namespace mmpc_crash
{
    // The name of the thread that calls it, for the report (and for a debugger).
    void nameThread(const char *name);
    // A fact for the report, kept from now on (the graphics card). `key` is a string literal; the value is copied, cut to fit.
    void note(const char *key, const char *value);
    // The game's update, once each, with the state it is in.
    void gameStep(uint32_t state);
    // An exception ended the game's program (the runtime caught it and is about to close the window): reports it.
    void programError();
    // MMPC_CRASH_TEST=<place>:<kind> crashes on purpose at the 300th call of testPoint(<place>), to test the report: kind read,
    // throw, abort or stack.
    void testPoint(const char *place);
}
