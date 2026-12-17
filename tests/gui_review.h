#pragma once

#include "library.h"
#include "shuffle.h"
#include "windows_media.h"
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace ipod {
namespace gui_review {
inline fs::path output;
// Gallery mode captures every page for visual comparison with design/ and exits.
inline bool gallery = false, second_language = true;
inline fs::path gallery_playlist;
inline bool gallery_hover_check = false;
inline std::uint64_t sim_capacity = 0, sim_free = 0;
inline int width = 0, height = 0;
inline std::wstring pending_dialog;
// The button a captured message dialog presses.
inline int dialog_result = IDCANCEL;
// VoiceOver review: lazy loading, the missing-kit dialog with and without an installer, the
// install-and-resume path and engine reuse. The test installer copies a staged portable kit.
inline bool voice_review = false;
// voice_kit is the staged portable kit; voice_stage is what the test installer copies and
// stays empty while the review checks the dialog without an installer.
inline fs::path voice_root, voice_kit, voice_stage;
inline bool voice_system = true;
// --stress: rapid-operation stress test with stale-pixel checks (tests/gui_stress.h).
inline bool stress = false;
inline bool resize_only = false;
inline fs::path music_file, music_folder;
inline bool music_menu_seen = false;
inline double stress_minutes = 5;
// --legacy-paint: the main window's invalidation as it was before the stale-pixel fix.
inline bool legacy_paint = false;
inline bool active() { return !output.empty() && !gallery && !voice_review && !stress && music_file.empty(); }
inline constexpr UINT_PTR open_itunes=16, select_lists=17, capture_device=18, gallery_timer=19, capture_dialog=20,
    after_sync=21, voice_step=22, stress_start=23, stress_close=24, music_drop=25;

struct Original {
    std::string hash;
    fs::file_time_type modified;
};
inline std::map<fs::path,Original> originals;
inline std::multiset<std::vector<std::string>> orders;

inline void require(bool valid,const char* why) {
    if (!valid) throw std::runtime_error(why);
}

inline BOOL CALLBACK clear_capture_hover(HWND child, LPARAM) {
    wchar_t type[32]{};
    GetClassNameW(child,type,int(std::size(type)));
    if (std::wstring_view(type)==WC_LISTVIEWW) ListView_SetHotItem(child,-1);
    SendMessageW(child,WM_MOUSELEAVE,0,0);
    return TRUE;
}

inline void capture(HWND window,const wchar_t* file,bool keep_hover=false) {
    if (gallery && !keep_hover) EnumChildWindows(window,clear_capture_hover,0);
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    RECT r{}; GetWindowRect(window,&r);
    const int w=r.right-r.left, h=r.bottom-r.top;
    require(w>0 && h>0,"Review window had no visible bounds");
    const auto screen=GetDC(nullptr);
    const auto dc=CreateCompatibleDC(screen);
    BITMAPINFO info{}; auto& head=info.bmiHeader;
    head.biSize=sizeof(head); head.biWidth=w; head.biHeight=-h; head.biPlanes=1; head.biBitCount=32;
    void* pixels=nullptr;
    const auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    require(bitmap!=nullptr,"Could not allocate the review screenshot");
    const auto old=SelectObject(dc,bitmap);
    const bool drawn=PrintWindow(window,dc,2)!=FALSE;
    GdiFlush();
    BITMAPFILEHEADER header{}; header.bfType=0x4d42;
    header.bfOffBits=sizeof(header)+sizeof(head);
    header.bfSize=header.bfOffBits+w*h*4;
    const auto* data=static_cast<std::uint8_t*>(pixels);
    Bytes bytes(header.bfSize);
    std::memcpy(bytes.data(),&header,sizeof(header));
    std::memcpy(bytes.data()+sizeof(header),&head,sizeof(head));
    std::copy_n(data,w*h*4,bytes.data()+header.bfOffBits);
    SelectObject(dc,old); DeleteObject(bitmap); DeleteDC(dc); ReleaseDC(nullptr,screen);
    require(drawn,"The review window could not be captured");
    write_atomic(output/file,bytes);
}

inline std::string remember(const fs::path& file) {
    auto it=originals.find(file);
    if (it==originals.end())
        it=originals.emplace(file,Original{sha256(file),fs::last_write_time(file)}).first;
    return it->second.hash;
}

inline std::vector<int> select_playlists(const SourceLibrary& source,const std::vector<std::size_t>& visible,
                                        const fs::path& itl) {
    require(!itl.empty() && itl.extension()==L".itl","The real iTunes library was not auto-detected");
    require(source.tracks.size()>100 && visible.size()>10,"The chooser did not contain the real library");
    remember(itl);
    std::map<std::string,fs::path> tracks;
    for (const auto& t:source.tracks) if (!t.protected_media) tracks.emplace(t.id,t.path);
    std::vector<int> possible;
    for (std::size_t i=0;i<visible.size();++i) {
        const auto& p=source.playlists[visible[i]];
        if (!p.folder && p.tracks.size()>=2 && p.tracks.size()<=36) possible.push_back(int(i));
    }
    std::stable_sort(possible.begin(),possible.end(),[&](int a,int b) {
        return source.playlists[visible[a]].tracks.size()<source.playlists[visible[b]].tracks.size();
    });
    std::vector<int> selected;
    for (const int row:possible) {
        const auto& p=source.playlists[visible[row]];
        std::vector<fs::path> files;
        for (const auto& id:p.tracks) {
            const auto it=tracks.find(id);
            if (it==tracks.end() || !fs::is_regular_file(it->second)) break;
            try { inspect_media(it->second); }
            catch (const std::exception&) { break; }
            files.push_back(it->second);
        }
        if (files.size()!=p.tracks.size()) continue;
        std::vector<std::string> expected;
        for (const auto& f:files) expected.push_back(remember(f));
        orders.insert(std::move(expected));
        selected.push_back(row);
        if (selected.size()==4) break;
    }
    require(selected.size()==4,"Could not find four small playlists with readable local music");
    return selected;
}

inline void verify_import(const Library& library,const ImportReport& report) {
    require(report.playlists==orders.size() && report.added>0,"The GUI import did not copy the selected real playlists");
    std::multiset<std::vector<std::string>> actual;
    for (const auto& p:library.playlists()) {
        std::vector<std::string> entry;
        for (const auto& t:p.tracks) entry.push_back(sha256(library.music_file(t)));
        actual.insert(std::move(entry));
    }
    require(actual==orders,"Imported playlist entries or audio hashes differ from the original");
    for (const auto& [file,before]:originals)
        require(sha256(file)==before.hash && fs::last_write_time(file)==before.modified,"An original iTunes source changed");
    write_atomic(output/L"review.txt",report.text()+"Source files and stored playlist entries verified.\n");
}

// After the GUI sync to the simulated shuffle: every selected playlist must be on the
// device in stored order with byte-identical audio, and the originals must be unchanged.
inline void verify_sync(const Library& library,const std::vector<Playlist>& selected,const fs::path& device) {
    const auto shuffle=inspect_shuffle(device);
    std::map<std::uint64_t,std::string> audio;
    for (const auto& t:shuffle.tracks) audio[t.id]=sha256(device/t.relative);
    std::multiset<std::vector<std::string>> expected, actual;
    for (const auto& p:selected) {
        std::vector<std::string> entry;
        for (const auto& t:p.tracks) entry.push_back(sha256(library.music_file(t)));
        expected.insert(std::move(entry));
    }
    unsigned voiced=0;
    for (const auto& list:shuffle.lists) {
        if (list.master) continue;
        std::vector<std::string> entry;
        for (const auto id:list.tracks) entry.push_back(audio.at(id));
        actual.insert(std::move(entry));
        if (fs::is_regular_file(device/fs::u8path(voice_path(list.id,true)))) ++voiced;
    }
    require(actual==expected,"The synced shuffle playlists differ from the selected playlists");
    require(voiced==selected.size(),"A synced playlist has no VoiceOver announcement");
    for (const auto& [file,before]:originals)
        require(sha256(file)==before.hash && fs::last_write_time(file)==before.modified,"An original iTunes source changed");
    write_atomic(output/L"sync.txt","Synced "+std::to_string(selected.size())+" playlists and "+
                 std::to_string(shuffle.tracks.size())+" tracks to the simulated shuffle; order, audio and "
                 "playlist VoiceOver verified.\n");
}
}
}
