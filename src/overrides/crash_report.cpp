// The crash report. See crash_report.h.
//
// A thread made at the start waits for a crash: the thread that crashed only hands over its state and waits, since its stack may
// be used up (or be a small one, the game's threads being fibers) and its locks held. The report is written in steps, the most
// telling first and without the heap, and the crashed thread waits 20 seconds at most, so a report that gets stuck still
// leaves what it had written.

#include "crash_report.h"

#if defined(_WIN32) && defined(_M_X64)

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#include <psapi.h>

#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <intrin.h>

#if __has_include("mmpc_build.h")
#include "mmpc_build.h" // MMPC_BUILD_COMMIT, written by tools/pipeline.py stage
#endif
#ifndef MMPC_BUILD_COMMIT
#define MMPC_BUILD_COMMIT "unknown"
#endif

namespace mmpc_crash
{
    namespace
    {
        constexpr DWORD kCppException = 0xE06D7363u; // a C++ exception nothing caught
        constexpr DWORD kAborted = 0xE0000001u;      // our own codes, for what is not an exception
        constexpr DWORD kBadArgument = 0xE0000002u;
        constexpr DWORD kPureCall = 0xE0000003u;

        using MiniDump = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                        PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
        using SetDescription = HRESULT(WINAPI *)(HANDLE, PCWSTR);
        using GetDescription = HRESULT(WINAPI *)(HANDLE, PWSTR *);

        struct Note
        {
            const char *key;
            char value[160];
        };

        HANDLE g_wake = nullptr, g_done = nullptr;
        DWORD g_reporterId = 0;
        volatile LONG g_taken = 0;
        LPTOP_LEVEL_EXCEPTION_FILTER g_before = nullptr;
        ULONGLONG g_started = 0;

        // the crash handed over
        EXCEPTION_POINTERS *g_info = nullptr;
        DWORD g_thread = 0;

        wchar_t g_folder[MAX_PATH] = {}; // where the files go; empty: the log alone
        wchar_t g_textPath[MAX_PATH + 40] = {};
        Note g_notes[12] = {};
        std::atomic<int> g_noteCount{0};
        std::atomic<uint32_t> g_gameState{0}, g_gameSteps{0};
        char g_system[320] = {}; // Windows, processor, memory: worked out at the start

        // The last C++ exception of each thread, noted as it was thrown: when one nothing caught ends the program, what arrives is
        // often only the abort that follows.
        struct Thrown
        {
            std::atomic<DWORD> thread{0};
            ULONGLONG when = 0;
            char type[128] = {}, words[256] = {};
            void *calls[32] = {}; // where, for a std::exception (the stack is gone by the time one is reported)
            USHORT callCount = 0;
        };
        Thrown g_thrown[16];

        // What the compiler lays down for a throw (x64: places from the start of the program that threw).
        struct ThrowInfo
        {
            uint32_t attributes;
            int32_t unwind, forward, types;
        };
        struct CatchableTypes
        {
            int32_t count, types[1];
        };
        struct CatchableType
        {
            uint32_t properties;
            int32_t type, thisAt, vbtableAt, inVbtable, size, copy;
        };
        struct TypeDescriptor
        {
            const void *table;
            void *spare;
            char name[1]; // ".?AVbad_alloc@std@@"
        };

        // ".?AVbad_alloc@std@@" as "std::bad_alloc"; a template's name as it is.
        void plainName(const char *name, char *out, size_t size)
        {
            const char *start = name, *end = name + std::strlen(name);
            if (std::strncmp(name, ".?A", 3) != 0 || end - name < 7 || std::strchr(name + 4, '?') != nullptr)
            {
                std::snprintf(out, size, "%s", name);
                return;
            }
            start += 4;
            end -= 2; // "@@"
            size_t used = 0;
            while (end > start && used + 1 < size) // its parts are listed from the inside out
            {
                const char *part = end;
                while (part > start && part[-1] != '@')
                    --part;
                const int made = std::snprintf(out + used, size - used, "%s%.*s", used != 0 ? "::" : "", static_cast<int>(end - part), part);
                used += made > 0 ? static_cast<size_t>(made) : 0;
                end = part > start ? part - 1 : start;
            }
        }

