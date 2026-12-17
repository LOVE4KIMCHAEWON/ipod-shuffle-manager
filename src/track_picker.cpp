#include "track_picker.h"
#include "resource.h"
#include "win32_visuals.h"

#include <commctrl.h>
#include <uxtheme.h>
#include <algorithm>
#include <exception>
#include <iterator>

namespace ipod {
namespace {

struct Picker {
    Picker(const std::vector<Track>& source, bool chinese)
        : tracks(source), chosen(tracks.size()), cn(chinese) {}

    const std::vector<Track>& tracks;
    std::vector<bool> chosen;
    bool cn;
    HWND dialog = nullptr, list = nullptr;
    std::vector<std::size_t> visible;
    std::vector<fs::path> result;
    std::exception_ptr failure;
    std::size_t hidden_selection = 0;
    bool filtering = false;

    const wchar_t* tr(const wchar_t* en, const wchar_t* zh) const { return cn ? zh : en; }

    void remember_selection() {
        for (const auto track : visible) chosen[track] = false;
        for (int i = -1; (i = ListView_GetNextItem(list, i, LVNI_SELECTED)) != -1; )
            chosen[visible.at(i)] = true;
    }

    void update_count() const {
        const auto count = hidden_selection + ListView_GetSelectedCount(list);
        const auto label = count ? std::to_wstring(count) + tr(L" selected", L" 首已选")
            : std::wstring(tr(L"Use Ctrl or Shift to select multiple songs.", L"按住 Ctrl 或 Shift 可多选曲目。"));
        SetDlgItemTextW(dialog, IDC_TRACK_SELECTED, label.c_str());
        EnableWindow(GetDlgItem(dialog, IDOK), count != 0);
    }

    void filter() {
        remember_selection();
        const auto edit = GetDlgItem(dialog, IDC_TRACK_SEARCH);
        std::wstring text(std::size_t(GetWindowTextLengthW(edit)) + 1, L'\0');
        text.resize(GetWindowTextW(edit, text.data(), int(text.size())));
        const auto query = lower(utf8(text));
        visible.clear();
        hidden_selection = 0;
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const auto& t = tracks[i].tags;
            if (query.empty() || lower(t.title + " " + t.artist + " " + t.album).find(query) != std::string::npos)
                visible.push_back(i);
            else if (chosen[i]) ++hidden_selection;
        }

