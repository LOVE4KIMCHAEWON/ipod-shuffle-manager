#include "sync_dialog.h"
#include "resource.h"
#include "win32_visuals.h"

#include <uxtheme.h>
#include <algorithm>
#include <cstdio>
#ifdef IPOD_GUI_REVIEW
#include "gui_review.h"
#endif

namespace ipod {

std::wstring size_text(std::uint64_t bytes) {
    wchar_t value[48]{};
    if (bytes >= 1000000000) swprintf(value, 48, L"%.2f GB", double(bytes) / 1e9);
    else if (bytes >= 10000000) swprintf(value, 48, L"%.0f MB", double(bytes) / 1e6);
    else if (bytes >= 1000000) swprintf(value, 48, L"%.2f MB", double(bytes) / 1e6);
    else if (bytes >= 1000) swprintf(value, 48, L"%.1f kB", double(bytes) / 1e3);
    else return std::to_wstring(bytes) + L" B";
    return value;
}

std::wstring capacity_text(std::uint64_t bytes) {
    for (std::uint64_t gb = 1; gb <= 4096; gb *= 2) {
        const double ratio = double(bytes) / (double(gb) * 1e9);
        if (ratio > 0.9 && ratio < 1.1) return std::to_wstring(gb) + L" GB";
    }
    return size_text(bytes);
}

namespace {
namespace ui = visuals;

std::wstring safe_wide(const std::string& text) {
    try { return wide(text); } catch (...) { return std::wstring(text.begin(), text.end()); }
}

// "Rock/Hard Rock.m3u8" is shown as "Rock/Hard Rock".
std::wstring playlist_name(const std::string& relative) {
    auto name = fs::u8path(relative);
    const auto extension = name.extension().wstring();
    if (_wcsicmp(extension.c_str(), L".m3u8") == 0 || _wcsicmp(extension.c_str(), L".m3u") == 0) name.replace_extension();
    return name.generic_wstring();
}

struct Review {
    const SyncPlan& plan;
    bool cn;
    HFONT heading = nullptr, number = nullptr, small = nullptr;
    const wchar_t* tr(const wchar_t* en, const wchar_t* zh) const { return cn ? zh : en; }

    ~Review() { release(); }
    void release() {
        for (auto* font : {&heading, &number, &small})
            if (*font) { DeleteObject(*font); *font = nullptr; }
    }

    void fonts(HWND window) {
        release();
        LOGFONTW base{};
        GetObjectW(HFONT(SendMessageW(window, WM_GETFONT, 0, 0)), sizeof(base), &base);
        auto make = [&](double factor, LONG weight) {
            auto lf = base;
            lf.lfHeight = LONG(base.lfHeight * factor);
            lf.lfWeight = weight;
            return CreateFontIndirectW(&lf);
        };
        heading = make(1.3, FW_SEMIBOLD);
        number = make(1.75, FW_SEMIBOLD);
        small = make(0.92, FW_NORMAL);
    }

    void open(HWND window) {
        SetWindowTextW(window, tr(L"Review sync", L"确认同步"));
        SetDlgItemTextW(window, IDOK, plan.device.simulated ? tr(L"Sync now", L"立即同步") : tr(L"Write to iPod", L"写入 iPod"));
        SetDlgItemTextW(window, IDCANCEL, tr(L"Cancel", L"取消"));
        const auto issues = GetDlgItem(window, IDC_SYNC_ISSUES);
        for (const auto& issue : plan.issues)
            SendMessageW(issues, LB_ADDSTRING, 0, LPARAM(safe_wide(issue).c_str()));
        ShowWindow(issues, plan.issues.empty() ? SW_HIDE : SW_SHOW);
        layout(window);
        ui::dialog_init(window, IDOK);
        EnableWindow(GetDlgItem(window,IDOK),plan.capacity.fits());
        if (!plan.capacity.fits()) {
            SendMessageW(window,DM_SETDEFID,IDCANCEL,0);
            SetFocus(GetDlgItem(window,IDCANCEL));
        }
        fonts(window);
        SendMessageW(issues, WM_SETFONT, WPARAM(small), FALSE);
#ifdef IPOD_GUI_REVIEW
        if (!gui_review::output.empty()) SetTimer(window, gui_review::capture_dialog, 350, nullptr);
#endif
    }

    // Height of the painted summary in DIPs; paint() uses the same steps.
    static constexpr int summary_height = 18 + 28 + 30 + 62 + 16 + 30 + 30 + 26 + 16 + 22 + 26 + 20 + 12;
    static constexpr int note_height = 20;

