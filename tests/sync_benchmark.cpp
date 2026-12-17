#include "sync.h"
#include "windows_media.h"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>

using namespace ipod;
namespace {
using Clock = std::chrono::steady_clock;
double ms(Clock::time_point a) { return std::chrono::duration<double,std::milli>(Clock::now()-a).count(); }
void need(bool v, const std::string& why) { if (!v) throw std::runtime_error(why); }
IO_COUNTERS io() { IO_COUNTERS c{}; need(GetProcessIoCounters(GetCurrentProcess(),&c),"Process I/O unavailable"); return c; }

// Windows denies GENERIC_READ on these particular fixture files for the entire no-op.
struct DenyContent {
    std::vector<HANDLE> handles;
    void add(const fs::path& p) {
        auto h=CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
        need(h!=INVALID_HANDLE_VALUE,"Cannot lock fixture "+p.u8string());
        handles.push_back(h);
        auto probe=CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
        if(probe!=INVALID_HANDLE_VALUE) CloseHandle(probe);
        need(probe==INVALID_HANDLE_VALUE,"Fixture permits an audio content reader");
    }
    ~DenyContent(){ for(auto h:handles) CloseHandle(h); }
};

void make_song(const fs::path& path, unsigned frames, unsigned tag) {
    Bytes data(std::size_t(frames)*417);
    for (std::size_t i=0;i<data.size();i+=417) {
        data[i]=0xff; data[i+1]=0xfb; data[i+2]=0x90; data[i+3]=0xc0;
    }
    data.back()=std::uint8_t(tag);
    write_atomic(path,data);
}

void direct(const Library& lib,const std::vector<Track>& tracks,const fs::path& dest) {
    fs::create_directories(dest);
    auto start=Clock::now();
    std::uint64_t bytes=0;
    for (const auto& t:tracks) {
        const auto target=dest/t.relative.filename();
        need(CopyFileW(lib.music_file(t.relative).c_str(),target.c_str(),TRUE),"Baseline CopyFileW failed");
        const auto h=CreateFileW(target.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        need(h!=INVALID_HANDLE_VALUE,"Baseline copy could not be flushed");
        const bool flushed=FlushFileBuffers(h)!=FALSE; CloseHandle(h); need(flushed,"Baseline flush failed");
        bytes+=t.bytes;
    }
    std::cout<<"windows_copy bytes="<<bytes<<" ms="<<ms(start)<<"\n";
}

void run_benchmark(const fs::path& root) {
    need(!fs::exists(root),"Use a new benchmark folder");
    fs::create_directories(root/L"Shuffle");
    const auto volume=root/L"Shuffle";
    write_atomic(root/L"Shuffle.capacity","240000000 8192");
    Library lib(root/L"Host");
    std::vector<fs::path> files;
    for (unsigned i=0;i<10;++i) {
        files.push_back(root/L"Input"/fs::u8path("Song "+std::to_string(i)+".mp3"));
        make_song(files.back(),40767+i,i);
    }
    need(lib.import_files(files).added==files.size(),"Benchmark import failed");
    auto loaded=lib.tracks();
    auto cat=sync_catalogue(lib,loaded);
    auto d=simulated_shuffle(volume);
    auto image=read_inventory(lib,d);
    auto list=lib.new_playlist("All"), shared=lib.new_playlist("Shared");
    for(const auto& t:loaded) list.tracks.push_back(t.relative);
    shared.tracks={loaded[0].relative,loaded[0].relative,loaded[1].relative};
    lib.save_playlist(list); lib.save_playlist(shared);
    const auto system=volume/L"iPod_Control/Speakable/System/preserved.txt";
    write_atomic(system,"system fixture");
    direct(lib,loaded,root/L"Direct A");
    const auto run=[&](const char* label,const std::vector<Playlist>& lists,bool expect_noop=false) {
        auto start=Clock::now(); const auto before=io();
        auto plan=plan_sync(lib,d,lists,"",false,{},nullptr,cat,image);
        const auto diff_ms=ms(start);
        if(expect_noop) need(plan.staging.empty() && plan.changes.empty(),"No-op staged files or rebuilt databases");
        SyncStage stage=SyncStage::voice;
        std::map<SyncStage,double> times;
        auto event_time=Clock::now();
        SyncProgress feedback;
        feedback.stage=[&](SyncStage next,std::size_t,std::size_t,std::uint64_t,std::uint64_t) {
            if(next!=stage){times[stage]+=ms(event_time);event_time=Clock::now();stage=next;}
        };
        std::vector<DeviceWrite> writes;
        apply_sync(lib,plan,false,&writes,&feedback);
        const auto elapsed=ms(start); times[stage]+=ms(event_time); const auto after=io();
        unsigned songs=0,deleted=0;
        std::uint64_t bytes=0,audio=0,originals=0;
        // Write-first deletions follow the commit and keep no copy; everything else replaced keeps one.
        for (const auto& c:plan.changes) if (!c.after.empty() || plan.capacity.low_space) originals+=c.before_bytes;
        for(const auto& w:writes) {
            if(w.removed) ++deleted;
            bytes+=w.bytes;
            if(w.relative.parent_path().parent_path().filename()==L"Music" && !w.removed){++songs;audio+=w.bytes;}
        }
        std::cout<<label<<" total_ms="<<elapsed<<" diff_prepare_ms="<<diff_ms
                 <<" recovery_ms="<<times[SyncStage::recovery]<<" transfer_ms="<<times[SyncStage::transfer]
                 <<" database_commit_ms="<<times[SyncStage::databases]<<" journal_original_bytes="<<originals
                 <<" read_process_bytes="<<after.ReadTransferCount-before.ReadTransferCount
                 <<" write_process_bytes="<<after.WriteTransferCount-before.WriteTransferCount
                 <<" device_operations="<<writes.size()<<" device_bytes="<<bytes<<" music_written="<<songs
                 <<" music_bytes="<<audio<<" deleted="<<deleted<<"\n";
        if(expect_noop) need(writes.empty() && !originals && !bytes,"No-op performed device work");
        cat=sync_result_catalogue(lib,plan); discard_staging(plan);
        image=read_inventory(lib,refresh_device(d));
        return std::make_pair(songs,deleted);
    };
    need(run("add-170MB",{list,shared}).first==10,"Shared songs were duplicated");
    direct(lib,loaded,root/L"Direct B");
    {
        DenyContent locked;
        for(const auto& t:loaded) locked.add(lib.music_file(t.relative));
        for(const auto& t:inspect_shuffle(volume).tracks) locked.add(volume/t.relative);
        const auto before=io();
        std::vector<double> timings;
        for(int i=0;i<40;++i) {
            const auto start=Clock::now();
            const auto cap=estimate_sync(*cat,*image,i%2?std::vector<Playlist>{shared}:std::vector<Playlist>{list,shared},
                                         "",i%3==0,{i%4==0,128});
            timings.push_back(ms(start)); need(cap.total==240000000,"Unexpected forecast geometry");
        }
        const auto after=io(); std::sort(timings.begin(),timings.end());
        std::cout<<"capacity_40 p50_ms="<<timings[20]<<" p95_ms="<<timings[37]<<" max_ms="<<timings.back()
                 <<" read_bytes="<<after.ReadTransferCount-before.ReadTransferCount
                 <<" write_bytes="<<after.WriteTransferCount-before.WriteTransferCount<<"\n";
        need(after.ReadTransferCount==before.ReadTransferCount && after.WriteTransferCount==before.WriteTransferCount,
             "A capacity change performed I/O");
        run("noop-content-denied",{list,shared},true);
        std::reverse(shared.tracks.begin(),shared.tracks.end());
        need(run("playlist-order",{list,shared})==std::make_pair(0u,0u),"Reordering transferred music");
    }
    list.tracks.pop_back();
    need(run("delete-one",{list,shared})==std::make_pair(0u,1u),"Deletion transferred unrelated music");
    const auto target=lib.music_file(loaded.front().relative);
    { std::fstream out(target,std::ios::binary|std::ios::in|std::ios::out);out.seekp(-1,std::ios::end);out.put(77); }
    need(run("replace-same-size",{list,shared}).first==1,"A same-size source change did not replace exactly one song");
    run("repeat-replacement",{list,shared},true);
    // Leave a synchronized fixture for the native GUI and the crash-recovery child process.
    lib.save_playlist(list); lib.save_playlist(shared);
    Settings settings; settings.library_root=lib.root; settings.ui_language="en"; settings.voice_enabled=false;
    settings.selected={list.relative.generic_u8string(),shared.relative.generic_u8string()};
    save_settings(lib.root/L"settings.json",settings);
    need(read_text(system)=="system fixture","System speech changed");
}

// crash: terminated inside a transfer, before the commit; recovery puts the earlier files back.
// crash-delete: terminated after the commit, before a write-first deletion; recovery finishes it.
void crash_case(const fs::path& root,bool recover_it,bool deletion=false) {
    Library lib(root/L"Host"); const auto d=simulated_shuffle(root/L"Shuffle");
    const auto pending=recoverable_backups(lib,d);
    if(recover_it) {
        need(pending.size()==1,"A terminated transfer did not leave a recoverable transaction");
        const auto work=pending.front().directory;
        const bool committed=fs::exists(work/L"committed");
        if(committed) {
            std::uint64_t songs=0;
            if(fs::exists(work/L"original"))
                for(const auto& f:fs::recursive_directory_iterator(work/L"original"))
                    if(f.is_regular_file() && media_extension(f.path())) songs+=f.file_size();
            need(!songs,"A deletion after the commit copied the song to this PC");
        }
        bool blocked=false;
        try { plan_sync(lib,d,lib.playlists(),"",false,{},nullptr,sync_catalogue(lib,lib.tracks()),{}); }
        catch(const std::exception& e){blocked=std::string(e.what()).find("interrupted")!=std::string::npos;}
        need(blocked,"A pending sync allowed a new one");
        restore_backup(lib,d,pending.front().directory,false);
        for(const auto& f:fs::recursive_directory_iterator(d.root))
            need(f.path().filename().wstring().find(L".tmp-")==std::wstring::npos,"A partial device file remained");
        auto p=plan_sync(lib,d,lib.playlists(),"",false,{},nullptr,sync_catalogue(lib,lib.tracks()),{});
        need(p.changes.empty() && recoverable_backups(lib,d).empty(),"Recovered selection differs from original");
        std::cout<<(committed?"Interrupted deletion after the commit finished without a host copy of the song; selection matches\n":
                    "Interrupted transfer recovered, temporary file removed, original databases and selection restored\n");
        return;
    }
    need(pending.empty(),"Existing incomplete transaction");
    auto tracks=lib.tracks(); auto playlists=lib.playlists();
    if(deletion) { playlists.front().tracks.pop_back(); lib.save_playlist(playlists.front()); }
    else playlists.front().tracks.push_back(tracks.back().relative);
    auto p=plan_sync(lib,d,playlists,"",false,{},nullptr,sync_catalogue(lib,tracks),{});
    need(!deletion || (!p.capacity.low_space && p.removes==1),"The deletion fixture is not a write-first removal");
    SyncProgress fail;
    fail.stage=[deletion](SyncStage stage,std::size_t,std::size_t,std::uint64_t bytes,std::uint64_t) {
        if(deletion?stage==SyncStage::remove:(stage==SyncStage::transfer && bytes>0)) TerminateProcess(GetCurrentProcess(),59);
    };
    apply_sync(lib,p,false,nullptr,&fail);
    throw std::runtime_error("Fixture did not terminate inside the device transfer");
}

void mounted_estimate(const fs::path& app) {
    const auto devices=connected_shuffles();
    need(devices.size()==1,"Connect exactly one shuffle for the read-only timing");
    // The existing portable directory must be complete so the Library constructor creates nothing.
    for(const auto* dir:{L"Library/Music",L"Library/Playlists",L"Library/VoiceOver",L"Cache",L"Backups"})
        need(fs::is_directory(app/dir),"Existing portable library directory missing");
    Library lib(app); const auto settings=load_settings(app/L"settings.json",app);
    need(path_key(settings.library_root)==path_key(app),"Read-only check expects the selected portable library");
    const auto& d=devices.front(); auto start=Clock::now();
    auto image=read_inventory(lib,d); const auto read_ms=ms(start);
    const auto tracks=lib.tracks(false); const auto cat=sync_catalogue(lib,tracks);
    std::vector<Playlist> selected;
    for(const auto& key:settings.selected) selected.push_back(lib.playlist(fs::u8path(key)));
    const auto it=settings.conversions.find(d.identity);
    const auto conversion=it==settings.conversions.end()?Conversion{}:it->second;
    start=Clock::now(); const auto before=io();
    auto cap=estimate_sync(*cat,*image,selected,settings.voice_language,settings.voice_enabled,conversion);
    const auto after=io();
    std::cout<<"mounted_inventory_ms="<<read_ms<<" tracks_local="<<tracks.size()<<" selected_lists="<<selected.size()
             <<" estimate_ms="<<ms(start)<<" estimate_read="<<after.ReadTransferCount-before.ReadTransferCount
             <<" estimate_write="<<after.WriteTransferCount-before.WriteTransferCount<<" total="<<cap.total
             <<" free="<<cap.free<<" allocated="<<cap.allocated<<" reclaimed="<<cap.reclaimed
             <<" projected="<<cap.final_used<<" peak="<<cap.peak_needed<<" shortage="<<cap.shortage()<<"\n";
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    try {
        need(argc==3,"Usage: sync_benchmark run|crash|crash-delete|recover|mounted PATH");
        const auto root=fs::absolute(argv[2]); const std::wstring mode=argv[1];
        std::cout<<std::fixed<<std::setprecision(3);
        if(mode==L"mounted") mounted_estimate(root);
        else if(mode==L"run") run_benchmark(root);
        else if(mode==L"crash" || mode==L"crash-delete" || mode==L"recover")
            crash_case(root,mode==L"recover",mode==L"crash-delete");
        else throw std::runtime_error("Unknown benchmark mode");
    } catch(const std::exception& e){std::cerr<<error_text(e)<<"\n";CoUninitialize();return 1;}
    CoUninitialize(); return 0;
}