        LONG CALLBACK onThrow(EXCEPTION_POINTERS *info)
        {
            const EXCEPTION_RECORD &record = *info->ExceptionRecord;
            if (record.ExceptionCode != kCppException || record.NumberParameters < 4 || record.ExceptionInformation[2] == 0)
                return EXCEPTION_CONTINUE_SEARCH;
            const DWORD self = GetCurrentThreadId();
            Thrown *slot = nullptr;
            for (Thrown &t : g_thrown)
            {
                DWORD nobody = 0;
                if (t.thread.load(std::memory_order_relaxed) == self || t.thread.compare_exchange_strong(nobody, self, std::memory_order_relaxed))
                {
                    slot = &t;
                    break;
                }
            }
            if (slot == nullptr)
                return EXCEPTION_CONTINUE_SEARCH;
            __try
            {
                const auto base = static_cast<uint64_t>(record.ExceptionInformation[3]);
                const auto *thrown = reinterpret_cast<const ThrowInfo *>(record.ExceptionInformation[2]);
                const auto *types = reinterpret_cast<const CatchableTypes *>(base + thrown->types);
                char type[sizeof(slot->type)] = {}, words[sizeof(slot->words)] = {};
                bool standard = false; // a std::exception
                for (int32_t i = 0; i < types->count; ++i) // its own type first, then its bases
                {
                    const auto *one = reinterpret_cast<const CatchableType *>(base + types->types[i]);
                    const char *name = reinterpret_cast<const TypeDescriptor *>(base + one->type)->name;
                    if (i == 0)
                        plainName(name, type, sizeof(type));
                    if (std::strcmp(name, ".?AVexception@std@@") != 0 || one->vbtableAt != -1)
                        continue;
                    standard = true;
                    std::snprintf(words, sizeof(words), "%s",
                                  reinterpret_cast<const std::exception *>(record.ExceptionInformation[1] + one->thisAt)->what());
                }
                if (std::strcmp(type, "EeDispatcherTransfer") == 0)
                    return EXCEPTION_CONTINUE_SEARCH; // how the scheduler changes threads, many times a second
                // the same one thrown on (std::rethrow_exception, as a fiber's goes on in its thread): its first throw stays
                const ULONGLONG now = GetTickCount64();
                if (standard && slot->callCount != 0 && now - slot->when < 1000u && std::strcmp(type, slot->type) == 0 &&
                    std::strcmp(words, slot->words) == 0)
                    return EXCEPTION_CONTINUE_SEARCH;
                slot->when = now;
                std::memcpy(slot->type, type, sizeof(type));
                std::memcpy(slot->words, words, sizeof(words));
                slot->callCount = standard ? RtlCaptureStackBackTrace(0, 32, slot->calls, nullptr) : static_cast<USHORT>(0);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            return EXCEPTION_CONTINUE_SEARCH;
        }

        // ---- the text ----

        HANDLE g_file = INVALID_HANDLE_VALUE;

        void put(const char *format, ...)
        {
            static char line[2048];
            va_list arguments;
            va_start(arguments, format);
            const int made = std::vsnprintf(line, sizeof(line), format, arguments);
            va_end(arguments);
            if (made <= 0)
                return;
            const DWORD length = static_cast<DWORD>(made) < sizeof(line) ? static_cast<DWORD>(made) : static_cast<DWORD>(sizeof(line) - 1);
            DWORD written = 0;
            if (g_file != INVALID_HANDLE_VALUE)
                WriteFile(g_file, line, length, &written, nullptr);
            if (const HANDLE log = GetStdHandle(STD_ERROR_HANDLE); log != nullptr && log != INVALID_HANDLE_VALUE)
                WriteFile(log, line, length, &written, nullptr);
        }

        // An address as a place in the file it was loaded from, "ps2EntryRunner.exe+0x1234". Not through the loader, whose lock
        // the crashed thread may hold; the file's name only, since its folder names the player's.
        void place(ULONG64 address, char *out, size_t size)
        {
            MEMORY_BASIC_INFORMATION region{};
            wchar_t path[MAX_PATH] = {};
            if (VirtualQuery(reinterpret_cast<const void *>(address), &region, sizeof(region)) != 0 && region.Type == MEM_IMAGE &&
                GetMappedFileNameW(GetCurrentProcess(), region.AllocationBase, path, MAX_PATH) != 0)
            {
                const wchar_t *name = std::wcsrchr(path, L'\\');
                std::snprintf(out, size, "%ls+0x%llx", name != nullptr ? name + 1 : path,
                              static_cast<unsigned long long>(address - reinterpret_cast<ULONG64>(region.AllocationBase)));
            }
            else
                std::snprintf(out, size, "0x%llx", static_cast<unsigned long long>(address));
        }

        const char *describe(DWORD code)
        {
            switch (code)
            {
            case EXCEPTION_ACCESS_VIOLATION: return "access violation";
            case EXCEPTION_IN_PAGE_ERROR: return "a file or memory page could not be read";
            case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
            case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction (a processor without AVX2?)";
            case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
            case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer division by zero";
            case EXCEPTION_INT_OVERFLOW: return "integer overflow";
            case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned access";
            case EXCEPTION_BREAKPOINT: return "breakpoint";
            case kCppException: return "a C++ exception nothing caught";
            case kAborted: return "the program stopped itself (abort)";
            case kBadArgument: return "a library function was given a bad argument";
            case kPureCall: return "a call of a function that is not there (pure virtual)";
            default: return "exception";
            }
        }

        // The crashed thread's calls, newest first, from the unwind data in the programs. Its memory holds still: it waits. A
        // broken stack ends the walk (the read faults).
        int walk(const CONTEXT &from, ULONG64 *out, int most)
        {
            static CONTEXT context;
            context = from;
            int count = 0;
            __try
            {
                while (count < most && context.Rip != 0)
                {
                    out[count++] = context.Rip;
                    ULONG64 base = 0;
                    const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
                    const ULONG64 before = context.Rsp;
                    if (function == nullptr) // a leaf function: its return address is on top
                    {
                        context.Rip = *reinterpret_cast<const ULONG64 *>(context.Rsp);
                        context.Rsp += 8;
                    }
                    else
                    {
                        void *handlerData = nullptr;
                        ULONG64 frame = 0;
                        RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handlerData, &frame, nullptr);
                    }
                    if (context.Rsp <= before)
                        break;
                }
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            return count;
        }

        // The switches the settings file and the environment set, by name; a value that names a folder is left out.
        void putSettings()
        {
            wchar_t *all = GetEnvironmentStringsW();
            if (all == nullptr)
                return;
            put("Settings:\r\n");
            for (const wchar_t *entry = all; *entry != L'\0'; entry += std::wcslen(entry) + 1)
            {
                if (std::wcsncmp(entry, L"MMPC_", 5) != 0 && std::wcsncmp(entry, L"PS2X_", 5) != 0)
                    continue;
                const wchar_t *equals = std::wcschr(entry, L'=');
                if (equals == nullptr)
                    continue;
                if (std::wcspbrk(equals + 1, L"\\/") != nullptr)
                    put("  %.*ls=(a folder or file)\r\n", static_cast<int>(equals - entry), entry);
                else
                    put("  %ls\r\n", entry);
            }
            FreeEnvironmentStringsW(all);
        }

        void writeDump(const wchar_t *path)
        {
            const HMODULE library = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            const auto dump = library != nullptr ? reinterpret_cast<MiniDump>(GetProcAddress(library, "MiniDumpWriteDump")) : nullptr;
            if (dump == nullptr)
                return;
            const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE)
                return;
            MINIDUMP_EXCEPTION_INFORMATION exception{g_thread, g_info, FALSE};
            // the threads' stacks and registers, not the heap: the console's memory (the game's data) stays out
            const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
            const BOOL made = dump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &exception, nullptr, nullptr);
            CloseHandle(file);
            if (!made)
                DeleteFileW(path);
        }