    // A target above what Windows encodes: new copies are made at the encoder's limit.
    bool encoder_note() const {
        return plan.conversion.enabled && plan.conversion.kbps > native_aac_limit && plan.converted;
    }
    int summary_dips() const { return summary_height + (encoder_note() ? note_height : 0); }

    // Places the summary, the issue list and the buttons in DIPs and fits the dialog to them.
    void layout(HWND window) {
        const auto dpi = GetDpiForWindow(window);
        const auto px = [&](int v) { return ui::scale(v, dpi); };
        RECT client{};
        GetClientRect(window, &client);
        const int width = client.right;
        const auto move = [&](int id, int x, int y, int w, int h) {
            SetWindowPos(GetDlgItem(window, id), nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        };
        int y = px(summary_dips());
        move(IDC_SYNC_SUMMARY, 0, 0, width, y);
        if (!plan.issues.empty()) {
            const int rows = int(std::min<std::size_t>(plan.issues.size(), 4));
            const int list_h = px(14) + rows * px(20);
            move(IDC_SYNC_ISSUES, px(24), y, width - px(48), list_h);
            y += list_h + px(8);
        }
        y += px(12);
        const auto button = [&](int id) {
            RECT r{};
            GetWindowRect(GetDlgItem(window, id), &r);
            return SIZE{r.right - r.left, r.bottom - r.top};
        };
        const auto cancel = button(IDCANCEL), ok = button(IDOK);
        move(IDCANCEL, width - px(24) - cancel.cx, y, cancel.cx, cancel.cy);
        move(IDOK, width - px(24) - cancel.cx - px(8) - ok.cx, y, ok.cx, ok.cy);
        RECT wanted{0, 0, width, y + ok.cy + px(20)};
        AdjustWindowRectExForDpi(&wanted, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
                                 DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE)), dpi);
        RECT frame{};
        GetWindowRect(window, &frame);
        SetWindowPos(window, nullptr, 0, 0, frame.right - frame.left, wanted.bottom - wanted.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void paint(const DRAWITEMSTRUCT& item) {
        const auto window = GetParent(item.hwndItem);
        const auto dpi = GetDpiForWindow(window);
        const auto px = [&](int v) { return ui::scale(v, dpi); };
        const auto body = HFONT(SendMessageW(window, WM_GETFONT, 0, 0));
        RECT all = item.rcItem;
        HDC buffered = nullptr;
        const auto buffer = BeginBufferedPaint(item.hDC, &all, BPBF_TOPDOWNDIB, nullptr, &buffered);
        const auto dc = buffer ? buffered : item.hDC;
        ui::fill(dc, all, ui::paper);
        const int left = all.left + px(24), right = all.right - px(24);
        int y = all.top + px(18);

        // Heading: where the changes go.
        const auto name = plan.device.name.empty() ? std::wstring(L"iPod shuffle") : plan.device.name;
        std::wstring title = std::wstring(tr(L"Sync preview for ", L"同步预览 · ")) + name;
        ui::text(dc, {left, y, right, y + px(26)}, title, heading, ui::ink, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += px(28);
        const auto& storage = plan.capacity;
        const std::wstring where = storage.final_used>storage.total?
            tr(L"The projected files exceed this device's capacity.",L"预计同步后的文件超出设备容量。"):
            storage.peak_needed>storage.free?
            tr(L"Free space is too low for the temporary copies.",L"设备可用空间不足以存放临时副本。"):
            storage.low_space?
            tr(L"Low space: removed files are backed up here, then deleted before copying.",
               L"空间不足以先写后删：先在本机备份，再移除旧文件并写入新文件。"):
            plan.device.simulated?tr(L"Simulated device folder",L"模拟设备文件夹"):
            plan.adoption?tr(L"First sync backs up the device on this PC.",L"首次同步会先在本机备份设备。"):
            tr(L"Changed device files are backed up on this PC first.",L"写入前会先在本机备份被更改的设备文件。");
        ui::text(dc, {left, y, right, y + px(18)}, where, small, storage.fits()?ui::muted:ui::warning,
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += px(30);

        // Three change tiles.
        {
            const int gap = px(10), tile_h = px(62), tile_w = (right - left - 2 * gap) / 3;
            const std::pair<unsigned, const wchar_t*> tiles[] = {
                {plan.adds, tr(L"songs to add", L"首将添加")},
                {plan.removes, tr(L"songs to remove", L"首将移除")},
                {plan.updates, tr(L"songs to update", L"首将更新")}};
            int x = left;
            for (const auto& [count, caption] : tiles) {
                const RECT tile{x, y, x + tile_w, y + tile_h};
                {
                    ui::Canvas canvas(dc, tile);
                    canvas.round(tile, ui::scalef(10, dpi), ui::sidebar);
                }
                ui::text(dc, {tile.left + px(14), tile.top + px(8), tile.right - px(8), tile.top + px(36)},
                         std::to_wstring(count), number, count ? ui::ink : ui::faint,
                         DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                ui::text(dc, {tile.left + px(14), tile.top + px(36), tile.right - px(8), tile.bottom - px(6)}, caption,
                         small, ui::muted, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
                x += tile_w + gap;
            }
            y += tile_h + px(16);
        }

        // Selected playlists.
        std::wstring lists;
        for (std::size_t i = 0; i < plan.selected.size(); ++i) {
            std::wstring name;
            try { name = playlist_name(plan.selected[i]); } catch (...) { name = safe_wide(plan.selected[i]); }
            lists += (i ? L"  ·  " : L"") + name;
        }
        ui::text(dc, {left, y, left + px(150), y + px(20)}, tr(L"Playlists", L"歌单"), small, ui::muted,
                 DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        ui::text(dc, {left + px(150), y, right, y + px(20)}, lists, body, ui::ink,
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | DT_RIGHT);
        y += px(30);

        // How songs are written: the original files, or AAC copies at the device's setting.
        std::wstring format = tr(L"Original files", L"原始文件");
        if (plan.conversion.enabled) {
            const auto kbps = std::to_wstring(plan.conversion.kbps);
            const auto made = std::to_wstring(encoding_kbps(plan.conversion));
            const auto kept = std::to_wstring(plan.conversions.size() - plan.converted);
            // Windows encodes up to native_aac_limit; a higher target gets new copies at that rate.
            const auto rate = plan.conversion.kbps > native_aac_limit
                ? std::wstring(tr(L" (", L"（")) + made + tr(L" kbps)", L" kbps）") : std::wstring();
            format = L"AAC " + kbps + L" kbps" + tr(L"  ·  ", L" · ") +
                     (cn ? L"新转换 " + std::to_wstring(plan.converted) + L" 首" + rate + L" · 沿用 " + kept + L" 首"
                         : std::to_wstring(plan.converted) + L" new" + rate + L"  ·  " + kept + L" kept");
        }
        ui::text(dc, {left, y, left + px(150), y + px(20)}, tr(L"Song format", L"歌曲格式"), small, ui::muted,
                 DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        ui::text(dc, {left + px(150), y, right, y + px(20)}, format, body, ui::ink,
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | DT_RIGHT);
        if (encoder_note()) {
            y += px(note_height);
            const auto made = std::to_wstring(encoding_kbps(plan.conversion)), kbps = std::to_wstring(plan.conversion.kbps);
            const auto note = cn ? L"Windows 编码器最高 " + made + L" kbps，已有的 " + kbps + L" kbps 副本保持不变。"
                                 : L"Windows encodes AAC at up to " + made + L" kbps; existing " + kbps + L" kbps copies are kept.";
            ui::text(dc, {left, y, right, y + px(18)}, note, small, ui::muted,
                     DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | DT_RIGHT);
        }
        y += px(30);

        // Storage after the sync.
        ui::text(dc, {left, y, left + px(180), y + px(20)}, tr(L"Storage after sync", L"同步后占用"), small, ui::muted,
                 DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        ui::text(dc, {left + px(180), y, right, y + px(20)}, size_text(storage.final_used) + L" / " + size_text(storage.total),
                 body, storage.fits()?ui::ink:ui::warning, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
        y += px(26);
        {
            const RECT bar{left, y, right, y + px(8)};
            ui::Canvas canvas(dc, bar);
            ui::progress(canvas, bar, storage.total?std::min(1.0,double(storage.final_used)/double(storage.total)):0.0,
                         storage.fits()?ui::accent:ui::warning);
        }
        y += px(16);
        const std::wstring changes=std::wstring(tr(L"Device allocation ",L"设备分配空间 "))+
            L"+"+size_text(storage.allocated)+L"  ·  −"+size_text(storage.reclaimed);
        ui::text(dc,{left,y,right,y+px(18)},changes,small,ui::muted,DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += px(22);
        std::wstring peak=std::wstring(tr(L"Peak extra space ",L"峰值额外空间 "))+size_text(storage.peak_needed);
        if (storage.low_space)
            peak+=std::wstring(tr(L" (delete first; ",L"（先删后写，否则需 "))+size_text(storage.write_first_peak)+
                  tr(L" otherwise)",L"）");
        peak+=std::wstring(tr(L"  ·  Available ",L"  ·  可用 "))+size_text(storage.free);
        ui::text(dc,{left,y,right,y+px(18)},peak,small,storage.fits()?ui::muted:ui::warning,
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += px(26);

        // Problems that the sync will leave out.
        const bool clean = plan.issues.empty();
        const int glyph = px(16), top = y + (px(20) - glyph) / 2;
        {
            ui::Canvas canvas(dc, all);
            const float cx = left + glyph / 2.f, cy = top + glyph / 2.f;
            canvas.circle(cx, cy, glyph / 2.f, clean ? ui::success : ui::warning);
            if (clean) {
                canvas.path(all, [&](ui::Figure& f, float, float, float) {
                    const float k = glyph / 18.f;
                    f.begin({cx - 4.1f * k, cy + 0.2f * k});
                    f.line({cx - 1.3f * k, cy + 2.9f * k});
                    f.line({cx + 4.2f * k, cy - 2.9f * k});
                    f.end();
                }, ui::paper, std::max(1.4f, glyph / 9.5f));
            } else {
                canvas.line(cx, cy - glyph * 0.24f, cx, cy + glyph * 0.06f, ui::paper, std::max(1.4f, glyph / 8.f));
                canvas.circle(cx, cy + glyph * 0.25f, std::max(1.f, glyph / 13.f), ui::paper);
            }
        }
        std::wstring status = clean ? std::wstring(tr(L"No incompatible or missing songs", L"没有不兼容或缺失的曲目"))
                                    : std::to_wstring(plan.issues.size()) +
                                          tr(L" songs cannot be synced and will be left out:", L" 项无法同步，将被跳过：");
        ui::text(dc, {left + glyph + px(8), y, right, y + px(20)}, status, body, clean ? ui::ink : ui::warning,
                 DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (buffer) EndBufferedPaint(buffer, TRUE);
    }

    INT_PTR message(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
#ifdef IPOD_GUI_REVIEW
        if (msg == WM_TIMER && wp == gui_review::capture_dialog) {
            KillTimer(window, gui_review::capture_dialog);
            // The gallery only looks; the review accepts the plan so the simulated sync runs.
            gui_review::capture(window, gui_review::gallery ? (cn ? L"sync-zh.bmp" : L"sync-en.bmp") : L"sync-review.bmp");
            EndDialog(window, gui_review::gallery || !plan.capacity.fits() ? IDCANCEL : IDOK);
            return TRUE;
        }
#endif
        if (msg == WM_DRAWITEM && wp == IDC_SYNC_SUMMARY) {
            paint(*reinterpret_cast<DRAWITEMSTRUCT*>(lp));
            return TRUE;
        }
        INT_PTR styled = 0;
        if (ui::dialog_message(window, msg, wp, lp, styled)) return styled;
        if (msg == WM_DPICHANGED) { PostMessageW(window, WM_APP, 0, 0); return FALSE; }
        if (msg == WM_APP) {
            fonts(window);
            SendDlgItemMessageW(window, IDC_SYNC_ISSUES, WM_SETFONT, WPARAM(small), TRUE);
            InvalidateRect(GetDlgItem(window, IDC_SYNC_SUMMARY), nullptr, FALSE);
            return TRUE;
        }
        if (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
            if (LOWORD(wp)==IDOK && !plan.capacity.fits()) return TRUE;
            EndDialog(window, LOWORD(wp));
            return TRUE;
        }
        return FALSE;
    }
};

INT_PTR CALLBACK review_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    auto* review = msg == WM_INITDIALOG ? reinterpret_cast<Review*>(lp)
                                        : reinterpret_cast<Review*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!review) return FALSE;
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(window, GWLP_USERDATA, lp);
        review->open(window);
        return review->plan.capacity.fits()?TRUE:FALSE;
    }
    return review->message(window, msg, wp, lp);
}
}  // namespace

bool review_sync(HINSTANCE instance, HWND owner, const SyncPlan& plan, bool chinese) {
    Review review{plan, chinese};
    const auto result = DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_SYNC), owner, review_proc, LPARAM(&review));
    if (result == -1) throw std::runtime_error("Could not open the sync review");
    return result == IDOK;
}

}  // namespace ipod
