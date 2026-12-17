#include "itunes_dialog.h"
#include "resource.h"
#include "win32_visuals.h"

#include <commctrl.h>
#include <uxtheme.h>
#include <algorithm>
#include <exception>
#include <map>
#ifdef IPOD_GUI_REVIEW
#include "gui_review.h"
#endif

namespace ipod {
namespace {
namespace ui = visuals;

struct Row { std::size_t index; unsigned depth; };

std::vector<Row> ordered_rows(const std::vector<SourceList>& playlists) {
    std::map<std::string, std::size_t> folders;
    for (std::size_t i=0; i<playlists.size(); ++i)
        if (playlists[i].folder && !playlists[i].id.empty()) folders.emplace(playlists[i].id,i);
    const auto root=playlists.size();
    std::vector<std::vector<std::size_t>> children(root+1);
    // Built-in iTunes lists (Music, Downloaded, Movies…) mirror the library; "Import entire
    // library" covers them, so only the user's own playlists and folders are offered.
    const auto offered=[&](const SourceList& p) { return p.folder || (!p.unsupported && p.kind==0); };
    for (std::size_t i=0; i<playlists.size(); ++i) {
        if (!offered(playlists[i])) continue;
        const auto parent=folders.find(playlists[i].parent);
        children[parent==folders.end()?root:parent->second].push_back(i);
    }
    std::vector<Row> rows, pending;
    std::vector<bool> seen(root);
    const auto visit = [&](std::size_t i) {
        pending.push_back({i,0});
        while (!pending.empty()) {
            const auto row=pending.back(); pending.pop_back();
            if (seen[row.index]) continue;
            seen[row.index]=true;
            rows.push_back(row);
            const auto& nested=children[row.index];
            for (auto it=nested.rbegin(); it!=nested.rend(); ++it) pending.push_back({*it,row.depth+1});
        }
    };
    for (const auto i:children[root]) visit(i);
    for (std::size_t i=0; i<root; ++i)
        if (!seen[i] && offered(playlists[i])) visit(i);
    return rows;
}

struct Picker {
    const SourceLibrary& source;
    const fs::path& file;
    bool cn;
    std::vector<Row> rows;
    ItunesSelection result;
    std::exception_ptr error;
    bool updating = true;
    HFONT strong = nullptr;
    HIMAGELIST metrics = nullptr;
    const wchar_t* tr(const wchar_t* en,const wchar_t* zh) const { return cn?zh:en; }

    ~Picker() {
        if (strong) DeleteObject(strong);
        if (metrics) ImageList_Destroy(metrics);
    }

    void update_selection(HWND window) {
        const auto list=GetDlgItem(window,IDC_ITUNES_LIST);
        unsigned selected=0, count=0;
        for (std::size_t i=0; i<rows.size(); ++i) if (!source.playlists[rows[i].index].folder) {
            ++count;
            if (ListView_GetCheckState(list,int(i))) ++selected;
        }
        EnableWindow(GetDlgItem(window,IDOK),selected!=0);
        EnableWindow(GetDlgItem(window,IDC_ALL),selected<count);
        EnableWindow(GetDlgItem(window,IDC_CLEAR),selected!=0);
        const auto label=std::to_wstring(selected)+L" / "+std::to_wstring(count)+tr(L" playlists selected  ·  ",L" 个歌单已选  ·  ")+
            std::to_wstring(source.tracks.size())+tr(L" songs in this library",L" 首资料库曲目");
        SetDlgItemTextW(window,IDC_ITUNES_COUNT,label.c_str());
    }

