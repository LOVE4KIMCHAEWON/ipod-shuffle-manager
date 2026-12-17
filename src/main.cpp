#include "itunes_dialog.h"
#include "library.h"
#include "library_delete.h"
#include "delete_dialog.h"
#include "resource.h"
#include "sync.h"
#include "sync_dialog.h"
#include "message_dialog.h"
#include "track_picker.h"
#include "voiceover/apple_voiceover.h"
#include "windows_media.h"
#include "win32_visuals.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dbt.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <iomanip>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <sstream>
#include <thread>
#include <tuple>
#include <type_traits>
#ifdef IPOD_GUI_REVIEW
#include "gui_review.h"
#include "gui_stress.h"
#include <random>
#endif

namespace {
using namespace ipod;
namespace ui = visuals;

constexpr UINT finished = WM_APP+1;
constexpr UINT import_progress = WM_APP+2;
constexpr UINT columns_changed = WM_APP+5;
constexpr UINT convert_progress = WM_APP+6;
constexpr unsigned conversion_rates[] = {128, 192, 256};
constexpr UINT_PTR playback_timer = 1, device_timer = 2, smoke_timer = 3, progress_timer = 4;
constexpr UINT_PTR navigation_tip_timer = 5, playlist_name_tool = 1;
constexpr UINT sync_progress = WM_APP+7;
struct StageUpdate {
    SyncStage stage;
    std::size_t done, total;
    std::uint64_t bytes, all;
};
constexpr int min_client_width = 720, min_client_height = 540;
constexpr int min_sidebar = 172, max_sidebar = 340, min_content_width = 508;
enum Command {
    import_files = 101, import_itunes, import_playlist, choose_library,
    new_playlist, add_to_playlist, remove_entries, rename_playlist, delete_playlist, edit_tags, delete_track,
    play, stop, seek, search, tree, table, device_lists, voice_language,
    refresh_device, device_import, apply_sync, restore, eject_device, english, chinese, browse_itunes, enable_voice,
    about, back, locate_voiceover, import_folder, add_to_device,
    playlist_files, playlist_library, manage_playlist, play_selection, reveal_track, move_entries_up, move_entries_down,
    device_actions, playlist_new_menu, select_playlists, batch_all, batch_none, batch_delete, batch_cancel, batch_list,
    new_playlist_folder, rename_playlist_folder, delete_playlist_folder, move_playlist_here, move_playlist_parent,
    toggle_playlist_section, enable_conversion, conversion_rate,
};

std::wstring get_text(HWND h) {
    const int length = GetWindowTextLengthW(h);
    std::wstring value(std::size_t(length) + 1, L'\0');
    const auto n = GetWindowTextW(h, value.data(), length + 1);
    value.resize(n);
    return value;
}
// Messages are UTF-8. Text in the ANSI code page, which only an unconverted system message could
// be, is decoded as such rather than shown byte by byte.
std::wstring diagnostic(const std::string& text) {
    try { return wide(text); }
    catch (...) {
        const int n = MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), nullptr, 0);
        std::wstring out(n > 0 ? std::size_t(n) : 0, L'\0');
        if (n > 0) MultiByteToWideChar(CP_ACP, 0, text.data(), int(text.size()), out.data(), n);
        return out;
    }
}

std::wstring amount(std::uint64_t bytes) { return size_text(bytes); }
std::wstring nominal(std::uint64_t bytes) { return capacity_text(bytes); }

std::wstring clock_text(std::uint64_t milliseconds) {
    const auto seconds = milliseconds / 1000;
    wchar_t value[32]{};
    swprintf(value, 32, L"%llu:%02llu", static_cast<unsigned long long>(seconds / 60),
             static_cast<unsigned long long>(seconds % 60));
    return value;
}

struct Dialog {
    std::wstring title, text;
    std::vector<std::wstring> labels;
    std::vector<int> choices;
    Tags tags;
    bool cn = false, allow_entire = false, entire = false;
    int type = IDD_INPUT;
};

INT_PTR CALLBACK dialog_proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto& d = *reinterpret_cast<Dialog*>(lp);
        SetWindowLongPtrW(window, GWLP_USERDATA, lp);
        SetWindowTextW(window, d.title.c_str());
        SetDlgItemTextW(window, IDOK, d.cn ? L"确定" : L"OK");
        SetDlgItemTextW(window, IDCANCEL, d.cn ? L"取消" : L"Cancel");
        if (d.type == IDD_INPUT) {
            SetDlgItemTextW(window, IDC_VALUE, d.text.c_str());
            SendDlgItemMessageW(window, IDC_VALUE, EM_SETLIMITTEXT, 255, 0);
            SendDlgItemMessageW(window, IDC_VALUE, EM_SETSEL, 0, -1);
        } else if (d.type == IDD_TAGS) {
            const auto set = [&](int id, const std::string& s) { SetDlgItemTextW(window, id, wide(s).c_str()); };
            set(IDC_TAG_TITLE, d.tags.title); set(IDC_TAG_ARTIST, d.tags.artist); set(IDC_TAG_ALBUM, d.tags.album);
            if (d.tags.track) SetDlgItemInt(window, IDC_TAG_TRACK, d.tags.track, FALSE);
            if (d.tags.disc) SetDlgItemInt(window, IDC_TAG_DISC, d.tags.disc, FALSE);
            if (d.cn) {
                SetDlgItemTextW(window, IDC_LABEL_TITLE, L"曲名"); SetDlgItemTextW(window, IDC_LABEL_ARTIST, L"艺人");
                SetDlgItemTextW(window, IDC_LABEL_ALBUM, L"专辑"); SetDlgItemTextW(window, IDC_LABEL_TRACK, L"曲序");
                SetDlgItemTextW(window, IDC_LABEL_DISC, L"碟号");
            }
        } else {
            for (const auto& label : d.labels) SendDlgItemMessageW(window, IDC_CHOICES, LB_ADDSTRING, 0, LPARAM(label.c_str()));
            if (!d.allow_entire) ShowWindow(GetDlgItem(window, IDC_ENTIRE), SW_HIDE);
            if (d.cn) SetDlgItemTextW(window, IDC_ENTIRE, L"导入整个资料库");
        }
        ui::dialog_init(window, IDOK);
#ifdef IPOD_GUI_REVIEW
        if (!gui_review::pending_dialog.empty()) SetTimer(window, gui_review::capture_dialog, 350, nullptr);
#endif
        return TRUE;
    }
#ifdef IPOD_GUI_REVIEW
    if (msg == WM_TIMER && wp == gui_review::capture_dialog) {
        KillTimer(window, gui_review::capture_dialog);
        SendDlgItemMessageW(window, IDC_CHOICES, LB_SETSEL, TRUE, 1);
        SendDlgItemMessageW(window, IDC_CHOICES, LB_SETSEL, TRUE, 2);
        gui_review::capture(window, gui_review::pending_dialog.c_str());
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
#endif
    INT_PTR styled = 0;
    if (ui::dialog_message(window, msg, wp, lp, styled)) return styled;
    if (msg != WM_COMMAND) return FALSE;
    auto* d = reinterpret_cast<Dialog*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!d) return FALSE;
    if (LOWORD(wp) == IDCANCEL) { EndDialog(window, IDCANCEL); return TRUE; }
    if (LOWORD(wp) == IDC_ENTIRE && d->allow_entire) {
        d->entire = true;
        EndDialog(window, IDOK);
        return TRUE;
    }
    if (LOWORD(wp) != IDOK) return FALSE;
    if (d->type == IDD_INPUT) d->text = get_text(GetDlgItem(window, IDC_VALUE));
    else if (d->type == IDD_TAGS) {
        d->tags = {utf8(get_text(GetDlgItem(window, IDC_TAG_TITLE))), utf8(get_text(GetDlgItem(window, IDC_TAG_ARTIST))),
                   utf8(get_text(GetDlgItem(window, IDC_TAG_ALBUM))), GetDlgItemInt(window, IDC_TAG_TRACK, nullptr, FALSE),
                   GetDlgItemInt(window, IDC_TAG_DISC, nullptr, FALSE)};
    } else if (d->type == IDD_ONE_CHOICE) {
        const auto index=SendDlgItemMessageW(window,IDC_CHOICES,LB_GETCURSEL,0,0);
        if (index!=LB_ERR) d->choices.push_back(int(index));
    } else {
        const auto count = SendDlgItemMessageW(window, IDC_CHOICES, LB_GETSELCOUNT, 0, 0);
        if (count > 0) {
            d->choices.resize(count);
            SendDlgItemMessageW(window, IDC_CHOICES, LB_GETSELITEMS, count, LPARAM(d->choices.data()));
        }
    }
    EndDialog(window, IDOK);
    return TRUE;
}

std::vector<fs::path> choose_files(HWND owner, const wchar_t* filter, bool several) {
    std::vector<wchar_t> paths(65536);
    OPENFILENAMEW f{};
    f.lStructSize = sizeof(f); f.hwndOwner = owner; f.lpstrFile = paths.data(); f.nMaxFile = DWORD(paths.size());
    f.lpstrFilter = filter; f.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (several) f.Flags |= OFN_ALLOWMULTISELECT;
    if (!GetOpenFileNameW(&f)) return {};
    const fs::path base = paths.data();
    const auto names = paths.data() + base.native().size() + 1;
    if (!*names) return {base};
    std::vector<fs::path> result;
    for (const wchar_t* p = names; *p; p += std::wcslen(p)+1) result.push_back(base / p);
    return result;
}

