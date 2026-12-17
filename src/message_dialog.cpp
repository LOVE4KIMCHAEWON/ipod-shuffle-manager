#include "message_dialog.h"
#include "resource.h"
#include "win32_visuals.h"

#include <uxtheme.h>
#include <algorithm>
#include <stdexcept>
#ifdef IPOD_GUI_REVIEW
#include "gui_review.h"
#endif

namespace ipod {
namespace {
namespace ui = visuals;

constexpr UINT text_format = DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX;

struct Message {
    Notice kind;
    std::wstring caption, heading, body, primary, cancel;
    HFONT heading_font = nullptr, body_font = nullptr;
    // Layout in pixels, computed in layout() and used by paint().
    int pad = 0, icon = 0, text_left = 0, heading_h = 0, body_h = 0;

    ~Message() { release(); }
    void release() {
        for (auto* font : {&heading_font, &body_font})
            if (*font) { DeleteObject(*font); *font = nullptr; }
    }

    void fonts(HWND window) {
        release();
        LOGFONTW base{};
        GetObjectW(HFONT(SendMessageW(window, WM_GETFONT, 0, 0)), sizeof(base), &base);
        auto lf = base;
        lf.lfHeight = LONG(base.lfHeight * 1.25);
        lf.lfWeight = FW_SEMIBOLD;
        heading_font = CreateFontIndirectW(&lf);
        body_font = CreateFontIndirectW(&base);
    }

    int measure(HWND window, const std::wstring& text, HFONT font, int width) const {
        if (text.empty()) return 0;
        const auto dc = GetDC(window);
        const auto old = SelectObject(dc, font);
        RECT r{0, 0, width, 0};
        DrawTextW(dc, text.c_str(), int(text.size()), &r, text_format | DT_CALCRECT);
        SelectObject(dc, old);
        ReleaseDC(window, dc);
        return r.bottom - r.top;
    }