    void metrics_for(HWND window) {
        const auto list=GetDlgItem(window,IDC_ITUNES_LIST);
        const auto dpi=GetDpiForWindow(window);
        if (strong) DeleteObject(strong);
        LOGFONTW lf{};
        GetObjectW(HFONT(SendMessageW(window,WM_GETFONT,0,0)),sizeof(lf),&lf);
        lf.lfWeight=FW_SEMIBOLD;
        strong=CreateFontIndirectW(&lf);
        SendDlgItemMessageW(window,IDC_ITUNES_COUNT,WM_SETFONT,WPARAM(strong),TRUE);
        const auto old=metrics;
        metrics=ui::row_metrics(dpi,ui::scale(30,dpi));
        ListView_SetImageList(list,metrics,LVSIL_STATE);
        // Rows are re-measured only when WM_SETFONT changes the handle, so a move to a lower DPI
        // would keep tall rows; passing through the system font forces the change.
        SendMessageW(list,WM_SETFONT,0,FALSE);
        SendMessageW(list,WM_SETFONT,SendMessageW(window,WM_GETFONT,0,0),TRUE);
        if (old) ImageList_Destroy(old);
        fit_column(list);
    }

    // The single column always spans the client area, leaving room for the vertical scroll bar
    // whenever the rows overflow, so no horizontal scroll bar appears.
    static void fit_column(HWND list) {
        RECT r{}; GetWindowRect(list,&r);
        RECT inner=r;
        SendMessageW(list,WM_NCCALCSIZE,FALSE,LPARAM(&inner));
        int width=inner.right-inner.left;
        const bool overflow=ListView_GetItemCount(list)>ListView_GetCountPerPage(list);
        if (overflow && !(GetWindowLongPtrW(list,GWL_STYLE)&WS_VSCROLL))
            width-=GetSystemMetricsForDpi(SM_CXVSCROLL,GetDpiForWindow(list));
        ListView_SetColumnWidth(list,0,std::max(1,width));
    }

    void open(HWND window) {
        SetWindowTextW(window,tr(L"Import from iTunes",L"从 iTunes 导入"));
        SetDlgItemTextW(window,IDC_ITUNES_PATH,file.empty()?tr(L"iPod shuffle library",L"iPod shuffle 资料库"):file.c_str());
        ShowWindow(GetDlgItem(window,IDC_OTHER_LIBRARY),file.empty()?SW_HIDE:SW_SHOW);
        SetDlgItemTextW(window,IDOK,tr(L"Import selected",L"导入所选歌单"));
        SetDlgItemTextW(window,IDCANCEL,tr(L"Cancel",L"取消"));
        SetDlgItemTextW(window,IDC_ALL,tr(L"Select all",L"全选"));
        SetDlgItemTextW(window,IDC_CLEAR,tr(L"Clear all",L"取消全选"));
        SetDlgItemTextW(window,IDC_ENTIRE,tr(L"Import entire library",L"导入整个资料库"));
        SetDlgItemTextW(window,IDC_OTHER_LIBRARY,tr(L"Choose another library…",L"选择其他资料库…"));
        const auto list=GetDlgItem(window,IDC_ITUNES_LIST);
        SetWindowTheme(list,L"Explorer",nullptr);
        ListView_SetExtendedListViewStyle(list,LVS_EX_CHECKBOXES|LVS_EX_DOUBLEBUFFER|LVS_EX_FULLROWSELECT);
        ui::full_width_rows(list);
        LVCOLUMNW col{}; col.mask=LVCF_WIDTH; col.cx=100;
        ListView_InsertColumn(list,0,&col);
        ui::dialog_init(window,IDOK,{IDC_ALL,IDC_CLEAR,IDC_OTHER_LIBRARY});
        metrics_for(window);
        rows=ordered_rows(source.playlists);
        for (std::size_t i=0; i<rows.size(); ++i) {
            const auto& p=source.playlists[rows[i].index];
            auto title=wide(p.name);
            LVITEMW item{}; item.mask=LVIF_TEXT; item.iItem=int(i); item.pszText=title.data();
            ListView_InsertItem(list,&item);
        }
        fit_column(list);
        EnableWindow(GetDlgItem(window,IDC_ENTIRE),!source.tracks.empty() || !rows.empty());
        updating=false;
        update_selection(window);
#ifdef IPOD_GUI_REVIEW
        if (gui_review::active() && !file.empty()) SetTimer(window,gui_review::select_lists,250,nullptr);
        if (gui_review::gallery) SetTimer(window,gui_review::capture_dialog,350,nullptr);
#endif
    }

