#include "delete_dialog.h"
#include "resource.h"
#include "win32_visuals.h"

#include <algorithm>
#include <stdexcept>

namespace ipod {
namespace {

struct Confirmation {
    bool chinese;
    const std::wstring& title;
    const std::wstring& summary;
    const std::vector<std::wstring>& options;
    const std::vector<std::wstring>& details;
    int initial;
};

INT_PTR CALLBACK delete_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        const auto& data = *reinterpret_cast<const Confirmation*>(lp);
        SetWindowTextW(window, data.title.c_str());
        SetDlgItemTextW(window, IDC_DELETE_SUMMARY, data.summary.c_str());
        SetDlgItemTextW(window, IDOK, data.chinese ? L"确认" : L"Confirm");
        SetDlgItemTextW(window, IDCANCEL, data.chinese ? L"取消" : L"Cancel");
        if (!data.details.empty()) {
            SetDlgItemTextW(window, IDC_DELETE_BACK, data.chinese ? L"返回" : L"Back");
            auto list = GetDlgItem(window, IDC_DELETE_DETAILS);
            auto dc = GetDC(list);
            const auto font = HFONT(SendMessageW(list, WM_GETFONT, 0, 0));
            LONG width = 0;
            for (const auto& line : data.details) {
                SendMessageW(list, LB_ADDSTRING, 0, LPARAM(line.c_str()));
                width = std::max(width, visuals::measure(dc, line, font).cx);
            }
            ReleaseDC(list, dc);
            SendMessageW(list, LB_SETHORIZONTALEXTENT, width + visuals::scale(16, GetDpiForWindow(window)), 0);
        }
        for (int i = 0; i < 3; ++i) {
            const auto id = IDC_DELETE_FIRST + i;
            if (std::size_t(i) < data.options.size()) SetDlgItemTextW(window, id, data.options[i].c_str());
            else ShowWindow(GetDlgItem(window, id), SW_HIDE);
        }
        CheckRadioButton(window, IDC_DELETE_FIRST, IDC_DELETE_THIRD, IDC_DELETE_FIRST + data.initial);
        visuals::dialog_init(window, IDOK);
        SetFocus(GetDlgItem(window, data.options.size() == 1 ? IDCANCEL : IDC_DELETE_FIRST + data.initial));
        return FALSE;
    }
    INT_PTR styled = 0;
    if (visuals::dialog_message(window, msg, wp, lp, styled)) return styled;
    if (msg == WM_CLOSE) { EndDialog(window, IDCANCEL); return TRUE; }
    if (msg != WM_COMMAND) return FALSE;
    switch (LOWORD(wp)) {
    case IDOK:
        for (int i = 0; i < 3; ++i)
            if (IsDlgButtonChecked(window, IDC_DELETE_FIRST + i) == BST_CHECKED) {
                EndDialog(window, IDC_DELETE_FIRST + i);
                return TRUE;
            }
        break;
    case IDCANCEL: case IDC_DELETE_BACK:
        EndDialog(window, LOWORD(wp));
        return TRUE;
    }
    return FALSE;
}
}  // namespace

int confirm_deletion(HINSTANCE instance, HWND owner, bool chinese, const std::wstring& title,
                     const std::wstring& summary, const std::vector<std::wstring>& options,
                     const std::vector<std::wstring>& details, int initial) {
    const Confirmation state{chinese, title, summary, options, details, initial};
    const auto result = DialogBoxParamW(instance, MAKEINTRESOURCEW(details.empty() ? IDD_DELETE_CHOICE : IDD_DELETE_SHARED),
                                        owner, delete_proc, LPARAM(&state));
    if (result == -1) throw std::runtime_error("Could not open the deletion confirmation");
    if (result == IDC_DELETE_BACK) return delete_back;
    if (result < IDC_DELETE_FIRST || result >= IDC_DELETE_FIRST + int(options.size())) return delete_cancel;
    return int(result - IDC_DELETE_FIRST);
}

}  // namespace ipod