    void layout(HWND window) {
        const auto dpi = GetDpiForWindow(window);
        const auto px = [&](int v) { return ui::scale(v, dpi); };
        RECT client{};
        GetClientRect(window, &client);
        const int width = client.right;
        pad = px(24);
        icon = px(32);
        text_left = pad + icon + px(16);
        const int text_w = width - text_left - pad;
        heading_h = measure(window, heading, heading_font, text_w);
        // Long reports stay readable without growing past most screens.
        body_h = std::min(measure(window, body, body_font, text_w), px(360));
        int bottom = px(22) + std::max(icon, heading_h + (body_h ? px(8) + body_h : 0)) + px(22);
        const auto move = [&](int id, int x, int y, int w, int h) {
            SetWindowPos(GetDlgItem(window, id), nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        };
        move(IDC_MESSAGE_PANEL, 0, 0, width, bottom);
        const auto size_of = [&](int id) {
            RECT r{};
            GetWindowRect(GetDlgItem(window, id), &r);
            return SIZE{r.right - r.left, r.bottom - r.top};
        };
        const auto ok = size_of(IDOK), no = size_of(IDCANCEL);
        int right = width - pad;
        if (!cancel.empty()) {
            move(IDCANCEL, right - no.cx, bottom, no.cx, no.cy);
            right -= no.cx + px(8);
        }
        move(IDOK, right - ok.cx, bottom, ok.cx, ok.cy);
        RECT wanted{0, 0, width, bottom + ok.cy + px(20)};
        AdjustWindowRectExForDpi(&wanted, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
                                 DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE)), dpi);
        RECT frame{};
        GetWindowRect(window, &frame);
        SetWindowPos(window, nullptr, 0, 0, frame.right - frame.left, wanted.bottom - wanted.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void open(HWND window) {
        SetWindowTextW(window, caption.c_str());
        SetDlgItemTextW(window, IDOK, primary.c_str());
        SetDlgItemTextW(window, IDCANCEL, cancel.c_str());
        ShowWindow(GetDlgItem(window, IDCANCEL), cancel.empty() ? SW_HIDE : SW_SHOW);
        // Button widths follow their labels.
        const auto dpi = GetDpiForWindow(window);
        const auto dc = GetDC(window);
        for (const int id : {IDOK, IDCANCEL}) {
            const auto button = GetDlgItem(window, id);
            const auto label = id == IDOK ? primary : cancel;
            const auto extent = ui::measure(dc, label, HFONT(SendMessageW(window, WM_GETFONT, 0, 0)));
            RECT r{};
            GetWindowRect(button, &r);
            const int w = std::max<int>(ui::scale(84, dpi), extent.cx + ui::scale(40, dpi));
            SetWindowPos(button, nullptr, 0, 0, w, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        ReleaseDC(window, dc);
        fonts(window);
        layout(window);
        ui::dialog_init(window, IDOK);
        // Destructive confirmations start on Cancel so Enter does not act by accident.
        if (!cancel.empty() && kind != Notice::info) SetFocus(GetDlgItem(window, IDCANCEL));
#ifdef IPOD_GUI_REVIEW
        if (!gui_review::pending_dialog.empty()) SetTimer(window, gui_review::capture_dialog, 350, nullptr);
#endif
    }

    void paint(const DRAWITEMSTRUCT& item) {
        const auto dpi = GetDpiForWindow(GetParent(item.hwndItem));
        const auto px = [&](int v) { return ui::scale(v, dpi); };
        RECT all = item.rcItem;
        HDC buffered = nullptr;
        const auto buffer = BeginBufferedPaint(item.hDC, &all, BPBF_TOPDOWNDIB, nullptr, &buffered);
        const auto dc = buffer ? buffered : item.hDC;
        ui::fill(dc, all, ui::paper);
        const COLORREF tint = kind == Notice::error ? RGB(196, 43, 28) : kind == Notice::warning ? ui::warning : ui::accent;
        const float cx = pad + icon / 2.f, cy = px(22) + icon / 2.f, r = icon / 2.f;
        {
            ui::Canvas canvas(dc, all);
            canvas.circle(cx, cy, r, tint);
            const float stroke = std::max(1.6f, icon / 11.f);
            if (kind == Notice::error) {
                const float d = icon * 0.17f;
                canvas.line(cx - d, cy - d, cx + d, cy + d, ui::paper, stroke);
                canvas.line(cx + d, cy - d, cx - d, cy + d, ui::paper, stroke);
            } else if (kind == Notice::warning) {
                canvas.line(cx, cy - icon * 0.22f, cx, cy + icon * 0.05f, ui::paper, stroke);
                canvas.circle(cx, cy + icon * 0.22f, stroke * 0.62f, ui::paper);
            } else {
                canvas.circle(cx, cy - icon * 0.2f, stroke * 0.62f, ui::paper);
                canvas.line(cx, cy - icon * 0.04f, cx, cy + icon * 0.24f, ui::paper, stroke);
            }
        }
        const int right = all.right - pad;
        int y = px(22) + (body_h ? 0 : std::max(0, (icon - heading_h) / 2));
        ui::text(dc, {text_left, y, right, y + heading_h}, heading, heading_font, ui::ink, text_format);
        y += heading_h + px(8);
        if (body_h) ui::text(dc, {text_left, y, right, y + body_h}, body, body_font, ui::muted, text_format | DT_END_ELLIPSIS);
        if (buffer) EndBufferedPaint(buffer, TRUE);
    }

    INT_PTR message(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
#ifdef IPOD_GUI_REVIEW
        if (msg == WM_TIMER && wp == gui_review::capture_dialog) {
            KillTimer(window, gui_review::capture_dialog);
            gui_review::capture(window, gui_review::pending_dialog.c_str());
            EndDialog(window, gui_review::dialog_result);
            return TRUE;
        }
#endif
        if (msg == WM_DRAWITEM && wp == IDC_MESSAGE_PANEL) {
            paint(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        }
        INT_PTR styled = 0;
        if (ui::dialog_message(window, msg, wp, lp, styled)) return styled;
        if (msg == WM_DPICHANGED) { PostMessageW(window, WM_APP, 0, 0); return FALSE; }
        if (msg == WM_APP) {
            fonts(window);
            layout(window);
            InvalidateRect(window, nullptr, TRUE);
            return TRUE;
        }
        if (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
            EndDialog(window, LOWORD(wp));
            return TRUE;
        }
        return FALSE;
    }
};

INT_PTR CALLBACK message_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    auto* m = msg == WM_INITDIALOG ? reinterpret_cast<Message*>(lp)
                                   : reinterpret_cast<Message*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!m) return FALSE;
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(window, GWLP_USERDATA, lp);
        m->open(window);
        // Focus was set explicitly when Cancel should start focused.
        return m->cancel.empty() || m->kind == Notice::info;
    }
    return m->message(window, msg, wp, lp);
}
}  // namespace

bool notice(HINSTANCE instance, HWND owner, Notice kind, const std::wstring& caption, const std::wstring& heading,
            const std::wstring& body, const std::wstring& primary, const std::wstring& cancel) {
    Message m{kind, caption, heading, body, primary, cancel};
    const auto result = DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_MESSAGE), owner, message_proc, LPARAM(&m));
    if (result == -1) {
        // Fall back to the system box so an error is never lost.
        const auto text = body.empty() ? heading : heading + L"\n\n" + body;
        return MessageBoxW(owner, text.c_str(), caption.c_str(),
                           (cancel.empty() ? MB_OK : MB_OKCANCEL) |
                           (kind == Notice::error ? MB_ICONERROR : kind == Notice::warning ? MB_ICONWARNING : MB_ICONINFORMATION)) == IDOK;
    }
    return result == IDOK;
}

}  // namespace ipod