fs::path choose_folder(HWND owner) {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        throw std::runtime_error("Windows folder picker could not start");
    fs::path result;
    FILEOPENDIALOGOPTIONS options{};
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    if (SUCCEEDED(dialog->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                result = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return result;
}

void ensure_host(const fs::path& root) {
    for (const auto& d : connected_shuffles()) {
        if (path_key(fs::weakly_canonical(root)) == path_key(d.root) || below(d.root, root))
            throw std::runtime_error("Keep the application and library outside the connected iPod");
    }
}

enum class Pane { songs, artist, album, playlist, device, folder };
struct Node { Pane kind = Pane::songs; std::string text; fs::path path; bool heading = false; };
struct Row { std::size_t track, entry; };
struct Group { std::string name, detail; std::size_t songs = 0, albums = 0; };
enum class Columns { none, tracks, artists, albums };

class App {
public:
    App(HINSTANCE h, fs::path settings_path, fs::path root, fs::path fake, bool smoke)
        : instance(h), config(std::move(settings_path)), settings(load_settings(config, root)),
          simulation(std::move(fake)), smoke_test(smoke) {
        ensure_host(config.parent_path());
        ensure_host(settings.library_root);
        library = std::make_shared<Library>(settings.library_root);
        collapsed_folders.insert(settings.collapsed_playlist_folders.begin(),settings.collapsed_playlist_folders.end());
        cn = settings.ui_language.empty() ? PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE : settings.ui_language == "zh";
        configure_voiceover();
    }
    ~App() {
        if (job.joinable()) job.join();
        release_fonts();
        for (auto list:{check_rows,song_rows}) if (list) ImageList_Destroy(list);
    }

    static LRESULT CALLBACK dispatch(HWND w, UINT message, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(w, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->window = w;
            SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(w, message, wp, lp);
        try { return self->message(message, wp, lp); }
        catch (const std::exception& error) {
            self->error(diagnostic(error_text(error)));
            return message == WM_CREATE ? -1 : 0;
        }
    }
    int exit_code = 0;

    void size_initial_window(int width = 960, int height = 660) {
        auto rect=outer_size(width,height,dpi);
        MONITORINFO monitor{}; monitor.cbSize=sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor)) {
            const auto& work=monitor.rcWork;
            const auto w=std::min(rect.right-rect.left,work.right-work.left);
            const auto h=std::min(rect.bottom-rect.top,work.bottom-work.top);
            SetWindowPos(window,nullptr,work.left+(work.right-work.left-w)/2,
                         work.top+(work.bottom-work.top-h)/2,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        }
    }

    void focus_start() {
        if (!loading_library && IsWindowVisible(welcome_itunes)) SetFocus(welcome_itunes);
    }

    bool keyboard(const MSG& message) {
        if (busy || (message.message!=WM_KEYDOWN && message.message!=WM_SYSKEYDOWN)) return false;
        const auto key=message.wParam;
        const auto focus=GetFocus();
        const bool ctrl=GetKeyState(VK_CONTROL)<0, shift=GetKeyState(VK_SHIFT)<0, alt=GetKeyState(VK_MENU)<0;
        unsigned action=0;
        if (batch_mode && !alt) {
            if (key==VK_ESCAPE) action=batch_cancel;
            if (key==VK_DELETE && !ctrl && !shift) action=batch_delete;
            if (key=='A' && ctrl && !shift) action=batch_all;
            if (action) {
                SendMessageW(window,WM_COMMAND,action,0);
                return true;
            }
        }
        if (ctrl && !alt) {
            if (key=='N' && shift) action=new_playlist;
            else if (key=='O' && !shift) action=view.kind==Pane::playlist?playlist_files:import_files;
            else if (key=='I' && !shift && focus==songs) action=edit_tags;
            else if (key=='F' && !shift && IsWindowVisible(query)) {
                SetFocus(query); SendMessageW(query,EM_SETSEL,0,-1); return true;
            } else if (key=='A' && !shift && focus==songs && !grouped() && !rows.empty()) {
                ListView_SetItemState(songs,-1,LVIS_SELECTED,LVIS_SELECTED); return true;
            }
        } else if (alt && !ctrl && focus==songs && can_reorder()) {
            if (key==VK_UP || key==VK_DOWN) action=key==VK_UP?move_entries_up:move_entries_down;
        } else if (!ctrl && !alt) {
            if ((key==VK_APPS || (key==VK_F10 && shift)) && (focus==songs || focus==side)) {
                SendMessageW(window,WM_CONTEXTMENU,WPARAM(focus),-1); return true;
            }
            if (!batch_mode && !shift && focus==side && view.kind==Pane::playlist) {
                if (key==VK_F2) action=rename_playlist;
                else if (key==VK_DELETE) action=delete_playlist;
            } else if (!shift && focus==songs && key==VK_DELETE && !grouped()) {
                if (view.kind==Pane::playlist) action=remove_entries;
                else if (library_tracks_page()) action=delete_track;
            }
        }
        if (!action) return false;
        SendMessageW(window,WM_COMMAND,action,0);
        return true;
    }

private:
    HINSTANCE instance;
    HWND window = nullptr, side = nullptr, songs = nullptr, query = nullptr, pane_title = nullptr, pane_note = nullptr,
         back_button = nullptr, itunes_button = nullptr, import_button = nullptr, folder_button = nullptr,
         playlist_add = nullptr, playlist_add_tip = nullptr, playlist_files_button = nullptr,
         playlist_library_button = nullptr, playlist_manage_button = nullptr,
         playlist_select_button = nullptr, playlist_expand_button = nullptr, batch_title = nullptr, batch_count = nullptr,
         batch_all_button = nullptr, batch_none_button = nullptr, batch_delete_button = nullptr,
         batch_cancel_button = nullptr, batch_results = nullptr,
         playlist_empty_title = nullptr, playlist_empty_note = nullptr,
         welcome_title = nullptr, welcome_note = nullptr, welcome_itunes = nullptr, welcome_files = nullptr,
         welcome_browse = nullptr,
         device_name = nullptr, device_model = nullptr, device_status = nullptr, sync_heading = nullptr,
         device_actions_button = nullptr, checklist = nullptr, list_note = nullptr, list_import = nullptr,
         voice_heading = nullptr, voice_check = nullptr, locale = nullptr, convert_check = nullptr, convert_rate = nullptr,
         size_label = nullptr, size_value = nullptr, usage_note = nullptr, sync_button = nullptr, eject_button = nullptr,
         play_button = nullptr, slider = nullptr;
    HFONT font = nullptr, title_font = nullptr, device_font = nullptr, section_font = nullptr, small_font = nullptr,
          caption_font = nullptr;
    HIMAGELIST check_rows = nullptr, song_rows = nullptr;
    UINT dpi = 96;
    bool ready = false;
    // Painted regions, in client pixels.
    RECT sidebar_area{}, status_area{}, player_area{}, player_text{}, elapsed_box{}, total_box{}, progress_box{},
         device_art{}, rules[4]{}, capacity_bar{}, search_frame{}, search_icon{}, card{}, card_icon{}, splitter_area{};
    bool splitting = false;
    int splitter_offset = 0, previous_sidebar = 0;
    std::optional<SyncCapacity> capacity_forecast;
    bool capacity_dirty = true;
    CataloguePtr catalogue;
    InventoryPtr inventory;
    std::wstring inventory_error, capacity_error;
    fs::path config;
    Settings settings;
    fs::path simulation, detected_itunes;
    bool cn = false, smoke_test = false, busy = false, rendering = false, importing = false, loading_library = false;
    // A sync or direct add is encoding AAC copies; the sync button then cancels it.
    bool converting = false;
    std::atomic_bool conversion_cancelled{false};
    double work_fraction = -1;
    std::wstring status_text;
    std::shared_ptr<Library> library;
    std::optional<Device> target;
    std::thread job;
    // Kit installer state: the next sync resumes the one that started the installer.
    bool voiceover_resume = false;
    unsigned long install_code = 0;
#ifdef IPOD_GUI_REVIEW
    int gui_review_voice_dialogs = 0, gui_review_voice_phase = 0;
    unsigned main_paints = 0;
    double main_paint_ms = 0, initial_library_ms = 0;
    bool profile_resize = false;
    gui_stress::Timings resize_profile;
    std::vector<std::string> gui_review_device_files;
#endif
    std::vector<Track> tracks;
    std::vector<std::uint64_t> track_sizes;
    std::vector<Playlist> playlists;
    std::vector<fs::path> playlist_folders;
    bool batch_mode = false;
    std::set<std::string> playlist_selection;
    fs::path playlist_anchor;
    std::vector<std::size_t> batch_rows;
    std::set<std::string> collapsed_folders;
    HTREEITEM pressed_playlist = nullptr, playlist_drop_item = nullptr;
    POINT playlist_press{};
    WPARAM playlist_modifiers = 0;
    std::vector<fs::path> moving_playlists;
    std::vector<Row> rows;
    std::vector<Group> groups;
    std::size_t playlist_total = 0;
    std::uint64_t playlist_bytes = 0;
    Columns columns_shown = Columns::none;
    std::array<std::array<int,5>,3> column_widths{};
    std::map<HTREEITEM, Node> nodes;
    HTREEITEM playlist_heading = nullptr;
    HTREEITEM tipped_playlist = nullptr;
    std::wstring playlist_tip_text;
    std::map<std::string, std::size_t> indexes;
    Node view;
    Playback playback;
    HWND last_focus = nullptr;
    fs::path playing_path, playing_relative;  // the second only means something while the first is set
    std::wstring playing_title, playing_artist;
    int sort_column = -1;
    bool ascending = true;
    int dragging = -1;
#ifdef IPOD_GUI_REVIEW
    int gallery_step = 0;
#endif

    const wchar_t* tr(const wchar_t* en, const wchar_t* zh) const { return cn ? zh : en; }
    int px(int dip) const { return ui::scale(dip,dpi); }
    float pxf(float dip) const { return ui::scalef(dip,dpi); }
    RECT outer_size(int width, int height, UINT at_dpi) const {
        RECT r{0,0,ui::scale(width,at_dpi),ui::scale(height,at_dpi)};
        AdjustWindowRectExForDpi(&r,WS_OVERLAPPEDWINDOW,TRUE,0,at_dpi);
        return r;
    }
    bool grouped() const { return (view.kind==Pane::artist || view.kind==Pane::album) && view.text.empty(); }
    void say(const std::wstring& msg) {
        status_text = msg;
        if (window) InvalidateRect(window,&status_area,FALSE);
    }
    void error(const std::wstring& msg) {
#ifdef IPOD_GUI_REVIEW
        if (gui_review::active() || gui_review::gallery || gui_review::voice_review || gui_review::stress ||
            !gui_review::music_file.empty()) {
            write_atomic(gui_review::output/"error.txt",utf8(msg));
            exit_code=1; PostQuitMessage(1);
            return;
        }
#endif
        if (smoke_test && library) { write_atomic(library->cache / "gui-smoke-error.txt", utf8(msg)); exit_code = 1; PostQuitMessage(1); }
        else notice(instance, window, Notice::error, tr(L"iPod Manager", L"iPod 管理器"),
                    tr(L"Something went wrong", L"出现问题"), msg, tr(L"OK", L"确定"));
    }
    // Warning-style confirmation; Cancel starts focused. action names the primary button.
    bool confirm(const std::wstring& msg, const std::wstring& action = {}) {
        return notice(instance, window, Notice::warning, tr(L"iPod Manager", L"iPod 管理器"), msg, {},
                      action.empty() ? std::wstring(tr(L"OK", L"确定")) : action, tr(L"Cancel", L"取消"));
    }
    bool prompt(Dialog& d) {
        d.cn = cn;
        return DialogBoxParamW(instance, MAKEINTRESOURCEW(d.type), window, dialog_proc, LPARAM(&d)) == IDOK;
    }
    HWND control(const wchar_t* cls, int id, DWORD style, const wchar_t* name = L"", HWND parent = nullptr) {
        const auto h = CreateWindowExW(0, cls, name, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
             parent?parent:window, reinterpret_cast<HMENU>(INT_PTR(id)), instance, nullptr);
        if (!h) throw std::runtime_error("Could not create a Windows control");
        return h;
    }
    HWND pushbutton(int id, HWND parent = nullptr) {
        const auto h=control(L"BUTTON",id,BS_OWNERDRAW|WS_TABSTOP,L"",parent);
        ui::track_hover(h);
        return h;
    }

    void menus() {
        auto bar = CreateMenu();
        const auto add = [&](const wchar_t* title, std::initializer_list<std::pair<int, const wchar_t*>> entries) {
            auto popup = CreatePopupMenu();
            for (auto [id, label] : entries) {
                if (id) AppendMenuW(popup, MF_STRING, id, label);
                else AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
            }
            AppendMenuW(bar, MF_POPUP, UINT_PTR(popup), title);
        };
        add(tr(L"&File", L"文件(&F)"), {{import_itunes,tr(L"Import from iTunes…",L"从 iTunes 导入…")},
            {browse_itunes,tr(L"Choose iTunes library file…",L"选择 iTunes 资料库文件…")},
            {import_files,tr(L"Import songs…",L"导入音乐…")},
            {import_folder,tr(L"Import music folder…",L"导入音乐文件夹…")},
            {import_playlist,tr(L"Import M3U playlist…",L"导入 M3U 歌单…")},
            {0,L""},{choose_library,tr(L"Library location…",L"资料库位置…")}});
        add(tr(L"&Edit", L"编辑(&E)"), {{edit_tags,tr(L"Track info…\tCtrl+I",L"曲目信息…\tCtrl+I")},
            {delete_track,tr(L"Delete track from library…",L"从资料库删除曲目…")},{0,L""},
            {new_playlist,tr(L"New playlist…\tCtrl+Shift+N",L"新建歌单…\tCtrl+Shift+N")},
            {playlist_files,tr(L"Add music to current playlist…",L"向当前歌单添加音乐…")},
            {playlist_library,tr(L"Add from library to current playlist…",L"从资料库添加到当前歌单…")},
            {add_to_playlist,tr(L"Add selected songs to playlist…",L"将所选曲目添加到歌单…")},
            {remove_entries,tr(L"Delete selected playlist songs…",L"删除歌单中所选曲目…")},
            {rename_playlist,tr(L"Rename playlist…",L"重命名歌单…")},{delete_playlist,tr(L"Delete playlist…",L"删除歌单…")}});
        add(tr(L"&View",L"视图(&V)"), {{english,L"English"},{chinese,L"简体中文"}});
        add(tr(L"&Device",L"设备(&D)"), {{refresh_device,tr(L"Check for shuffle",L"检测 shuffle")},
            {add_to_device,tr(L"Add selected songs to shuffle…",L"将所选曲目添加到 shuffle…")},
            {device_import,tr(L"Import from shuffle…",L"从 shuffle 导入…")},
            {restore,tr(L"Recover interrupted sync…",L"恢复中断的同步…")},{eject_device,tr(L"Eject shuffle",L"弹出 shuffle")},
            {0,L""},{locate_voiceover,tr(L"Apple VoiceOver Kit location…",L"Apple VoiceOver Kit 位置…")}});
        add(tr(L"&Help",L"帮助(&H)"), {{about,tr(L"About iPod Manager",L"关于 iPod 管理器")}});
        CheckMenuRadioItem(bar,english,chinese,cn?chinese:english,MF_BYCOMMAND);
        auto old = GetMenu(window);
        SetMenu(window,bar);
        if (old) DestroyMenu(old);
        DrawMenuBar(window);
    }

    void release_fonts() {
        for (auto f:{font,title_font,device_font,section_font,small_font,caption_font}) if (f) DeleteObject(f);
        font=title_font=device_font=section_font=small_font=caption_font=nullptr;
    }

    RECT playlist_add_bounds(const RECT& heading,const RECT& area,int slot=0) const {
        // Equal insets preserve the row's center when the scaled row and button
        // sizes round to different pixel parities.
        const auto size=area.right-area.left<px(142)?20:23;
        const LONG inset=std::max<LONG>(0,(heading.bottom-heading.top-px(size))/2);
        const LONG top=heading.top+inset, bottom=heading.bottom-inset;
        const LONG right=slot==2?px(3)+bottom-top:area.right-px(5)-slot*(bottom-top+px(2));
        return {right-(bottom-top),top,right,bottom};
    }

    void position_playlist_add() {
        if (!playlist_add || rendering) return;
        RECT heading{}, area{};
        GetClientRect(side,&area);
        const bool show=playlist_heading && TreeView_GetItemRect(side,playlist_heading,&heading,FALSE) &&
            heading.top>=area.top && heading.bottom<=area.bottom;
        int slot=0;
        for (auto button:{playlist_add,playlist_select_button,playlist_expand_button}) {
            const bool visible=(GetWindowLongPtrW(button,GWL_STYLE)&WS_VISIBLE)!=0;
            if (!show) { if (visible) ShowWindow(button,SW_HIDE); continue; }
            const auto bounds=playlist_add_bounds(heading,area,slot++);
            RECT old{};
            GetWindowRect(button,&old);
            MapWindowPoints(nullptr,side,reinterpret_cast<POINT*>(&old),2);
            if (!visible || !EqualRect(&old,&bounds))
                SetWindowPos(button,nullptr,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
                             SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
        }
    }

    static LRESULT CALLBACK navigation_proc(HWND h, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        auto& app=*reinterpret_cast<App*>(data);
        if (message==WM_NCDESTROY) RemoveWindowSubclass(h,navigation_proc,id);
        if (message==WM_COMMAND && (HWND(lp)==app.playlist_add || HWND(lp)==app.playlist_select_button ||
                                   HWND(lp)==app.playlist_expand_button))
            return SendMessageW(app.window,message,wp,lp);
        if (message==WM_DRAWITEM) {
            const auto button=reinterpret_cast<DRAWITEMSTRUCT*>(lp)->hwndItem;
            if (button==app.playlist_add || button==app.playlist_select_button || button==app.playlist_expand_button)
                return SendMessageW(app.window,message,wp,lp);
        }
        try {
            const POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if ((message==WM_LBUTTONDOWN || message==WM_LBUTTONDBLCLK) && app.navigation_press(point,wp)) return 0;
            if (message==WM_MOUSEMOVE && app.pressed_playlist) {app.navigation_drag(point);return 0;}
            if (message==WM_LBUTTONUP && app.pressed_playlist) {app.navigation_release(point);return 0;}
            if (message==WM_CAPTURECHANGED) app.pressed_playlist=nullptr;
        } catch (const std::exception& e) {
            app.error(diagnostic(error_text(e)));
            return 0;
        }
        const auto result=DefSubclassProc(h,message,wp,lp);
        switch (message) {
        case WM_MOUSEMOVE:
            app.hover_playlist_name({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            break;
        case WM_MOUSELEAVE: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_KILLFOCUS:
            app.hide_playlist_name();
            break;
        case WM_SIZE: case WM_VSCROLL: case WM_MOUSEWHEEL: case WM_KEYDOWN:
        case TVM_EXPAND: case TVM_SELECTITEM: case TVM_ENSUREVISIBLE:
            app.hide_playlist_name();
            app.position_playlist_add();
            break;
        }
        return result;
    }

    static LRESULT CALLBACK columns_proc(HWND h, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        auto& app=*reinterpret_cast<App*>(data);
        if (message==WM_NCDESTROY) RemoveWindowSubclass(h,columns_proc,id);
        const auto* notice=message==WM_NOTIFY?reinterpret_cast<NMHEADERW*>(lp):nullptr;
        if (!notice || notice->hdr.hwndFrom!=ListView_GetHeader(h) ||
            (notice->hdr.code!=HDN_ENDTRACKW && notice->hdr.code!=HDN_ENDTRACKA &&
             notice->hdr.code!=HDN_DIVIDERDBLCLICKW && notice->hdr.code!=HDN_DIVIDERDBLCLICKA))
            return DefSubclassProc(h,message,wp,lp);
        const auto index=notice->iItem;
        const auto user_width=notice->pitem && (notice->pitem->mask&HDI_WIDTH)?notice->pitem->cxy:-1;
        const auto result=DefSubclassProc(h,message,wp,lp);
        if (app.columns_shown!=Columns::none && index>=0 && index<5) {
            const auto width=user_width>=0?user_width:ListView_GetColumnWidth(h,index);
            app.column_widths[std::size_t(app.columns_shown)-1][index]=std::max(1,MulDiv(width,96,int(app.dpi)));
            PostMessageW(app.window,columns_changed,0,0);
        }
        return result;
    }

    void fonts() {
        NONCLIENTMETRICSW metrics{}; metrics.cbSize=sizeof(metrics);
        LOGFONTW base{};
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS,sizeof(metrics),&metrics,0,dpi)) base=metrics.lfMessageFont;
        else lstrcpyW(base.lfFaceName,L"Segoe UI");
        base.lfQuality=CLEARTYPE_QUALITY;
        const auto make=[&](int size,int weight) {
            auto lf=base; lf.lfHeight=-px(size); lf.lfWeight=weight;
            const auto f=CreateFontIndirectW(&lf);
            if (!f) throw std::runtime_error("Could not create a monitor-scale font");
            return f;
        };
        // The new fonts exist before the old ones are deleted, so their handles differ: a list
        // view ignores WM_SETFONT with an unchanged handle and would keep its old row height.
        const HFONT previous[]={font,title_font,device_font,section_font,small_font,caption_font};
        font=make(13,FW_NORMAL); title_font=make(21,FW_SEMIBOLD); device_font=make(17,FW_SEMIBOLD);
        section_font=make(14,FW_SEMIBOLD); small_font=make(12,FW_NORMAL); caption_font=make(11,FW_NORMAL);
        // Row metrics come from the image lists, so they change before the fonts are applied.
        // Both list views use LVS_SHAREIMAGELISTS, so the app owns these image lists.
        const auto old_checks=check_rows, old_songs=song_rows;
        check_rows=ui::row_metrics(dpi,px(30));
        song_rows=ImageList_Create(1,px(26),ILC_COLOR32,1,0);
        ListView_SetImageList(checklist,check_rows,LVSIL_STATE);
        ListView_SetImageList(songs,song_rows,LVSIL_SMALL);
        for (auto list:{old_checks,old_songs}) if (list) ImageList_Destroy(list);
        for (auto h=GetWindow(window,GW_CHILD); h; h=GetWindow(h,GW_HWNDNEXT)) SendMessageW(h,WM_SETFONT,WPARAM(font),FALSE);
        SendMessageW(playlist_add,WM_SETFONT,WPARAM(font),FALSE);
        SendMessageW(playlist_select_button,WM_SETFONT,WPARAM(font),FALSE);
        SendMessageW(playlist_expand_button,WM_SETFONT,WPARAM(font),FALSE);
        SendMessageW(batch_title,WM_SETFONT,WPARAM(title_font),FALSE);
        SendMessageW(batch_count,WM_SETFONT,WPARAM(small_font),FALSE);
        SendMessageW(playlist_empty_title,WM_SETFONT,WPARAM(device_font),FALSE);
        SendMessageW(playlist_empty_note,WM_SETFONT,WPARAM(small_font),FALSE);
        // A report-view list view never lowers its cached row height (for example after a move
        // to a lower-DPI monitor); switching the view mode makes it measure the rows again.
        for (auto list:{checklist,songs}) { ListView_SetView(list,LV_VIEW_LIST); ListView_SetView(list,LV_VIEW_DETAILS); }
        SendMessageW(pane_title,WM_SETFONT,WPARAM(title_font),FALSE);
        for (auto h:{device_name,welcome_title}) SendMessageW(h,WM_SETFONT,WPARAM(device_font),FALSE);
        for (auto h:{sync_heading,voice_heading}) SendMessageW(h,WM_SETFONT,WPARAM(section_font),FALSE);
        for (auto h:{pane_note,device_status,usage_note,size_label}) SendMessageW(h,WM_SETFONT,WPARAM(small_font),FALSE);
        SendMessageW(ListView_GetHeader(songs),WM_SETFONT,WPARAM(small_font),FALSE);
        ui::style_header(songs,small_font);
        TreeView_SetItemHeight(side,px(30));
        TreeView_SetIndent(side,px(14));
        if (playlist_add_tip) SendMessageW(playlist_add_tip,TTM_SETMAXTIPWIDTH,0,px(440));
        for (auto combo:{locale,convert_rate}) {
            SendMessageW(combo,CB_SETITEMHEIGHT,WPARAM(-1),px(34)-6);
            SendMessageW(combo,CB_SETITEMHEIGHT,0,px(28));
        }
        for (auto f:previous) if (f) DeleteObject(f);
        columns_shown=Columns::none;
        set_columns();
    }

    void controls() {
        const auto current_dpi=GetDpiForWindow(window);
        dpi=current_dpi?current_dpi:96;
        itunes_button=pushbutton(import_itunes);
        import_button=pushbutton(import_files);
        folder_button=pushbutton(import_folder);
        playlist_files_button=pushbutton(playlist_files);
        playlist_library_button=pushbutton(playlist_library);
        playlist_manage_button=pushbutton(manage_playlist);
        back_button=pushbutton(back);
        query=control(L"EDIT",search,ES_AUTOHSCROLL|WS_TABSTOP);
        side=control(WC_TREEVIEWW,tree,TVS_SHOWSELALWAYS|TVS_FULLROWSELECT|TVS_NOHSCROLL|TVS_NOTOOLTIPS|WS_TABSTOP|WS_CLIPCHILDREN);
        SetWindowLongPtrW(side,GWL_EXSTYLE,GetWindowLongPtrW(side,GWL_EXSTYLE)|WS_EX_CONTROLPARENT);
        playlist_add=pushbutton(playlist_new_menu,side);
        playlist_select_button=pushbutton(select_playlists,side);
        playlist_expand_button=pushbutton(toggle_playlist_section,side);
        ShowWindow(playlist_add,SW_HIDE);
        ShowWindow(playlist_select_button,SW_HIDE);
        ShowWindow(playlist_expand_button,SW_HIDE);
        if (!SetWindowSubclass(side,navigation_proc,1,DWORD_PTR(this)))
            throw std::runtime_error("Could not connect the playlist navigation controls");
        playlist_add_tip=CreateWindowExW(0,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                                        CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,window,nullptr,instance,nullptr);
        if (playlist_add_tip) {
            TOOLINFOW tip{};
            tip.cbSize=sizeof(tip);
            tip.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
            tip.hwnd=window;
            tip.lpszText=LPSTR_TEXTCALLBACKW;
            for (auto button:{playlist_add,playlist_select_button}) {
                tip.uId=UINT_PTR(button);
                SendMessageW(playlist_add_tip,TTM_ADDTOOLW,0,LPARAM(&tip));
            }
            const auto name_tip=playlist_name_tool_info();
            SendMessageW(playlist_add_tip,TTM_ADDTOOLW,0,LPARAM(&name_tip));
        }
        songs=control(WC_LISTVIEWW,table,LVS_REPORT|LVS_OWNERDATA|LVS_SHOWSELALWAYS|LVS_SHAREIMAGELISTS|WS_TABSTOP);
        if (!SetWindowSubclass(songs,columns_proc,1,DWORD_PTR(this)))
            throw std::runtime_error("Could not connect the resizable track columns");
        SetWindowTheme(side,L"Explorer",nullptr); SetWindowTheme(songs,L"ItemsView",nullptr);
        TreeView_SetBkColor(side,ui::sidebar);
        TreeView_SetExtendedStyle(side,TVS_EX_DOUBLEBUFFER,TVS_EX_DOUBLEBUFFER);
        ListView_SetExtendedListViewStyle(songs,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_HEADERDRAGDROP);
        checklist=control(WC_LISTVIEWW,device_lists,LVS_REPORT|LVS_NOCOLUMNHEADER|LVS_SINGLESEL|LVS_SHOWSELALWAYS|
                          LVS_SHAREIMAGELISTS|WS_TABSTOP);
        ListView_SetExtendedListViewStyle(checklist,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_CHECKBOXES);
        SetWindowTheme(checklist,L"Explorer",nullptr);
#ifdef IPOD_GUI_REVIEW
        if (!gui_review::legacy_paint)
#endif
        for (auto rows_control:{side,songs,checklist}) ui::full_width_rows(rows_control);
        pane_title=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS|SS_NOPREFIX);
        pane_note=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS|SS_NOPREFIX);
        batch_title=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS|SS_NOPREFIX);
        batch_count=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS|SS_NOPREFIX);
        batch_all_button=pushbutton(batch_all);
        batch_none_button=pushbutton(batch_none);
        batch_delete_button=pushbutton(batch_delete);
        batch_cancel_button=pushbutton(batch_cancel);
        batch_results=control(WC_LISTVIEWW,batch_list,LVS_REPORT|LVS_OWNERDATA|LVS_NOCOLUMNHEADER|
                              LVS_SINGLESEL|WS_TABSTOP);
        SetWindowTheme(batch_results,L"Explorer",nullptr);
        ListView_SetExtendedListViewStyle(batch_results,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_INFOTIP);
        LVCOLUMNW batch_column{};
        batch_column.mask=LVCF_WIDTH;
        batch_column.cx=1;
        ListView_InsertColumn(batch_results,0,&batch_column);
        playlist_empty_title=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS|SS_NOPREFIX);
        playlist_empty_note=control(L"STATIC",0,SS_LEFT|SS_NOPREFIX|SS_EDITCONTROL);
        welcome_title=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS);
        welcome_note=control(L"STATIC",0,SS_LEFT|SS_NOPREFIX|SS_EDITCONTROL);
        welcome_itunes=pushbutton(import_itunes);
        welcome_files=pushbutton(import_files);
        welcome_browse=pushbutton(browse_itunes);
        device_name=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS|SS_NOPREFIX);
        device_model=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS);
        device_status=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS);
        sync_heading=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS);
        device_actions_button=pushbutton(device_actions);
        list_note=control(L"STATIC",0,SS_LEFT|SS_NOPREFIX|SS_EDITCONTROL);
        list_import=pushbutton(import_itunes);
        voice_heading=control(L"STATIC",0,SS_LEFT);
        voice_check=pushbutton(enable_voice);
        size_label=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS);
        size_value=control(L"STATIC",0,SS_RIGHT|SS_ENDELLIPSIS);
        usage_note=control(L"STATIC",0,SS_LEFT|SS_ENDELLIPSIS);
        locale=control(WC_COMBOBOXW,voice_language,CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_TABSTOP|WS_VSCROLL);
        ui::style_combo(locale);
        convert_check=pushbutton(enable_conversion);
        convert_rate=control(WC_COMBOBOXW,conversion_rate,CBS_DROPDOWNLIST|CBS_OWNERDRAWFIXED|CBS_HASSTRINGS|WS_TABSTOP|WS_VSCROLL);
        ui::style_combo(convert_rate);
        for (const auto kbps:conversion_rates)
            SendMessageW(convert_rate,CB_ADDSTRING,0,LPARAM((std::to_wstring(kbps)+L" kbps AAC").c_str()));
        sync_button=pushbutton(apply_sync);
        eject_button=pushbutton(eject_device);
        play_button=pushbutton(play);
        slider=control(TRACKBAR_CLASSW,seek,TBS_HORZ|TBS_NOTICKS|TBS_BOTH|WS_TABSTOP);
        SendMessageW(slider,TBM_SETRANGEMAX,TRUE,1000);
        SendMessageW(slider,TBM_SETPAGESIZE,0,50);
        detect_itunes_file();
        localize();
        fonts();
        DragAcceptFiles(window, TRUE);
        ready=true;
        refresh();
        load_library(true);
    }

    void schedule_review() {
        if (smoke_test) {
            write_atomic(library->cache/L"gui-smoke-ready.txt","The window has applied the initial library.\n");
            SetTimer(window, smoke_timer, 2500, nullptr);
        }
#ifdef IPOD_GUI_REVIEW
        if (gui_review::active()) SetTimer(window,gui_review::open_itunes,600,nullptr);
        if (gui_review::gallery) SetTimer(window,gui_review::gallery_timer,500,nullptr);
        if (gui_review::voice_review) SetTimer(window,gui_review::voice_step,800,nullptr);
        if (gui_review::stress) SetTimer(window,gui_review::stress_start,1500,nullptr);
        if (!gui_review::music_file.empty()) SetTimer(window,gui_review::music_drop,250,nullptr);
#endif
    }

    static constexpr const char* languages[] = {"","en_US","en_GB","en_AU","fr_FR","fr_CA","de_DE","es_ES","es_MX","it_IT","nl_NL",
        "pt_PT","pt_BR","sv_SE","sk_SK","cs_CZ","tr_TR","pl_PL","zh_CN","ja_JP","el_GR","da_DK","no_NO","fi_FI","yue_CN","hu_HU",
        "ko_KR","ro_RO","ru_RU","th_TH"};

    void detect_itunes_file() {
        detected_itunes.clear();
        for (const auto& file:itunes_library_candidates(settings.itunes_source)) {
            std::error_code ec;
            if (fs::is_regular_file(file,ec)) { detected_itunes=file; break; }
        }
    }

    void localize() {
        menus();
        SetWindowTextW(window,tr(L"iPod Manager",L"iPod 管理器"));
        SetWindowTextW(itunes_button,tr(L"Import from iTunes",L"从 iTunes 导入"));
        SetWindowTextW(import_button,tr(L"Import songs",L"导入音乐"));
        SetWindowTextW(folder_button,tr(L"Import folder",L"导入文件夹"));
        SetWindowTextW(playlist_add,tr(L"Add playlist or folder",L"新建歌单或文件夹"));
        SetWindowTextW(playlist_select_button,tr(L"Select multiple playlists",L"选择多个歌单"));
        name_playlist_expander();
        SetWindowTextW(batch_title,tr(L"Select playlists",L"选择歌单"));
        SetWindowTextW(batch_all_button,tr(L"Select all",L"全选"));
        SetWindowTextW(batch_none_button,tr(L"Clear all",L"取消全选"));
        SetWindowTextW(batch_cancel_button,tr(L"Cancel",L"取消"));
        update_batch_selection();
        SetWindowTextW(playlist_files_button,tr(L"Add music",L"添加音乐"));
        SetWindowTextW(playlist_library_button,tr(L"Add from library",L"从资料库添加"));
        SetWindowTextW(playlist_manage_button,tr(L"Manage playlist",L"管理歌单"));
        SendMessageW(query,EM_SETCUEBANNER,TRUE,LPARAM(tr(L"Search",L"搜索")));
        SetWindowTextW(welcome_title,tr(L"Bring in your iTunes music",L"导入你的 iTunes 音乐"));
        SetWindowTextW(welcome_files,tr(L"Import songs…",L"导入音乐…"));
        SetWindowTextW(welcome_browse,tr(L"Choose another library file…",L"选择其他资料库文件…"));
        SetWindowTextW(device_model,tr(L"4th generation",L"第四代"));
        SetWindowTextW(sync_heading,tr(L"Sync selected playlists",L"同步所选歌单"));
        SetWindowTextW(device_actions_button,tr(L"Device actions",L"设备操作"));
        SetWindowTextW(list_note,tr(L"Create a playlist with +, or import playlists from iTunes.",
                                    L"点击 + 新建歌单，或从 iTunes 导入歌单。"));
        SetWindowTextW(list_import,tr(L"Import playlists from iTunes",L"从 iTunes 导入歌单"));
        SetWindowTextW(voice_heading,L"VoiceOver");
        SetWindowTextW(voice_check,tr(L"Enable VoiceOver",L"启用 VoiceOver"));
        SetWindowTextW(convert_check,tr(L"Convert higher bit rate songs to",L"将较高比特率的歌曲转换为"));
        SetWindowTextW(size_label,tr(L"Storage after sync",L"预计同步后占用"));
        SetWindowTextW(sync_button,converting?tr(L"Cancel",L"取消"):tr(L"Apply && Sync",L"应用并同步"));
        SetWindowTextW(eject_button,tr(L"Eject",L"弹出"));
        SetWindowTextW(back_button,L"");
        SetWindowTextW(play_button,L"");
        update_welcome();
        SendMessageW(locale,CB_RESETCONTENT,0,0);
        for (unsigned i=0;i<std::size(languages);++i) {
            std::wstring name;
            if (!i) name=tr(L"Automatic language",L"自动识别语言");
            else {
                auto normalized = wide(languages[i]);
                std::replace(normalized.begin(), normalized.end(), L'_', L'-');
                wchar_t label[128]{};
                if (GetLocaleInfoEx(normalized.c_str(),LOCALE_SLOCALIZEDDISPLAYNAME,label,128)) name = label;
                else name = normalized;
            }
            SendMessageW(locale,CB_ADDSTRING,0,LPARAM(name.c_str()));
            if (settings.voice_language == languages[i]) SendMessageW(locale,CB_SETCURSEL,i,0);
        }
        if (SendMessageW(locale,CB_GETCURSEL,0,0) == CB_ERR) SendMessageW(locale,CB_SETCURSEL,0,0);
        columns_shown=Columns::none;
        if (ready) set_columns();
    }

    void update_welcome() {
        std::wstring note;
        if (!detected_itunes.empty()) {
            note=tr(L"Found your iTunes library. Choose the playlists to copy into this portable library. iTunes and its files are not changed.\n",
                    L"已找到你的 iTunes 资料库。选择要复制到便携资料库的歌单，iTunes 及其文件不会被修改。\n");
            note+=detected_itunes.wstring();
            SetWindowTextW(welcome_itunes,tr(L"Choose playlists to import",L"选择要导入的歌单"));
        } else {
            note=tr(L"No iTunes library was found in your Music folder. Choose an iTunes Library.itl or XML file, or import song files directly.",
                    L"在“音乐”文件夹中没有找到 iTunes 资料库。请选择 iTunes Library.itl 或 XML 文件，或直接导入音乐文件。");
            SetWindowTextW(welcome_itunes,tr(L"Choose iTunes library…",L"选择 iTunes 资料库…"));
        }
        SetWindowTextW(welcome_note,note.c_str());
    }

    void set_columns() {
        const auto wanted=view.kind==Pane::artist&&view.text.empty()?Columns::artists:
                          view.kind==Pane::album&&view.text.empty()?Columns::albums:Columns::tracks;
        if (wanted==columns_shown) return;
        columns_shown=wanted;
        // Each column change repaints the header and the rows on the spot; the new set is
        // painted once at the end instead.
        const bool visible=IsWindowVisible(songs)!=FALSE;
        if (visible) SendMessageW(songs,WM_SETREDRAW,FALSE,0);
        while (ListView_DeleteColumn(songs,0)) {}
        std::vector<std::pair<const wchar_t*,int>> labels;
        if (wanted==Columns::tracks)
            labels={{tr(L"Title",L"曲名"),LVCFMT_LEFT},{tr(L"Artist",L"艺人"),LVCFMT_LEFT},{tr(L"Album",L"专辑"),LVCFMT_LEFT},
                    {tr(L"Track",L"曲序"),LVCFMT_RIGHT},{tr(L"Disc",L"碟号"),LVCFMT_RIGHT}};
        else if (wanted==Columns::artists)
            labels={{tr(L"Artist",L"艺人"),LVCFMT_LEFT},{tr(L"Albums",L"专辑数"),LVCFMT_RIGHT},{tr(L"Songs",L"曲目数"),LVCFMT_RIGHT}};
        else labels={{tr(L"Album",L"专辑"),LVCFMT_LEFT},{tr(L"Artist",L"艺人"),LVCFMT_LEFT},{tr(L"Songs",L"曲目数"),LVCFMT_RIGHT}};
        for (int i=0;i<int(labels.size());++i) {
            LVCOLUMNW column{}; column.mask=LVCF_TEXT|LVCF_WIDTH|LVCF_FMT;
            column.pszText=const_cast<wchar_t*>(labels[i].first); column.cx=px(100); column.fmt=labels[i].second;
            ListView_InsertColumn(songs,i,&column);
        }
        size_columns(false);
        if (visible) {
            SendMessageW(songs,WM_SETREDRAW,TRUE,0);
            RedrawWindow(songs,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        }
    }

    void size_columns(bool can_batch=true) {
        if (columns_shown==Columns::none) return;
        // Use the outer width so a vertical scrollbar appearing after a filter does
        // not resize the columns. User-set widths take priority over automatic ones.
        RECT r{}; GetWindowRect(songs,&r);
        const int width=r.right-r.left-GetSystemMetricsForDpi(SM_CXVSCROLL,dpi)-px(2);
        const auto& manual=column_widths[std::size_t(columns_shown)-1];
        const int track_count=columns_shown==Columns::tracks?5:3;
        const int minimums[3][5]={{96,76,76,44,44},{100,70,70},{102,80,70}};
        const int fixed[3][5]={{0,0,0,64,64},{0,96,96},{0,0,96}};
        const int weights[3][5]={{42,29,29,0,0},{100,0,0},{58,42,0}};
        const auto kind=std::size_t(columns_shown)-1;
        int widths[5]{}, remaining=width, weight=0;
        for (int i=0;i<track_count;++i) {
            widths[i]=px(std::max(minimums[kind][i],manual[i]?manual[i]:fixed[kind][i]));
            remaining-=widths[i];
            if (!manual[i]) weight+=weights[kind][i];
        }
        remaining=std::max(0,remaining);
        bool changed[5]{}, needs_layout=false;
        for (int i=0;i<track_count;++i) {
            if (!manual[i] && weights[kind][i]) {
                const auto share=remaining*weights[kind][i]/weight;
                widths[i]+=share;
                remaining-=share;
                weight-=weights[kind][i];
            }
            changed[i]=ListView_GetColumnWidth(songs,i)!=widths[i];
            needs_layout|=changed[i];
        }
        if (!needs_layout) return;
        const bool batch=can_batch && IsWindowVisible(songs);
        if (batch) SendMessageW(songs,WM_SETREDRAW,FALSE,0);
        for (int i=0;i<track_count;++i) if (changed[i]) ListView_SetColumnWidth(songs,i,widths[i]);
        if (batch) {
            SendMessageW(songs,WM_SETREDRAW,TRUE,0);
            RedrawWindow(songs,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_FRAME);
        }
    }

    int button_width(HWND button, int padding, bool glyph=false) const {
        const auto dc=GetDC(window);
        const auto extent=ui::measure(dc,get_text(button),font);
        ReleaseDC(window,dc);
        return extent.cx+px(padding)+(glyph?px(22):0);
    }

    int sidebar_limit(int width) const {
        return std::clamp(width-px(min_content_width),px(min_sidebar),px(max_sidebar));
    }

    bool welcome_page() const {
        return view.kind==Pane::songs && tracks.empty() && !loading_library;
    }

    void layout() {
        if (!ready || IsIconic(window)) return;
        RECT client{}; GetClientRect(window,&client);
        const int width=client.right, height=client.bottom;
        const bool device=!batch_mode && view.kind==Pane::device;
        if (device) queue_capacity();
        const bool welcome=!batch_mode && welcome_page();
        const bool playlist=view.kind==Pane::playlist;
        const bool has_lists=!playlists.empty();
        const bool player=!loading_library && !welcome && (!device || playback.active());
        const bool drilled=(view.kind==Pane::artist||view.kind==Pane::album) && !view.text.empty();

        // A single deferred batch moves or hides children as a group. Resized controls
        // repaint their text and selection from scratch instead of copying old pixels.
        struct Placement { HWND child; int x, y, w, h; UINT flags; };
        std::vector<Placement> placements;
        placements.reserve(33);
        std::vector<HWND> used;
        used.reserve(22);
        constexpr UINT placement_flags=SWP_NOZORDER|SWP_NOACTIVATE;
        const auto place=[&](HWND child,int x,int y,int w,int h) {
            used.push_back(child);
            const bool shown=(GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE)!=0;
            w=std::max(1,w); h=std::max(1,h);
            RECT old{}; GetWindowRect(child,&old);
            MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&old),2);
            // A combo reports its collapsed height even when its drop-down is sized.
            const bool resized=old.right-old.left!=w || (child!=locale && child!=convert_rate && old.bottom-old.top!=h);
            if (!resized && old.left==x && old.top==y && shown) return;
            UINT flags=placement_flags|(resized?SWP_NOCOPYBITS:0)|(shown?0:SWP_SHOWWINDOW);
#ifdef IPOD_GUI_REVIEW
            if (gui_review::legacy_paint) flags&=~SWP_NOCOPYBITS;
#endif
            placements.push_back({child,x,y,w,h,flags});
        };

        const int preferred=settings.sidebar_width>0?std::clamp(settings.sidebar_width,min_sidebar,max_sidebar):
            width<px(860)?min_sidebar:184;
        const int sidebar_width=std::min(px(preferred),sidebar_limit(width));
        const int status_height=px(28), player_height=player?px(60):0;
        const int bottom=height-status_height-player_height;
        const int main_pad=px(width-sidebar_width<px(580)?20:28);
        const int x=sidebar_width+main_pad, right=width-main_pad, available=right-x;
        sidebar_area={0,0,sidebar_width,height-status_height};
        splitter_area={sidebar_width-px(5),0,sidebar_width+px(5),sidebar_area.bottom};
        status_area={0,sidebar_area.bottom,width,height};
        progress_box={width-px(196),status_area.top+(status_height-px(6))/2,
                      width-px(20),status_area.top+(status_height+px(6))/2};
        player_area={sidebar_width+px(1),bottom,width,bottom+player_height};
        place(side,px(8),px(10),sidebar_width-px(16),status_area.top-px(20));

        const auto button_row=[&](int left,int limit,int top,int height_dip) {
            // Normalized bounds are captured by value so the same row policy also
            // applies to the welcome card's narrower content.
            return [&,left,limit,cursor=left,y=top,height_dip](HWND button,int w) mutable {
                if (cursor!=left && cursor+w>limit) { cursor=left; y+=px(height_dip+8); }
                place(button,cursor,y,std::min(w,limit-cursor),px(height_dip));
                cursor+=w+px(8);
                return y+px(height_dip);
            };
        };

        if (batch_mode) {
            place(batch_title,x,px(20),available,px(32));
            place(batch_count,x,px(54),available,px(19));
            auto actions=button_row(x,right,px(86),32);
            actions(batch_all_button,button_width(batch_all_button,26));
            const int top=actions(batch_none_button,button_width(batch_none_button,26))+px(12);
            const int footer=bottom-px(48), cancel_width=button_width(batch_cancel_button,28);
            const int delete_width=button_width(batch_delete_button,32);
            place(batch_results,x,top,available,footer-top-px(10));
            place(batch_cancel_button,right-cancel_width,footer,cancel_width,px(34));
            place(batch_delete_button,right-cancel_width-px(8)-delete_width,footer,delete_width,px(34));
        } else if (!device) {
            if (welcome) {
                place(pane_title,x,px(20),available,px(32));
                place(pane_note,x,px(54),available,px(18));
                card={x,px(92),x+std::min(available,px(620)),0};
                card_icon={x+px(28),card.top+px(30),x+px(72),card.top+px(74)};
                const int text_x=x+px(92), text_right=card.right-px(28);
                place(welcome_title,text_x,card.top+px(26),text_right-text_x,px(26));
                place(welcome_note,text_x,card.top+px(58),text_right-text_x,px(76));
                auto actions=button_row(text_x,text_right,card.top+px(144),34);
                actions(welcome_itunes,button_width(welcome_itunes,32,true));
                int last=actions(welcome_files,button_width(welcome_files,32,true));
                if (!detected_itunes.empty()) last=actions(welcome_browse,button_width(welcome_browse,24));
                card.bottom=last+px(24);
            } else {
                const int search_width=std::clamp(available/3,px(140),px(240));
                search_frame={right-search_width,px(22),right,px(54)};
                search_icon={search_frame.left+px(12),search_frame.top+px(9),
                             search_frame.left+px(26),search_frame.top+px(23)};
                const int title_width=search_frame.left-x-px(14);
                place(pane_title,x,px(20),title_width,px(32));
                place(pane_note,x,px(54),title_width,px(18));
                place(query,search_frame.left+px(34),search_frame.top+px(8),search_width-px(46),px(17));

                auto actions=button_row(x,right,px(86),32);
                int last=0;
                if (playlist) {
                    actions(playlist_files_button,button_width(playlist_files_button,30,true));
                    actions(playlist_library_button,button_width(playlist_library_button,30,true));
                    last=actions(playlist_manage_button,button_width(playlist_manage_button,26));
                } else {
                    if (drilled) actions(back_button,px(32));
                    actions(itunes_button,button_width(itunes_button,30,true));
                    actions(import_button,button_width(import_button,30,true));
                    last=actions(folder_button,button_width(folder_button,30,true));
                }
                const int table_y=last+px(14);
                if (playlist && rows.empty()) {
                    place(playlist_empty_title,x,table_y+px(24),available,px(26));
                    if (!playlist_total) place(playlist_empty_note,x,table_y+px(56),available,px(42));
                } else place(songs,x-px(8),table_y,available+px(16),bottom-table_y-px(10));
            }
        } else {
            const int dw=std::min(available,px(760)), dright=x+dw;
            const bool compact=bottom<px(574);
            const int top=px(22), art=px(64);
            device_art={x,top,x+art,top+art};
            const int info=x+art+px(16), action_width=button_width(device_actions_button,24);
            const int info_width=dright-action_width-px(12)-info;
            place(device_name,info,top+px(2),info_width,px(26));
            place(device_model,info,top+px(30),info_width,px(19));
            place(device_status,info,top+px(50),info_width,px(18));
            place(device_actions_button,dright-action_width,top,action_width,px(32));
            rules[0]={x,top+art+px(16),dright,top+art+px(17)};
            const int heading_y=rules[0].bottom+px(compact?10:14);
            place(sync_heading,x,heading_y,dw,px(24));

            const int foot_y=bottom-px(48);
            const int sync_w=button_width(sync_button,40,true), eject_w=button_width(eject_button,36,true);
            const int footer_space=dw-sync_w-eject_w-px(24);
            const bool separate_usage=button_width(usage_note,0)>footer_space;
            place(sync_button,dright-sync_w,foot_y,sync_w,px(34));
            place(eject_button,dright-sync_w-px(10)-eject_w,foot_y,eject_w,px(34));
            place(usage_note,x,separate_usage?foot_y-px(25):foot_y+px(8),separate_usage?dw:footer_space,px(20));

            const int bar_y=foot_y-px(separate_usage?38:23), size_y=bar_y-px(22);
            capacity_bar={x,bar_y,dright,bar_y+px(8)};
            place(size_label,x,size_y,dw/2,px(20));
            place(size_value,x+dw/2,size_y,dw-dw/2,px(20));
            rules[2]={x,size_y-px(compact?8:16),dright,size_y-px(compact?8:16)+px(1)};
            // The conversion setting sits on its own row between VoiceOver and the storage bar.
            const int convert_y=rules[2].top-px(compact?42:52);
            const int convert_w=std::min(dw-px(130),button_width(convert_check,38));
            const int rate_x=x+convert_w+px(8);
            place(convert_check,x,convert_y+px(3),convert_w,px(28));
            place(convert_rate,rate_x,convert_y,std::min(px(170),dright-rate_x),px(300));
            rules[3]={x,convert_y-px(compact?8:16),dright,convert_y-px(compact?8:16)+px(1)};
            const int locale_y=rules[3].top-px(compact?42:52);
            const int check_y=compact?locale_y+px(3):locale_y-px(38);
            const int voice_y=(compact?locale_y:check_y)-px(29);
            rules[1]={x,voice_y-px(compact?8:16),dright,voice_y-px(compact?8:16)+px(1)};
            const int check_w=std::min(dw,button_width(voice_check,38));
            const int language_x=compact?x+check_w+px(14):x;
            place(voice_heading,x,voice_y,dw,px(24));
            place(voice_check,x,check_y,check_w,px(28));
            place(locale,language_x,locale_y,dright-language_x,px(300));

            const int list_y=heading_y+px(30);
            if (has_lists) {
                place(checklist,x-px(4),list_y,dw+px(8),rules[1].top-px(9)-list_y);
                const int column=dw+px(8)-GetSystemMetricsForDpi(SM_CXVSCROLL,dpi);
                if (ListView_GetColumnWidth(checklist,0)!=column) ListView_SetColumnWidth(checklist,0,column);
            } else {
                place(list_note,x,list_y,dw,px(32));
                place(list_import,x,list_y+px(35),button_width(list_import,32,true),px(34));
            }
        }

        if (player) {
            const int cy=bottom+player_height/2;
            place(play_button,x,cy-px(18),px(36),px(36));
            const int player_x=x+px(50), text_width=std::clamp(available/4,px(108),px(240));
            player_text={player_x,bottom+px(10),player_x+text_width,bottom+player_height-px(10)};
            const int slider_x=player_text.right+px(62), slider_right=right-px(50);
            elapsed_box={player_text.right+px(7),cy-px(10),slider_x-px(7),cy+px(10)};
            total_box={slider_right+px(8),cy-px(10),right,cy+px(10)};
            place(slider,slider_x,cy-px(12),slider_right-slider_x,px(24));
        }

        for (const auto child:{pane_title,pane_note,query,back_button,itunes_button,import_button,folder_button,
             songs,playlist_files_button,playlist_library_button,playlist_manage_button,playlist_empty_title,
             playlist_empty_note,welcome_title,welcome_note,welcome_itunes,welcome_files,welcome_browse,device_name,
             device_model,device_status,sync_heading,device_actions_button,checklist,list_note,list_import,voice_heading,
             voice_check,locale,convert_check,convert_rate,size_label,size_value,usage_note,sync_button,eject_button,
             play_button,slider,batch_title,batch_count,batch_all_button,batch_none_button,batch_delete_button,batch_cancel_button,batch_results}) {
            if ((GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE) && std::find(used.begin(),used.end(),child)==used.end())
                placements.push_back({child,0,0,0,0,placement_flags|SWP_HIDEWINDOW|SWP_NOMOVE|SWP_NOSIZE});
        }
        if (!placements.empty()) {
            auto batch=BeginDeferWindowPos(int(placements.size()));
            for (const auto& p:placements)
                if (batch) batch=DeferWindowPos(batch,p.child,nullptr,p.x,p.y,p.w,p.h,p.flags);
            if (!batch || !EndDeferWindowPos(batch))
                for (const auto& p:placements) SetWindowPos(p.child,nullptr,p.x,p.y,p.w,p.h,p.flags);
        }
        position_playlist_add();
        if (batch_mode) {
            const int column=std::max(1,available-GetSystemMetricsForDpi(SM_CXVSCROLL,dpi)-px(2));
            if (ListView_GetColumnWidth(batch_results,0)!=column) ListView_SetColumnWidth(batch_results,0,column);
        } else if (!device && !welcome && (!playlist || !rows.empty())) size_columns();
        InvalidateRect(window,nullptr,FALSE);
    }

    void update_title() {
        std::wstring title;
        if (view.kind==Pane::playlist||view.kind==Pane::folder) title=view.path.stem().wstring();
        else if (!view.text.empty()) title=wide(view.text);
        else title=view.kind==Pane::artist?tr(L"Artists",L"艺人"):view.kind==Pane::album?tr(L"Albums",L"专辑"):tr(L"Songs",L"曲目");
        SetWindowTextW(pane_title,title.c_str());
        std::wstring note;
        if (grouped()) {
            note=std::to_wstring(groups.size())+(view.kind==Pane::artist?tr(L" artists",L" 位艺人"):tr(L" albums",L" 张专辑"));
        } else {
            std::uint64_t bytes=playlist_bytes;
            const bool playlist=view.kind==Pane::playlist;
            const auto total=playlist?playlist_total:rows.size();
            if (!playlist) for (const auto& row:rows) bytes+=track_sizes[row.track];
            if (playlist && rows.size()!=total) note=std::to_wstring(rows.size())+L" / ";
            note+=std::to_wstring(total)+(cn?L" 首":total==1?L" song":L" songs")+L"  ·  "+amount(bytes);
            if (playlist) {
                note+=sort_column>=0?tr(L"  ·  sorted view",L"  ·  已排序视图"):tr(L"  ·  playlist order",L"  ·  歌单顺序");
                SetWindowTextW(playlist_empty_title,playlist_total?tr(L"No songs match your search",L"没有符合搜索条件的曲目"):
                    tr(L"This playlist has no music",L"此歌单暂无音乐"));
                SetWindowTextW(playlist_empty_note,tr(L"Drop music files or folders here, or choose Add music.",
                                                     L"将音乐文件或文件夹拖到这里，或点击“添加音乐”。"));
            }
        }
        SetWindowTextW(pane_note,note.c_str());
    }

    void paint() {
#ifdef IPOD_GUI_REVIEW
        const auto paint_start=gui_stress::now_ms();
        ++main_paints;
#endif
        PAINTSTRUCT ps{}; const auto dc=BeginPaint(window,&ps);
        RECT client{}; GetClientRect(window,&client);
        HDC buffered=nullptr;
        const auto buffer=BeginBufferedPaint(dc,&ps.rcPaint,BPBF_TOPDOWNDIB,nullptr,&buffered);
        const auto draw=buffer?buffered:dc;
        const bool device=!batch_mode && view.kind==Pane::device;
        const bool welcome=IsWindowVisible(welcome_title)!=FALSE;
        ui::fill(draw,client,ui::paper);
        ui::fill(draw,sidebar_area,ui::sidebar);
        ui::fill(draw,{sidebar_area.right,0,sidebar_area.right+px(1),sidebar_area.bottom},splitting?ui::accent:ui::divider);
        ui::fill(draw,status_area,ui::chrome);
        ui::fill(draw,{0,status_area.top,client.right,status_area.top+1},ui::divider);
        const bool player=IsWindowVisible(play_button)!=FALSE;
        if (player) ui::fill(draw,{player_area.left,player_area.top,player_area.right,player_area.top+1},ui::divider);
        {
            ui::Canvas canvas(draw,client);
            if (device) {
                ui::shuffle(canvas,device_art);
                for (const auto& rule:rules) canvas.round(rule,0,ui::divider);
                const int height=capacity_bar.bottom-capacity_bar.top;
                canvas.round(capacity_bar,height/2.f,ui::track);
                if (target && target->capacity) {
                    const auto total=capacity_forecast?capacity_forecast->total:target->capacity;
                    const auto bytes=capacity_forecast?capacity_forecast->final_used:
                        target->capacity-std::min(target->capacity,target->free);
                    const double share=double(bytes)/double(total);
                    auto used=capacity_bar;
                    if (bytes) {
                        used.right=capacity_bar.left+std::max(height,int((capacity_bar.right-capacity_bar.left)*std::min(1.0,share)));
                        canvas.round(used,height/2.f,capacity_forecast?
                            (capacity_forecast->fits()?ui::accent:ui::warning):ui::faint);
                    }
                }
            } else if (welcome) {
                canvas.round(card,pxf(12),ui::paper,ui::border);
                canvas.circle((card_icon.left+card_icon.right)/2.f,(card_icon.top+card_icon.bottom)/2.f,
                              (card_icon.right-card_icon.left)/2.f,ui::selection);
                auto glyph=card_icon; InflateRect(&glyph,-px(11),-px(11));
                ui::icon(canvas,ui::Icon::itunes,glyph,ui::accent_ink,dpi);
            } else if (IsWindowVisible(query)) {
                ui::field(canvas,search_frame,GetFocus()==query,false,dpi);
                ui::icon(canvas,ui::Icon::search,search_icon,ui::muted,dpi);
            }
            if (importing) ui::progress(canvas,progress_box,work_fraction);
        }
        RECT status_label{px(16),status_area.top,importing?progress_box.left-px(16):client.right-px(16),status_area.bottom};
        ui::text(draw,status_label,status_text,small_font,ui::muted,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
        if (player) {
            auto title_box=player_text; title_box.bottom=(player_text.top+player_text.bottom)/2+px(1);
            auto artist_box=player_text; artist_box.top=title_box.bottom;
            const auto heading=playing_title.empty()?std::wstring(tr(L"Not playing",L"未在播放")):playing_title;
            ui::text(draw,title_box,heading,font,playing_title.empty()?ui::muted:ui::ink,
                     DT_SINGLELINE|DT_BOTTOM|DT_END_ELLIPSIS|DT_NOPREFIX);
            ui::text(draw,artist_box,playing_title.empty()?std::wstring(tr(L"Double-click to play",L"双击曲目即可播放")):playing_artist,
                     small_font,ui::muted,DT_SINGLELINE|DT_TOP|DT_END_ELLIPSIS|DT_NOPREFIX);
            const auto position=playback.active()?playback.position():0, length=playback.active()?playback.duration():0;
            ui::text(draw,elapsed_box,clock_text(position),small_font,ui::muted,DT_SINGLELINE|DT_VCENTER|DT_RIGHT|DT_END_ELLIPSIS);
            ui::text(draw,total_box,clock_text(length),small_font,ui::muted,DT_SINGLELINE|DT_VCENTER|DT_LEFT|DT_END_ELLIPSIS);
        }
        if (buffer) EndBufferedPaint(buffer,TRUE);
        EndPaint(window,&ps);
#ifdef IPOD_GUI_REVIEW
        main_paint_ms+=gui_stress::now_ms()-paint_start;
#endif
    }

    LRESULT draw_item(const DRAWITEMSTRUCT& item) {
        if (item.CtlType==ODT_COMBOBOX) { ui::draw_combo_item(item,font,dpi); return TRUE; }
        if (item.CtlType!=ODT_BUTTON) return FALSE;
        const auto h=item.hwndItem;
        const auto state=ui::item_state(item);
        if (h==voice_check || h==convert_check) {
            const bool checked=h==voice_check?settings.voice_enabled:conversion().enabled;
            ui::check_button(item.hDC,item.rcItem,get_text(h),font,checked,state,ui::paper,dpi);
            return TRUE;
        }
        if (h==play_button) {
            const auto r=item.rcItem;
            HDC buffered=nullptr;
            const auto buffer=BeginBufferedPaint(item.hDC,&r,BPBF_TOPDOWNDIB,nullptr,&buffered);
            const auto draw=buffer?buffered:item.hDC;
            ui::fill(draw,r,ui::paper);
            {
                ui::Canvas canvas(draw,r);
                const float cx=(r.left+r.right)/2.f, cy=(r.top+r.bottom)/2.f, radius=(r.right-r.left)/2.f;
                const auto face=(state&ui::disabled)?ui::track:(state&ui::pressed)?RGB(18,20,23):(state&ui::hot)?RGB(58,62,68):ui::check_fill;
                canvas.circle(cx,cy,radius,face);
                if (state&ui::focused) canvas.circle(cx,cy,radius,ui::none,ui::accent,pxf(2));
                const int g=px(14);
                const bool pause=playback.playing();
                const RECT glyph{int(cx)-g/2+(pause?0:px(1)),int(cy)-g/2,int(cx)+g/2+(pause?0:px(1)),int(cy)+g/2};
                ui::icon(canvas,pause?ui::Icon::pause:ui::Icon::play,glyph,ui::paper,dpi);
            }
            if (buffer) EndBufferedPaint(buffer,TRUE);
            return TRUE;
        }
        if (h==playlist_add || h==playlist_select_button || h==playlist_expand_button) {
            const auto& r=item.rcItem;
            HDC buffered=nullptr;
            const auto buffer=BeginBufferedPaint(item.hDC,&r,BPBF_TOPDOWNDIB,nullptr,&buffered);
            const auto draw=buffer?buffered:item.hDC;
            ui::fill(draw,r,ui::sidebar);
            {
                ui::Canvas canvas(draw,r);
                const float cx=(r.left+r.right)/2.f, cy=(r.top+r.bottom)/2.f, radius=(r.right-r.left)/2.f;
                if (state&(ui::hot|ui::pressed))
                    canvas.circle(cx,cy,radius,state&ui::pressed?RGB(222,229,239):ui::hover);
                else if (h==playlist_select_button && batch_mode) canvas.circle(cx,cy,radius,ui::selection);
                if (state&ui::focused) canvas.circle(cx,cy,radius,ui::none,ui::accent,pxf(2));
                auto glyph=r;
                const LONG inset=std::max<LONG>(0,(r.right-r.left-px(15))/2);
                InflateRect(&glyph,-inset,-inset);
                const auto icon=h==playlist_add?ui::Icon::add:h==playlist_select_button?ui::Icon::select_playlists:
                    settings.playlists_collapsed?ui::Icon::chevron_right:ui::Icon::chevron_down;
                ui::icon(canvas,icon,glyph,
                         state&ui::disabled?ui::faint:ui::accent_ink,dpi);
            }
            if (buffer) EndBufferedPaint(buffer,TRUE);
            return TRUE;
        }
        auto tone=ui::Tone::secondary;
        auto glyph=ui::Icon::none;
        if (h==itunes_button||h==welcome_itunes||h==list_import) { tone=ui::Tone::primary; glyph=ui::Icon::itunes; }
        else if (h==sync_button) { tone=ui::Tone::primary; glyph=ui::Icon::sync; }
        else if (h==batch_delete_button) tone=ui::Tone::primary;
        else if (h==eject_button) glyph=ui::Icon::eject;
        else if (h==import_button||h==welcome_files||h==playlist_files_button) glyph=ui::Icon::add;
        else if (h==folder_button) glyph=ui::Icon::folder;
        else if (h==playlist_library_button) glyph=ui::Icon::song;
        else if (h==device_actions_button||h==playlist_manage_button||h==welcome_browse) tone=ui::Tone::quiet;
        else if (h==back_button) { tone=ui::Tone::quiet; glyph=ui::Icon::chevron_left; }
        ui::button(item.hDC,item.rcItem,get_text(h),font,tone,state,ui::paper,glyph,dpi);
        return TRUE;
    }

    LRESULT draw_navigation(const NMTVCUSTOMDRAW& draw) const {
        if (draw.nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (draw.nmcd.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
        const auto tree_item=reinterpret_cast<HTREEITEM>(draw.nmcd.dwItemSpec);
        const auto found=nodes.find(tree_item);
        if (found==nodes.end()) return CDRF_DODEFAULT;
        const auto& node=found->second;
        const auto dc=draw.nmcd.hdc;
        RECT r=draw.nmcd.rc, client{}; GetClientRect(side,&client);
        r.left=0; r.right=client.right;
        ui::fill(dc,r,ui::sidebar);
        wchar_t title[320]{};
        TVITEMW item{}; item.mask=TVIF_TEXT; item.hItem=tree_item; item.pszText=title; item.cchTextMax=int(std::size(title));
        TreeView_GetItem(side,&item);
        if (node.heading) {
            auto label=r;
            UINT alignment=DT_BOTTOM;
            label.left=px(10);
            if (tree_item==playlist_heading) {
                RECT heading{};
                if (TreeView_GetItemRect(side,tree_item,&heading,FALSE)) label=heading;
                label.left=playlist_add_bounds(label,client,2).right+px(5);
                label.right=playlist_add_bounds(label,client,1).left-px(5);
                alignment=DT_VCENTER;
                ui::Canvas canvas(dc,r);
                if (playlist_drop_item==tree_item)
                    canvas.round(r,pxf(5),ui::none,ui::accent,pxf(1));
            } else label.bottom-=px(5);
            ui::text(dc,label,title,caption_font,ui::muted,DT_SINGLELINE|alignment|DT_END_ELLIPSIS|DT_NOPREFIX);
            return CDRF_SKIPDEFAULT;
        }
        const bool marked=batch_mode && node.kind==Pane::playlist && playlist_selection.count(path_key(node.path));
        const bool selected=batch_mode?marked:tree_item==TreeView_GetSelection(side);
        const bool has_children=TreeView_GetChild(side,tree_item)!=nullptr;
        const int x=navigation_indent(tree_item);
        const int glyph=px(16);
        const auto icon=node.kind==Pane::album?ui::Icon::album:node.kind==Pane::artist?ui::Icon::artists:
            node.kind==Pane::playlist?ui::Icon::playlist:node.kind==Pane::folder?ui::Icon::folder:
            node.kind==Pane::device?ui::Icon::device:ui::Icon::song;
        {
            ui::Canvas canvas(dc,r);
            if (selected) {
                auto pill=r; InflateRect(&pill,-px(1),-px(2));
                canvas.round(pill,pxf(7),ui::selection);
            }
            if (playlist_drop_item==tree_item) canvas.round(r,pxf(6),ui::none,ui::accent,pxf(1));
            const int top=(r.top+r.bottom-glyph)/2;
            const RECT icon_box{x,top,x+glyph,top+glyph};
            if (batch_mode && node.kind==Pane::playlist) ui::check(canvas,icon_box,marked,!busy,dpi,ui::accent);
            else ui::icon(canvas,icon,icon_box,selected?ui::accent_ink:RGB(64,70,78),dpi);
            if (has_children) {
                const bool expanded=(TreeView_GetItemState(side,tree_item,TVIS_EXPANDED)&TVIS_EXPANDED)!=0;
                auto arrow=folder_expander(r,client);
                InflateRect(&arrow,-px(5),-px(5));
                ui::icon(canvas,expanded?ui::Icon::chevron_down:ui::Icon::chevron_right,arrow,ui::muted,dpi);
            }
        }
        r.left=x+glyph+px(10); r.right-=px(has_children?26:8);
        ui::text(dc,r,title,node.kind==Pane::playlist||node.kind==Pane::folder?small_font:font,
                 selected?ui::accent_ink:ui::ink,DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
        return CDRF_SKIPDEFAULT;
    }

    RECT folder_expander(const RECT& row,const RECT& client) const {
        const int size=px(22), top=(row.top+row.bottom-size)/2, right=client.right-px(4);
        return {right-size,top,right,top+size};
    }

    // Song and group rows are painted entirely here so selection and hover match the sidebar
    // pill, and the theme's column-detail lines never appear in the body.
    LRESULT draw_songs(NMLVCUSTOMDRAW& draw) {
        const auto dc=draw.nmcd.hdc;
        RECT client{}; GetClientRect(songs,&client);
        if (draw.nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW|CDRF_NOTIFYPOSTPAINT;
        if (draw.nmcd.dwDrawStage==CDDS_POSTPAINT) {
            const int count=ListView_GetItemCount(songs);
            RECT last{}; int bottom=client.top;
            if (count>0 && ListView_GetItemRect(songs,count-1,&last,LVIR_BOUNDS)) bottom=std::max<int>(bottom,last.bottom);
            else if (count==0) {
                if (const auto header=ListView_GetHeader(songs)) { RECT hr{}; GetWindowRect(header,&hr); bottom=hr.bottom-hr.top; }
            }
            if (bottom<client.bottom) ui::fill(dc,{client.left,bottom,client.right,client.bottom},ui::paper);
            return CDRF_DODEFAULT;
        }
        if (draw.nmcd.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
        const int i=int(draw.nmcd.dwItemSpec);
        RECT r{}; ListView_GetItemRect(songs,i,&r,LVIR_BOUNDS);
        const int origin=r.left;
        r.left=client.left; r.right=client.right;
        ui::fill(dc,r,ui::paper);
        const bool selected=(ListView_GetItemState(songs,i,LVIS_SELECTED)&LVIS_SELECTED)!=0;
        const bool focused=GetFocus()==songs;
        bool hot=ui::row_hot(songs,i);
#ifdef IPOD_GUI_REVIEW
        if (gui_review::legacy_paint) hot=(draw.nmcd.uItemState&CDIS_HOT)!=0;
#endif
        // Compared by library-relative path: music_file() validates the path on disk, which a
        // row paint must not do.
        const bool playing=!grouped() && std::size_t(i)<rows.size() && !playing_path.empty() &&
            tracks[rows[i].track].relative==playing_relative;
        if (selected || hot) {
            ui::Canvas canvas(dc,r);
            auto pill=r; InflateRect(&pill,-px(2),-px(1));
            canvas.round(pill,pxf(6),selected?(focused?ui::selection:RGB(232,235,240)):ui::hover);
        }
        if (selected && focused && (ListView_GetItemState(songs,i,LVIS_FOCUSED)&LVIS_FOCUSED) &&
            ListView_GetSelectedCount(songs)>1) {
            ui::Canvas canvas(dc,r);
            auto pill=r; InflateRect(&pill,-px(2),-px(1));
            canvas.round(pill,pxf(6),ui::none,ui::selection_edge,pxf(1));
        }
        const auto header=ListView_GetHeader(songs);
        const int columns=header?Header_GetItemCount(header):0;
        for (int c=0;c<columns;++c) {
            RECT box{};
            if (!Header_GetItemRect(header,c,&box)) continue;
            box.left+=origin; box.right+=origin; box.top=r.top; box.bottom=r.bottom;
            LVCOLUMNW column{}; column.mask=LVCF_FMT; ListView_GetColumn(songs,c,&column);
            const bool right=(column.fmt&LVCFMT_JUSTIFYMASK)==LVCFMT_RIGHT;
            box.left+=px(8); box.right-=px(8);
            if (box.right<=box.left) continue;
            if (c==0 && playing && box.right-box.left>px(24)) {
                const int size=px(12), top=(box.top+box.bottom-size)/2;
                ui::Canvas canvas(dc,r);
                ui::icon(canvas,playback.playing()?ui::Icon::play:ui::Icon::pause,
                         {box.left,top,box.left+size,top+size},ui::accent,dpi);
                canvas.flush();
                box.left+=size+px(6);
            }
            std::string value;
            if (grouped()) { if (std::size_t(i)<groups.size()) value=group_cell(groups[i],c); }
            else if (std::size_t(i)<rows.size()) value=cell(rows[i],c);
            ui::text(dc,box,wide(value),font,playing?ui::accent_ink:c==0||grouped()?ui::ink:RGB(58,64,72),
                     DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX|(right?DT_RIGHT:DT_LEFT));
        }
        return CDRF_SKIPDEFAULT;
    }

    LRESULT draw_checklist(NMLVCUSTOMDRAW& draw) {
        if (draw.nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (draw.nmcd.dwDrawStage!=CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
        const int i=int(draw.nmcd.dwItemSpec);
        if (i<0 || std::size_t(i)>=playlists.size()) return CDRF_DODEFAULT;
        RECT r{}; ListView_GetItemRect(checklist,i,&r,LVIR_BOUNDS);
        RECT client{}; GetClientRect(checklist,&client);
        r.left=client.left; r.right=client.right;
        ui::Row row;
        row.name=playlist_label(playlists[i]);
        const auto size=playlists[i].tracks.size();
        row.detail=std::to_wstring(size)+(cn?L" 首":size==1?L" song":L" songs");
        row.checked=ListView_GetCheckState(checklist,i)!=FALSE;
        row.focused=GetFocus()==checklist && (ListView_GetItemState(checklist,i,LVIS_FOCUSED)&LVIS_FOCUSED);
        row.enabled=!busy;
        ui::check_row(draw.nmcd.hdc,r,row,font,font,ui::paper,dpi);
        return CDRF_SKIPDEFAULT;
    }

    static std::wstring playlist_label(const Playlist& p) {
        std::wstring label;
        for (const auto& part:p.relative.parent_path()) label+=part.wstring()+L" › ";
        return label+p.relative.stem().wstring();
    }

    HTREEITEM insert(HTREEITEM parent, const std::wstring& label, Node node) {
        TVINSERTSTRUCTW item{};
        item.hParent=parent; item.hInsertAfter=TVI_LAST; item.item.mask=TVIF_TEXT;
        item.item.pszText=const_cast<wchar_t*>(label.c_str());
        auto h=TreeView_InsertItem(side,&item);
        if (h) nodes[h]=std::move(node);
        return h;
    }

    // Reads the library again and rebuilds the sidebar and lists. Callers that changed only
    // playlists (or nothing in the library) pass false: reading every track's tags is the
    // slow part, about 2.3 s for 10,000 songs on this PC.
    void reload(bool tracks_changed=true) {
        if (tracks_changed) assign_tracks(library->tracks());
        playlists=library->playlists();
        playlist_folders=library->playlist_folders();
        rebuild_library();
    }

    void assign_tracks(std::vector<Track> loaded, CataloguePtr prepared = {}) {
        catalogue = prepared ? std::move(prepared) : sync_catalogue(*library, loaded);
        tracks=std::move(loaded);
        track_sizes.clear();
        indexes.clear();
        for (std::size_t i=0;i<tracks.size();++i) {
            track_sizes.push_back(tracks[i].bytes);
            indexes[path_key(tracks[i].relative)]=i;
        }
    }

    void load_library(bool initial) {
#ifdef IPOD_GUI_REVIEW
        if (initial) initial_library_ms=gui_stress::now_ms();
#endif
        loading_library=true;
        layout();
        start(tr(L"Loading library…",L"正在加载资料库…"),[this,initial]{
            auto loaded=library->tracks();
        auto prepared=sync_catalogue(*library,loaded);
            auto lists=library->playlists();
            auto folders=library->playlist_folders();
            return [this,initial,prepared=std::move(prepared),loaded=std::move(loaded),lists=std::move(lists),folders=std::move(folders)]() mutable {
                assign_tracks(std::move(loaded),std::move(prepared));
                playlists=std::move(lists);
                playlist_folders=std::move(folders);
                loading_library=false;
                rebuild_library();
                if (initial) {
#ifdef IPOD_GUI_REVIEW
                    initial_library_ms=gui_stress::now_ms()-initial_library_ms;
#endif
                    if (GetActiveWindow()==window) focus_start();
                    schedule_review();
                }
            };
        });
    }

    static std::string nav_key(const Node& node) {
        return std::to_string(int(node.kind))+(node.heading?"/heading/":"/")+path_key(node.path);
    }

    bool navigation_expanded(HTREEITEM item) const {
        for (auto parent=TreeView_GetParent(side,item);parent;parent=TreeView_GetParent(side,parent))
            if (!(TreeView_GetItemState(side,parent,TVIS_EXPANDED)&TVIS_EXPANDED)) return false;
        return true;
    }

    std::vector<std::string> sidebar_anchors(const std::vector<PlaylistMove>& moves) const {
        const auto top=TreeView_GetFirstVisible(side);
        if (!top) return {};
        std::vector<std::string> anchors;
        const auto remember=[&](HTREEITEM item) {
            const auto found=nodes.find(item);
            if (found==nodes.end()) return;
            auto node=found->second;
            node.path=moved_playlist_path(node.path,moves);
            anchors.push_back(nav_key(node));
        };
        for (auto item=top;item;item=TreeView_GetNextVisible(side,item)) remember(item);
        for (auto item=TreeView_GetPrevVisible(side,top);item;item=TreeView_GetPrevVisible(side,item)) remember(item);
        return anchors;
    }

    void rebuild_library(const std::vector<PlaylistMove>& moves={}) {
        const auto anchors=sidebar_anchors(moves);
        rendering=true;
        const bool redraw=IsWindowVisible(side)!=FALSE;
        if (redraw) SendMessageW(side,WM_SETREDRAW,FALSE,0);
        hide_playlist_name();
        playlist_drop_item=nullptr;
        playlist_heading=nullptr;
        TreeView_DeleteAllItems(side); nodes.clear();
        auto lib=insert(TVI_ROOT,tr(L"LIBRARY",L"资料库"),{Pane::songs,{},{},true});
        auto song=insert(lib,tr(L"Songs",L"曲目"),{});
        insert(lib,tr(L"Albums",L"专辑"),{Pane::album,{},{}});
        insert(lib,tr(L"Artists",L"艺人"),{Pane::artist,{},{}});
        playlist_heading=insert(TVI_ROOT,tr(L"PLAYLISTS",L"歌单"),{Pane::folder,{},{},true});
        std::map<std::string,Node> entries;
        for (const auto& f:playlist_folders) entries.emplace(path_key(f),Node{Pane::folder,{},f});
        for (const auto& p:playlists) entries.emplace(path_key(p.relative),Node{Pane::playlist,{},p.relative});
        std::map<std::string,HTREEITEM> folders{{"",playlist_heading}};
        for (const auto& [key,node]:entries) {
            if (node.kind==Pane::folder)
                folders[key]=insert(folders.at(path_key(node.path.parent_path())),node.path.filename().wstring(),node);
            else insert(folders.at(path_key(node.path.parent_path())),node.path.stem().wstring(),node);
        }
        auto devices=insert(TVI_ROOT,tr(L"DEVICES",L"设备"),{Pane::device,{},{},true});
        insert(devices,target&&!target->name.empty()?target->name:L"iPod shuffle",{Pane::device,{},{}});
        for (auto h : {lib,devices}) TreeView_Expand(side,h,TVE_EXPAND);
        for (const auto& [prefix,h] : folders)
            if (prefix.empty()?!settings.playlists_collapsed:!collapsed_folders.count(prefix))
                TreeView_Expand(side,h,TVE_EXPAND);
        HTREEITEM selected=song;
        std::map<std::string,HTREEITEM> by_key;
        for (const auto& [h,n] : nodes) {
            by_key.emplace(nav_key(n),h);
            if(!n.heading && n.kind==view.kind && path_key(n.path)==path_key(view.path) && view.kind!=Pane::songs) selected=h;
        }
        const auto text=view.text;
        view=nodes.at(selected);
        if (view.kind==Pane::artist||view.kind==Pane::album) view.text=text;
        while (!navigation_expanded(selected)) selected=TreeView_GetParent(side,selected);
        TreeView_SelectItem(side,selected);
        for (const auto& anchor:anchors) {
            const auto match=by_key.find(anchor);
            if (match!=by_key.end() && navigation_expanded(match->second)) {
                TreeView_Select(side,match->second,TVGN_FIRSTVISIBLE);
                break;
            }
        }
        if (redraw) {
            SendMessageW(side,WM_SETREDRAW,TRUE,0);
            InvalidateRect(side,nullptr,FALSE);
        }
        ListView_DeleteAllItems(checklist);
        const std::set<std::string> checked(settings.selected.begin(),settings.selected.end());
        for (std::size_t i=0;i<playlists.size();++i) {
            const auto label=playlist_label(playlists[i]);
            LVITEMW item{}; item.mask=LVIF_TEXT; item.iItem=int(i); item.pszText=const_cast<wchar_t*>(label.c_str());
            ListView_InsertItem(checklist,&item);
            ListView_SetCheckState(checklist,int(i),checked.count(playlists[i].relative.generic_u8string())!=0);
        }
        rendering=false;
        for (auto i=playlist_selection.begin();i!=playlist_selection.end();)
            if (!entries.count(*i)) i=playlist_selection.erase(i); else ++i;
        update_batch_selection();
        EnableWindow(playlist_library_button,!busy && !tracks.empty());
        set_columns();
        refresh_rows();
        invalidate_capacity();
        update_device_view();
        layout();
    }

    Playlist current_playlist() const { return library->playlist(view.path); }

    void refresh_rows() {
        rows.clear(); groups.clear();
        playlist_total=0; playlist_bytes=0;
        const auto search_text=lower(utf8(get_text(query)));
        if (grouped()) {
            std::map<std::string,Group> found;
            std::map<std::string,std::set<std::string>> albums;
            for (const auto& t:tracks) {
                const auto& tags=t.tags;
                const auto name=view.kind==Pane::artist?(tags.artist.empty()?std::string(cn?"未知艺人":"Unknown Artist"):tags.artist)
                                                       :(tags.album.empty()?std::string(cn?"未知专辑":"Unknown Album"):tags.album);
                auto& g=found[name];
                g.name=name; ++g.songs;
                if (view.kind==Pane::artist) albums[name].insert(tags.album);
                else if (g.detail.empty()) g.detail=tags.artist;
            }
            for (auto& [name,g]:found) {
                g.albums=albums[name].size();
                if (search_text.empty() || lower(g.name+" "+g.detail).find(search_text)!=std::string::npos) groups.push_back(g);
            }
            const int column=sort_column;
            if (column>0) std::stable_sort(groups.begin(),groups.end(),[&](const Group& a,const Group& b){
                const bool numeric=column==2 || (view.kind==Pane::artist && column==1);
                if (numeric) {
                    const auto x=column==2?a.songs:a.albums, y=column==2?b.songs:b.albums;
                    return ascending?x<y:x>y;
                }
                return ascending?lower(a.detail)<lower(b.detail):lower(a.detail)>lower(b.detail);
            });
            else if (column==0 && !ascending) std::reverse(groups.begin(),groups.end());
            ListView_SetItemState(songs,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemCountEx(songs,int(groups.size()),0);
            size_columns();
            ui::set_sort(songs,sort_column,ascending);
            InvalidateRect(songs,nullptr,FALSE);
            if (ready && view.kind!=Pane::device) update_title();
            return;
        }
        if (view.kind==Pane::playlist) {
            const auto key=path_key(view.path);
            const auto playlist=std::find_if(playlists.begin(),playlists.end(),[&](const auto& p) {
                return path_key(p.relative)==key;
            });
            if (playlist==playlists.end()) throw std::runtime_error("The selected playlist is no longer in the library");
            library->refresh_playlist(*playlist);
            rows.reserve(playlist->tracks.size());
            for (std::size_t i=0;i<playlist->tracks.size();++i) {
                const auto found=indexes.find(path_key(playlist->tracks[i]));
                if (found!=indexes.end()) {
                    rows.push_back({found->second,i});
                    playlist_bytes+=track_sizes[found->second];
                }
            }
            playlist_total=rows.size();
        } else if (view.kind==Pane::folder) {
            for (const auto& p:playlists) {
                if (!below(view.path,p.relative.parent_path()) && path_key(view.path)!=path_key(p.relative.parent_path())) continue;
                for (const auto& entry:p.tracks) {
                    const auto found=indexes.find(path_key(entry));
                    if (found!=indexes.end()) rows.push_back({found->second,SIZE_MAX});
                }
            }
        } else if (view.kind!=Pane::device) {
            for (std::size_t i=0;i<tracks.size();++i) {
                const auto& t=tracks[i].tags;
                const auto& key=view.kind==Pane::artist?t.artist:t.album;
                const auto unknown=view.kind==Pane::artist?(cn?"未知艺人":"Unknown Artist"):(cn?"未知专辑":"Unknown Album");
                if (view.text.empty() || view.text==key || (key.empty() && view.text==unknown)) rows.push_back({i,i});
            }
        }
        if (!search_text.empty()) rows.erase(std::remove_if(rows.begin(),rows.end(),[&](const Row& row){
            const auto& t=tracks[row.track].tags;
            return lower(t.title+" "+t.artist+" "+t.album).find(search_text)==std::string::npos;
        }),rows.end());
        int column=sort_column;
        if (column<0 && !view.text.empty()) column=view.kind==Pane::artist?2:-1;
        if (column>=0) {
            // Text keys are lowered once per row; lowering inside the comparison meant about
            // 280,000 conversions to sort 10,000 songs.
            std::vector<std::string> keys;
            if (column<3) {
                keys.reserve(rows.size());
                for (const auto& row:rows) keys.push_back(lower(sort_column<0?tracks[row.track].tags.album:cell(row,column)));
            }
            std::vector<std::size_t> order(rows.size());
            std::iota(order.begin(),order.end(),std::size_t(0));
            std::stable_sort(order.begin(),order.end(),[&](std::size_t i,std::size_t j){
                const auto& x=tracks[rows[i].track].tags; const auto& y=tracks[rows[j].track].tags;
                if (column>=3) {
                    const auto c=column==3?x.track:x.disc, d=column==3?y.track:y.disc;
                    return ascending?c<d:c>d;
                }
                if (sort_column<0) return std::tie(keys[i],x.disc,x.track)<std::tie(keys[j],y.disc,y.track);
                return ascending?keys[i]<keys[j]:keys[i]>keys[j];
            });
            std::vector<Row> sorted;
            sorted.reserve(rows.size());
            for (const auto i:order) sorted.push_back(rows[i]);
            rows=std::move(sorted);
        }
        else if (!view.text.empty() && view.kind==Pane::album) std::stable_sort(rows.begin(),rows.end(),[&](const Row& a,const Row& b){
            const auto& x=tracks[a.track].tags; const auto& y=tracks[b.track].tags;
            return std::tie(x.disc,x.track)<std::tie(y.disc,y.track);
        });
        ListView_SetItemState(songs,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
        ListView_SetItemCountEx(songs,int(rows.size()),0);
        size_columns();
        ui::set_sort(songs,sort_column,ascending);
        InvalidateRect(songs,nullptr,FALSE);
        if (ready && view.kind!=Pane::device) update_title();
    }

    std::string cell(const Row& row, int column) const {
        const auto& t=tracks[row.track].tags;
        switch (column) {
        case 0:return t.title;case 1:return t.artist;case 2:return t.album;
        case 3:return t.track?std::to_string(t.track):"";case 4:return t.disc?std::to_string(t.disc):"";
        default:return {};
        }
    }

    std::string group_cell(const Group& g, int column) const {
        if (column==0) return g.name;
        if (view.kind==Pane::artist) return std::to_string(column==1?g.albums:g.songs);
        return column==1?g.detail:std::to_string(g.songs);
    }

    std::vector<Row> selected() const {
        std::vector<Row> result;
        if (grouped()) return result;
        for (int i=-1; (i=ListView_GetNextItem(songs,i,LVNI_SELECTED))!=-1; )
            if (std::size_t(i)<rows.size()) result.push_back(rows[i]);
        return result;
    }

    void open_group(int index) {
        if (index<0 || std::size_t(index)>=groups.size()) return;
        view.text=groups[index].name;
        sort_column=-1; ascending=true;
        reset_search();
        set_columns(); refresh_rows(); layout();
        SetFocus(songs);
    }

    void reset_search() {
        if (!GetWindowTextLengthW(query)) return;
        const auto previous=rendering;
        rendering=true;
        SetWindowTextW(query,L"");
        rendering=previous;
    }

    void refresh() {
        if (!simulation.empty()) {
            target=simulated_shuffle(simulation);
#ifdef IPOD_GUI_REVIEW
            if (gui_review::sim_capacity) { target->capacity=gui_review::sim_capacity; target->free=gui_review::sim_free; }
#endif
        } else {
            auto found=connected_shuffles();
            if (found.size()==1) target=std::move(found.front());
            else target.reset();
            if (found.size()>1) say(tr(L"Disconnect additional shuffles before managing a device", L"请先断开其他 shuffle"));
        }
        inventory.reset();
        inventory_error.clear();
        if (target) {
            try { inventory = read_inventory(*library, *target); }
            catch (const std::exception& e) { inventory_error = diagnostic(error_text(e)); }
        }
        invalidate_capacity();
        update_device_view();
    }

    std::vector<Playlist> selected_playlists() const {
        std::vector<Playlist> chosen;
        for (std::size_t i=0;i<playlists.size();++i)
            if (ListView_GetCheckState(checklist,int(i))) chosen.push_back(playlists[i]);
        return chosen;
    }

    bool has_selected_playlists() const {
        for (std::size_t i=0;i<playlists.size();++i)
            if (ListView_GetCheckState(checklist,int(i))) return true;
        return false;
    }

    // The connected shuffle's sync conversion setting; off until the user turns it on.
    Conversion conversion() const {
        if (!target) return {};
        const auto found=settings.conversions.find(target->identity);
        return found==settings.conversions.end()?Conversion{}:found->second;
    }

    void set_conversion(const Conversion& value) {
        if (!target || value==conversion()) return;
        settings.conversions[target->identity]=value;
        save_options();
        invalidate_capacity();
        update_device_view();
        InvalidateRect(convert_check,nullptr,FALSE);
    }

    // Sync and direct-add planning report AAC encoding here, from worker threads.
    SyncProgress conversion_feedback() {
        conversion_cancelled=false;
        SyncProgress feedback;
        feedback.cancelled=&conversion_cancelled;
        feedback.converting=[w=window](std::size_t done,std::size_t total,double fraction) {
            PostMessageW(w,convert_progress,WPARAM(fraction*10000),LPARAM((std::uint64_t(total)<<32)|done));
        };
        feedback.stage=[w=window,last=std::chrono::steady_clock::time_point{},previous=SyncStage::databases]
            (SyncStage stage,std::size_t done,std::size_t total,std::uint64_t bytes,std::uint64_t all) mutable {
            const auto now=std::chrono::steady_clock::now();
            if (stage==previous && done!=total && bytes!=all && now-last<std::chrono::milliseconds(65)) return;
            last=now; previous=stage;
            auto message=std::make_unique<StageUpdate>(StageUpdate{stage,done,total,bytes,all});
            if (PostMessageW(w,sync_progress,0,LPARAM(message.get()))) message.release();
        };
        return feedback;
    }

    void conversion_progress(double fraction,std::size_t done,std::size_t total) {
        if (!busy || conversion_cancelled) return;
        if (!converting) {
            converting=true;
            importing=true;
            SetWindowTextW(sync_button,tr(L"Cancel",L"取消"));
            layout();
            update_device_view();
        }
        work_fraction=fraction;
        say(std::wstring(tr(L"Converting songs to AAC  ",L"正在转换为 AAC  "))+std::to_wstring(done)+L" / "+std::to_wstring(total));
        InvalidateRect(window,&progress_box,FALSE);
    }

    void queue_capacity() {
        if (!capacity_dirty || !ready || !catalogue || !inventory || view.kind != Pane::device) return;
        // Cleared first: a selection the planner rejects is reported once, under the capacity bar.
        capacity_dirty = false;
        capacity_error.clear();
        try {
            capacity_forecast = estimate_sync(*catalogue, *inventory, selected_playlists(), settings.voice_language,
                                              settings.voice_enabled, conversion());
        } catch (const std::exception& e) {
            capacity_forecast.reset();
            capacity_error = diagnostic(error_text(e));
        }
    }

    void invalidate_capacity() {
        capacity_dirty = true;
        capacity_forecast.reset();
        queue_capacity();
    }

    void update_device_view() {
        queue_capacity();
        SetWindowTextW(device_name,target&&!target->name.empty()?target->name.c_str():L"iPod shuffle");
        auto model=std::wstring(tr(L"4th generation",L"第四代"));
        if (target) model+=L"  ·  "+nominal(target->capacity);
        SetWindowTextW(device_model,model.c_str());
        SetWindowTextW(device_status,!target?tr(L"Not connected",L"未连接"):target->simulated?
            tr(L"Connected  ·  Simulation",L"已连接 · 模拟设备"):tr(L"Connected",L"已连接"));
        const bool selected=has_selected_playlists();
        std::wstring estimate=L"—", usage;
        if (target) {
            const auto total=capacity_forecast?capacity_forecast->total:target->capacity;
            const auto free=capacity_forecast?capacity_forecast->free:std::min(total,target->free);
            const auto used=total-free;
            if (capacity_forecast) estimate=amount(capacity_forecast->final_used);
            else estimate=amount(used);
            estimate+=L" / "+amount(total);
            usage=std::wstring(tr(L"On iPod now ",L"iPod 当前 ")) + amount(used)+
                tr(L" used  ·  ",L" 已用  ·  ")+amount(free)+tr(L" free",L" 可用");
            if (capacity_forecast && !capacity_forecast->fits())
                usage+=std::wstring(tr(L"  ·  Short by ",L"  ·  预计还差 "))+amount(capacity_forecast->shortage());
            if (!capacity_error.empty()) usage=capacity_error;
            if (!inventory_error.empty()) usage=inventory_error;
        } else usage=tr(L"Connect your iPod shuffle with its USB cable.",L"请用 USB 线连接 iPod shuffle。");
        SetWindowTextW(size_value,estimate.c_str());
        SetWindowTextW(usage_note,usage.c_str());
        EnableWindow(locale,!busy && settings.voice_enabled);
        EnableWindow(voice_check,!busy);
        const auto convert=conversion();
        const auto rate=std::find(std::begin(conversion_rates),std::end(conversion_rates),convert.kbps);
        const auto rate_index=rate==std::end(conversion_rates)?2:int(rate-std::begin(conversion_rates));
        if (SendMessageW(convert_rate,CB_GETCURSEL,0,0)!=rate_index) SendMessageW(convert_rate,CB_SETCURSEL,rate_index,0);
        EnableWindow(convert_check,!busy && target.has_value());
        EnableWindow(convert_rate,!busy && target.has_value() && convert.enabled);
        InvalidateRect(convert_check,nullptr,FALSE);
        // While songs are encoded, the sync button cancels the encoding.
        EnableWindow(sync_button,converting?!conversion_cancelled.load():
                     !busy && catalogue && inventory && (selected || !playlists.empty()));
        EnableWindow(eject_button,!busy && target.has_value());
        EnableWindow(device_actions_button,!busy);
        InvalidateRect(window,nullptr,FALSE);
        InvalidateRect(checklist,nullptr,FALSE);
        for (auto h:{device_status,size_value,usage_note}) InvalidateRect(h,nullptr,TRUE);
    }

    void save_options() {
        settings.selected.clear();
        for (std::size_t i=0;i<playlists.size();++i)
            if (ListView_GetCheckState(checklist,int(i))) settings.selected.push_back(playlists[i].relative.generic_u8string());
        const auto i=SendMessageW(locale,CB_GETCURSEL,0,0);
        if (i!=CB_ERR) settings.voice_language=languages[i];
        save_settings(config,settings);
    }

    void enable_library_controls(bool enable) {
        for (auto h:{side,playlist_add,playlist_select_button,playlist_expand_button,songs,checklist,query,import_button,folder_button,itunes_button,
                     welcome_itunes,welcome_files,welcome_browse,list_import,playlist_files_button,playlist_manage_button,
                     batch_results,batch_cancel_button})
            EnableWindow(h,enable);
        EnableWindow(playlist_library_button,enable && !tracks.empty());
        enable_batch_actions();
    }

    void start(const wchar_t* label, std::function<std::function<void()>()> work) {
        if (busy) return;
        busy=true; say(label); DragAcceptFiles(window,FALSE);
        enable_library_controls(false);
        update_device_view();
        job=std::thread([this, work=std::move(work)]() mutable {
            const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            std::function<void()> done;
            try { done=work(); }
            catch (const std::exception& e) {
                const auto note=diagnostic(error_text(e));
                done=[this,note]{
                    if (loading_library) {
                        loading_library=false;
                        layout();
                    }
                    error(note);
                };
            }
            if (SUCCEEDED(com)) CoUninitialize();
            auto completion=std::make_unique<std::function<void()>>(std::move(done));
            if (PostMessageW(window,finished,0,LPARAM(completion.get()))) completion.release();
        });
    }

    std::function<void()> complete_import(ImportReport report, fs::path destination={}) {
        auto loaded=library->tracks();
        auto prepared=sync_catalogue(*library,loaded);
        auto lists=library->playlists();
        auto folders=library->playlist_folders();
        return [this,report=std::move(report),destination=std::move(destination),
                prepared=std::move(prepared),loaded=std::move(loaded),lists=std::move(lists),folders=std::move(folders)]() mutable {
            assign_tracks(std::move(loaded),std::move(prepared));
            playlists=std::move(lists);
            playlist_folders=std::move(folders);
            rebuild_library();
            show_report(report,destination);
        };
    }

    void show_report(const ImportReport& report,const fs::path& destination) {
        auto text=std::wstring(tr(L"Added: ",L"已导入："))+std::to_wstring(report.added)+tr(L"\nReused: ",L"\n已复用：")+
            std::to_wstring(report.reused)+tr(L"\nPlaylists: ",L"\n歌单：")+std::to_wstring(report.playlists);
        if (!destination.empty()) text+=tr(L"\nAdded to playlist: ",L"\n已加入歌单：")+std::to_wstring(report.playlist_entries);
        const auto limit=std::min<std::size_t>(8,report.issues.size());
        for(std::size_t i=0;i<limit;++i) text+=L"\n"+diagnostic(report.issues[i]);
        if(limit<report.issues.size()) text+=std::wstring(L"\n")+tr(L"Full report: ",L"完整报告：")+(library->cache/L"last-import.txt").wstring();
        if (destination.empty()) say(tr(L"Import complete",L"导入完成"));
        else playlist_added(destination,report.playlist_entries);
#ifdef IPOD_GUI_REVIEW
        if (!gui_review::music_file.empty()) { verify_music_review(report); return; }
        if (gui_review::active()) {
            gui_review::verify_import(*library,report);
            gui_review::capture(window,L"library.bmp");
            const auto device=std::find_if(nodes.begin(),nodes.end(),[](const auto& n) {
                return n.second.kind==Pane::device && !n.second.heading;
            });
            gui_review::require(device!=nodes.end(),"Device navigation item was missing");
            TreeView_SelectItem(side,device->first);
            for (int i=0;i<ListView_GetItemCount(checklist);++i) ListView_SetCheckState(checklist,i,i!=2);
            SetTimer(window,gui_review::capture_device,300,nullptr);
            return;
        }
#endif
        if (!smoke_test && (destination.empty() || !report.issues.empty()))
            notice(instance,window,report.issues.empty()?Notice::info:Notice::warning,tr(L"Import result",L"导入结果"),
                   tr(L"Import complete",L"导入完成"),text,tr(L"OK",L"确定"));
    }

    void playlist_added(const fs::path& destination,std::size_t count) {
        const auto name=destination.stem().wstring();
        say(cn?L"已向“"+name+L"”添加 "+std::to_wstring(count)+L" 首曲目":
            L"Added "+std::to_wstring(count)+(count==1?L" song to ":L" songs to ")+name);
    }

    void import_paths(std::vector<fs::path> paths,fs::path destination={}) {
        if (paths.empty()) return;
        std::error_code status_error;
        if (destination.empty() && paths.size()==1 && !fs::is_directory(paths.front(),status_error)) {
            const auto ext=lower(paths.front().extension().u8string());
            if (ext==".itl" || ext==".xml") { import_library(paths.front()); return; }
            if (ext==".m3u" || ext==".m3u8") { import_list_file(paths.front()); return; }
        }
        importing=true;
        work_fraction=-1;
        SetTimer(window,progress_timer,40,nullptr);
        const auto label=destination.empty()?tr(L"Copying music into the library…",L"正在将音乐复制到资料库…"):
            tr(L"Importing music into the playlist…",L"正在导入音乐并添加到歌单…");
        start(label,[this,paths=std::move(paths),destination=std::move(destination)]{
            auto report=library->import_files(paths,destination);
            return complete_import(std::move(report),destination);
        });
    }

    void choose_music_files(const fs::path& destination={}) {
        import_paths(choose_files(window,L"Music (*.mp3;*.m4a;*.mp4)\0*.mp3;*.m4a;*.mp4\0",true),destination);
    }

    void browse_for_itunes() {
        const auto files=choose_files(window,L"iTunes library (*.itl;*.xml)\0*.itl;*.xml\0",false);
        if (!files.empty()) import_library(files.front());
    }

    void detect_itunes() {
        start(tr(L"Looking for the iTunes library…",L"正在查找 iTunes 资料库…"),[this,remembered=settings.itunes_source] {
            std::wstring problem;
            for (const auto& file:itunes_library_candidates(remembered)) {
                std::error_code ec;
                if (!fs::is_regular_file(file,ec)) continue;
                try {
                    auto source=read_itunes(file);
                    return std::function<void()>{[this,source=std::move(source),file]() mutable {
                        choose_import(std::move(source),file);
                    }};
                } catch (const std::exception& e) {
                    problem=file.wstring()+L"\n"+diagnostic(error_text(e));
                }
            }
            return std::function<void()>{[this,problem] {
                if (!problem.empty()) error(problem);
                say(tr(L"Choose an iTunes library file",L"请选择 iTunes 资料库文件"));
                browse_for_itunes();
            }};
        });
    }

    void import_library(fs::path file) {
        if(file.empty()) return;
        start(tr(L"Reading iTunes library…",L"正在读取 iTunes 资料库…"),[this,file=std::move(file)]{
            auto source=read_itunes(file);
            return [this,source=std::move(source),file]() mutable {
                settings.itunes_source=file;
                save_settings(config,settings);
                detect_itunes_file();
                update_welcome();
                choose_import(std::move(source),file);
            };
        });
    }

    void import_list_file(fs::path file) {
        if(file.empty()) return;
        start(tr(L"Importing playlist…",L"正在导入歌单…"),[this,file=std::move(file)]{
            return complete_import(library->import_m3u(file));
        });
    }

    void progress(ImportStage stage,std::size_t done,std::size_t total) {
        const bool animate=stage==ImportStage::indexing;
        const auto label=animate?tr(L"Checking existing music…",L"正在检查资料库中已有的音乐…"):
            stage==ImportStage::tracks?tr(L"Importing tracks",L"正在导入曲目"):tr(L"Saving playlists",L"正在保存歌单");
        work_fraction=animate?-1:total?double(done)/double(total):1.0;
        if (animate) say(label);
        else say(std::wstring(label)+L"  "+std::to_wstring(done)+L" / "+std::to_wstring(total));
        InvalidateRect(window,&progress_box,FALSE);
    }

    void choose_import(SourceLibrary source,const fs::path& file={}) {
        auto choice=select_itunes_playlists(instance,window,source,file,cn);
        if (choice.browse) { browse_for_itunes(); return; }
        if (!choice.entire && choice.playlists.empty()) return;
        importing=true;
        SetTimer(window,progress_timer,40,nullptr);
        progress(ImportStage::indexing,0,0);
        start(tr(L"Importing library and playlist contents…",L"正在导入资料库和歌单内容…"),
            [this,source=std::move(source),choice=std::move(choice)]{
                const auto notify=[w=window,last=std::chrono::steady_clock::time_point{}]
                    (ImportStage stage,std::size_t done,std::size_t total) mutable {
                    const auto now=std::chrono::steady_clock::now();
                    if (!done || done==total || now-last>=std::chrono::milliseconds(65)) {
                        PostMessageW(w,import_progress+UINT(stage),done,LPARAM(total));
                        last=now;
                    }
                };
                return complete_import(library->import_itunes(source,choice.playlists,choice.entire,notify));
            });
    }

    void configure_voiceover() {
        voiceover::Options options;
        // Keeps the engine's unpacked files inside the portable library instead of %TEMP%.
        options.temp_root=library->cache/L"VoiceOver";
        if (!settings.voiceover_kit.empty())
            options.user_dll=settings.voiceover_kit.is_absolute()?settings.voiceover_kit:config.parent_path()/settings.voiceover_kit;
#ifdef IPOD_GUI_REVIEW
        options.portable_root=gui_review::voice_root;
        options.system_search=gui_review::voice_system;
#endif
        voiceover::Engine::Shared().Configure(std::move(options));
    }

    // The official kit installer next to the executable. Hashes the package: worker thread only.
    std::optional<voiceover::Installer> find_installer(std::string& rejected) {
#ifdef IPOD_GUI_REVIEW
        // The review installs by copying a staged portable kit into the portable folder.
        if (!gui_review::voice_stage.empty()) {
            wchar_t system[MAX_PATH]{}; GetSystemDirectoryW(system,MAX_PATH);
            return voiceover::Installer{gui_review::voice_stage,(fs::path(system)/L"robocopy.exe").wstring(),
                L"\""+gui_review::voice_stage.wstring()+L"\" \""+voiceover::PortableDirectory(gui_review::voice_root).wstring()+
                L"\" /E /NFL /NDL /NJH /NJS /NP"};
        }
#endif
        return voiceover::FindInstaller({},&rejected);
    }

    void snapshot_sync() {
        if(!target || !inventory || !catalogue) return;
        save_options();
        auto chosen=selected_playlists();
        // Set when this run resumes the sync that started the kit installer.
        const bool resumed=std::exchange(voiceover_resume,false);
        start(tr(L"Synchronizing…",L"正在同步…"),
              [this,device=*target,chosen=std::move(chosen),lang=settings.voice_language,voice=settings.voice_enabled,resumed,
               code=install_code,convert=conversion(),feedback=conversion_feedback(),host=catalogue,shuffle=inventory]()
               -> std::function<void()> {
            SyncPlan plan;
            try { plan=plan_sync(*library,device,chosen,lang,voice,convert,&feedback,host,shuffle); }
            catch (const Cancelled&) {
                return [this]{ say(tr(L"Sync cancelled. Converted songs are kept for the next sync.",
                                      L"已取消同步。已转换的歌曲会保留，供下次同步使用。")); };
            }
            catch (const voiceover::Unavailable& missing) {
                // Nothing was staged or written. Record every location that was checked.
                write_atomic(library->cache/L"voiceover.txt",missing.report());
                std::string rejected;
                auto installer=resumed?std::nullopt:find_installer(rejected);
                return [this,missing,installer,rejected,resumed,code]{
                    voiceover_missing(missing,installer,rejected,resumed,code,[this]{ snapshot_sync(); });
                };
            }
            return execute_sync(plan,feedback);
        });
    }

    std::function<void()> execute_sync(const SyncPlan& plan,const SyncProgress& feedback) {
        const bool changed=!plan.changes.empty();
        try { ipod::apply_sync(*library,plan,true,nullptr,&feedback); }
        catch (...) { discard_staging(plan); throw; }
        discard_staging(plan);
        auto device=changed?ipod::refresh_device(plan.device):plan.device;
        auto current=(changed || plan.adoption)?read_inventory(*library,device):sync_inventory(plan);
        auto host=sync_result_catalogue(*library,plan);
        return [this,device,current=std::move(current),host=std::move(host),changed,issues=plan.issues] {
            target=device; inventory=current; catalogue=host;
            invalidate_capacity(); update_device_view();
            if (!issues.empty()) say(diagnostic(issues.front()));
            else say(changed?tr(L"Sync complete",L"同步完成"):tr(L"Sync complete. No updates needed.",L"同步完成，无需更新"));
#ifdef IPOD_GUI_REVIEW
            if (gui_review::active()) SetTimer(window,gui_review::after_sync,300,nullptr);
            if (gui_review::voice_review) SetTimer(window,gui_review::voice_step,300,nullptr);
#endif
        };
    }

    void add_songs_to_shuffle(const std::vector<Row>& picked) {
        if (!target) { say(tr(L"Connect a shuffle first",L"请先连接 shuffle")); return; }
        if (picked.empty()) { say(tr(L"Select songs first",L"请先选择曲目")); return; }
        std::vector<fs::path> songs_to_add;
        for (const auto& row:picked) songs_to_add.push_back(tracks[row.track].relative);
        append_to_shuffle(std::move(songs_to_add));
    }

    void append_to_shuffle(std::vector<fs::path> files) {
        // Set when this run resumes the add that started the kit installer.
        const bool resumed=std::exchange(voiceover_resume,false);
        start(tr(L"Adding songs…",L"正在添加曲目…"),
              [this,device=*target,files,lang=settings.voice_language,voice=settings.voice_enabled,resumed,
               code=install_code,convert=conversion(),feedback=conversion_feedback(),host=catalogue,shuffle=inventory]()
               -> std::function<void()> {
            SyncPlan plan;
            try { plan=plan_append(*library,device,files,lang,voice,convert,&feedback,host,shuffle); }
            catch (const Cancelled&) {
                return [this]{ say(tr(L"Adding songs was cancelled. Converted songs are kept for next time.",
                                      L"已取消添加。已转换的歌曲会保留，供下次使用。")); };
            }
            catch (const voiceover::Unavailable& missing) {
                write_atomic(library->cache/L"voiceover.txt",missing.report());
                std::string rejected;
                auto installer=resumed?std::nullopt:find_installer(rejected);
                return [this,missing,installer,rejected,resumed,code,files]{
                    voiceover_missing(missing,installer,rejected,resumed,code,[this,files]{ append_to_shuffle(files); });
                };
            }
            return execute_sync(plan,feedback);
        });
    }

    std::wstring voiceover_reason(const voiceover::Unavailable& missing) const {
        for (const auto& a:missing.attempts()) if (a.reason!="not found") return wide(missing.summary());
        return tr(L"No kit was found in the portable VoiceOver folder, the registry or the default install folders.",
                  L"在便携 VoiceOver 文件夹、注册表和默认安装位置都没有找到组件。");
    }

    std::wstring installer_result(unsigned long code) const {
        const auto number=std::to_wstring(code);
        switch (code) {
        case 0: return tr(L"The installer finished (exit code 0).",L"安装程序已完成（退出代码 0）。");
        case 1602: case 1223: return tr(L"The installation was cancelled (",L"安装已取消（")+number+L")";
        case 3010: return tr(L"The installer asks for a restart (3010).",L"安装程序要求重新启动（3010）。");
        default: return tr(L"The installer exited with code ",L"安装程序的退出代码为 ")+number+L".";
        }
    }

    // A sync or direct add needed new announcements and no usable kit was found. Only that
    // operation is cancelled; the dialog appears again only when the user starts another one.
    // After an installation, `retry` runs the same operation again and searches afresh.
    void voiceover_missing(const voiceover::Unavailable& missing, const std::optional<voiceover::Installer>& installer,
                           const std::string& rejected, bool after_install, unsigned long code, std::function<void()> retry) {
        const auto caption=tr(L"iPod Manager",L"iPod 管理器");
        const auto cancelled=tr(L"Cancelled: Apple VoiceOver Kit is unavailable",L"已取消：Apple VoiceOver Kit 不可用");
        if (after_install) {
#ifdef IPOD_GUI_REVIEW
            if (gui_review::voice_review) gui_review::pending_dialog=L"voiceover-still-missing.bmp";
#endif
            notice(instance,window,Notice::error,caption,tr(L"Apple VoiceOver Kit is still unavailable",L"Apple VoiceOver Kit 仍不可用"),
                   std::wstring(tr(L"The installer has finished, but the VoiceOver components still cannot be loaded. Nothing was written to the iPod.",
                      L"安装程序已结束，但仍无法加载 VoiceOver 组件。没有向 iPod 写入任何内容。"))+L"\n\n"+installer_result(code)+L"\n"+
                   voiceover_reason(missing)+L"\n\n"+
                   tr(L"Apple's installer only installs the speech engine and requires iTunes. On a PC without iTunes, "
                      L"copy the VoiceOver folder from the iPod Manager release next to iPodManager.exe.",
                      L"Apple 安装包只安装语音引擎，并要求本机已安装 iTunes。在没有 iTunes 的电脑上，"
                      L"请将 iPod 管理器发行包中的 VoiceOver 文件夹复制到 iPodManager.exe 旁边。"),tr(L"OK",L"确定"));
            say(cancelled);
#ifdef IPOD_GUI_REVIEW
            if (gui_review::voice_review) SetTimer(window,gui_review::voice_step,300,nullptr);
#endif
            return;
        }
        std::wstring body=tr(L"The Apple VoiceOver speech components could not be loaded.\n\n"
                             L"Creating iPod announcements requires the original Apple VoiceOver Kit. ",
                             L"无法加载 Apple VoiceOver 语音组件。\n\n生成 iPod 语音需要原版 Apple VoiceOver Kit。");
        body+=installer?tr(L"Install it with Apple's installer in the program folder? Windows asks for administrator permission, "
                              L"and Apple's installer requires iTunes.",
                              L"是否使用程序目录中的 Apple 官方安装包进行安装？Windows 会请求管理员权限，Apple 安装包要求本机已安装 iTunes。")
                       :tr(L"No installer was found in the program folder (VoiceOver\\Installer\\iPodVoiceOver64.msi). "
                           L"Install the kit yourself, or put a portable VoiceOver folder next to iPodManager.exe, then sync again.",
                           L"程序目录中没有找到安装包（VoiceOver\\Installer\\iPodVoiceOver64.msi）。"
                           L"请自行安装，或将便携 VoiceOver 文件夹放在 iPodManager.exe 旁边，然后重新同步。");
        body+=L"\n\n"+voiceover_reason(missing);
        if (!rejected.empty()) body+=L"\n"+wide(rejected);
        const auto heading=tr(L"Apple VoiceOver Kit is not installed or is incomplete",L"Apple VoiceOver Kit 未安装或组件缺失");
        const auto close=tr(L"Close and install myself",L"关闭并自行安装");
#ifdef IPOD_GUI_REVIEW
        if (gui_review::voice_review) {
            ++gui_review_voice_dialogs;
            gui_review::pending_dialog=(installer?L"voiceover-install-":L"voiceover-missing-")+std::to_wstring(gui_review_voice_dialogs)+L".bmp";
        }
#endif
        const bool install=installer?notice(instance,window,Notice::warning,caption,heading,body,tr(L"Install now",L"立即安装"),close)
                                    :(notice(instance,window,Notice::warning,caption,heading,body,close),false);
#ifdef IPOD_GUI_REVIEW
        gui_review::pending_dialog.clear();
#endif
        if (!install) {
            say(cancelled);
#ifdef IPOD_GUI_REVIEW
            if (gui_review::voice_review) SetTimer(window,gui_review::voice_step,300,nullptr);
#endif
            return;
        }
        // Runs only after the explicit click. The wait happens on the worker thread; afterwards
        // the same operation starts again and searches for the kit afresh.
        start(tr(L"Installing Apple VoiceOver Kit…",L"正在安装 Apple VoiceOver Kit…"),[this,setup=*installer,retry=std::move(retry)]{
            const auto result=voiceover::RunInstaller(setup,window);
            return [this,result,retry]{
                install_code=result;
                voiceover_resume=true;
                if (!target) { voiceover_resume=false; say(tr(L"The shuffle was disconnected during installation",L"安装期间 shuffle 已断开")); return; }
                retry();
            };
        });
    }

    // Device → Apple VoiceOver Kit location: remembers the chosen DLL and checks that a kit loads.
    void locate_kit() {
        const auto picked=choose_files(window,L"iPodVoiceOver.dll\0iPodVoiceOver.dll\0",false);
        if (picked.empty()) return;
        const auto chosen=fs::absolute(picked.front());
        const auto relative=chosen.lexically_relative(config.parent_path());
        settings.voiceover_kit=!relative.empty()&&*relative.begin()!=L".."?relative:chosen;
        save_settings(config,settings);
        configure_voiceover();
        start(tr(L"Checking Apple VoiceOver Kit…",L"正在检查 Apple VoiceOver Kit…"),[this,chosen]() -> std::function<void()> {
            try {
                auto& engine=voiceover::Engine::Shared();
                engine.Load();
                const auto where=*engine.Location();
                const auto languages=engine.Languages().size();
                return [this,where,languages,chosen]{
                    auto body=tr(L"Loaded from ",L"已从以下位置加载：")+where.dll.wstring()+L"\n"+
                              std::to_wstring(languages)+tr(L" voice languages are available.",L" 种语音语言可用。");
                    if (path_key(where.dll)!=path_key(chosen))
                        body+=L"\n\n"+std::wstring(tr(L"The chosen file is used only when no portable or installed kit is available.",
                                                     L"仅当没有便携或已安装的组件时才会使用所选文件。"));
                    notice(instance,window,Notice::info,tr(L"iPod Manager",L"iPod 管理器"),
                           tr(L"Apple VoiceOver Kit is ready",L"Apple VoiceOver Kit 可用"),body,tr(L"OK",L"确定"));
                    say(tr(L"Ready",L"就绪"));
                };
            } catch (const voiceover::Unavailable& missing) {
                write_atomic(library->cache/L"voiceover.txt",missing.report());
                return [this,missing]{
                    notice(instance,window,Notice::error,tr(L"iPod Manager",L"iPod 管理器"),
                           tr(L"Apple VoiceOver Kit cannot be loaded",L"无法加载 Apple VoiceOver Kit"),voiceover_reason(missing),tr(L"OK",L"确定"));
                    say(tr(L"Ready",L"就绪"));
                };
            }
        });
    }

    void play_track(int index) {
        if(index<0 || std::size_t(index)>=rows.size()) return;
        const auto& t=tracks[rows[index].track];
        const auto p=library->music_file(t.relative);
        if (playing_path!=p || !playback.active()) {
            playback.play(p);
            playing_path=p;
            playing_relative=t.relative;
            playing_title=wide(t.tags.title);
            playing_artist=wide(t.tags.artist.empty()?t.tags.album:t.tags.album.empty()?t.tags.artist:t.tags.artist+"  ·  "+t.tags.album);
            SetTimer(window,playback_timer,250,nullptr);
            player_progress();
        } else toggle_playback();
    }

    void toggle_playback() {
        const auto pausing=playback.playing();
        playback.toggle();
        if (pausing) KillTimer(window,playback_timer);
        else SetTimer(window,playback_timer,250,nullptr);
        player_progress();
    }

    void player_progress() {
        InvalidateRect(play_button,nullptr,FALSE);
        InvalidateRect(window,&player_area,FALSE);
        if(!playback.active()) { KillTimer(window,playback_timer); return; }
        const auto duration=playback.duration();
        if(duration && GetCapture()!=slider)
            SendMessageW(slider,TBM_SETPOS,TRUE,LPARAM(std::min<std::uint64_t>(1000,playback.position()*1000/duration)));
    }

    std::vector<fs::path> track_paths(const std::vector<Row>& picked) const {
        std::vector<fs::path> paths;
        paths.reserve(picked.size());
        for (const auto& row:picked) paths.push_back(tracks[row.track].relative);
        return paths;
    }

    void append_to_playlist(fs::path destination,const std::vector<fs::path>& paths) {
        if (paths.empty()) return;
        library->append_playlist_tracks(destination,paths);
        reload(false);
        playlist_added(destination,paths.size());
    }

    void check_playlist_row(const Playlist& playlist,const Row& row) const {
        if (row.entry>=playlist.tracks.size() || path_key(playlist.tracks[row.entry])!=path_key(tracks[row.track].relative))
            throw std::runtime_error("The playlist order changed. Reopen the playlist and try again.");
    }

    bool can_reorder() const {
        return view.kind==Pane::playlist && sort_column==-1 && !GetWindowTextLengthW(query);
    }

    bool move_playlist_selection(bool down,bool perform) {
        if (!can_reorder()) return false;
        auto picked=selected();
        if (picked.empty() || (down?picked.back().entry==rows.back().entry:picked.front().entry==rows.front().entry))
            return false;
        if (!perform) return true;
        const auto pivot=down?picked.back().entry:picked.front().entry;
        auto neighbor=std::lower_bound(rows.begin(),rows.end(),pivot,[](const Row& row,std::size_t entry) {
            return row.entry<entry;
        });
        neighbor+=down?1:-1;
        const auto destination=neighbor->entry;
        auto p=current_playlist();
        std::vector<std::size_t> entries;
        for (const auto& row:picked) {
            check_playlist_row(p,row);
            entries.push_back(row.entry);
        }
        check_playlist_row(p,*neighbor);
        reorder_playlist_entries(p,entries,destination);
        library->save_playlist(p);
        reload(false);
        const auto first=down?destination+1-entries.size():destination;
        int first_visible=-1;
        for (int i=0;i<int(rows.size());++i) if (rows[i].entry>=first && rows[i].entry<first+entries.size()) {
            ListView_SetItemState(songs,i,LVIS_SELECTED,LVIS_SELECTED);
            if (first_visible<0) first_visible=i;
        }
        if (first_visible>=0) {
            ListView_SetItemState(songs,first_visible,LVIS_FOCUSED,LVIS_FOCUSED);
            ListView_EnsureVisible(songs,first_visible,FALSE);
        }
        return true;
    }

    void reveal_selected_track() {
        const auto items=selected();
        if (items.size()!=1) return;
        const auto file=library->music_file(tracks[items.front().track].relative);
        std::unique_ptr<ITEMIDLIST,decltype(&ILFree)> item(ILCreateFromPathW(file.c_str()),ILFree);
        std::unique_ptr<ITEMIDLIST,decltype(&ILFree)> folder(item?ILCloneFull(item.get()):nullptr,ILFree);
        if (!folder || !ILRemoveLastID(folder.get()))
            throw std::runtime_error("Could not locate the managed music file in Explorer");
        PCUITEMID_CHILD children[]={ILFindLastID(item.get())};
        if (FAILED(SHOpenFolderAndSelectItems(folder.get(),1,children,0)))
            throw std::runtime_error("Windows Explorer could not open the managed music folder");
    }

    bool library_tracks_page() const {
        return view.kind==Pane::songs || ((view.kind==Pane::artist || view.kind==Pane::album) && !grouped());
    }

    struct SongAnchor { std::string track; std::size_t occurrence; };
    struct SongScroll { std::optional<SongAnchor> top, focus; };

    SongScroll remember_song_scroll(const DeleteRequest& request,const DeleteReport& result) const {
        if (grouped() || rows.empty()) return {};
        const int top=ListView_GetTopIndex(songs), focus=ListView_GetNextItem(songs,-1,LVNI_FOCUSED);
        const bool edited=view.kind==Pane::playlist && path_key(view.path)==path_key(request.entry_list);
        SongScroll scroll;
        std::map<std::string,std::size_t> occurrences;
        std::optional<SongAnchor> above_top, above_focus;
        for (int i=0;i<int(rows.size());++i) {
            const auto& row=rows[i];
            const auto key=path_key(tracks[row.track].relative);
            if (result.music.count(key) || (edited && result.entries.count(row.entry))) continue;
            SongAnchor anchor{key,occurrences[key]++};
            if (i<top) above_top=anchor;
            else if (!scroll.top) scroll.top=anchor;
            if (focus>=0) {
                if (i<focus) above_focus=anchor;
                else if (!scroll.focus) scroll.focus=anchor;
            }
        }
        if (!scroll.top) scroll.top=above_top;
        if (!scroll.focus) scroll.focus=above_focus;
        return scroll;
    }

    void restore_song_scroll(const SongScroll& scroll) {
        if (!scroll.top && !scroll.focus) return;
        int top=-1, focus=-1;
        std::map<std::string,std::size_t> occurrences;
        for (int i=0;i<int(rows.size());++i) {
            const auto key=path_key(tracks[rows[i].track].relative);
            const auto occurrence=occurrences[key]++;
            if (scroll.top && scroll.top->track==key && scroll.top->occurrence==occurrence) top=i;
            if (scroll.focus && scroll.focus->track==key && scroll.focus->occurrence==occurrence) focus=i;
        }
        if (focus>=0) ListView_SetItemState(songs,focus,LVIS_FOCUSED|LVIS_SELECTED,LVIS_FOCUSED|LVIS_SELECTED);
        RECT row{};
        if (top>=0 && ListView_GetItemRect(songs,0,&row,LVIR_BOUNDS))
            ListView_Scroll(songs,0,(top-ListView_GetTopIndex(songs))*(row.bottom-row.top));
    }

    bool browse_after_delete(const DeleteReport& result,const std::vector<fs::path>& folders) {
        if (view.kind==Pane::playlist && result.playlists.count(path_key(view.path))) {
            const auto key=path_key(view.path);
            const auto tree_item=std::find_if(nodes.begin(),nodes.end(),[&](const auto& item) {
                return item.second.kind==Pane::playlist && path_key(item.second.path)==key;
            });
            const auto adjacent=[&](bool down) {
                for (auto item=tree_item->first; (item=TreeView_GetNextItem(side,item,down?TVGN_NEXTVISIBLE:TVGN_PREVIOUSVISIBLE)); ) {
                    const auto& node=nodes.at(item);
                    if (node.kind==Pane::playlist && !result.playlists.count(path_key(node.path))) return node.path;
                }
                return fs::path{};
            };
            fs::path next;
            if (tree_item!=nodes.end() && navigation_expanded(tree_item->first)) {
                next=adjacent(true);
                if (next.empty()) next=adjacent(false);
            }
            if (next.empty()) {
                // A collapsed branch can hide every surviving playlist.
                const auto current=std::find_if(playlists.begin(),playlists.end(),[&](const Playlist& p) {
                    return path_key(p.relative)==key;
                });
                const auto exists=[&](const Playlist& p) { return !result.playlists.count(path_key(p.relative)); };
                const auto below=std::find_if(current==playlists.end()?current:std::next(current),playlists.end(),exists);
                if (below!=playlists.end()) next=below->relative;
                else {
                    const auto above=std::find_if(std::make_reverse_iterator(current),playlists.rend(),exists);
                    if (above!=playlists.rend()) next=above->relative;
                }
            }
            view=next.empty()?Node{}:Node{Pane::playlist,{},std::move(next)};
        } else if (view.kind==Pane::folder && std::find(folders.begin(),folders.end(),view.path)==folders.end()) {
            const auto parent=view.path.parent_path();
            view=parent.empty()?Node{}:Node{Pane::folder,{},parent};
        } else return false;
        sort_column=-1; ascending=true; reset_search();
        return true;
    }

    void return_delete_focus(HWND focus) const {
        if (focus && GetActiveWindow()==window && IsChild(window,focus) &&
            IsWindowVisible(focus) && IsWindowEnabled(focus)) SetFocus(focus);
    }

    void apply_deletion(DeletePlan plan,DeleteMusic choice) {
        const auto focus=GetFocus();
        if (!playing_path.empty()) {
            const auto playing=plan.tracks.find(path_key(playing_relative));
            if (playing!=plan.tracks.end() && deletes_music(playing->second,choice)) {
                playback.stop(); playing_path.clear(); playing_title.clear(); playing_artist.clear();
                SendMessageW(slider,TBM_SETPOS,TRUE,0); player_progress();
            }
        }
        start(tr(L"Applying deletion…",L"正在处理删除…"),[this,plan=std::move(plan),choice,focus]{
            auto result=execute_delete(*library,plan,choice);
            auto loaded=result.music.empty()?std::vector<Track>{}:library->tracks();
            auto prepared=result.music.empty()?CataloguePtr{}:sync_catalogue(*library,loaded);
            auto lists=library->playlists();
            auto folders=library->playlist_folders();
            if (!result.issues.empty()) {
                try {
                    std::string detail;
                    for (const auto& item:result.issues) detail+=item+"\n";
                    write_atomic(library->cache/L"last-delete.txt",detail);
                } catch (const std::exception& e) { result.issues.push_back(error_text(e)); }
            }
            return [this,request=plan.request,focus,result=std::move(result),loaded=std::move(loaded),prepared=std::move(prepared),
                    lists=std::move(lists),folders=std::move(folders)]() mutable {
                const auto scroll=remember_song_scroll(request,result);
                const bool changed_view=browse_after_delete(result,folders);
                if (!result.music.empty()) assign_tracks(std::move(loaded),std::move(prepared));
                playlists=std::move(lists);
                playlist_folders=std::move(folders);
                std::set<std::string> present_folders;
                for (const auto& folder:playlist_folders) present_folders.insert(path_key(folder));
                for (auto i=collapsed_folders.begin();i!=collapsed_folders.end();)
                    if (!present_folders.count(*i)) i=collapsed_folders.erase(i); else ++i;
                settings.selected.erase(std::remove_if(settings.selected.begin(),settings.selected.end(),[&](const std::string& p) {
                    return result.playlists.count(path_key(fs::u8path(p)))!=0;
                }),settings.selected.end());
                const bool was_batch=batch_mode;
                if (was_batch) {batch_mode=false;playlist_selection.clear();}
                rebuild_library();
                if (!changed_view) restore_song_scroll(scroll);
                return_delete_focus(was_batch?side:focus);
                persist_playlist_folding();
#ifdef IPOD_GUI_REVIEW
                if (!gui_review::music_file.empty()) {
                    gui_review::require(result.issues.empty() && tracks.size()==2 &&
                        library->playlist(request.entry_list).tracks.size()==1,
                        "Removing a playlist entry affected managed audio");
                    write_atomic(gui_review::output/L"music-review.txt",
                                 "Native shell drop, recursive import, multi-selection drag, context menu and playlist-only removal passed.\n");
                    DestroyWindow(window);
                    return;
                }
#endif
                const auto title=tr(L"Deletion complete",L"删除完成");
                say(result.issues.empty()?title:tr(L"Deletion finished with skipped items",L"删除完成，部分项目已跳过"));
                if (!result.issues.empty()) {
                    std::wstring detail;
                    for (std::size_t i=0;i<std::min<std::size_t>(5,result.issues.size());++i)
                        detail+=diagnostic(result.issues[i])+L"\n";
                    if (result.issues.size()>5) detail+=tr(L"See the full list in Cache/last-delete.txt.",L"完整列表请查看 Cache/last-delete.txt。");
                    notice(instance,window,Notice::warning,title,tr(L"Some items could not be removed",L"部分项目无法删除"),
                           detail,tr(L"OK",L"确定"));
                }
            };
        });
    }

    void review_deletion(DeletePlan plan) {
        const bool library_only=!plan.request.music.empty();
        const bool entries=!plan.request.entry_list.empty();
        const auto title=entries?tr(L"Delete songs",L"删除曲目"):library_only?tr(L"Delete from library",L"从资料库删除"):
            plan.request.folder.empty()?tr(L"Delete playlists",L"删除歌单"):tr(L"Delete folder and playlists",L"删除文件夹及歌单");
        const auto list_count=std::to_wstring(library_only?plan.other_playlists:entries?1:plan.lists_to_delete.size());
        const auto track_count=std::to_wstring(plan.tracks.size());
        const auto size=plan.bytes<1024*1024?std::to_wstring(plan.bytes/1024)+L" KiB":amount(plan.bytes);
        const auto scope=library_only?plan.other_playlists:entries?1:plan.lists_to_delete.size();
        const auto summary=cn?L"涉及 "+list_count+L" 个歌单、"+track_count+L" 首曲目。\n音乐文件共 "+size+L"，清空回收站后可释放空间。":
            list_count+(scope==1?L" playlist, ":L" playlists, ")+track_count+(plan.tracks.size()==1?L" song.":L" songs.")+
            L"\nMusic size "+size+L". Space is freed after emptying the Recycle Bin.";
        const auto keep=entries?tr(L"Remove only from this playlist",L"仅从歌单移除"):tr(L"Delete playlists only",L"仅删除歌单");
        const auto erase=entries?tr(L"Also delete the music files",L"同时删除音乐文件"):
            tr(L"Delete playlists and music files",L"删除歌单及音乐文件");
        std::vector<std::wstring> options;
        if (library_only) options={tr(L"Delete music files and remove all playlist references",L"删除音乐文件并清理所有歌单中的引用")};
        else {
            options={keep};
            if (plan.present) options.push_back(erase);
            if (!plan.request.folder.empty() && !plan.lists_to_delete.size())
                options[0]=tr(L"Delete the folder",L"删除文件夹");
        }
        int previous=0;
        while (true) {
            const auto first=confirm_deletion(instance,window,cn,title,summary,options,{},previous);
            if (first<0) { if (batch_mode) leave_batch(); return; }
            if (!library_only && first==0) { apply_deletion(std::move(plan),DeleteMusic::keep); return; }
            if (!plan.shared) { apply_deletion(std::move(plan),DeleteMusic::all); return; }
            previous=first;

            std::vector<std::wstring> details;
            for (const auto& [key,track]:plan.tracks) if (!track.other_playlists.empty()) {
                auto detail=wide(track.title)+L"  —  ";
                for (std::size_t i=0;i<track.other_playlists.size();++i) {
                    if (i) detail+=L"  ·  ";
                    detail+=playlist_label({track.other_playlists[i],{}});
                }
                details.push_back(std::move(detail));
            }
            const auto affected=std::to_wstring(plan.other_playlists), shared=std::to_wstring(plan.shared);
            const auto total=std::to_wstring(plan.present);
            const auto shared_summary=cn?L"选中的 "+total+L" 首曲目中，有 "+shared+L" 首同时存在于 "+affected+
                L" 个其他歌单。请选择如何处理音乐文件。":
                shared+L" of "+total+(plan.present==1?L" song":L" songs")+
                (plan.shared==1?L" also appears in ":L" also appear in ")+affected+
                (plan.other_playlists==1?L" other playlist. ":L" other playlists. ")+L"Choose how to handle the music files.";
            const auto counts=[&](std::size_t deletes) {
                const auto removed=std::to_wstring(deletes), kept=std::to_wstring(plan.present-deletes);
                return cn?L"（删除 "+removed+L"，保留 "+kept+L" 首）":L" ("+removed+L" deleted, "+kept+L" kept)";
            };
            const auto second=confirm_deletion(instance,window,cn,
                tr(L"Some songs are in other playlists",L"部分歌曲存在于其他歌单"),shared_summary,{
                    tr(L"Keep all music",L"全部保留在资料库")+counts(0),
                    tr(L"Delete only unshared music",L"仅删除未被其他歌单引用的音乐文件")+counts(plan.present-plan.shared),
                    tr(L"Delete all and clear other references",L"全部删除并清理其他歌单的引用")+counts(plan.present)},details);
            if (second==delete_back) continue;
            if (second==delete_cancel) { if (batch_mode) leave_batch(); return; }
            const DeleteMusic choices[]={DeleteMusic::keep,DeleteMusic::unshared,DeleteMusic::all};
            if (library_only && second==0) return;
            apply_deletion(std::move(plan),choices[second]);
            return;
        }
    }

    void begin_deletion(DeleteRequest request) {
        const auto focus=GetFocus();
        start(tr(L"Checking playlist references…",L"正在检查歌单引用…"),[this,request=std::move(request),focus]{
            auto plan=plan_delete(*library,request);
            return [this,plan=std::move(plan),focus]() mutable {
                return_delete_focus(focus);
                review_deletion(std::move(plan));
                if (!busy) return_delete_focus(focus);
            };
        });
    }

    void delete_selected_tracks(bool references) {
        const auto picked=selected();
        if (picked.empty()) return;
        DeleteRequest request;
        if (references) {
            request.entry_list=view.path;
            for (const auto& row:picked) request.entries.push_back({row.entry,tracks[row.track].relative});
        } else request.music=track_paths(picked);
        begin_deletion(std::move(request));
    }

    std::wstring delete_playlists_label(std::size_t count) const {
        return cn?L"删除 "+std::to_wstring(count)+L" 个歌单":
            L"Delete "+std::to_wstring(count)+(count==1?L" playlist":L" playlists");
    }

    void enable_batch_actions() {
        EnableWindow(batch_all_button,!busy && playlist_selection.size()<playlists.size());
        EnableWindow(batch_none_button,!busy && !playlist_selection.empty());
        EnableWindow(batch_delete_button,!busy && !playlist_selection.empty());
    }

    void update_batch_selection() {
        batch_rows.clear();
        if (batch_mode) for (std::size_t i=0;i<playlists.size();++i)
            if (playlist_selection.count(path_key(playlists[i].relative))) batch_rows.push_back(i);
        const auto count=std::to_wstring(batch_rows.size());
        SetWindowTextW(batch_count,(cn?L"已选择 "+count+L" 个歌单":count+(batch_rows.size()==1?L" playlist selected":L" playlists selected")).c_str());
        SetWindowTextW(batch_delete_button,delete_playlists_label(batch_rows.size()).c_str());
        ListView_SetItemCountEx(batch_results,int(batch_rows.size()),LVSICF_NOSCROLL);
        enable_batch_actions();
        InvalidateRect(batch_results,nullptr,FALSE);
        InvalidateRect(side,nullptr,FALSE);
        InvalidateRect(playlist_select_button,nullptr,FALSE);
        if (batch_mode) layout();
    }

    std::vector<fs::path> picked_playlists() const {
        std::vector<fs::path> result;
        result.reserve(playlist_selection.size());
        for (const auto i:batch_rows) result.push_back(playlists[i].relative);
        return result;
    }

    void leave_batch() {
        batch_mode=false;
        playlist_selection.clear();
        if (view.kind==Pane::playlist) playlist_anchor=view.path;
        update_batch_selection();
        layout();
        SetFocus(side);
    }

    HTREEITEM next_expanded_item(HTREEITEM item) const {
        if (TreeView_GetItemState(side,item,TVIS_EXPANDED)&TVIS_EXPANDED)
            if (auto child=TreeView_GetChild(side,item)) return child;
        for (auto node=item;node;node=TreeView_GetParent(side,node))
            if (auto sibling=TreeView_GetNextSibling(side,node)) return sibling;
        return nullptr;
    }

    void select_playlist_click(const fs::path& path,WPARAM modifiers) {
        const auto key=path_key(path);
        if (!batch_mode) {
            batch_mode=true;
            if (view.kind==Pane::playlist) {
                playlist_selection.insert(path_key(view.path));
                playlist_anchor=view.path;
            }
        }
        if (modifiers&MK_SHIFT) {
            std::vector<std::string> visible;
            for (auto item=TreeView_GetRoot(side);item;item=next_expanded_item(item)) {
                const auto& node=nodes.at(item);
                if (node.kind==Pane::playlist) visible.push_back(path_key(node.path));
            }
            const auto end=std::find(visible.begin(),visible.end(),key);
            if (end!=visible.end()) {
                auto start=std::find(visible.begin(),visible.end(),path_key(playlist_anchor));
                if (start==visible.end()) {start=end;playlist_anchor=path;}
                if (!(modifiers&MK_CONTROL)) for (const auto& visible_key:visible) playlist_selection.erase(visible_key);
                const auto range=std::minmax(start,end);
                playlist_selection.insert(range.first,std::next(range.second));
            }
        } else {
            if (!playlist_selection.erase(key)) {
                playlist_selection.insert(key);
                playlist_anchor=path;
            } else if (path_key(playlist_anchor)==key) {
                playlist_anchor=playlist_selection.count(path_key(view.path))?view.path:
                    playlist_selection.empty()?fs::path{}:fs::u8path(*playlist_selection.begin());
            }
        }
        update_batch_selection();
    }

    void name_playlist_expander() {
        SetWindowTextW(playlist_expand_button,settings.playlists_collapsed?
                       tr(L"Expand playlists",L"展开歌单"):tr(L"Collapse playlists",L"折叠歌单"));
    }

    void persist_playlist_folding() {
        settings.collapsed_playlist_folders.assign(collapsed_folders.begin(),collapsed_folders.end());
        save_settings(config,settings);
    }

    void fold_playlist_section(bool collapse) {
        settings.playlists_collapsed=collapse;
        rendering=true;
        const auto top=TreeView_GetFirstVisible(side);
        TreeView_Expand(side,playlist_heading,collapse?TVE_COLLAPSE:TVE_EXPAND);
        if (top && navigation_expanded(top)) TreeView_Select(side,top,TVGN_FIRSTVISIBLE);
        rendering=false;
        name_playlist_expander();
        InvalidateRect(playlist_expand_button,nullptr,FALSE);
        position_playlist_add();
        persist_playlist_folding();
    }

    void apply_playlist_moves(const std::vector<PlaylistMove>& moves) {
        if (view.kind==Pane::playlist || view.kind==Pane::folder) view.path=moved_playlist_path(view.path,moves);
        playlist_anchor=moved_playlist_path(playlist_anchor,moves);
        for (auto& selected:settings.selected)
            selected=moved_playlist_path(fs::u8path(selected),moves).generic_u8string();
        std::set<std::string> selected, folds;
        for (const auto& key:playlist_selection)
            selected.insert(path_key(moved_playlist_path(fs::u8path(key),moves)));
        for (const auto& key:collapsed_folders)
            folds.insert(path_key(moved_playlist_path(fs::u8path(key),moves)));
        playlist_selection=std::move(selected);
        collapsed_folders=std::move(folds);
    }

    void change_playlist_files(std::function<std::vector<PlaylistMove>()> change,fs::path unwrapped={}) {
        start(tr(L"Updating playlists…",L"正在更新歌单…"),[this,change=std::move(change),unwrapped=std::move(unwrapped)]{
            auto moves=change();
            auto lists=library->playlists();
            auto folders=library->playlist_folders();
            return [this,moves=std::move(moves),lists=std::move(lists),folders=std::move(folders),unwrapped]() mutable {
                apply_playlist_moves(moves);
                if (!unwrapped.empty()) {
                    collapsed_folders.erase(path_key(unwrapped));
                    if (view.kind==Pane::folder && path_key(view.path)==path_key(unwrapped)) {
                        const auto parent=unwrapped.parent_path();
                        view=parent.empty()?Node{}:Node{Pane::folder,{},parent};
                    }
                }
                playlists=std::move(lists);
                playlist_folders=std::move(folders);
                rebuild_library(moves);
                persist_playlist_folding();
                say(tr(L"Playlists updated",L"已更新歌单"));
            };
        });
    }

    void move_playlists_to(std::vector<fs::path> items,fs::path folder) {
        if (items.empty()) return;
        change_playlist_files([this,items=std::move(items),folder=std::move(folder)] {
            return library->move_playlist_items(items,folder);
        });
    }

    void choose_playlist_destination(const std::vector<fs::path>& items) {
        if (items.empty()) return;
        Dialog d; d.type=IDD_ONE_CHOICE; d.title=tr(L"Move to playlist folder",L"移动到歌单文件夹");
        std::vector<fs::path> available{{}};
        d.labels.emplace_back(tr(L"Playlists (top level)",L"歌单（顶层）"));
        for (const auto& folder:playlist_folders) {
            if (std::any_of(items.begin(),items.end(),[&](const fs::path& item) {
                return item==folder || in_playlist_folder(folder,item);
            })) continue;
            available.push_back(folder);
            d.labels.push_back(folder.generic_wstring());
        }
        if (prompt(d) && !d.choices.empty()) move_playlists_to(items,available.at(d.choices.front()));
    }

    void delete_folder(fs::path folder) {
        if (folder.empty()) return;
        const auto count=std::count_if(playlists.begin(),playlists.end(),[&](const Playlist& p) {
            return in_playlist_folder(p.relative,folder);
        });
        if (count) {
            const auto name=folder.filename().wstring(), n=std::to_wstring(count);
            const auto summary=cn?L"文件夹“"+name+L"”中有 "+n+L" 个歌单。":
                L"“"+name+L"” contains "+n+L" playlist(s).";
            const auto choice=confirm_deletion(instance,window,cn,tr(L"Delete playlist folder",L"删除歌单文件夹"),summary,{
                tr(L"Delete the folder and move its contents up one level",L"仅删除文件夹，并将内容移到上一级"),
                tr(L"Delete the folder and all its playlists",L"删除文件夹及其中所有歌单")});
            if (choice<0) return;
            if (choice==0) {
                change_playlist_files([this,folder] {return library->unwrap_playlist_folder(folder);},folder);
                return;
            }
        }
        DeleteRequest request;
        request.folder=std::move(folder);
        begin_deletion(std::move(request));
    }

    void command(unsigned id,const fs::path& clicked_playlist={}) {
        if (id==apply_sync && converting) {
            // Running encodes stop at their next sample; finished files stay in the cache.
            conversion_cancelled=true;
            say(tr(L"Cancelling the conversion…",L"正在取消转换…"));
            update_device_view();
            return;
        }
        if (busy) return;
        const auto& destination=clicked_playlist.empty() && view.kind==Pane::playlist?view.path:clicked_playlist;
        switch (id) {
        case import_files: choose_music_files(); break;
        case playlist_files: if (!destination.empty()) choose_music_files(destination); break;
        case playlist_library:
            if (!destination.empty() && !tracks.empty())
                append_to_playlist(destination,pick_library_tracks(instance,window,tracks,cn));
            break;
        case manage_playlist:
            if (!destination.empty()) playlist_menu(destination,button_anchor(playlist_manage_button));
            break;
        case import_folder: {
            const auto folder=choose_folder(window);
            if (!folder.empty()) import_paths({folder});
            break;
        }
        case import_itunes: detect_itunes(); break;
        case browse_itunes: browse_for_itunes(); break;
        case import_playlist: {
            const auto files=choose_files(window,L"Playlists (*.m3u8;*.m3u)\0*.m3u8;*.m3u\0",false);
            if(!files.empty()) import_list_file(files.front());
            break;
        }
        case choose_library: {
            const auto p=choose_folder(window);
            if(!p.empty()) { ensure_host(p); auto next=std::make_shared<Library>(p); playback.stop(); playing_path.clear();
                playing_title.clear(); playing_artist.clear();
                library=std::move(next); settings.library_root=library->root; settings.selected.clear();
                settings.playlists_collapsed=false; collapsed_folders.clear(); settings.collapsed_playlist_folders.clear();
                playlist_anchor.clear();
                if (batch_mode) leave_batch();
                save_settings(config,settings); configure_voiceover(); view={}; catalogue.reset(); refresh(); load_library(false); }
            break;
        }
        case new_playlist: {
            Dialog d;d.title=tr(L"New playlist",L"新建歌单");
            const auto folder=!clicked_playlist.empty()?clicked_playlist:view.kind==Pane::folder?view.path:fs::path{};
            if(prompt(d)&&!d.text.empty()) {auto p=library->new_playlist(utf8(d.text),folder);
                if (batch_mode) leave_batch();
                view={Pane::playlist,{},p.relative};sort_column=-1;ascending=true;reset_search();reload(false);
                playlist_anchor=p.relative;
                SetFocus(playlist_files_button);}
            break;
        }
        case playlist_new_menu: {
            const auto action=popup(button_anchor(playlist_add),{
                {new_playlist,tr(L"New playlist…",L"新建歌单…")},
                {new_playlist_folder,tr(L"New playlist folder…",L"新建歌单文件夹…")}});
            if (action) command(action);
            break;
        }
        case new_playlist_folder: {
            Dialog d;d.title=tr(L"New playlist folder",L"新建歌单文件夹");
            const auto folder=!clicked_playlist.empty()?clicked_playlist:view.kind==Pane::folder?view.path:fs::path{};
            if (prompt(d) && !d.text.empty()) {
                change_playlist_files([this,folder,name=utf8(d.text)] {
                    library->new_playlist_folder(name,folder);
                    return std::vector<PlaylistMove>{};
                });
            }
            break;
        }
        case rename_playlist_folder: if (!clicked_playlist.empty()) {
            const auto folder=clicked_playlist;
            Dialog d;d.title=tr(L"Rename playlist folder",L"重命名歌单文件夹");d.text=folder.filename().wstring();
            if (prompt(d) && !d.text.empty()) change_playlist_files([this,folder,name=utf8(d.text)] {
                return library->rename_playlist_folder(folder,name);
            });
            } break;
        case delete_playlist_folder: delete_folder(clicked_playlist);break;
        case toggle_playlist_section: fold_playlist_section(!settings.playlists_collapsed);break;
        case select_playlists:
            if (batch_mode && clicked_playlist.empty()) leave_batch();
            else {
                batch_mode=true;
                if (!clicked_playlist.empty()) {
                    playlist_anchor=clicked_playlist;
                    playlist_selection.insert(path_key(clicked_playlist));
                }
                update_batch_selection();
                SetFocus(side);
            }
            break;
        case batch_all:
            if (batch_mode) {
                for (const auto& p:playlists) playlist_selection.insert(path_key(p.relative));
                update_batch_selection();
            }
            break;
        case batch_none: if (batch_mode) {playlist_selection.clear();playlist_anchor.clear();update_batch_selection();}break;
        case batch_cancel: if (batch_mode) leave_batch();break;
        case batch_delete:
            if (batch_mode && !playlist_selection.empty()) {
                DeleteRequest request;
                request.playlists=picked_playlists();
                begin_deletion(std::move(request));
            }
            break;
        case move_playlist_here: case move_playlist_parent: {
            auto items=batch_mode && (clicked_playlist.empty() || playlist_selection.count(path_key(clicked_playlist)))?
                picked_playlists():std::vector<fs::path>{destination};
            if (items.empty() || items.front().empty()) break;
            if (id==move_playlist_here) choose_playlist_destination(items);
            else {
                const auto parent=items.front().parent_path();
                if (!parent.empty() && std::all_of(items.begin(),items.end(),[&](const fs::path& path) {
                    return path_key(path.parent_path())==path_key(parent);
                })) move_playlists_to(std::move(items),parent.parent_path());
            }
            break;
        }
        case add_to_playlist: {
            const auto picked=selected();if(picked.empty() || playlists.empty())break;
            Dialog d;d.type=IDD_CHOOSE;d.title=tr(L"Add to playlists",L"添加到歌单");
            for(const auto& p:playlists)d.labels.push_back(playlist_label(p));
            if(prompt(d) && !d.choices.empty()){
                const auto paths=track_paths(picked);
                for(const auto i:d.choices) library->append_playlist_tracks(playlists.at(i).relative,paths);
                reload(false);
            }
            break;
        }
        case remove_entries: if(!batch_mode && view.kind==Pane::playlist) delete_selected_tracks(true);break;
        case move_entries_up: move_playlist_selection(false,true);break;
        case move_entries_down: move_playlist_selection(true,true);break;
        case rename_playlist: if(!destination.empty()){const auto from=destination;Dialog d;
            d.title=tr(L"Rename playlist",L"重命名歌单");d.text=from.stem().wstring();
            if(prompt(d)&&!d.text.empty()){
                change_playlist_files([this,from,name=utf8(d.text)] {
                    return std::vector<PlaylistMove>{{from,library->rename_playlist(library->playlist(from),name).relative}};
                });
            }} break;
        case delete_playlist: {
            if (batch_mode && clicked_playlist.empty()) command(batch_delete);
            else if (!destination.empty()) {
                DeleteRequest request;
                request.playlists={destination};
                begin_deletion(std::move(request));
            }
            break;
        }
        case edit_tags: {const auto items=selected();if(items.size()!=1)break;
            const auto track=tracks[items.front().track];Dialog d;d.type=IDD_TAGS;d.tags=track.tags;
            d.title=tr(L"Edit managed track",L"编辑资料库曲目");
            if(prompt(d)){playback.stop();playing_path.clear();library->edit_track(track,d.tags);reload();}break;}
        case delete_track: if (!batch_mode) delete_selected_tracks(false);break;
        case reveal_track: reveal_selected_track();break;
        case play_selection:
            if (ListView_GetSelectedCount(songs)==1) play_track(ListView_GetNextItem(songs,-1,LVNI_SELECTED));
            break;
        case play: {
            if (playback.active()) toggle_playback();
            else if (!grouped()) {
                const auto row=ListView_GetNextItem(songs,-1,LVNI_SELECTED);
                play_track(row>=0?row:0);
            }
            break;
        }
        case back: if(view.kind==Pane::artist||view.kind==Pane::album){view.text.clear();sort_column=-1;ascending=true;
            reset_search();set_columns();refresh_rows();layout();} break;
        case refresh_device: view={Pane::device,{},{}};refresh();reload(false);break;
        case device_actions: device_menu();break;
        case device_import: if(target)start(tr(L"Reading shuffle library…",L"正在读取 shuffle 资料库…"),[this,device=*target]{
            auto source=device_library(device);return [this,source=std::move(source)]() mutable{choose_import(std::move(source));};});break;
        case add_to_device: add_songs_to_shuffle(selected()); break;
        case apply_sync: snapshot_sync();break;
        case eject_device:
            if (!target) break;
            eject(*target);
            target.reset(); inventory.reset(); inventory_error.clear();
            invalidate_capacity();
            update_device_view();
            layout();
            say(tr(L"Shuffle ejected",L"shuffle 已弹出"));
            break;
        case restore: if(target){
            auto backups=recoverable_backups(*library,*target);
            if(backups.empty()){say(tr(L"No interrupted sync for this shuffle",L"这台 shuffle 没有中断的同步"));break;}
            if(confirm(tr(L"Restore files affected by the interrupted sync?",L"恢复本次中断的同步所涉及的文件？"),tr(L"Recover",L"恢复"))){
                const auto b=backups.front().directory;
                start(tr(L"Recovering interrupted sync…",L"正在恢复中断的同步…"),[this,device=*target,b]{
                    restore_backup(*library,device,b,true);
                    return [this]{refresh();say(tr(L"Interrupted sync recovered",L"已恢复中断的同步"));};});}
            }break;
        case english:case chinese:
            cn=id==chinese; settings.ui_language=cn?"zh":"en";save_options();localize();reload(false);
            // Messages from earlier work stay in the language they were written in; the idle prompt follows the UI.
            if (!busy) say(tr(L"Ready",L"就绪"));
            break;
        case voice_language:save_options();invalidate_capacity();update_device_view();break;
        case enable_voice:
            settings.voice_enabled=!settings.voice_enabled;
            save_options();invalidate_capacity();update_device_view();InvalidateRect(voice_check,nullptr,FALSE);
            break;
        case enable_conversion: {
            auto value=conversion();
            value.enabled=!value.enabled;
            set_conversion(value);
            break;
        }
        case conversion_rate: {
            const auto i=SendMessageW(convert_rate,CB_GETCURSEL,0,0);
            if (i<0 || i>=LRESULT(std::size(conversion_rates))) break;
            auto value=conversion();
            value.kbps=conversion_rates[i];
            set_conversion(value);
            break;
        }
        case locate_voiceover: locate_kit(); break;
        case about:
            notice(instance,window,Notice::info,tr(L"About iPod Manager",L"关于 iPod 管理器"),tr(L"iPod Manager 1.1",L"iPod 管理器 1.1"),
                   tr(L"Portable manager for the fourth-generation iPod shuffle.\n\n"
                      L"Uses the original Apple VoiceOver Kit from the portable VoiceOver folder or the one installed with iTunes. No data leaves this computer.",
                      L"第四代 iPod shuffle 便携管理工具。\n\n使用便携 VoiceOver 文件夹中或随 iTunes 安装的原版 Apple VoiceOver 组件。所有数据都保留在本机。"),
                   tr(L"OK",L"确定"));
            break;
        }
    }

    LRESULT notify(NMHDR* h) {
        if (h->hwndFrom==playlist_add_tip && h->code==TTN_GETDISPINFOW) {
            auto& tip=*reinterpret_cast<NMTTDISPINFOW*>(h);
            if (h->idFrom==playlist_name_tool) tip.lpszText=playlist_tip_text.data();
            else if (h->idFrom==UINT_PTR(playlist_select_button))
                tip.lpszText=const_cast<wchar_t*>(tr(L"Select multiple playlists",L"选择多个歌单"));
            else tip.lpszText=const_cast<wchar_t*>(tr(L"Add playlist or folder",L"新建歌单或文件夹"));
            return 0;
        }
        if (h->hwndFrom==side && h->code==NM_CUSTOMDRAW)
            return draw_navigation(*reinterpret_cast<NMTVCUSTOMDRAW*>(h));
        if (h->hwndFrom==checklist && h->code==NM_CUSTOMDRAW)
            return draw_checklist(*reinterpret_cast<NMLVCUSTOMDRAW*>(h));
        if (h->hwndFrom==songs && h->code==NM_CUSTOMDRAW)
            return draw_songs(*reinterpret_cast<NMLVCUSTOMDRAW*>(h));
        if (h->hwndFrom==slider && h->code==NM_CUSTOMDRAW)
            return ui::slider(*reinterpret_cast<NMCUSTOMDRAW*>(h),slider,dpi);
        if (h->hwndFrom==batch_results && h->code==LVN_GETDISPINFOW) {
            auto& cell=reinterpret_cast<NMLVDISPINFOW*>(h)->item;
            if ((cell.mask&LVIF_TEXT) && cell.iItem>=0 && std::size_t(cell.iItem)<batch_rows.size())
                lstrcpynW(cell.pszText,playlist_label(playlists[batch_rows[cell.iItem]]).c_str(),cell.cchTextMax);
            return 0;
        }
        if (h->hwndFrom==side && h->code==TVN_SELCHANGINGW && !rendering) {
            const auto item=reinterpret_cast<NMTREEVIEWW*>(h)->itemNew.hItem;
            const auto node=nodes.find(item);
            if (node!=nodes.end() && node->second.heading) return TRUE;
        } else if (h->hwndFrom==side && h->code==NM_RCLICK && !busy) {
            POINT point{}; GetCursorPos(&point);
            navigation_context(point);
            return TRUE;
        } else if (h->hwndFrom==side && h->code==TVN_BEGINDRAGW && !busy) {
            begin_navigation_move(reinterpret_cast<NMTREEVIEWW*>(h)->itemNew.hItem);
        } else if (h->hwndFrom==side && h->code==TVN_ITEMEXPANDEDW && !rendering && !busy) {
            const auto* expand=reinterpret_cast<NMTREEVIEWW*>(h);
            const auto node=nodes.find(expand->itemNew.hItem);
            if (node!=nodes.end() && node->second.kind==Pane::folder && !node->second.heading)
                remember_folder_fold(node->second.path,(expand->itemNew.state&TVIS_EXPANDED)==0);
            position_playlist_add();
        } else if (h->hwndFrom==side && h->code==TVN_SELCHANGEDW && !rendering && !busy) {
            const auto item=reinterpret_cast<NMTREEVIEWW*>(h)->itemNew.hItem;
            const auto node=nodes.find(item);
            if (node!=nodes.end()) {
                if (batch_mode && node->second.kind==Pane::folder) return 0;
                if (batch_mode) leave_batch();
                view=node->second;sort_column=-1;ascending=true;
                if (view.kind==Pane::playlist) playlist_anchor=view.path;
                reset_search();
                set_columns();refresh_rows();layout();
            }
        } else if (h->hwndFrom==songs && h->code==LVN_GETDISPINFOW) {
            auto& item=reinterpret_cast<NMLVDISPINFOW*>(h)->item;
            if ((item.mask&LVIF_TEXT) && item.iItem>=0 && item.cchTextMax>0) {
                std::string value;
                if (grouped()) { if (std::size_t(item.iItem)<groups.size()) value=group_cell(groups[item.iItem],item.iSubItem); }
                else if (std::size_t(item.iItem)<rows.size()) value=cell(rows[item.iItem],item.iSubItem);
                const auto text=wide(value);
                lstrcpynW(item.pszText,text.c_str(),item.cchTextMax);
            }
        } else if (h->hwndFrom==songs && h->code==LVN_COLUMNCLICK && !busy) {
            const auto col=reinterpret_cast<NMLISTVIEW*>(h)->iSubItem;
            ascending=sort_column==col?!ascending:true;
            sort_column=col;refresh_rows();
        } else if (h->hwndFrom==songs && (h->code==NM_DBLCLK || h->code==NM_RETURN) && !busy) {
            const int index=h->code==NM_DBLCLK?reinterpret_cast<NMITEMACTIVATE*>(h)->iItem:ListView_GetNextItem(songs,-1,LVNI_FOCUSED);
            if (grouped()) open_group(index);
            else play_track(index);
        } else if (h->hwndFrom==songs && h->code==NM_RCLICK && !busy && !grouped()) {
            POINT point{};
            GetCursorPos(&point);
            song_menu(reinterpret_cast<NMITEMACTIVATE*>(h)->iItem,point);
            return TRUE;
        } else if(h->hwndFrom==songs && h->code==LVN_BEGINDRAG && !busy && !grouped()) {
            dragging=reinterpret_cast<NMLISTVIEW*>(h)->iItem;SetCapture(window);
        } else if(h->hwndFrom==checklist && h->code==LVN_ITEMCHANGED && !rendering && !busy) {
            const auto& change=*reinterpret_cast<NMLISTVIEW*>(h);
            if ((change.uOldState&LVIS_STATEIMAGEMASK)!=(change.uNewState&LVIS_STATEIMAGEMASK)) {
                save_options(); invalidate_capacity(); update_device_view();
            }
        } else if(h->hwndFrom==checklist && h->code==NM_CLICK && !busy) {
            LVHITTESTINFO hit{}; hit.pt=reinterpret_cast<NMITEMACTIVATE*>(h)->ptAction;
            ListView_SubItemHitTest(checklist,&hit);
            if (hit.iItem>=0 && !(hit.flags&LVHT_ONITEMSTATEICON))
                ListView_SetCheckState(checklist,hit.iItem,!ListView_GetCheckState(checklist,hit.iItem));
        }
        return 0;
    }

    struct Action { unsigned id; const wchar_t* label; bool enabled=true; };

    unsigned popup(POINT point,const std::vector<Action>& actions) const {
        const auto menu=CreatePopupMenu();
        if (!menu) return 0;
        for (const auto& a:actions) {
            if (a.id) AppendMenuW(menu,MF_STRING|(a.enabled?MF_ENABLED:MF_GRAYED),a.id,a.label);
            else AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        }
        const auto action=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,point.x,point.y,0,window,nullptr);
        DestroyMenu(menu);
        return action;
    }

    static POINT button_anchor(HWND button) {
        RECT r{}; GetWindowRect(button,&r);
        return {r.left,r.bottom};
    }

    HTREEITEM navigation_item(POINT point) const {
        if (!PtInRectClient(side,point)) return nullptr;
        TVHITTESTINFO hit{};hit.pt=point;TreeView_HitTest(side,&hit);
        if (hit.hItem) return hit.hItem;
        for (auto item=TreeView_GetFirstVisible(side);item;item=TreeView_GetNextVisible(side,item)) {
            RECT bounds{};
            if (!TreeView_GetItemRect(side,item,&bounds,FALSE) || bounds.top>point.y) break;
            if (bounds.top<=point.y && bounds.bottom>point.y) return item;
        }
        return nullptr;
    }

    void remember_folder_fold(const fs::path& folder,bool collapsed) {
        if (collapsed) collapsed_folders.insert(path_key(folder));
        else collapsed_folders.erase(path_key(folder));
        persist_playlist_folding();
    }

    void toggle_folder(HTREEITEM item,const fs::path& folder) {
        const bool collapse=(TreeView_GetItemState(side,item,TVIS_EXPANDED)&TVIS_EXPANDED)!=0;
        const auto top=TreeView_GetFirstVisible(side);
        rendering=true;
        TreeView_Expand(side,item,collapse?TVE_COLLAPSE:TVE_EXPAND);
        if (top && navigation_expanded(top)) TreeView_Select(side,top,TVGN_FIRSTVISIBLE);
        rendering=false;
        remember_folder_fold(folder,collapse);
        position_playlist_add();
    }

    bool navigation_press(POINT point,WPARAM modifiers) {
        if (busy) return false;
        const auto item=navigation_item(point);
        const auto hit=nodes.find(item);
        if (hit==nodes.end()) return false;
        if (hit->second.kind==Pane::folder && !hit->second.heading && TreeView_GetChild(side,item)) {
            RECT row{}, area{};
            GetClientRect(side,&area);
            if (TreeView_GetItemRect(side,item,&row,FALSE)) {
                const auto arrow=folder_expander(row,area);
                if (PtInRect(&arrow,point)) {toggle_folder(item,hit->second.path);return true;}
            }
        }
        if (hit->second.kind!=Pane::playlist || (!batch_mode && !(modifiers&(MK_CONTROL|MK_SHIFT)))) return false;
        SetFocus(side);
        hide_playlist_name();
        pressed_playlist=item;
        playlist_press=point;
        playlist_modifiers=modifiers;
        SetCapture(side);
        return true;
    }

    void navigation_drag(POINT point) {
        if (std::abs(point.x-playlist_press.x)<GetSystemMetricsForDpi(SM_CXDRAG,dpi) &&
            std::abs(point.y-playlist_press.y)<GetSystemMetricsForDpi(SM_CYDRAG,dpi)) return;
        const auto item=pressed_playlist;
        pressed_playlist=nullptr;
        ReleaseCapture();
        if (!(playlist_modifiers&(MK_CONTROL|MK_SHIFT))) begin_navigation_move(item);
    }

    void navigation_release(POINT point) {
        const auto item=pressed_playlist;
        pressed_playlist=nullptr;
        ReleaseCapture();
        if (item==navigation_item(point)) select_playlist_click(nodes.at(item).path,playlist_modifiers);
    }

    void begin_navigation_move(HTREEITEM item) {
        const auto found=nodes.find(item);
        if (found==nodes.end() || found->second.heading) return;
        const auto& node=found->second;
        if (node.kind!=Pane::playlist && node.kind!=Pane::folder) return;
        moving_playlists=batch_mode && playlist_selection.count(path_key(node.path))?
            picked_playlists():std::vector<fs::path>{node.path};
        hide_playlist_name();
        SetCapture(window);
    }

    HTREEITEM move_destination(POINT point) const {
        MapWindowPoints(window,side,&point,1);
        const auto target_item=navigation_item(point);
        const auto found=nodes.find(target_item);
        if (found==nodes.end() || found->second.kind!=Pane::folder) return nullptr;
        const auto& folder=found->second.path;
        if (std::any_of(moving_playlists.begin(),moving_playlists.end(),[&](const fs::path& path) {
            return path_key(path)==path_key(folder) || in_playlist_folder(folder,path);
        })) return nullptr;
        return target_item;
    }

    void update_navigation_drop(POINT point) {
        const auto item=move_destination(point);
        if (item!=playlist_drop_item) {
            playlist_drop_item=item;
            InvalidateRect(side,nullptr,FALSE);
        }
        SetCursor(LoadCursorW(nullptr,item?IDC_SIZEALL:IDC_NO));
    }

    void finish_navigation_move(POINT point) {
        const auto item=move_destination(point);
        auto sources=std::move(moving_playlists);
        moving_playlists.clear();
        playlist_drop_item=nullptr;
        ReleaseCapture();
        InvalidateRect(side,nullptr,FALSE);
        if (item) move_playlists_to(std::move(sources),nodes.at(item).path);
    }

    int navigation_indent(HTREEITEM item) const {
        int depth=0;
        for (auto p=TreeView_GetParent(side,item);p;p=TreeView_GetParent(side,p)) ++depth;
        return px(10+std::clamp(depth-1,0,4)*14);
    }

    TOOLINFOW playlist_name_tool_info() const {
        TOOLINFOW info{};
        info.cbSize=sizeof(info);
        info.uFlags=TTF_TRACK;
        info.hwnd=window;
        info.uId=playlist_name_tool;
        info.lpszText=LPSTR_TEXTCALLBACKW;
        return info;
    }

    void hide_playlist_name() {
        if (!tipped_playlist) return;
        KillTimer(window,navigation_tip_timer);
        const auto tip=playlist_name_tool_info();
        SendMessageW(playlist_add_tip,TTM_TRACKACTIVATE,FALSE,LPARAM(&tip));
        tipped_playlist=nullptr;
        playlist_tip_text.clear();
    }

    void hover_playlist_name(POINT point) {
        if (!playlist_add_tip || busy || rendering || GetCapture()) return;
        const auto item=navigation_item(point);
        if (item==tipped_playlist) return;
        hide_playlist_name();
        const auto found=nodes.find(item);
        if (found==nodes.end() || found->second.heading ||
            (found->second.kind!=Pane::playlist && found->second.kind!=Pane::folder)) return;
        tipped_playlist=item;
        TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,side,0};
        TrackMouseEvent(&leave);
        const auto text=(found->second.kind==Pane::folder?found->second.path.filename():found->second.path.stem()).wstring();
        RECT area{}; GetClientRect(side,&area);
        const auto dc=GetDC(side);
        const auto extent=ui::measure(dc,text,small_font);
        ReleaseDC(side,dc);
        if (extent.cx>area.right-navigation_indent(item)-px(TreeView_GetChild(side,item)?52:34)) {
            playlist_tip_text=text;
            SetTimer(window,navigation_tip_timer,500,nullptr);
        }
    }

    void show_playlist_name() {
        KillTimer(window,navigation_tip_timer);
        if (playlist_tip_text.empty() || busy) return;
        POINT screen{}; GetCursorPos(&screen);
        auto point=screen;
        ScreenToClient(side,&point);
        if (navigation_item(point)!=tipped_playlist) return;
        const auto tip=playlist_name_tool_info();
        SendMessageW(playlist_add_tip,TTM_TRACKPOSITION,0,MAKELPARAM(screen.x,screen.y+px(18)));
        SendMessageW(playlist_add_tip,TTM_TRACKACTIVATE,TRUE,LPARAM(&tip));
    }

    void playlist_menu(fs::path destination,POINT point) {
        if (batch_mode && playlist_selection.count(path_key(destination))) {
            const auto count=delete_playlists_label(playlist_selection.size())+L"…";
            const auto picked=picked_playlists();
            const auto parent=picked.front().parent_path();
            const bool can_move_up=!parent.empty() && std::all_of(picked.begin(),picked.end(),[&](const fs::path& path) {
                return path_key(path.parent_path())==path_key(parent);
            });
            const auto action=popup(point,{
                {move_playlist_here,tr(L"Move selection to folder…",L"将所选歌单移动到文件夹…")},
                {move_playlist_parent,tr(L"Move up one level",L"移到上一级"),can_move_up},
                {batch_delete,count.c_str()},{batch_cancel,tr(L"Cancel selection",L"取消选择")}});
            if (action) command(action,destination);
            return;
        }
        const auto action=popup(point,{
            {playlist_files,tr(L"Add music…",L"添加音乐…")},
            {playlist_library,tr(L"Add from library…",L"从资料库添加…"),!tracks.empty()},
            {0,L""},{rename_playlist,tr(L"Rename…",L"重命名…")},
            {move_playlist_here,tr(L"Move to folder…",L"移动到文件夹…")},
            {move_playlist_parent,tr(L"Move up one level",L"移到上一级"),!destination.parent_path().empty()},
            {select_playlists,tr(L"Select multiple playlists",L"选择多个歌单")},
            {delete_playlist,tr(L"Delete playlist…",L"删除歌单…")}});
        if (action) command(action,destination);
    }

    void navigation_context(POINT screen) {
        auto point=screen;
        ScreenToClient(side,&point);
        const auto node=nodes.find(navigation_item(point));
        if (node==nodes.end() || node->second.heading) return;
        if (node->second.kind==Pane::playlist) playlist_menu(node->second.path,screen);
        else if (node->second.kind==Pane::folder) {
            const auto folder=node->second.path;
            const auto action=popup(screen,{
                {new_playlist,tr(L"New playlist…",L"新建歌单…")},
                {new_playlist_folder,tr(L"New playlist folder…",L"新建歌单文件夹…")},
                {0,L""},{rename_playlist_folder,tr(L"Rename folder…",L"重命名文件夹…")},
                {move_playlist_here,tr(L"Move folder…",L"移动文件夹…")},
                {move_playlist_parent,tr(L"Move up one level",L"移到上一级"),!folder.parent_path().empty()},
                {delete_playlist_folder,tr(L"Delete folder…",L"删除文件夹…")}});
            if (action) command(action,folder);
        }
    }

    void device_menu() {
        const auto action=popup(button_anchor(device_actions_button),{
            {refresh_device,tr(L"Check for shuffle",L"检测 shuffle")},
            {device_import,tr(L"Import from shuffle…",L"从 shuffle 导入…"),target.has_value()},
            {restore,tr(L"Recover interrupted sync…",L"恢复中断的同步…"),target.has_value()},
            {0,L""},{locate_voiceover,tr(L"Apple VoiceOver Kit location…",L"Apple VoiceOver Kit 位置…")}});
        if (action) command(action);
    }

    void song_menu(int index, POINT point) {
        if (index<0 || std::size_t(index)>=rows.size()) return;
        if (!(ListView_GetItemState(songs,index,LVIS_SELECTED)&LVIS_SELECTED)) {
            ListView_SetItemState(songs,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemState(songs,index,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        }
        const bool single=ListView_GetSelectedCount(songs)==1;
        std::vector<Action> actions={
            {play_selection,tr(L"Play",L"播放"),single},{0,L""},
            {add_to_playlist,tr(L"Add to playlist…",L"添加到歌单…"),!playlists.empty()},
            {add_to_device,tr(L"Add to iPod…",L"添加到 iPod…"),target.has_value()},
            {0,L""},{edit_tags,tr(L"Track info…\tCtrl+I",L"曲目信息…\tCtrl+I"),single},
            {reveal_track,tr(L"Open file location",L"打开文件位置"),single}};
        if (view.kind==Pane::playlist) {
            actions.insert(actions.end(),{
                {0,L""},{remove_entries,tr(L"Delete songs…\tDel",L"删除曲目…\tDel")},
                {move_entries_up,tr(L"Move up\tAlt+Up",L"向上移动\tAlt+↑"),move_playlist_selection(false,false)},
                {move_entries_down,tr(L"Move down\tAlt+Down",L"向下移动\tAlt+↓"),move_playlist_selection(true,false)}});
        } else if (library_tracks_page()) actions.insert(actions.end(),{
            {0,L""},{delete_track,tr(L"Delete from library…\tDel",L"从资料库删除…\tDel")}});
        const auto action=popup(point,actions);
        if (action) command(action);
    }

    void drop_track(POINT point) {
        const auto index=dragging;
        dragging=-1;
        ReleaseCapture();
        if (index<0 || std::size_t(index)>=rows.size()) return;
        ClientToScreen(window,&point);
        auto nav_point=point;
        ScreenToClient(side,&nav_point);
        const auto hit=nodes.find(navigation_item(nav_point));
        const auto items=(ListView_GetItemState(songs,index,LVIS_SELECTED)&LVIS_SELECTED)?selected():std::vector<Row>{rows[index]};
        if (hit!=nodes.end() && hit->second.kind==Pane::device && !hit->second.heading) {
            add_songs_to_shuffle(items);
            return;
        }
        if (hit!=nodes.end() && hit->second.kind==Pane::playlist) {
            append_to_playlist(hit->second.path,track_paths(items));
            return;
        }
        LVHITTESTINFO list_hit{};list_hit.pt=point;ScreenToClient(songs,&list_hit.pt);
        if(view.kind!=Pane::playlist || !PtInRectClient(songs,list_hit.pt)) return;
        if(!can_reorder()) {say(tr(L"Clear search and reopen the playlist to edit its stored order",L"请清除搜索并重新打开歌单以编辑存储顺序"));return;}
        ListView_HitTest(songs,&list_hit);
        if(list_hit.iItem<0 || list_hit.iItem==index || std::size_t(list_hit.iItem)>=rows.size()) return;
        auto p=current_playlist();
        std::vector<std::size_t> from;
        for (const auto& row:items) {
            check_playlist_row(p,row);
            from.push_back(row.entry);
        }
        const auto to=rows[list_hit.iItem].entry;
        // The virtual table skips missing media, so locate rows by their stored entry index.
        check_playlist_row(p,rows[list_hit.iItem]);
        reorder_playlist_entries(p,from,to);
        library->save_playlist(p);reload(false);
    }

    static bool PtInRectClient(HWND control,POINT p) {RECT rect{};GetClientRect(control,&rect);return PtInRect(&rect,p)!=FALSE;}

    fs::path playlist_drop_target(POINT point) const {
        if (PtInRect(&sidebar_area,point)) {
            MapWindowPoints(window,side,&point,1);
            const auto node=nodes.find(navigation_item(point));
            if (node!=nodes.end() && node->second.kind==Pane::playlist) return node->second.path;
        } else if (view.kind==Pane::playlist && point.x>=sidebar_area.right && point.y>=0 &&
                   point.y<player_area.top && PtInRectClient(window,point)) return view.path;
        return {};
    }

    void move_splitter(int x) {
        RECT client{}; GetClientRect(window,&client);
        const int side_pixels=std::clamp(x-splitter_offset,px(min_sidebar),sidebar_limit(client.right));
        if (side_pixels==sidebar_area.right) return;
        settings.sidebar_width=MulDiv(side_pixels,96,int(dpi));
        layout();
    }

    void finish_splitter() {
        splitting=false;
        if (GetCapture()==window) ReleaseCapture();
        InvalidateRect(window,&splitter_area,FALSE);
        if (settings.sidebar_width!=previous_sidebar) save_settings(config,settings);
    }

#ifdef IPOD_GUI_REVIEW
    void review_music_drop() {
        std::wstring paths;
        for (const auto& p:{gui_review::music_file,gui_review::music_folder}) {
            paths+=p.wstring();
            paths.push_back(wchar_t{});
        }
        paths.push_back(wchar_t{});
        const auto bytes=paths.size()*sizeof(wchar_t);
        const auto drop=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,sizeof(DROPFILES)+bytes);
        gui_review::require(drop!=nullptr,"Cannot allocate the shell-drop test payload");
        auto* data=static_cast<DROPFILES*>(GlobalLock(drop));
        gui_review::require(data!=nullptr,"Cannot lock the shell-drop test payload");
        data->pFiles=sizeof(DROPFILES);
        data->fWide=TRUE;
        std::memcpy(data+1,paths.data(),bytes);
        GlobalUnlock(drop);
        SendMessageW(window,WM_DROPFILES,WPARAM(drop),0);
    }

    void verify_music_review(const ImportReport& result) {
        gui_review::require(result.added==2 && result.issues.empty() && tracks.size()==2,
                            "The shell drop did not import the file and nested folder");
        const auto playlist=library->new_playlist("Music review");
        reload(false);
        const auto item=std::find_if(nodes.begin(),nodes.end(),[&](const auto& node) {
            return node.second.kind==Pane::playlist && node.second.path==playlist.relative;
        });
        RECT bounds{};
        gui_review::require(item!=nodes.end() && TreeView_GetItemRect(side,item->first,&bounds,TRUE),
                            "The test playlist is not visible in the sidebar");
        ListView_SetItemState(songs,-1,LVIS_SELECTED,LVIS_SELECTED);
        POINT point{bounds.left+2,(bounds.top+bounds.bottom)/2};
        MapWindowPoints(side,window,&point,1);
        dragging=0;
        drop_track(point);
        gui_review::require(library->playlist(playlist.relative).tracks.size()==2,"Dragging a selection lost songs");
        const auto reloaded=std::find_if(nodes.begin(),nodes.end(),[&](const auto& node) {
            return node.second.kind==Pane::playlist && node.second.path==playlist.relative;
        });
        gui_review::require(reloaded!=nodes.end(),"The playlist was lost after the drag");
        TreeView_SelectItem(side,reloaded->first);
        ListView_SetItemState(songs,-1,LVIS_SELECTED,LVIS_SELECTED);
        ListView_SetItemState(songs,0,LVIS_FOCUSED,LVIS_FOCUSED);
        SetTimer(window,gui_review::stress_close,40,nullptr);
        SendMessageW(window,WM_CONTEXTMENU,WPARAM(songs),-1);
        KillTimer(window,gui_review::stress_close);
        gui_review::require(gui_review::music_menu_seen && ListView_GetSelectedCount(songs)==2,
                            "The native song context menu did not retain the selection");
        ListView_SetItemState(songs,0,0,LVIS_SELECTED);
        DeleteRequest request;
        request.entry_list=playlist.relative;
        for (const auto& row:selected()) request.entries.push_back({row.entry,tracks[row.track].relative});
        apply_deletion(plan_delete(*library,request),DeleteMusic::keep);
    }

    void review_dpi() {
        gui_review::require(AreDpiAwarenessContextsEqual(GetWindowDpiAwarenessContext(window),
            DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2),"The executable did not activate PerMonitorV2");
        ACTCTX_SECTION_KEYED_DATA registration{}; registration.cbSize=sizeof(registration);
        gui_review::require(FindActCtxSectionStringW(0,nullptr,ACTIVATION_CONTEXT_SECTION_DLL_REDIRECTION,L"comctl32.dll",&registration),
                            "Common Controls v6 was not in the activation context");
        RECT saved{}; GetWindowRect(window,&saved);
        const auto actual=dpi;
        for (const UINT test:{96u,144u,192u}) {
            auto r=outer_size(720,540,test);
            r.right+=saved.left-r.left; r.bottom+=saved.top-r.top;
            r.left=saved.left; r.top=saved.top;
            SendMessageW(window,WM_DPICHANGED,MAKEWPARAM(test,test),LPARAM(&r));
            RECT area{}; GetClientRect(window,&area);
            for (auto child:{side,checklist,voice_check,locale,size_label,size_value,sync_button,eject_button,device_name,usage_note}) {
                RECT box{}; GetWindowRect(child,&box);
                MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&box),2);
                gui_review::require(box.left>=0 && box.top>=0 && box.right<=area.right && box.bottom<=area.bottom-px(28),
                                    "Device controls fell outside the client area after a DPI change");
            }
            for (auto button:{sync_button,eject_button,voice_check}) {
                RECT box{}; GetClientRect(button,&box);
                gui_review::require(box.right>=button_width(button,0),"A button label is clipped after a DPI change");
            }
            LOGFONTW lf{};
            GetObjectW(HFONT(SendMessageW(voice_check,WM_GETFONT,0,0)),sizeof(lf),&lf);
            gui_review::require(lf.lfHeight==-visuals::scale(13,test),"Control font did not follow its monitor DPI");
        }
        SendMessageW(window,WM_DPICHANGED,MAKEWPARAM(actual,actual),LPARAM(&saved));
        if (ListView_GetItemCount(checklist)>0 && !gui_review::stress) {
            RECT row{}; ListView_GetItemRect(checklist,0,&row,LVIR_BOUNDS);
            // The list view adds one pixel below the 30-DIP state image.
            if (std::abs(int(row.bottom-row.top)-px(30))>1) {
                int cx=0, cy=0; ImageList_GetIconSize(ListView_GetImageList(checklist,LVSIL_STATE),&cx,&cy);
                const auto detail="Check-list rows kept the height of a previous DPI: row "+std::to_string(row.bottom-row.top)+
                    ", expected "+std::to_string(px(30))+", state images "+std::to_string(cy)+", dpi "+std::to_string(dpi);
                gui_review::require(false,detail.c_str());
            }
        }
    }

    // --stress: rapid operations with timing, paint accounting, resource samples and a stale-
    // pixel check. Each check compares what is on screen once every message is handled with
    // what a forced full repaint produces; any difference is content a user would see.
    void stress() {
        namespace st=gui_stress;
        std::ostringstream log;
        st::Timings timings, handlers;
        unsigned checks=0, dirty=0, saved_frames=0, inconsistent=0, unstable=0, operations=0;
        std::mt19937 random(20261216);
        const auto pane_name=[](Pane kind)->std::string{
            switch (kind) { case Pane::songs:return "songs"; case Pane::album:return "albums"; case Pane::artist:return "artists";
                            case Pane::playlist:return "playlist"; case Pane::folder:return "playlist folder"; default:return "device"; } };
        const auto pick=[&](int n){ return n>0?int(random()%unsigned(n)):0; };
        const auto record=[&](const std::string& line){ log<<line<<'\n'; write_atomic(gui_review::output/L"stress.txt",log.str()); };
        SetWindowPos(window,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);
        SetForegroundWindow(window);
        SetFocus(side);
        std::vector<HTREEITEM> pages;
        const auto page_of=[&](Pane kind){ for (auto h:pages) if (nodes.at(h).kind==kind) return h; return HTREEITEM{}; };
        const auto consistent=[&](const std::string& label) {
            const auto node=nodes.find(TreeView_GetSelection(side));
            bool ok=node!=nodes.end() && node->second.kind==view.kind &&
                    path_key(node->second.path)==path_key(view.path);
            const bool device=view.kind==Pane::device, empty=!device && tracks.empty() && view.kind==Pane::songs;
            ok=ok && (IsWindowVisible(songs)!=FALSE)==(!device && !empty) && (IsWindowVisible(device_name)!=FALSE)==device;
            if (!device && !empty) ok=ok && ListView_GetItemCount(songs)==int(grouped()?groups.size():rows.size());
            if (!ok) {
                ++inconsistent;
                record("INCONSISTENT after "+label+": tree "+(node==nodes.end()?std::string("none"):pane_name(node->second.kind)+" "+
                       node->second.path.generic_u8string())+", view "+pane_name(view.kind)+" "+view.path.generic_u8string()+
                       ", list "+std::to_string(ListView_GetItemCount(songs))+"/"+std::to_string(grouped()?groups.size():rows.size())+
                       (IsWindowVisible(songs)?" shown":" hidden")+(IsWindowVisible(device_name)?", device shown":""));
            }
        };
        // Hover depends on where the real mouse pointer is; a change between the two captures
        // is a new state, not a missing paint, so such a comparison is repeated.
        const auto hover=[&]{
            POINT cursor{}; GetCursorPos(&cursor);
            wchar_t under[64]{};
            if (const auto h=WindowFromPoint(cursor)) GetClassNameW(h,under,64);
            auto state=std::to_string(ListView_GetHotItem(songs))+","+std::to_string(ListView_GetHotItem(checklist))+" at "+
                       std::to_string(cursor.x)+","+std::to_string(cursor.y)+" over "+utf8(under)+
                       " focus "+std::to_string(UINT_PTR(GetFocus()))+(GetCapture()?" captured":"");
            for (auto h=GetWindow(window,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT))
                if (IsWindowVisible(h) && ui::is_hot(h)) state+=" hot:"+std::to_string(GetDlgCtrlID(h));
            return state;
        };
        const auto artifact=[&](const std::string& label,const std::string& keep="") {
            st::Frame shown, clean;
            std::string before, after;
            bool comparable=false;
            for (int attempt=0; attempt<3; ++attempt) {
                st::settle();
                before=hover();
                shown=st::grab(window);
                // The forced repaint is the reference, not work the application asked for.
                const auto counted=st::paints; const auto own=main_paints; const auto own_ms=main_paint_ms;
                RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN|RDW_FRAME|RDW_UPDATENOW);
                st::settle();
                clean=st::grab(window);
                st::paints=counted; main_paints=own; main_paint_ms=own_ms;
                after=hover();
                comparable=before==after && (!st::from_surface || (shown.surface && clean.surface));
                if (comparable) break;
            }
            if (!comparable) {
                ++unstable;
                record("INCONCLUSIVE after "+label+": capture mode, pointer or focus changed during all attempts");
                return;
            }
            // Consecutive frames of a sequence are kept whether or not they are clean.
            if (!keep.empty()) st::save(shown,gui_review::output/fs::u8path(keep+".bmp"));
            std::vector<RECT> moving;
            if (playback.active()) moving.push_back(player_area);
            RECT box{};
            const auto n=st::differ(shown,clean,box,moving);
            ++checks;
            if (!n) return;
            ++dirty;
            record("STALE after "+label+": "+std::to_string(n)+" pixels in ("+std::to_string(box.left)+","+std::to_string(box.top)+")-("+
                   std::to_string(box.right)+","+std::to_string(box.bottom)+"); hot items "+before+(before==after?"":" then "+after));
            if (saved_frames<24) {
                const auto stem="stale-"+std::to_string(++saved_frames);
                st::save(shown,gui_review::output/fs::u8path(stem+"-shown.bmp"));
                st::save(clean,gui_review::output/fs::u8path(stem+"-repainted.bmp"));
            }
        };
        const auto timed=[&](const std::string& kind,const std::function<void()>& op) {
            const auto start=st::now_ms();
            op();
            handlers.add(kind,st::now_ms()-start);
            st::settle();
            timings.add(kind,st::now_ms()-start);
            ++operations;
        };
        const auto resources=[&](const std::string& label){ record(label+": "+st::describe(st::sample())); };
        const auto paint_line=[&](const std::string& label) {
            std::string by;
            for (const auto& [name,count]:st::paints.by_class) by+=" "+utf8(name)+"="+std::to_string(count);
            std::ostringstream s; s.setf(std::ios::fixed); s.precision(1);
            s<<label<<": "<<st::paints.count<<" queued WM_PAINT in "<<st::paints.ms<<" ms ("<<by<<" ); main window paint() "
             <<main_paints<<" in "<<main_paint_ms<<" ms";
            record(s.str());
            st::paints={}; main_paints=0; main_paint_ms=0;
        };
        const auto switch_to=[&](HTREEITEM h){ TreeView_SelectItem(side,h); };
        const auto rows_now=[&]{ return ListView_GetItemCount(songs); };
        const auto select_row=[&](int i, int span) {
            ListView_SetItemState(songs,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            for (int k=0;k<span && i+k<rows_now();++k) ListView_SetItemState(songs,i+k,LVIS_SELECTED,LVIS_SELECTED);
            ListView_SetItemState(songs,i,LVIS_FOCUSED,LVIS_FOCUSED);
            ListView_EnsureVisible(songs,i,FALSE);
        };
        const auto scroll=[&](int kind) {
            const POINT center{0,0};
            switch (kind%4) {
            case 0: SendMessageW(songs,WM_MOUSEWHEEL,MAKEWPARAM(0,short(-120*(1+pick(6)))),MAKELPARAM(center.x,center.y)); break;
            case 1: SendMessageW(songs,WM_MOUSEWHEEL,MAKEWPARAM(0,short(120*(1+pick(6)))),MAKELPARAM(center.x,center.y)); break;
            case 2: SendMessageW(songs,WM_VSCROLL,pick(2)?SB_PAGEDOWN:SB_PAGEUP,0); break;
            default: if (rows_now()) ListView_EnsureVisible(songs,pick(rows_now()),FALSE); break;
            }
        };
        RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        const auto minimum=outer_size(720,540,dpi);
        const int min_w=minimum.right-minimum.left, min_h=minimum.bottom-minimum.top;
        const int max_w=std::max(min_w,int(work.right-work.left)-40), max_h=std::max(min_h,int(work.bottom-work.top)-40);
        const auto place=[&](int w,int h){ SetWindowPos(window,nullptr,work.left+20,work.top+20,w,h,SWP_NOZORDER|SWP_NOACTIVATE); };
        const auto modal=[&](const std::string& kind,int id) {
            SetTimer(window,gui_review::stress_close,40,nullptr);
            timed(kind,[&]{ command(id); });
            KillTimer(window,gui_review::stress_close);
        };
        const auto menu=[&](wchar_t key) {
            SetTimer(window,gui_review::stress_close,40,nullptr);
            timed("menu open and close",[&]{ SendMessageW(window,WM_SYSCOMMAND,SC_KEYMENU,key); });
            KillTimer(window,gui_review::stress_close);
        };

        timed("library reload",[&]{ reload(); });
        // What a playlist edit (add, remove, reorder, rename, delete) costs afterwards.
        for (int i=0;i<5;++i) timed("reload after a playlist edit",[&]{ reload(false); });
        for (auto h=TreeView_GetRoot(side); h; h=TreeView_GetNextVisible(side,h))
            if (!nodes.at(h).heading) pages.push_back(h);
        st::settle();
        record(st::surface_capture(window,songs)?"Capture: the window's composition surface (verified with a marker painted outside WM_PAINT)"
                                                :"Capture: the screen (the surface capture did not show a marker painted outside WM_PAINT)");
        if (gui_review::legacy_paint) record("Legacy paint: full-width row invalidation and layout copy-bits handling are off");
        record("Library: "+std::to_string(tracks.size())+" tracks, "+std::to_string(playlists.size())+" playlists; "+
               std::to_string(pages.size())+" pages; DPI "+std::to_string(dpi)+"; work area "+std::to_string(work.right-work.left)+"x"+
               std::to_string(work.bottom-work.top));
        record("Initial library scan and apply: "+std::to_string(unsigned(initial_library_ms))+" ms");
        resources("Start");
        artifact("start");
        paint_line("Startup and reload");

        const auto finish=[&]{
            record("\nOperations: "+std::to_string(operations)+"\nStale-pixel checks: "+std::to_string(checks)+", with stale pixels: "+
                   std::to_string(dirty)+"\nInconclusive comparisons: "+std::to_string(unstable)+
                   "\nState mismatches: "+std::to_string(inconsistent)+"\nLatency (operation to all paints processed):\n"+
                   timings.report()+"Of which in the handler, before any queued paint:\n"+handlers.report());
            exit_code=dirty||unstable||inconsistent?1:0;
            DestroyWindow(window);
        };

        if (!gui_review::resize_only) {
            // 1. Page switches: one at a time, then bursts handled before any paint.
            for (int i=0;i<500 && !st::quit;++i) {
                const auto h=pages[std::size_t(i%3==2?pick(int(pages.size())):i%int(pages.size()))];
                timed("page switch to "+pane_name(nodes.at(h).kind),[&]{ switch_to(h); });
                consistent("page switch "+std::to_string(i));
                if (i%25==24) artifact("page switch "+std::to_string(i));
            }
            for (int b=0;b<20 && !st::quit;++b) {
                timed("burst of 10 page switches",[&]{ for (int k=0;k<10;++k) switch_to(pages[std::size_t(pick(int(pages.size())))]); });
                consistent("burst "+std::to_string(b));
                artifact("burst "+std::to_string(b));
            }
            paint_line("Page switches");
            resources("After page switches");
            {
                // Where a page switch spends its time, per kind of page.
                std::map<Pane,HTREEITEM> one;
                for (auto h:pages) {
                    const auto kind=nodes.at(h).kind;
                    // The largest playlist is the one worth measuring.
                    if (kind==Pane::playlist && one.count(kind) &&
                        library->playlist(nodes.at(one[kind]).path).tracks.size()>=library->playlist(nodes.at(h).path).tracks.size()) continue;
                    one[kind]=h;
                }
                for (const auto& entry:one) {
                    const auto kind=entry.first; const auto h=entry.second;
                    switch_to(h);
                    st::settle();
                    const auto measure=[&](const std::string& part,const std::function<void()>& op) {
                        for (int k=0;k<5;++k) { const auto s=st::now_ms(); op(); timings.add("profile "+pane_name(kind)+": "+part,st::now_ms()-s); st::settle(); }
                    };
                    measure("set_columns",[&]{ columns_shown=Columns::none; set_columns(); });
                    measure("refresh_rows",[&]{ refresh_rows(); });
                    measure("layout",[&]{ layout(); });
                    measure("tree selection",[&]{ rendering=true; TreeView_SelectItem(side,pages.front()==h?pages.back():pages.front());
                                                  TreeView_SelectItem(side,h); rendering=false; });
                    if (kind==Pane::playlist) measure("read playlist file",[&]{ (void)current_playlist(); });
                    measure("paint everything",[&]{ RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW); });
                    measure("paint sidebar",[&]{ RedrawWindow(side,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW); });
                    if (IsWindowVisible(songs)) measure("paint song list",[&]{ RedrawWindow(songs,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW); });
                }
                st::paints={}; main_paints=0; main_paint_ms=0;
            }

            // 2. Row selection, multi-selection, sorting and device-page controls.
            switch_to(page_of(Pane::songs));
            st::settle();
            for (int i=0;i<500 && !st::quit && rows_now();++i) {
                timed("row select",[&]{ select_row(pick(rows_now()),i%10==9?1+pick(6):1); });
                if (i%25==24) artifact("row select "+std::to_string(i));
            }
            for (int i=0;i<60 && !st::quit;++i) {
                NMLISTVIEW click{}; click.hdr={songs,UINT_PTR(table),UINT(LVN_COLUMNCLICK)}; click.iSubItem=i%5;
                timed("column sort click",[&]{ SendMessageW(window,WM_NOTIFY,WPARAM(table),LPARAM(&click)); });
                if (i%10==9) artifact("column sort "+std::to_string(i));
            }
            if (const auto device=page_of(Pane::device)) {
                switch_to(device);
                st::settle();
                for (int i=0;i<60 && !st::quit;++i) {
                    if (i%3==0) timed("voice toggle",[&]{ command(enable_voice); });
                    else if (i%3==1) timed("language change",[&]{ SendMessageW(locale,CB_SETCURSEL,WPARAM(pick(int(SendMessageW(locale,CB_GETCOUNT,0,0)))),0);
                                                                 command(voice_language); });
                    else if (ListView_GetItemCount(checklist))
                        timed("playlist check toggle",[&]{ const int k=pick(ListView_GetItemCount(checklist));
                                                           ListView_SetCheckState(checklist,k,!ListView_GetCheckState(checklist,k)); });
                    if (i%10==9) artifact("device controls "+std::to_string(i));
                }
            }
            paint_line("Row selection and controls");
            resources("After selection");

            // 3. Fast scrolling of the song list.
            switch_to(page_of(Pane::songs));
            st::settle();
            for (int i=0;i<200 && !st::quit;++i) {
                timed("scroll",[&]{ scroll(i); });
                if (i%10==9) artifact("scroll "+std::to_string(i));
            }
            paint_line("Scrolling");
        }

        // 4. Window size: repeated shrinking in eight steps on each kind of page, random sizes,
        // maximize/restore and minimize/restore.
        profile_resize=true;
        const Pane kinds[]={Pane::songs,Pane::device,Pane::artist,Pane::playlist,Pane::album};
        for (const auto kind:kinds) {
            const auto h=page_of(kind);
            if (!h) continue;
            switch_to(h);
            // A selected, focused row shows the selection pill whose ends used to stay behind.
            if (IsWindowVisible(songs) && rows_now()>2) { select_row(1,1); SetFocus(songs); }
            place(max_w,max_h);
            // The songs and device pages keep every frame: consecutive screenshots of the
            // eight shrinking steps, the dialog closing over the small window and growing back.
            const bool keep=kind==Pane::songs||kind==Pane::device;
            const auto frame_name=[&](int index,const std::string& what){
                if (!keep) return std::string();
                char number[8]; std::snprintf(number,sizeof number,"%02d",index);
                return "seq-"+pane_name(kind)+"-"+number+"-"+what;
            };
            artifact("full size on page "+pane_name(kind),frame_name(0,"full"));
            for (int step=1;step<=8 && !st::quit;++step) {
                const int w=max_w-(max_w-min_w)*step/8, hgt=max_h-(max_h-min_h)*step/8;
                timed("resize",[&]{ place(w,hgt); });
                artifact("shrink step "+std::to_string(step)+" on page "+pane_name(kind)+" to "+std::to_string(w)+"x"+std::to_string(hgt),
                         frame_name(step,"shrink"+std::to_string(step)));
            }
            // Close a dialog over the shrunken window, then grow back in one step.
            modal("dialog open and close",about);
            artifact("dialog closed over shrunken page "+pane_name(kind),frame_name(9,"dialog-closed"));
            timed("resize",[&]{ place(max_w,max_h); });
            artifact("grow back on page "+pane_name(kind),frame_name(10,"grow-back"));
            // A drag at full speed: forty small steps, each followed by one pass over the
            // queue (the paint included) and no waiting, then one check.
            const auto drag_start=st::now_ms();
            for (int step=1;step<=40 && !st::quit;++step) {
                place(max_w-(max_w-min_w)*step/40,max_h-(max_h-min_h)*step/40);
                st::pump();
            }
            st::settle();
            timings.add("drag of 40 sizes",st::now_ms()-drag_start);
            artifact("fast drag on page "+pane_name(kind),frame_name(11,"after-fast-drag"));
        }
        for (int i=0;i<30 && !st::quit;++i) {
            timed("resize",[&]{ place(min_w+pick(max_w-min_w+1),min_h+pick(max_h-min_h+1)); });
            artifact("random size "+std::to_string(i));
        }
        for (int i=0;i<10 && !st::quit;++i) {
            timed("maximize",[&]{ ShowWindow(window,SW_MAXIMIZE); });
            artifact("maximized "+std::to_string(i));
            timed("restore",[&]{ ShowWindow(window,SW_RESTORE); });
            artifact("restored "+std::to_string(i));
            if (i%2) {
                timed("minimize",[&]{ ShowWindow(window,SW_MINIMIZE); });
                timed("restore from minimized",[&]{ ShowWindow(window,SW_RESTORE); });
                artifact("restored from minimized "+std::to_string(i));
            }
        }
        place(std::min(max_w,px(1280)),std::min(max_h,px(820)));
        profile_resize=false;
        record("Inside WM_SIZE:\n"+resize_profile.report());
        paint_line("Resizing");
        resources("After resizing");

        if (gui_review::resize_only) { finish(); return; }

        // 5. Dialogs and menus opened and closed quickly.
        switch_to(page_of(Pane::songs));
        st::settle();
        if (rows_now()) select_row(0,1);
        const int dialogs[]={about,new_playlist,edit_tags,add_to_playlist,delete_track};
        for (int i=0;i<100 && !st::quit;++i) {
            modal("dialog open and close",dialogs[i%5]);
            if (i%5==4) artifact("dialogs "+std::to_string(i));
        }
        const wchar_t menus[]={L'f',L'e',L'v',L'd',L'h'};
        for (int i=0;i<50 && !st::quit;++i) {
            menu(menus[i%5]);
            if (i%10==9) artifact("menus "+std::to_string(i));
        }
        paint_line("Dialogs and menus");
        resources("After dialogs and menus");

        // 6. The same operations while a song plays.
        if (!tracks.empty()) {
            switch_to(page_of(Pane::songs));
            st::settle();
            play_track(0);
            for (int i=0;i<300 && !st::quit;++i) {
                if (i%3==0) timed("page switch while playing",[&]{ switch_to(pages[std::size_t(pick(int(pages.size())))]); });
                else if (i%3==1) { if (!IsWindowVisible(songs)) switch_to(page_of(Pane::songs));
                                   timed("row select while playing",[&]{ if (rows_now()) select_row(pick(rows_now()),1); }); }
                else timed("scroll while playing",[&]{ if (IsWindowVisible(songs)) scroll(i); });
                if (i%30==29) artifact("while playing "+std::to_string(i));
            }
            playback.stop(); playing_path.clear(); KillTimer(window,playback_timer); player_progress();
            paint_line("Operations during playback");
            resources("After playback");
        }

        // 7. Sustained random operations.
        const auto sustained_end=st::now_ms()+gui_review::stress_minutes*60000;
        auto next_sample=st::now_ms();
        unsigned sustained=0;
        std::string samples="seconds,gdi,user,handles,threads,private_mb,working_mb,cpu_ms\n";
        const auto begin=st::now_ms();
        while (!st::quit && st::now_ms()<sustained_end) {
            const int kind=pick(100);
            if (kind<35) timed("page switch",[&]{ switch_to(pages[std::size_t(pick(int(pages.size())))]); });
            else if (kind<60) { if (IsWindowVisible(songs) && rows_now()) timed("row select",[&]{ select_row(pick(rows_now()),1+(kind%7==0?pick(5):0)); }); }
            else if (kind<80) { if (IsWindowVisible(songs)) timed("scroll",[&]{ scroll(kind); }); }
            else if (kind<92) timed("resize",[&]{ place(min_w+pick(max_w-min_w+1),min_h+pick(max_h-min_h+1)); });
            else if (kind<96) { if (IsWindowVisible(songs)) { NMLISTVIEW click{}; click.hdr={songs,UINT_PTR(table),UINT(LVN_COLUMNCLICK)};
                                click.iSubItem=pick(3); timed("column sort click",[&]{ SendMessageW(window,WM_NOTIFY,WPARAM(table),LPARAM(&click)); }); } }
            else if (kind<98) modal("dialog open and close",about);
            else menu(menus[pick(5)]);
            if (++sustained%100==0) { consistent("sustained "+std::to_string(sustained)); artifact("sustained "+std::to_string(sustained)); }
            if (st::now_ms()>=next_sample) {
                const auto r=st::sample();
                std::ostringstream s; s.setf(std::ios::fixed); s.precision(1);
                s<<(st::now_ms()-begin)/1000<<','<<r.gdi<<','<<r.user<<','<<r.handles<<','<<r.threads<<','<<r.private_mb<<','<<r.working_mb<<','<<r.cpu_ms<<'\n';
                samples+=s.str();
                write_atomic(gui_review::output/L"sustained.csv",samples);
                next_sample+=10000;
            }
        }
        record("Sustained: "+std::to_string(sustained)+" random operations in "+std::to_string(int((st::now_ms()-begin)/1000))+" s");
        paint_line("Sustained operations");
        resources("After sustained operations");

        // 8. Idle: nothing may keep painting or using CPU.
        artifact("before idle");
        const auto before=st::sample();
        st::idle(30000);
        const auto after=st::sample();
        std::ostringstream idle_line; idle_line.setf(std::ios::fixed); idle_line.precision(1);
        idle_line<<"Idle 30 s: CPU "<<(after.cpu_ms-before.cpu_ms)<<" ms";
        record(idle_line.str());
        paint_line("Idle 30 s");
        resources("End");
        finish();
    }

    // Visual gallery: captures each page in both languages for comparison with design/.
    std::vector<std::string> device_files() const {
        std::vector<std::string> out;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(target->root,ec),end; !ec && it!=end; it.increment(ec))
            if (it->is_regular_file(ec))
                out.push_back(it->path().lexically_relative(target->root).generic_u8string()+":"+std::to_string(it->file_size(ec)));
        std::sort(out.begin(),out.end());
        return out;
    }

    // Steps of --voice-review. Each step starts a sync; the dialogs answer themselves and the
    // next step runs when the sync finishes or is cancelled.
    void voice_review_step() {
        auto& engine=voiceover::Engine::Shared();
        const auto phase=gui_review_voice_phase++;
        gui_review::require(target && target->simulated,"The VoiceOver review needs a simulated shuffle");
        const auto select=[&](Pane kind) {
            for (const auto& [h,n]:nodes) if (!n.heading && n.kind==kind) { TreeView_SelectItem(side,h); return true; }
            return false;
        };
        const auto sync_again=[&]{ SendMessageW(window,WM_COMMAND,MAKEWPARAM(apply_sync,BN_CLICKED),LPARAM(sync_button)); };
        const auto unchanged=[&](const char* why) { gui_review::require(device_files()==gui_review_device_files,why); };
        constexpr const wchar_t* apple[]={L"iPodVoiceOver.dll",L"CoreFoundation.dll",L"ASL.dll",L"objc.dll",L"libdispatch.dll",
                                         L"libicuuc.dll",L"libicuin.dll",L"icudt62.dll"};
        if (phase==0) {
            const auto stats=engine.Statistics();
            gui_review::require(stats.searches==0 && stats.loads==0 && !engine.Loaded(),"The VoiceOver Kit was searched for at startup");
            for (const auto* name:apple) gui_review::require(!GetModuleHandleW(name),"An Apple module was loaded at startup");
            gui_review_device_files=device_files();
            gui_review::require(select(Pane::device),"Device navigation item was missing");
            for (int i=0;i<ListView_GetItemCount(checklist);++i) ListView_SetCheckState(checklist,i,TRUE);
            gui_review::capture(window,L"voice-device.bmp");
            // No installer next to the program: only the close button is offered.
            gui_review::voice_stage.clear();
            gui_review::dialog_result=IDOK;
            sync_again();
            return;
        }
        if (phase==1) {
            gui_review::require(gui_review_voice_dialogs==1,"The missing-kit dialog did not appear exactly once");
            gui_review::require(!engine.Loaded(),"The kit loaded without a valid location");
            unchanged("The shuffle changed although VoiceOver was unavailable");
            // The rest of the program keeps working after the cancelled sync.
            gui_review::require(select(Pane::songs) && ListView_GetItemCount(songs)==int(tracks.size()),"The song list failed after cancelling");
            gui_review::require(select(Pane::device),"Device navigation item was missing");
            // A direct add of every song, with an installer that installs nothing: the add
            // offers the installer and the resumed add must report the failure.
            const auto empty=gui_review::output/L"empty-installer";
            fs::create_directories(empty);
            gui_review::voice_stage=empty;
            std::vector<fs::path> all;
            for (const auto& t:tracks) all.push_back(t.relative);
            append_to_shuffle(std::move(all));
            return;
        }
        if (phase==2) {
            gui_review::require(gui_review_voice_dialogs==2,"The install offer did not appear for the direct add");
            gui_review::require(fs::exists(gui_review::output/L"voiceover-still-missing.bmp"),"No error was shown after a failed installation");
            unchanged("The shuffle changed after a failed installation");
            gui_review::voice_stage=gui_review::voice_kit;
            sync_again();
            return;
        }
        gui_review::require(gui_review_voice_dialogs==3,"The install offer did not appear for the third sync");
        const auto where=engine.Location();
        gui_review::require(engine.Loaded() && where && where->source==voiceover::Source::portable,"The installed portable kit was not used");
        const auto portable=voiceover::PortableDirectory(gui_review::voice_root);
        std::string modules;
        for (const auto* name:apple) {
            const auto module=GetModuleHandleW(name);
            gui_review::require(module!=nullptr,"An Apple module of the kit was not loaded");
            wchar_t path[MAX_PATH]{}; GetModuleFileNameW(module,path,MAX_PATH);
            gui_review::require(path_key(fs::path(path).parent_path())==path_key(portable),"An Apple module came from outside the portable folder");
            modules+="  "+fs::path(path).filename().u8string()+"\n";
        }
        const auto stats=engine.Statistics();
        gui_review::require(stats.loads==1 && stats.initializations==1,"The kit was loaded or initialized more than once");
        // The engine unpacked its pronunciation rules into the library cache, not %TEMP%.
        bool rules=false;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(library->cache/L"VoiceOver"/std::to_wstring(GetCurrentProcessId()),ec),end;
             !ec && it!=end; it.increment(ec))
            rules=rules || it->path().filename()==L"conditioner";
        gui_review::require(rules,"The engine did not unpack its files into the library cache");
        const auto shuffle=inspect_shuffle(target->root);
        for (const auto& t:shuffle.tracks)
            gui_review::require(fs::file_size(target->root/fs::u8path(voice_path(t.id,false)))>4096,"A synced track has no VoiceOver");
        gui_review::capture(window,L"voice-synced.bmp");
        std::vector<Playlist> chosen;
        for(std::size_t i=0;i<playlists.size();++i)if(ListView_GetCheckState(checklist,int(i))) chosen.push_back(playlists[i]);
        gui_review::verify_sync(*library,chosen,target->root);
        write_atomic(gui_review::output/L"voice.txt",
            "Startup: no search, no load, no Apple modules.\n"
            "Missing kit without installer: one dialog, sync cancelled, shuffle unchanged, other pages working.\n"
            "Direct add, installer that installs nothing: the resumed add reported the kit as still unavailable, shuffle unchanged.\n"
            "Installer that installs the portable kit: resumed sync loaded it and finished.\n"
            "Searches "+std::to_string(stats.searches)+", loads "+std::to_string(stats.loads)+", initializations "+
            std::to_string(stats.initializations)+", announcements generated "+std::to_string(stats.generated)+".\n"
            "Loaded from the portable folder:\n"+modules);
        DestroyWindow(window);
    }

    void gallery() {
        const auto select=[&](auto predicate) {
            for (const auto& [h,n]:nodes) if (!n.heading && predicate(n)) { TreeView_SelectItem(side,h); return true; }
            return false;
        };
        const auto suffix=std::wstring(cn?L"-zh":L"-en");
        switch (gallery_step++) {
        case 0: gui_review::capture(window,(L"songs"+suffix+L".bmp").c_str()); break;
        case 1: {
            if (playlists.empty() && gui_review::gallery_playlist.empty()) { ++gallery_step; break; }
            auto wanted=gui_review::gallery_playlist;
            if (wanted.empty()) {
                const auto preferred=std::find_if(playlists.begin(),playlists.end(),[](const Playlist& p) {
                    return path_key(p.relative)=="k-pop.m3u8";
                });
                wanted=(preferred==playlists.end()?playlists.front():*preferred).relative;
            }
            const auto key=path_key(wanted);
            gui_review::require(select([&](const Node& n){return n.kind==Pane::playlist && path_key(n.path)==key;}) &&
                                view.kind==Pane::playlist && path_key(view.path)==key,
                                "Requested gallery playlist was not selected");
            break;
        }
        case 2: {
            const auto page=L"playlist"+suffix;
            write_atomic(gui_review::output/(page+L".txt"),view.path.generic_u8string()+"\n");
            if (gui_review::gallery_hover_check) {
                gui_review::require(ListView_GetItemCount(songs)>0,"The gallery hover check needs a track");
                ListView_SetHotItem(songs,0);
                gui_review::capture(window,(page+L"-hot.bmp").c_str(),true);
            }
            gui_review::capture(window,(page+L".bmp").c_str());
            break;
        }
        case 3: select([](const Node& n){return n.kind==Pane::artist;}); break;
        case 4: gui_review::capture(window,(L"artists"+suffix+L".bmp").c_str()); open_group(0); break;
        case 5: gui_review::capture(window,(L"artist"+suffix+L".bmp").c_str()); break;
        case 6: select([](const Node& n){return n.kind==Pane::device;}); break;
        case 7: gui_review::capture(window,(L"device"+suffix+L".bmp").c_str()); break;
        case 8: {
            // The picker captures itself from a synthetic in-memory source; no iTunes file is read.
            SourceLibrary source;
            for (int i=0;i<24;++i) source.tracks.push_back({std::to_string(i),{},{},{},false});
            const auto add=[&](std::string id,std::string parent,std::string name,int count,bool folder,bool smart) {
                SourceList list; list.id=std::move(id); list.parent=std::move(parent); list.name=std::move(name);
                list.folder=folder; list.smart=smart;
                for (int i=0;i<count;++i) list.tracks.push_back(std::to_string(i%24));
                source.playlists.push_back(std::move(list));
            };
            add("A","","Rock",0,true,false);
            add("B","A","Hard Rock",86,false,false);
            add("C","A","Progressive Rock",28,false,false);
            add("D","","K-pop",64,false,false);
            add("E","",u8"\u7761\u524d\u542c",35,false,false);
            add("F","","Daily Mix",42,false,true);
            add("G","","Recently Added",25,false,true);
            select_itunes_playlists(instance,window,source,L"C:\\Users\\Example\\Music\\iTunes\\iTunes Library.itl",cn);
            break;
        }
        case 9: {
            Dialog d;d.type=IDD_CHOOSE;d.title=tr(L"Add to playlists",L"添加到歌单");d.cn=cn;
            for (const auto& p:playlists) d.labels.push_back(p.relative.stem().wstring());
            gui_review::pending_dialog=cn?L"choose-zh.bmp":L"choose-en.bmp";
            DialogBoxParamW(instance,MAKEINTRESOURCEW(d.type),window,dialog_proc,LPARAM(&d));
            gui_review::pending_dialog.clear();
            break;
        }
        case 10: {
            // Sync review from an in-memory plan; nothing is staged or written.
            SyncPlan plan;
            plan.device.name=L"iPod shuffle"; plan.device.simulated=true;
            plan.device.capacity=gui_review::sim_capacity?gui_review::sim_capacity:2016387072ull;
            // A nearly full shuffle that syncs in the low-space order.
            plan.adds=26; plan.removes=32; plan.updates=3;
            plan.capacity.total=plan.device.capacity; plan.capacity.free=53772288ull;
            plan.capacity.final_used=1959000000ull; plan.capacity.peak_needed=2400000ull;
            plan.capacity.low_space=true; plan.capacity.write_first_peak=171000000ull;
            plan.capacity.added=170500000ull; plan.capacity.removed=173600000ull;
            plan.capacity.allocated=171000000ull; plan.capacity.reclaimed=174000000ull;
            for (const auto& p:playlists) plan.selected.push_back(p.relative.stem().u8string());
            if (plan.selected.size()>3) plan.selected.resize(3);
            plan.issues={"Music/Example/Example/03 - Old Recording.wma: unsupported audio format",
                         "Music/Example/Example/07 - Missing Song.mp3: file not found"};
            plan.conversion={true,256};
            plan.conversions.resize(48);
            plan.converted=12;
            review_sync(instance,window,plan,cn);
            break;
        }
        case 11:
            gui_review::pending_dialog=cn?L"confirm-zh.bmp":L"confirm-en.bmp";
            confirm(tr(L"Delete this managed music file and remove it from every playlist?",
                       L"删除资料库中的音乐文件，并从所有歌单中移除？"),tr(L"Delete",L"删除"));
            gui_review::pending_dialog=cn?L"about-zh.bmp":L"about-en.bmp";
            command(about);
            gui_review::pending_dialog.clear();
            break;
        case 12:
            if (!gui_review::second_language) { DestroyWindow(window); return; }
            gui_review::second_language=false;
            command(cn?english:chinese);
            view={};reload();gallery_step=0;
            break;
        }
        SetTimer(window,gui_review::gallery_timer,350,nullptr);
    }
#endif

    LRESULT message(UINT msg,WPARAM wp,LPARAM lp) {
        switch(msg){
        case WM_CREATE:controls();return 0;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:paint();return 0;
        case WM_ACTIVATE:
            // A top-level window does not keep its focused control across a dialog or a switch
            // to another program; without this the song list loses the keyboard (and shows
            // its selection as inactive) after every dialog.
            if (LOWORD(wp)==WA_INACTIVE) {
                const auto focus=GetFocus();
                if (focus && IsChild(window,focus)) last_focus=focus;
            } else if (!HIWORD(wp) && last_focus && IsWindow(last_focus) && IsWindowVisible(last_focus) && IsWindowEnabled(last_focus)) {
                SetFocus(last_focus);
                return 0;
            }
            break;
        case WM_MEASUREITEM: {
            auto& item=*reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
            if (item.CtlType==ODT_COMBOBOX) { item.itemHeight=UINT(px(28)); return TRUE; }
            break;
        }
        case WM_DRAWITEM:
            if (const auto* item=reinterpret_cast<DRAWITEMSTRUCT*>(lp)) return draw_item(*item);
            break;
        case WM_CTLCOLORSTATIC: {
            const auto child=HWND(lp);
            const auto dc=HDC(wp);
            const bool muted=child==device_model||child==pane_note||child==size_label||child==usage_note||child==list_note||child==batch_count||
                             child==welcome_note||child==playlist_empty_note;
            COLORREF color=muted?ui::muted:ui::ink;
            if (child==device_status) color=target?ui::success:ui::muted;
            if ((child==size_value || child==usage_note) && capacity_forecast && !capacity_forecast->fits()) color=ui::warning;
            SetTextColor(dc,color);
            SetBkColor(dc,ui::paper);
            return LRESULT(GetStockObject(WHITE_BRUSH));
        }
        case WM_CTLCOLOREDIT:
            SetTextColor(HDC(wp),ui::ink); SetBkColor(HDC(wp),ui::paper);
            return LRESULT(GetStockObject(WHITE_BRUSH));
        case WM_SIZE:
#ifdef IPOD_GUI_REVIEW
            if (profile_resize) {
                const auto begun=gui_stress::now_ms();
                layout();
                resize_profile.add("window layout",gui_stress::now_ms()-begun);
                return 0;
            }
#endif
            layout();return 0;
        case WM_GETMINMAXINFO: {
            auto* dims=reinterpret_cast<MINMAXINFO*>(lp);
            const auto minimum=outer_size(min_client_width,min_client_height,dpi);
            dims->ptMinTrackSize={minimum.right-minimum.left,minimum.bottom-minimum.top};
            return 0;
        }
        case WM_DPICHANGED: {
            if (splitting) splitter_offset=MulDiv(splitter_offset,HIWORD(wp),int(dpi));
            dpi=HIWORD(wp);
            if (ready) fonts();
            const auto& bounds=*reinterpret_cast<const RECT*>(lp);
            SetWindowPos(window,nullptr,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
                         SWP_NOZORDER|SWP_NOACTIVATE);
            layout();
            return 0;
        }
        case WM_COMMAND:
            if(LOWORD(wp)==search) {
                if (HIWORD(wp)==EN_CHANGE && songs && !busy && !rendering) {
                    const bool had_rows=!rows.empty();
                    refresh_rows();
                    if (view.kind==Pane::playlist && had_rows!=(!rows.empty())) layout();
                }
                else if (HIWORD(wp)==EN_SETFOCUS || HIWORD(wp)==EN_KILLFOCUS) {
                    auto frame=search_frame; InflateRect(&frame,2,2); InvalidateRect(window,&frame,FALSE);
                }
            } else if (LOWORD(wp)==voice_language) {
                if (HIWORD(wp)==CBN_SELCHANGE) command(voice_language);
                InvalidateRect(locale,nullptr,FALSE);
            } else if (LOWORD(wp)==conversion_rate) {
                if (HIWORD(wp)==CBN_SELCHANGE) command(conversion_rate);
                InvalidateRect(convert_rate,nullptr,FALSE);
            } else if (HIWORD(wp)==BN_CLICKED || HIWORD(wp)==BN_DOUBLECLICKED || lp==0) {
                if (HIWORD(wp)==BN_DOUBLECLICKED && HWND(lp)!=voice_check && HWND(lp)!=convert_check) return 0;
                command(LOWORD(wp));
            }
            return 0;
        case WM_INITMENUPOPUP:
            if (!HIWORD(lp)) {
                const auto menu=HMENU(wp);
                const bool on_playlist=!batch_mode && view.kind==Pane::playlist;
                const auto count=grouped()||batch_mode?0u:ListView_GetSelectedCount(songs);
                const auto enable=[&](unsigned id,bool visible) {
                    EnableMenuItem(menu,id,MF_BYCOMMAND|(visible && !busy?MF_ENABLED:MF_GRAYED));
                };
                for (const auto id:{playlist_files,rename_playlist}) enable(id,on_playlist);
                enable(delete_playlist,on_playlist || (batch_mode && !playlist_selection.empty()));
                enable(playlist_library,on_playlist && !tracks.empty());
                enable(add_to_playlist,count && !playlists.empty());
                enable(remove_entries,on_playlist && count);
                enable(edit_tags,count==1);
                enable(delete_track,count!=0);
                enable(add_to_device,count && target.has_value());
            }
            break;
        case WM_NOTIFY:return notify(reinterpret_cast<NMHDR*>(lp));
        case columns_changed: size_columns();return 0;
        case WM_CONTEXTMENU:
            if (busy) return 0;
            if (HWND(wp)==side) {
                if (lp==-1) {
                    const auto item=TreeView_GetSelection(side);
                    RECT row{};
                    if (item && TreeView_GetItemRect(side,item,&row,FALSE)) {
                        POINT location{px(10),row.bottom-1};
                        ClientToScreen(side,&location);
                        navigation_context(location);
                    }
                } else navigation_context({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
                return 0;
            }
            if (HWND(wp)==songs && !grouped()) {
                if (lp==-1) {
                    auto i=ListView_GetNextItem(songs,-1,LVNI_FOCUSED);
                    if (i<0) i=ListView_GetNextItem(songs,-1,LVNI_SELECTED);
                    RECT row{};
                    if (i>=0 && ListView_GetItemRect(songs,i,&row,LVIR_LABEL)) {
                        POINT location{row.left,row.bottom};
                        ClientToScreen(songs,&location);
                        song_menu(i,location);
                    }
                } else {
                    POINT location{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
                    LVHITTESTINFO hit{};hit.pt=location;ScreenToClient(songs,&hit.pt);
                    song_menu(ListView_SubItemHitTest(songs,&hit),location);
                }
                return 0;
            }
            break;
        case WM_HSCROLL:if(HWND(lp)==slider&&LOWORD(wp)!=TB_THUMBTRACK&&playback.active()){
            playback.seek(playback.duration()*SendMessageW(slider,TBM_GETPOS,0,0)/1000);player_progress();}return 0;
        case WM_SETCURSOR: {
            POINT point{};GetCursorPos(&point);ScreenToClient(window,&point);
            if (!moving_playlists.empty()) {
                SetCursor(LoadCursorW(nullptr,move_destination(point)?IDC_SIZEALL:IDC_NO));
                return TRUE;
            }
            if (splitting || (LOWORD(lp)==HTCLIENT && PtInRect(&splitter_area,point))) {
                SetCursor(LoadCursorW(nullptr,IDC_SIZEWE));
                return TRUE;
            }
            break;
        }
        case WM_LBUTTONDOWN: {
            const POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if (PtInRect(&splitter_area,point)) {
                splitting=true;
                splitter_offset=point.x-sidebar_area.right;
                previous_sidebar=settings.sidebar_width;
                SetCapture(window);
                InvalidateRect(window,&splitter_area,FALSE);
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (splitting) move_splitter(GET_X_LPARAM(lp));
            else if (!moving_playlists.empty()) update_navigation_drop({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            return 0;
        case WM_LBUTTONUP:
            if (splitting) {move_splitter(GET_X_LPARAM(lp));finish_splitter();}
            else if (!moving_playlists.empty()) finish_navigation_move({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            else if(dragging!=-1) drop_track({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            return 0;
        case WM_CAPTURECHANGED:
            if (splitting) finish_splitter();
            dragging=-1;
            moving_playlists.clear();
            if (playlist_drop_item) {playlist_drop_item=nullptr;InvalidateRect(side,nullptr,FALSE);}
            return 0;
        case WM_CANCELMODE:
            if (splitting) finish_splitter();
            if (dragging!=-1) {dragging=-1;ReleaseCapture();}
            if (!moving_playlists.empty()) ReleaseCapture();
            return 0;
        case WM_DROPFILES:{
            const auto drop=HDROP(wp);
            const auto release=std::unique_ptr<std::remove_pointer_t<HDROP>,decltype(&DragFinish)>(drop,DragFinish);
            if (busy) return 0;
            std::vector<fs::path> paths;
            for(UINT i=0,n=DragQueryFileW(drop,0xffffffff,nullptr,0);i<n;++i){
                const auto len=DragQueryFileW(drop,i,nullptr,0);std::wstring p(len+1,L'\0');
                DragQueryFileW(drop,i,p.data(),len+1);p.resize(len);paths.emplace_back(p);
            }
            POINT point{};
            const auto destination=DragQueryPoint(drop,&point)?playlist_drop_target(point):fs::path{};
            if (batch_mode && destination.empty()) return 0;
            import_paths(std::move(paths),destination);
            return 0;
        }
        case WM_DEVICECHANGE:if(wp==DBT_DEVICEARRIVAL || wp==DBT_DEVICEREMOVECOMPLETE)SetTimer(window,device_timer,400,nullptr);return TRUE;
        case WM_TIMER:
            if (wp==navigation_tip_timer) {
                show_playlist_name();
                return 0;
            }
#ifdef IPOD_GUI_REVIEW
            if (wp==gui_review::music_drop) {
                KillTimer(window,gui_review::music_drop);
                review_music_drop();
                return 0;
            }
            if (wp==gui_review::open_itunes) {
                KillTimer(window,gui_review::open_itunes);
                gui_review::capture(window,L"empty.bmp");
                SendMessageW(window,WM_COMMAND,MAKEWPARAM(import_itunes,BN_CLICKED),LPARAM(itunes_button));
                return 0;
            }
            if (wp==gui_review::capture_device) {
                KillTimer(window,gui_review::capture_device);
                gui_review::capture(window,L"device.bmp");
                review_dpi();
                write_atomic(gui_review::output/L"dpi.txt","PerMonitorV2, Common Controls v6 and device bounds passed at 96, 144 and 192 DPI.\n");
                // Continue with Apply & Sync to the simulated shuffle; it starts without a review dialog.
                gui_review::require(target && target->simulated,"The review only syncs to a simulated shuffle");
                SendMessageW(window,WM_COMMAND,MAKEWPARAM(apply_sync,BN_CLICKED),LPARAM(sync_button));
                return 0;
            }
            if (wp==gui_review::after_sync) {
                KillTimer(window,gui_review::after_sync);
                gui_review::capture(window,L"synced.bmp");
                std::vector<Playlist> chosen;
                for(std::size_t i=0;i<playlists.size();++i)if(ListView_GetCheckState(checklist,int(i))) chosen.push_back(playlists[i]);
                gui_review::verify_sync(*library,chosen,target->root);
                DestroyWindow(window);
                return 0;
            }
            if (wp==gui_review::gallery_timer) {
                KillTimer(window,gui_review::gallery_timer);
                gallery();
                return 0;
            }
            if (wp==gui_review::stress_start) {
                KillTimer(window,gui_review::stress_start);
                stress();
                return 0;
            }
            if (wp==gui_review::stress_close) {
                // Closes whatever modal UI the stress test just opened: a dialog or a menu. The
                // timer keeps firing until one is found; the stress test stops it afterwards.
                const auto popup=GetWindow(window,GW_ENABLEDPOPUP);
                wchar_t name[16]{};
                if (popup && popup!=window) GetClassNameW(popup,name,16);
                GUITHREADINFO gui{sizeof(gui)};
                GetGUIThreadInfo(GetCurrentThreadId(),&gui);
                if (std::wstring(name)==L"#32770") { PostMessageW(popup,WM_COMMAND,IDCANCEL,0); KillTimer(window,gui_review::stress_close); }
                else if (gui.flags&GUI_INMENUMODE) {
                    gui_review::music_menu_seen=true;
                    EndMenu(); KillTimer(window,gui_review::stress_close);
                }
                return 0;
            }
            if (wp==gui_review::voice_step) {
                KillTimer(window,gui_review::voice_step);
                voice_review_step();
                return 0;
            }
#endif
            if(wp==playback_timer)player_progress();
            else if(wp==progress_timer){
                if(!importing)KillTimer(window,progress_timer);
                else if(work_fraction<0)InvalidateRect(window,&progress_box,FALSE);
            }
            else if(wp==device_timer){KillTimer(window,device_timer);if(!busy){refresh();reload(false);}}
            else if(wp==smoke_timer){
                KillTimer(window,smoke_timer);
                if(!IsWindow(songs)||!IsWindow(side)||ListView_GetItemCount(songs)!=int(tracks.size())||!target||!target->simulated)
                    throw std::runtime_error("Native GUI smoke check failed");
                SetWindowTextW(query,L"~__ipod_manager_smoke__~");
                if(ListView_GetItemCount(songs)!=0) throw std::runtime_error("Native library search smoke check failed");
                SetWindowTextW(query,L"");
                if(ListView_GetItemCount(songs)!=int(tracks.size())) throw std::runtime_error("Native library reset smoke check failed");
                view={Pane::device,{},{}};layout();
                if(ListView_GetItemCount(checklist)!=int(playlists.size())) throw std::runtime_error("Native device view smoke check failed");
                command(eject_device);
                if(target) throw std::runtime_error("Simulated device eject smoke check failed");
                write_atomic(library->cache/L"gui-smoke.txt","Native library search, device controls and simulated eject verified.\n"
                             "Tracks "+std::to_string(tracks.size())+", playlists "+std::to_string(playlists.size())+
                             ", interface "+(cn?"zh":"en")+", sidebar "+std::to_string(settings.sidebar_width)+"\n");
                DestroyWindow(window);
            }
            return 0;
        case import_progress: case import_progress+1: case import_progress+2:
            if (importing) progress(ImportStage(msg-import_progress),wp,std::size_t(lp));
            return 0;
        case sync_progress: {
            std::unique_ptr<StageUpdate> p(reinterpret_cast<StageUpdate*>(lp));
            if (!busy) return 0;
            if (converting) { converting=false; SetWindowTextW(sync_button,tr(L"Apply && Sync",L"应用并同步")); }
            if (!importing) { importing=true; layout(); }
            EnableWindow(sync_button,FALSE);
            const wchar_t* label=L"";
            switch (p->stage) {
            case SyncStage::voice: label=tr(L"Generating VoiceOver",L"正在生成 VoiceOver"); break;
            case SyncStage::recovery: label=tr(L"Saving transaction originals",L"正在准备事务恢复数据"); break;
            case SyncStage::remove: label=tr(L"Removing files",L"正在移除文件"); break;
            case SyncStage::transfer: label=tr(L"Transferring files",L"正在传输文件"); break;
            case SyncStage::databases: label=tr(L"Updating device databases",L"正在更新设备数据库"); break;
            }
            auto message=std::wstring(label);
            if (p->stage!=SyncStage::databases) message+=L"  "+std::to_wstring(p->done)+L" / "+std::to_wstring(p->total);
            if (p->all) message+=L"  "+amount(p->bytes)+L" / "+amount(p->all);
            work_fraction=p->all?double(p->bytes)/p->all:p->total?double(p->done)/p->total:0;
            say(message); InvalidateRect(window,&progress_box,FALSE);
            return 0;
        }
        case convert_progress:
            conversion_progress(double(wp)/10000.0,std::size_t(std::uint64_t(lp)&0xffffffffu),std::size_t(std::uint64_t(lp)>>32));
            return 0;
        case finished:{
            auto completion=std::unique_ptr<std::function<void()>>(reinterpret_cast<std::function<void()>*>(lp));
            if(job.joinable())job.join();busy=false;DragAcceptFiles(window,TRUE);
            if (importing) {
                importing=false;
                KillTimer(window,progress_timer);
                InvalidateRect(window,&status_area,FALSE);
            }
            if (std::exchange(converting,false)) {
                SetWindowTextW(sync_button,tr(L"Apply && Sync",L"应用并同步"));
                layout();
            }
            enable_library_controls(true);
            queue_capacity();
            update_device_view(); say(tr(L"Ready",L"就绪")); if(*completion)(*completion)();return 0;
        }
        case WM_CLOSE:if(busy){say(tr(L"Wait for the active operation to finish",L"请等待当前操作完成"));return 0;}DestroyWindow(window);return 0;
        case WM_DESTROY:playback.stop();PostQuitMessage(exit_code);return 0;
        }
        return DefWindowProcW(window,msg,wp,lp);
    }
};

}  // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES|ICC_BAR_CLASSES|ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&controls);
    BufferedPaintInit();
    int result=1;
    bool smoke=false;
    try {
        std::vector<wchar_t> executable(32768);
        const auto length=GetModuleFileNameW(nullptr,executable.data(),DWORD(executable.size()));
        if(!length || length==executable.size())throw std::runtime_error("Cannot locate the portable app directory");
        fs::path base=fs::path(executable.data()).parent_path(),root=base,fake;
        int argc=0;
        const auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
        if(argv) {
            for(int i=1;i<argc;++i) {
                const std::wstring_view arg(argv[i]);
                if(arg==L"--root"&&i+1<argc){root=fs::absolute(argv[++i]);base=root;}
                else if(arg==L"--simulate"&&i+1<argc)fake=fs::absolute(argv[++i]);
                else if(arg==L"--smoke")smoke=true;
#ifdef IPOD_GUI_REVIEW
                else if(arg==L"--review"&&i+1<argc)gui_review::output=fs::absolute(argv[++i]);
                else if(arg==L"--gallery"&&i+1<argc){gui_review::output=fs::absolute(argv[++i]);gui_review::gallery=true;}
                else if(arg==L"--gallery-playlist"&&i+1<argc)gui_review::gallery_playlist=argv[++i];
                else if(arg==L"--gallery-hover-check")gui_review::gallery_hover_check=true;
                else if(arg==L"--sim-capacity"&&i+1<argc)gui_review::sim_capacity=std::stoull(argv[++i]);
                else if(arg==L"--sim-free"&&i+1<argc)gui_review::sim_free=std::stoull(argv[++i]);
                else if(arg==L"--size"&&i+2<argc){gui_review::width=std::stoi(argv[++i]);gui_review::height=std::stoi(argv[++i]);}
                else if(arg==L"--one-language")gui_review::second_language=false;
                else if(arg==L"--music-review"&&i+3<argc){
                    gui_review::output=fs::absolute(argv[++i]);
                    gui_review::music_file=fs::absolute(argv[++i]);
                    gui_review::music_folder=fs::absolute(argv[++i]);
                }
                else if(arg==L"--voice-review"&&i+1<argc){gui_review::output=fs::absolute(argv[++i]);gui_review::voice_review=true;}
                else if(arg==L"--vo-root"&&i+1<argc)gui_review::voice_root=fs::absolute(argv[++i]);
                else if(arg==L"--vo-kit"&&i+1<argc)gui_review::voice_kit=fs::absolute(argv[++i]);
                else if(arg==L"--vo-no-system")gui_review::voice_system=false;
                else if(arg==L"--stress"&&i+1<argc){gui_review::output=fs::absolute(argv[++i]);gui_review::stress=true;}
                else if(arg==L"--stress-minutes"&&i+1<argc)gui_review::stress_minutes=std::stod(argv[++i]);
                else if(arg==L"--resize-only")gui_review::resize_only=true;
                else if(arg==L"--legacy-paint")gui_review::legacy_paint=true;
#endif
            }
            LocalFree(argv);
        }
        App app(instance,base/L"settings.json",root,fake,smoke);
        WNDCLASSW wc{};wc.hInstance=instance;wc.lpfnWndProc=App::dispatch;wc.lpszClassName=L"iPodManagerNative";
        wc.hbrBackground=nullptr;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(IDI_APP));
        if(!RegisterClassW(&wc))throw std::runtime_error("Cannot register the main Windows class");
        const auto window=CreateWindowExW(0,wc.lpszClassName,L"iPod Manager",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
            CW_USEDEFAULT,CW_USEDEFAULT,1080,680,nullptr,nullptr,instance,&app);
        if(!window)throw std::runtime_error("Cannot create the main window");
#ifdef IPOD_GUI_REVIEW
        if (gui_review::width) app.size_initial_window(gui_review::width,gui_review::height); else
#endif
        app.size_initial_window();
        ShowWindow(window,smoke?SW_HIDE:show);
        if (!smoke) app.focus_start();
        MSG msg{};
        while(GetMessageW(&msg,nullptr,0,0)>0) {
            if (!app.keyboard(msg) && !IsDialogMessageW(window,&msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        result=int(msg.wParam);
    } catch (const std::exception& e) {
        if(!smoke) MessageBoxW(nullptr,diagnostic(error_text(e)).c_str(),L"iPod Manager",MB_OK|MB_ICONERROR);
    }
    if(SUCCEEDED(com))CoUninitialize();
    BufferedPaintUnInit();
    return result;
}