        void writeReport()
        {
            SYSTEMTIME now;
            GetLocalTime(&now);
            wchar_t dumpPath[MAX_PATH + 40] = {};
            if (g_folder[0] != L'\0')
            {
                CreateDirectoryW(g_folder, nullptr);
                wchar_t stem[MAX_PATH + 32];
                std::swprintf(stem, sizeof(stem) / sizeof(stem[0]), L"%ls\\crash-%04d%02d%02d-%02d%02d%02d", g_folder, now.wYear, now.wMonth,
                              now.wDay, now.wHour, now.wMinute, now.wSecond);
                std::swprintf(g_textPath, sizeof(g_textPath) / sizeof(g_textPath[0]), L"%ls.txt", stem);
                std::swprintf(dumpPath, sizeof(dumpPath) / sizeof(dumpPath[0]), L"%ls.dmp", stem);
                g_file = CreateFileW(g_textPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            }
            const EXCEPTION_RECORD &record = *g_info->ExceptionRecord;
            const CONTEXT &context = *g_info->ContextRecord;
            char where[400];
            place(reinterpret_cast<ULONG64>(record.ExceptionAddress), where, sizeof(where));
            put("\r\nMetropolismania PC crash report\r\n");
            put("Build:    " MMPC_BUILD_COMMIT "\r\n");
            put("When:     %04d-%02d-%02d %02d:%02d:%02d, %llu seconds after the start\r\n", now.wYear, now.wMonth, now.wDay, now.wHour,
                now.wMinute, now.wSecond, (GetTickCount64() - g_started) / 1000u);
            put("What:     %s (0x%08lX)", describe(record.ExceptionCode), record.ExceptionCode);
            if ((record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && record.NumberParameters >= 2)
                put(", %s 0x%llx",
                    record.ExceptionInformation[0] == 0 ? "reading" : record.ExceptionInformation[0] == 1 ? "writing" : "running code at",
                    static_cast<unsigned long long>(record.ExceptionInformation[1]));
            put("\r\nWhere:    %s\r\n", where);
            for (const Thrown &t : g_thrown)
                if (t.thread.load(std::memory_order_relaxed) == g_thread && t.type[0] != '\0')
                {
                    put("Thrown:   %s \"%s\", %llu ms before\r\n", t.type, t.words, GetTickCount64() - t.when);
                    for (USHORT i = 0; i < t.callCount; ++i)
                    {
                        place(reinterpret_cast<ULONG64>(t.calls[i]), where, sizeof(where));
                        put("  %2d  %s\r\n", i, where);
                    }
                }

            static ULONG64 calls[64];
            const int count = walk(context, calls, 64);
            put("Calls:\r\n");
            for (int i = 0; i < count; ++i)
            {
                place(calls[i], where, sizeof(where));
                put("  %2d  %s\r\n", i, where);
            }
            put("Registers:\r\n  rax %016llx rbx %016llx rcx %016llx rdx %016llx\r\n  rsi %016llx rdi %016llx rbp %016llx rsp %016llx\r\n", context.Rax,
                context.Rbx, context.Rcx, context.Rdx, context.Rsi, context.Rdi, context.Rbp, context.Rsp);
            put("  r8  %016llx r9  %016llx r10 %016llx r11 %016llx\r\n  r12 %016llx r13 %016llx r14 %016llx r15 %016llx\r\n", context.R8, context.R9,
                context.R10, context.R11, context.R12, context.R13, context.R14, context.R15);

            put("Game:     state %u, update %u\r\n", g_gameState.load(std::memory_order_relaxed), g_gameSteps.load(std::memory_order_relaxed));
            for (int i = 0, n = g_noteCount.load(std::memory_order_acquire); i < n; ++i)
                put("%-9s %s\r\n", g_notes[i].key, g_notes[i].value);
            put("%s", g_system);
            PROCESS_MEMORY_COUNTERS_EX used{};
            used.cb = sizeof(used);
            MEMORYSTATUSEX memory{};
            memory.dwLength = sizeof(memory);
            if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&used), sizeof(used)) && GlobalMemoryStatusEx(&memory))
                put("Memory:   %llu MB used by the game, %llu MB of the PC's free\r\n", static_cast<unsigned long long>(used.PrivateUsage >> 20),
                    static_cast<unsigned long long>(memory.ullAvailPhys >> 20));