        filtering = true;
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_SetItemCountEx(list, int(visible.size()), 0);
        int first = -1;
        for (int i = 0; i < int(visible.size()); ++i) if (chosen[visible[i]]) {
            ListView_SetItemState(list, i, LVIS_SELECTED, LVIS_SELECTED);
            if (first < 0) first = i;
        }
        if (!visible.empty()) {
            ListView_SetItemState(list, std::max(first, 0), LVIS_FOCUSED, LVIS_FOCUSED);
            ListView_EnsureVisible(list, std::max(first, 0), FALSE);
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        RedrawWindow(list, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        filtering = false;
        update_count();
    }

    void init(HWND window) {
        dialog = window;
        list = GetDlgItem(window, IDC_TRACK_RESULTS);
        SetWindowTextW(window, tr(L"Add from library", L"从资料库添加"));
        SetDlgItemTextW(window, IDC_TRACK_SEARCH_LABEL, tr(L"&Search", L"搜索(&S)"));
        SetDlgItemTextW(window, IDOK, tr(L"Add selected", L"添加所选曲目"));
        SetDlgItemTextW(window, IDCANCEL, tr(L"Cancel", L"取消"));
        const auto edit = GetDlgItem(window, IDC_TRACK_SEARCH);
        SendMessageW(edit, EM_SETCUEBANNER, TRUE, LPARAM(tr(L"Title, artist or album", L"曲名、艺人或专辑")));
        visuals::dialog_init(window, IDOK);
        SetWindowTheme(list, L"ItemsView", nullptr);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        visuals::style_header(list, HFONT(SendMessageW(window, WM_GETFONT, 0, 0)));
        RECT area{};
        GetClientRect(list, &area);
        const auto width = area.right - GetSystemMetricsForDpi(SM_CXVSCROLL, GetDpiForWindow(window)) - 2;
        const int widths[] = {width * 44 / 100, width * 28 / 100, width - width * 44 / 100 - width * 28 / 100};
        const wchar_t* labels[] = {tr(L"Title", L"曲名"), tr(L"Artist", L"艺人"), tr(L"Album", L"专辑")};
        for (int i = 0; i < int(std::size(labels)); ++i) {
            LVCOLUMNW column{};
            column.mask = LVCF_TEXT | LVCF_WIDTH;
            column.pszText = const_cast<wchar_t*>(labels[i]);
            column.cx = widths[i];
            ListView_InsertColumn(list, i, &column);
        }
        filter();
        SetFocus(edit);
    }

    void notify(NMHDR* message) {
        if (message->hwndFrom != list) return;
        if (message->code == LVN_GETDISPINFOW) {
            const auto& cell = reinterpret_cast<NMLVDISPINFOW*>(message)->item;
            if (!(cell.mask & LVIF_TEXT) || cell.iItem < 0 || std::size_t(cell.iItem) >= visible.size()) return;
            const auto& tags = tracks[visible[cell.iItem]].tags;
            const auto& value = cell.iSubItem == 0 ? tags.title : cell.iSubItem == 1 ? tags.artist : tags.album;
            lstrcpynW(cell.pszText, wide(value).c_str(), cell.cchTextMax);
        } else if (!filtering && (message->code == LVN_ITEMCHANGED || message->code == LVN_ODSTATECHANGED)) {
            update_count();
        } else if (message->code == LVN_KEYDOWN && reinterpret_cast<NMLVKEYDOWN*>(message)->wVKey == 'A' &&
                   GetKeyState(VK_CONTROL) < 0 && !visible.empty()) {
            ListView_SetItemState(list, -1, LVIS_SELECTED, LVIS_SELECTED);
        }
    }

    void accept() {
        remember_selection();
        for (std::size_t i = 0; i < chosen.size(); ++i)
            if (chosen[i]) result.push_back(tracks[i].relative);
        if (!result.empty()) EndDialog(dialog, IDOK);
    }
};

INT_PTR CALLBACK pick_tracks_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    auto* picker = reinterpret_cast<Picker*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_INITDIALOG) {
        picker = reinterpret_cast<Picker*>(lp);
        SetWindowLongPtrW(window, GWLP_USERDATA, lp);
    }
    if (!picker) return FALSE;
    try {
        if (msg == WM_INITDIALOG) {
            picker->init(window);
            return FALSE;
        }
        INT_PTR styled = 0;
        if (visuals::dialog_message(window, msg, wp, lp, styled)) return styled;
        if (msg == WM_NOTIFY) picker->notify(reinterpret_cast<NMHDR*>(lp));
        if (msg == WM_COMMAND) {
            if (LOWORD(wp) == IDC_TRACK_SEARCH && HIWORD(wp) == EN_CHANGE) picker->filter();
            else if (LOWORD(wp) == IDOK) picker->accept();
            else if (LOWORD(wp) == IDCANCEL) EndDialog(window, IDCANCEL);
            else return FALSE;
            return TRUE;
        }
    } catch (...) {
        picker->failure = std::current_exception();
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
}  // namespace

std::vector<fs::path> pick_library_tracks(HINSTANCE instance, HWND owner,
                                          const std::vector<Track>& tracks, bool chinese) {
    Picker picker(tracks, chinese);
    const auto answer = DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_TRACK_PICKER), owner,
                                        pick_tracks_proc, LPARAM(&picker));
    if (picker.failure) std::rethrow_exception(picker.failure);
    if (answer == -1) throw std::runtime_error("Could not open the library track picker");
    return std::move(picker.result);
}
}  // namespace ipod
