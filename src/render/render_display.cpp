// See render_display.h.

#include "render_display.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace mm::render
{
    struct DisplaySync::Count
    {
        std::atomic<bool> done{false};
        std::atomic<double> rate{0.0}; // refreshes a second; 0 when they could not be counted
    };

    namespace
    {
        constexpr double kSettle = 1.0; // seconds the pictures come as they should before a count
        constexpr double kCount = 1.5;  // and the count's length

#if defined(_WIN32)
        // gdi32's way to the display kernel, declared here as Microsoft documents it (d3dkmthk.h comes with the driver kit alone).
        struct OpenAdapter
        {
            HDC hdc;
            UINT adapter;
            LUID luid;
            UINT source;
        };
        struct CloseAdapter
        {
            UINT adapter;
        };
        struct WaitBlank
        {
            UINT adapter, device, source;
        };

        // The refreshes a second of the display `name` over kCount seconds.
        double countRefreshes(const std::wstring &name)
        {
            const HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
            if (gdi == nullptr)
                return 0.0;
            const auto open = reinterpret_cast<LONG(WINAPI *)(OpenAdapter *)>(reinterpret_cast<void *>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc")));
            const auto close = reinterpret_cast<LONG(WINAPI *)(const CloseAdapter *)>(reinterpret_cast<void *>(GetProcAddress(gdi, "D3DKMTCloseAdapter")));
            const auto wait = reinterpret_cast<LONG(WINAPI *)(const WaitBlank *)>(reinterpret_cast<void *>(GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent")));
            if (open == nullptr || close == nullptr || wait == nullptr)
                return 0.0;
            OpenAdapter opened{};
            opened.hdc = CreateDCW(nullptr, name.c_str(), nullptr, nullptr);
            if (opened.hdc == nullptr)
                return 0.0;
            const bool there = open(&opened) == 0;
            DeleteDC(opened.hdc);
            if (!there)
                return 0.0;
            const WaitBlank blank{opened.adapter, 0, opened.source};
            using Clock = std::chrono::steady_clock;
            const auto seconds = [](Clock::duration d) { return std::chrono::duration<double>(d).count(); };
            double rate = 0.0;
            if (wait(&blank) == 0)
            {
                const auto first = Clock::now();
                auto last = first;
                uint32_t refreshes = 0;
                while (seconds(last - first) < kCount && wait(&blank) == 0)
                {
                    const auto now = Clock::now();
                    // while the game loads, a display that follows it at times reports a refresh twice, under a millisecond apart
                    if (seconds(now - last) > 0.001)
                        ++refreshes;
                    last = now;
                }
                if (const double whole = seconds(last - first); whole >= kCount)
                    rate = refreshes / whole;
            }
            const CloseAdapter closed{opened.adapter};
            close(&closed);
            return rate;
        }
#endif

        SDL_Window *gameWindow()
        {
            int count = 0;
            SDL_Window **const windows = SDL_GetWindows(&count);
            SDL_Window *const window = windows != nullptr && count > 0 ? windows[0] : nullptr;
            SDL_free(windows);
            return window;
        }
    }

    void DisplaySync::step(double hz, double rate, double now)
    {
#if defined(_WIN32)
        SDL_Window *const window = gameWindow();
        if (window == nullptr)
            return;
        const SDL_WindowFlags flags = SDL_GetWindowFlags(window);
        const uint64_t key = static_cast<uint64_t>(SDL_GetDisplayForWindow(window)) << 1 | ((flags & SDL_WINDOW_FULLSCREEN) != 0 ? 1u : 0u);
        if (key != m_window || hz != m_hz)
        {
            m_window = key, m_hz = hz;
            m_state = State::Unknown;
            m_count = nullptr;
            m_since = now;
        }
        if (rate != m_rate)
            m_rate = rate, m_since = now;
        if (m_state != State::Unknown || rate <= 0.0 || rate >= hz)
            return;
        // behind other windows Windows composes what it shows, whatever the display can do
        if ((flags & SDL_WINDOW_INPUT_FOCUS) == 0)
        {
            m_count = nullptr;
            m_since = now;
            return;
        }
        if (m_count == nullptr)
        {
            if (now - m_since < kSettle)
                return;
            const auto handle = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
            MONITORINFOEXW monitor{};
            monitor.cbSize = sizeof(monitor);
            if (handle == nullptr || !GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor))
                return;
            m_count = std::make_shared<Count>();
            m_countFrom = now, m_presents = 0;
            std::thread([count = m_count, name = std::wstring(monitor.szDevice)] {
                count->rate.store(countRefreshes(name), std::memory_order_relaxed);
                count->done.store(true, std::memory_order_release);
            }).detach();
            return;
        }
        ++m_presents;
        if (!m_count->done.load(std::memory_order_acquire))
            return;
        const double refreshes = m_count->rate.load(std::memory_order_relaxed), presents = m_presents / (now - m_countFrom);
        m_count = nullptr;
        m_since = now;
        // Fewer pictures than asked (a busy view) tell the two apart as well, but not many fewer (the game was loading): a display
        // that follows shows a picture again when the next is long in coming. Those are counted again, and so is a count that is
        // near neither the pictures nor the display's own rate.
        const double apart = hz - presents, off = 0.3 * apart;
        static const bool s_log = std::getenv("MMPC_FRAME_PACING") != nullptr;
        if (s_log)
            std::cerr << "[pacing] display count: " << refreshes << " refreshes, " << presents << " pictures a second" << std::endl;
        if (refreshes == 0.0 || presents < 0.75 * hz || apart < 0.5 * (hz - rate))
            return;
        const bool follows = std::fabs(refreshes - presents) < off, own = std::fabs(refreshes - hz) < off;
        if (follows == own)
            return;
        m_state = follows ? State::Follows : State::Own;
        std::cerr << "[render] frame rate: " << presents << " pictures a second, the display refreshes " << refreshes << " times: "
                  << (m_state == State::Follows ? "it follows them (adaptive sync)" : "it keeps its own rhythm") << std::endl;
#else
        (void)hz, (void)rate, (void)now;
#endif
    }
}