            // from here on calls that take locks the crashed thread might hold
            if (const HMODULE kernel = GetModuleHandleW(L"kernel32.dll"); kernel != nullptr)
                if (const auto getName = reinterpret_cast<GetDescription>(GetProcAddress(kernel, "GetThreadDescription")); getName != nullptr)
                    if (const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, g_thread); thread != nullptr)
                    {
                        PWSTR name = nullptr;
                        if (SUCCEEDED(getName(thread, &name)) && name != nullptr)
                        {
                            put("Thread:   %ls\r\n", name[0] != L'\0' ? name : L"(no name)");
                            LocalFree(name);
                        }
                        CloseHandle(thread);
                    }
            putSettings();
            if (g_file != INVALID_HANDLE_VALUE)
            {
                FlushFileBuffers(g_file);
                CloseHandle(g_file);
                g_file = INVALID_HANDLE_VALUE;
                writeDump(dumpPath);
            }
        }

        DWORD WINAPI reporter(void *)
        {
            WaitForSingleObject(g_wake, INFINITE);
            writeReport();
            SetEvent(g_done);
            return 0;
        }

        // ---- the ways a crash arrives ----

        // Hands the crash over and waits for the report. The first crash is the one reported; another one meanwhile (or the abort
        // that follows an exception) waits for it to be done.
        void report(EXCEPTION_POINTERS *info)
        {
            if (GetCurrentThreadId() == g_reporterId)
                return; // in the report itself: what it had written stays
            if (InterlockedExchange(&g_taken, 1) == 0)
            {
                g_info = info;
                g_thread = GetCurrentThreadId();
                SetEvent(g_wake);
            }
            WaitForSingleObject(g_done, 20000);
        }

        LONG WINAPI onException(EXCEPTION_POINTERS *info)
        {
            report(info);
            return g_before != nullptr ? g_before(info) : EXCEPTION_CONTINUE_SEARCH; // as without us: std::terminate, or Windows' own
        }

        void reportHere(DWORD code)
        {
            CONTEXT context;
            RtlCaptureContext(&context);
            EXCEPTION_RECORD record{};
            record.ExceptionCode = code;
            record.ExceptionAddress = reinterpret_cast<void *>(context.Rip);
            EXCEPTION_POINTERS info{&record, &context};
            report(&info);
        }

        // abort(), which std::terminate ends in too.
        void onAbort(int) { reportHere(kAborted); }

        void onBadArgument(const wchar_t *, const wchar_t *, const wchar_t *, unsigned int, uintptr_t)
        {
            reportHere(kBadArgument);
            TerminateProcess(GetCurrentProcess(), 0xC0000417u); // as the library itself would end it
        }

        void onPureCall()
        {
            reportHere(kPureCall);
            TerminateProcess(GetCurrentProcess(), 0xC0000025u);
        }

        // ---- the start ----

        void describeSystem()
        {
            struct
            {
                ULONG size, major, minor, build, platform;
                WCHAR pack[128];
            } version{};
            version.size = sizeof(version);
            using GetVersionFn = LONG(WINAPI *)(void *);
            if (const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"); ntdll != nullptr)
                if (const auto get = reinterpret_cast<GetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")); get != nullptr)
                    get(&version);
            int brand[12] = {};
            for (int i = 0; i < 3; ++i)
                __cpuid(brand + 4 * i, static_cast<int>(0x80000002u + static_cast<unsigned>(i)));
            char processor[49] = {};
            std::memcpy(processor, brand, 48);
            const char *name = processor;
            while (*name == ' ')
                ++name;
            MEMORYSTATUSEX memory{};
            memory.dwLength = sizeof(memory);
            GlobalMemoryStatusEx(&memory);
            SYSTEM_INFO system;
            GetNativeSystemInfo(&system);
            std::snprintf(g_system, sizeof(g_system), "Windows:  %lu.%lu.%lu\r\nCPU:      %s, %lu threads, %llu MB\r\n", version.major, version.minor,
                          version.build, name, system.dwNumberOfProcessors, static_cast<unsigned long long>(memory.ullTotalPhys >> 20));
        }

        // The ten newest reports stay.
        void dropOldReports()
        {
            wchar_t pattern[MAX_PATH + 16];
            std::swprintf(pattern, sizeof(pattern) / sizeof(pattern[0]), L"%ls\\crash-*.txt", g_folder);
            static wchar_t names[64][40];
            int count = 0;
            WIN32_FIND_DATAW found;
            const HANDLE search = FindFirstFileW(pattern, &found);
            if (search == INVALID_HANDLE_VALUE)
                return;
            do
            {
                // only names as writeReport makes them: crash-YYYYMMDD-HHMMSS.txt
                if (std::wcslen(found.cFileName) == 25 && count < 64)
                    std::wcscpy(names[count++], found.cFileName);
            } while (FindNextFileW(search, &found));
            FindClose(search);
            std::qsort(names, static_cast<size_t>(count), sizeof(names[0]), [](const void *a, const void *b) {
                return std::wcscmp(static_cast<const wchar_t *>(a), static_cast<const wchar_t *>(b));
            });
            for (int i = 0; i + 10 < count; ++i)
            {
                wchar_t path[MAX_PATH + 48];
                std::swprintf(path, sizeof(path) / sizeof(path[0]), L"%ls\\%ls", g_folder, names[i]);
                DeleteFileW(path);
                std::wcscpy(path + std::wcslen(path) - 3, L"dmp");
                DeleteFileW(path);
            }
        }

        bool install()
        {
            g_started = GetTickCount64();
            // MMPC_CRASH_DIR: the launcher and `pipeline.py play` name their logs folder; else a logs folder beside the program, when
            // there is one; else only the log has the report
            DWORD length = GetEnvironmentVariableW(L"MMPC_CRASH_DIR", g_folder, MAX_PATH);
            if (length == 0 || length >= MAX_PATH)
            {
                g_folder[0] = L'\0';
                length = GetModuleFileNameW(nullptr, g_folder, MAX_PATH);
                wchar_t *slash = length != 0 && length < MAX_PATH ? std::wcsrchr(g_folder, L'\\') : nullptr;
                if (slash != nullptr && slash - g_folder + 6 < MAX_PATH)
                    std::wcscpy(slash, L"\\logs");
                else
                    g_folder[0] = L'\0';
                const DWORD attributes = g_folder[0] != L'\0' ? GetFileAttributesW(g_folder) : INVALID_FILE_ATTRIBUTES;
                if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
                    g_folder[0] = L'\0';
            }
            if (g_folder[0] != L'\0')
                dropOldReports();
            describeSystem();
            g_wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            const HANDLE thread = CreateThread(nullptr, 512u << 10, reporter, nullptr, 0, &g_reporterId);
            if (g_wake == nullptr || g_done == nullptr || thread == nullptr)
                return false;
            CloseHandle(thread);
            AddVectoredExceptionHandler(0, onThrow);
            g_before = SetUnhandledExceptionFilter(onException);
            std::signal(SIGABRT, onAbort);
            _set_invalid_parameter_handler(onBadArgument);
            _set_purecall_handler(onPureCall);
            return true;
        }

        const bool g_installed = install();

        // ---- the test ----

        __declspec(noinline) uint32_t useUpStack(uint32_t depth)
        {
            if (depth == ~0u) // never: the stack is long used up
                return 0u;
            volatile char space[4096];
            space[depth % sizeof(space)] = static_cast<char>(depth);
            return useUpStack(depth + 1u) + static_cast<uint32_t>(space[(depth * 7u) % sizeof(space)]);
        }

        [[noreturn]] __declspec(noinline) void crashOnPurpose(const char *kind)
        {
            std::fprintf(stderr, "[crash] on purpose: %s (MMPC_CRASH_TEST)\n", kind);
            std::fflush(stderr);
            if (std::strcmp(kind, "throw") == 0)
                throw std::exception("a test of the crash report");
            if (std::strcmp(kind, "stack") == 0)
                std::exit(static_cast<int>(useUpStack(0)));
            if (std::strcmp(kind, "abort") != 0)
                *reinterpret_cast<volatile uint32_t *>(uintptr_t{0x10}) = 1u;
            std::abort();
        }
    }

    void nameThread(const char *name)
    {
        static const auto set =
            reinterpret_cast<SetDescription>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"));
        wchar_t wide[64] = {};
        for (size_t i = 0; name[i] != '\0' && i + 1 < sizeof(wide) / sizeof(wide[0]); ++i)
            wide[i] = static_cast<wchar_t>(name[i]);
        if (set != nullptr)
            set(GetCurrentThread(), wide);
    }

    void note(const char *key, const char *value)
    {
        const int at = g_noteCount.load(std::memory_order_relaxed);
        if (value == nullptr || at >= static_cast<int>(sizeof(g_notes) / sizeof(g_notes[0])))
            return;
        g_notes[at].key = key;
        std::snprintf(g_notes[at].value, sizeof(g_notes[at].value), "%s", value);
        g_noteCount.store(at + 1, std::memory_order_release);
    }

    void gameStep(uint32_t state)
    {
        g_gameState.store(state, std::memory_order_relaxed);
        g_gameSteps.fetch_add(1, std::memory_order_relaxed);
    }

    void programError() { reportHere(kCppException); }

    void testPoint(const char *place)
    {
        static const char *const wanted = std::getenv("MMPC_CRASH_TEST");
        if (wanted == nullptr)
            return;
        const size_t length = std::strlen(place);
        if (std::strncmp(wanted, place, length) != 0 || wanted[length] != ':')
            return;
        static std::atomic<int> s_calls{0};
        if (s_calls.fetch_add(1, std::memory_order_relaxed) == 300)
            crashOnPurpose(wanted + length + 1);
    }
}

#else

namespace mmpc_crash
{
    void nameThread(const char *) {}
    void note(const char *, const char *) {}
    void gameStep(uint32_t) {}
    void programError() {}
    void testPoint(const char *) {}
}

#endif