    LRESULT draw(HWND window, NMLVCUSTOMDRAW& draw) {
        if (draw.nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (draw.nmcd.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
        const int i=int(draw.nmcd.dwItemSpec);
        if (i<0 || std::size_t(i)>=rows.size()) return CDRF_DODEFAULT;
        const auto list=draw.nmcd.hdr.hwndFrom;
        const auto& p=source.playlists[rows[i].index];
        RECT r{}; ListView_GetItemRect(list,i,&r,LVIR_BOUNDS);
        RECT client{}; GetClientRect(list,&client);
        r.left=client.left; r.right=client.right;
        ui::Row row;
        row.name=wide(p.name);
        row.depth=int(std::min(rows[i].depth,6u));
        row.checkable=!p.folder;
        row.strong=p.folder;
        row.checked=ListView_GetCheckState(list,i)!=FALSE;
        row.focused=GetFocus()==list && (ListView_GetItemState(list,i,LVIS_FOCUSED)&LVIS_FOCUSED);
        if (p.folder) row.detail=tr(L"Folder",L"文件夹");
        else {
            row.detail=std::to_wstring(p.tracks.size())+(cn?L" 首":p.tracks.size()==1?L" song":L" songs");
            if (p.smart) row.detail=std::wstring(tr(L"Smart snapshot  ·  ",L"智能歌单快照  ·  "))+row.detail;
        }
        const auto font=HFONT(SendMessageW(window,WM_GETFONT,0,0));
        ui::check_row(draw.nmcd.hdc,r,row,p.folder?strong:font,font,ui::paper,GetDpiForWindow(window));
        return CDRF_SKIPDEFAULT;
    }

    INT_PTR message(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
        const auto list=GetDlgItem(window,IDC_ITUNES_LIST);
#ifdef IPOD_GUI_REVIEW
        if (msg==WM_TIMER && wp==gui_review::capture_dialog) {
            KillTimer(window,gui_review::capture_dialog);
            for (std::size_t i=0;i<rows.size() && i<6;++i)
                if (!source.playlists[rows[i].index].folder && i%2==0) ListView_SetCheckState(list,int(i),TRUE);
            gui_review::capture(window,cn?L"itunes-zh.bmp":L"itunes-en.bmp");
            EndDialog(window,IDCANCEL);
            return TRUE;
        }
        if (msg==WM_TIMER && wp==gui_review::select_lists) {
            KillTimer(window,gui_review::select_lists);
            gui_review::capture(window,L"itunes-import.bmp");
            SendMessageW(window,WM_COMMAND,IDC_ALL,0);
            for (std::size_t i=0;i<rows.size();++i)
                if (!source.playlists[rows[i].index].folder)
                    gui_review::require(ListView_GetCheckState(list,int(i)),"Select all did not check every playlist");
            SendMessageW(window,WM_COMMAND,IDC_CLEAR,0);
            gui_review::require(!IsWindowEnabled(GetDlgItem(window,IDOK)),"Clear all left an import selection");
            std::vector<std::size_t> visible;
            for (const auto& row:rows) visible.push_back(row.index);
            for (const int row:gui_review::select_playlists(source,visible,file)) ListView_SetCheckState(list,row,TRUE);
            SendMessageW(window,WM_COMMAND,IDOK,0);
            return TRUE;
        }
#endif
        INT_PTR styled=0;
        if (msg!=WM_NOTIFY && ui::dialog_message(window,msg,wp,lp,styled)) return styled;
        if (msg==WM_DPICHANGED) PostMessageW(window,WM_APP,0,0);
        if (msg==WM_APP) { metrics_for(window); return TRUE; }
        if (msg==WM_NOTIFY) {
            ui::dialog_message(window,msg,wp,lp,styled);
            auto* hdr=reinterpret_cast<NMHDR*>(lp);
            if (hdr->hwndFrom==list && hdr->code==NM_CUSTOMDRAW) {
                SetWindowLongPtrW(window,DWLP_MSGRESULT,draw(window,*reinterpret_cast<NMLVCUSTOMDRAW*>(lp)));
                return TRUE;
            }
            if (hdr->hwndFrom==list && hdr->code==NM_CLICK) {
                LVHITTESTINFO hit{}; hit.pt=reinterpret_cast<NMITEMACTIVATE*>(lp)->ptAction;
                ListView_SubItemHitTest(list,&hit);
                if (hit.iItem>=0 && std::size_t(hit.iItem)<rows.size() && !(hit.flags&LVHT_ONITEMSTATEICON) &&
                    !source.playlists[rows[hit.iItem].index].folder)
                    ListView_SetCheckState(list,hit.iItem,!ListView_GetCheckState(list,hit.iItem));
                return TRUE;
            }
            if (!updating && hdr->hwndFrom==list && (hdr->code==LVN_ITEMCHANGING || hdr->code==LVN_ITEMCHANGED)) {
                const auto* change=reinterpret_cast<NMLISTVIEW*>(lp);
                if (change->iItem>=0 && std::size_t(change->iItem)<rows.size() &&
                    ((change->uNewState^change->uOldState)&LVIS_STATEIMAGEMASK)) {
                    if (hdr->code==LVN_ITEMCHANGING && source.playlists[rows[change->iItem].index].folder) {
                        SetWindowLongPtrW(window,DWLP_MSGRESULT,TRUE);
                        return TRUE;
                    }
                    if (hdr->code==LVN_ITEMCHANGED) update_selection(window);
                }
            }
            return FALSE;
        }
        if (msg!=WM_COMMAND) return FALSE;
        const int id=LOWORD(wp);
        if (id==IDC_ALL || id==IDC_CLEAR) {
            updating=true;
            for (std::size_t i=0;i<rows.size();++i)
                if (!source.playlists[rows[i].index].folder) ListView_SetCheckState(list,int(i),id==IDC_ALL);
            updating=false;
            update_selection(window);
            return TRUE;
        }
        if (id==IDOK) {
            for (std::size_t i=0;i<rows.size();++i) {
                const auto& p=source.playlists[rows[i].index];
                if (!p.folder && ListView_GetCheckState(list,int(i))) result.playlists.insert(p.id);
            }
            if (result.playlists.empty()) return TRUE;
        } else if (id==IDC_ENTIRE) result.entire=true;
        else if (id==IDC_OTHER_LIBRARY) result.browse=true;
        else if (id!=IDCANCEL) return FALSE;
        EndDialog(window,id);
        return TRUE;
    }
};

INT_PTR CALLBACK picker_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    auto* picker=msg==WM_INITDIALOG?reinterpret_cast<Picker*>(lp):reinterpret_cast<Picker*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (!picker) return FALSE;
    try {
        if (msg==WM_INITDIALOG) {
            SetWindowLongPtrW(window,GWLP_USERDATA,lp);
            picker->open(window);
            return TRUE;
        }
        return picker->message(window,msg,wp,lp);
    } catch (...) {
        picker->error=std::current_exception();
        EndDialog(window,IDCANCEL);
        return TRUE;
    }
}
}

ItunesSelection select_itunes_playlists(HINSTANCE instance, HWND owner, const SourceLibrary& source,
                                       const fs::path& file, bool chinese) {
    Picker picker{source,file,chinese,{},{},{}};
    if (DialogBoxParamW(instance,MAKEINTRESOURCEW(IDD_ITUNES),owner,picker_proc,LPARAM(&picker))==-1)
        throw std::runtime_error("Could not open the iTunes playlist chooser");
    if (picker.error) std::rethrow_exception(picker.error);
    return std::move(picker.result);
}
}
