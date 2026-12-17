#pragma once
// Helpers for iPodManagerGuiReview --stress: message pumping with paint accounting, window
// surface captures for stale-pixel detection, timing statistics and process resource
// samples. Development only.

#include "core.h"

#include <windows.h>
#include <dwmapi.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstring>
#include <cstdint>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace ipod::gui_stress {

// Paint work dispatched through pump(): every WM_PAINT in this thread, by window class.
struct Paints {
    unsigned count = 0;
    double ms = 0;
    std::map<std::wstring, unsigned> by_class;
};
inline Paints paints;
inline bool quit = false;

inline double now_ms() {
    static const auto start = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// Dispatches queued messages until none is left, timing WM_PAINT.
inline unsigned pump() {
    MSG m;
    unsigned dispatched = 0;
    for (int guard = 0; guard < 100000 && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); ++guard) {
        if (m.message == WM_QUIT) { quit = true; PostQuitMessage(int(m.wParam)); return dispatched; }
        ++dispatched;
        if (m.message == WM_PAINT) {
            wchar_t name[64]{};
            GetClassNameW(m.hwnd, name, 64);
            const auto t = now_ms();
            DispatchMessageW(&m);
            paints.ms += now_ms() - t;
            ++paints.count;
            ++paints.by_class[name];
        } else {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    return dispatched;
}

// Processes everything the last operation caused, including the deferred paints.
inline void settle() {
    for (int i = 0; i < 50 && pump(); ++i) {}
}

// Waits while handling messages, for idle observation.
inline void idle(double ms) {
    const auto end = now_ms() + ms;
    while (!quit && now_ms() < end) {
        MsgWaitForMultipleObjects(0, nullptr, FALSE, DWORD(std::max(1.0, end - now_ms())), QS_ALLINPUT);
        pump();
    }
}

struct Frame {
    int width = 0, height = 0;
    bool surface = false;
    std::vector<std::uint32_t> pixels;
};

// Read the window's own composition surface (PrintWindow with PW_RENDERFULLCONTENT): its
// pixels as last painted, without asking it to paint and without other windows, tooltips
// or the pointer on top. surface_capture() checks that this is really what it returns;
// when it is not, the screen is read instead.
inline bool from_surface = false;

inline Frame grab_once(HWND window) {
    DwmFlush();
    RECT client{};
    GetClientRect(window, &client);
    POINT origin{0, 0};
    ClientToScreen(window, &origin);
    Frame f;
    f.width = client.right;
    f.height = client.bottom;
    if (f.width <= 0 || f.height <= 0) return f;
    const auto screen = GetDC(nullptr);
    const auto dc = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), f.width, -f.height, 1, 32, BI_RGB};
    void* bits = nullptr;
    const auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const auto old = SelectObject(dc, bitmap);
    f.surface = from_surface && PrintWindow(window, dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
    const bool captured = f.surface || BitBlt(dc, 0, 0, f.width, f.height, screen, origin.x, origin.y, SRCCOPY);
    GdiFlush();
    if (captured)
        f.pixels.assign(static_cast<std::uint32_t*>(bits), static_cast<std::uint32_t*>(bits) + std::size_t(f.width) * f.height);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    if (!captured) throw std::runtime_error("Could not capture the stress test frame");
    for (auto& p : f.pixels) p &= 0xffffff;
    return f;
}

// Pixels whose colour differs by more than a rounding step in some channel. Text drawn
// through a different buffer path can differ by one unit per channel, which nobody can see.
inline bool distinct(std::uint32_t p, std::uint32_t q) {
    for (int shift = 0; shift < 24; shift += 8) {
        const int d = int((p >> shift) & 0xff) - int((q >> shift) & 0xff);
        if (d > 4 || d < -4) return true;
    }
    return false;
}

// Number of differing pixels outside the excluded rectangles, with their bounding box.
inline std::size_t differ(const Frame& a, const Frame& b, RECT& box, const std::vector<RECT>& excluded = {}) {
    box = {INT_MAX, INT_MAX, INT_MIN, INT_MIN};
    if (a.width != b.width || a.height != b.height) { box = {0, 0, a.width, a.height}; return std::size_t(-1); }
    std::size_t n = 0;
    for (int y = 0; y < a.height; ++y) {
        for (int x = 0; x < a.width; ++x) {
            const auto i = std::size_t(y) * a.width + x;
            if (!distinct(a.pixels[i], b.pixels[i])) continue;
            const POINT p{x, y};
            if (std::any_of(excluded.begin(), excluded.end(), [&](const RECT& r) { return PtInRect(&r, p); })) continue;
            ++n;
            box.left = std::min<LONG>(box.left, x);
            box.top = std::min<LONG>(box.top, y);
            box.right = std::max<LONG>(box.right, x + 1);
            box.bottom = std::max<LONG>(box.bottom, y + 1);
        }
    }
    return n;
}

// Waits until two consecutive frames match, so window animations (a dialog fading out, a
// restore transition) have finished. Leftover pixels from missing paints do not change.
inline Frame grab(HWND window) {
    auto previous = grab_once(window);
    for (int i = 0; i < 60; ++i) {
        idle(25);
        auto next = grab_once(window);
        if (next.width == previous.width && next.height == previous.height && next.pixels == previous.pixels) return next;
        previous = std::move(next);
    }
    return previous;
}

// Paints a marker straight into a child, bypassing invalidation, and looks for it in a
// surface capture. Repainting into a WM_PRINT DC would not show it.
inline bool surface_capture(HWND window, HWND child) {
    from_surface = true;
    RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    const auto dc = GetDC(child);
    const RECT mark{2, 2, 14, 14};
    const auto brush = CreateSolidBrush(RGB(255, 0, 255));
    FillRect(dc, &mark, brush);
    DeleteObject(brush);
    ReleaseDC(child, dc);
    GdiFlush();
    POINT at{8, 8};
    MapWindowPoints(child, window, &at, 1);
    const auto f = grab_once(window);
    const bool seen = f.surface && at.x >= 0 && at.y >= 0 && at.x < f.width && at.y < f.height &&
                      f.pixels[std::size_t(at.y) * f.width + at.x] == 0xff00ff;
    RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    from_surface = seen;
    return seen;
}

inline void save(const Frame& f, const fs::path& file) {
    BITMAPFILEHEADER head{};
    BITMAPINFOHEADER info{sizeof(info), f.width, -f.height, 1, 32, BI_RGB};
    const auto bytes = DWORD(f.pixels.size() * 4);
    head.bfType = 0x4d42;
    head.bfOffBits = sizeof(head) + sizeof(info);
    head.bfSize = head.bfOffBits + bytes;
    std::vector<std::uint8_t> out(head.bfSize);
    std::memcpy(out.data(), &head, sizeof(head));
    std::memcpy(out.data() + sizeof(head), &info, sizeof(info));
    std::memcpy(out.data() + head.bfOffBits, f.pixels.data(), bytes);
    write_atomic(file, out);
}

struct Resources {
    DWORD gdi = 0, user = 0, handles = 0, threads = 0;
    double private_mb = 0, working_mb = 0, cpu_ms = 0;
};

inline Resources sample() {
    Resources r;
    const auto self = GetCurrentProcess();
    r.gdi = GetGuiResources(self, GR_GDIOBJECTS);
    r.user = GetGuiResources(self, GR_USEROBJECTS);
    GetProcessHandleCount(self, &r.handles);
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    r.private_mb = memory.PrivateUsage / 1048576.0;
    r.working_mb = memory.WorkingSetSize / 1048576.0;
    FILETIME created, exited, kernel, user;
    GetProcessTimes(self, &created, &exited, &kernel, &user);
    const auto ticks = [](const FILETIME& t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    r.cpu_ms = (ticks(kernel) + ticks(user)) / 10000.0;
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{sizeof(entry)};
    for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry))
        if (entry.th32OwnerProcessID == GetCurrentProcessId()) ++r.threads;
    CloseHandle(snapshot);
    return r;
}

inline std::string describe(const Resources& r) {
    std::ostringstream s;
    s.setf(std::ios::fixed);
    s.precision(1);
    s << "GDI " << r.gdi << ", USER " << r.user << ", handles " << r.handles << ", threads " << r.threads
      << ", private " << r.private_mb << " MB, working set " << r.working_mb << " MB, CPU " << r.cpu_ms << " ms";
    return s.str();
}

// Per-operation latency from the operation's start until everything it caused, including
// paints, has been processed.
struct Timings {
    std::map<std::string, std::vector<double>> ms;
    void add(const std::string& kind, double value) { ms[kind].push_back(value); }
    std::string report() const {
        std::ostringstream s;
        s.setf(std::ios::fixed);
        s.precision(1);
        for (const auto& entry : ms) {
            const auto& kind = entry.first;
            auto values = entry.second;
            std::sort(values.begin(), values.end());
            const auto at = [&](double q) { return values[std::min(values.size() - 1, std::size_t(q * (values.size() - 1) + 0.5))]; };
            s << "  " << kind << ": n=" << values.size() << "  median " << at(0.5) << " ms  p95 " << at(0.95)
              << " ms  max " << values.back() << " ms\n";
        }
        return s.str();
    }
};

}  // namespace ipod::gui_stress
