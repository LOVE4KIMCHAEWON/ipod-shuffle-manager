#include "sync_fixture.h"
#include "voiceover/apple_voiceover.h"
#include "windows_media.h"
#include "json/json.hpp"

#include <windows.h>
#include <algorithm>
#include <iostream>
#include <set>

namespace {
using namespace ipod;
using Json=nlohmann::json;
const auto sd_path=L"iPod_Control/iTunes/iTunesSD";
const auto db_path=L"iPod_Control/iTunes/iTunesDB";

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void require_host_path(const fs::path& path) {
    const auto resolved=fs::weakly_canonical(path);
    for (const auto& device:connected_shuffles())
        if (path_key(resolved)==path_key(device.root) || below(device.root,resolved))
            throw std::runtime_error("Keep the acceptance artifacts on the host");
}

void inspect(const fs::path& root) {
    const auto original=read_bytes(safe_child(root,sd_path));
    auto shuffle=read_sd(original);
    require(make_sd(shuffle)==original,"Playback database fails byte-exact round trip");
    read_itunes_db(read_bytes(safe_child(root,db_path)),shuffle,true);
    unsigned media=0, track_vo=0, list_vo=0, outside_ids=0, memberships=0;
    std::set<std::string> expected;
    for (const auto& t:shuffle.tracks) {
        if (fs::is_regular_file(safe_child(root,t.relative))) ++media;
        const auto wav=voice_path(t.id,false);
        expected.insert(lower(wav));
        if (fs::is_regular_file(safe_child(root,fs::u8path(wav)))) ++track_vo;
    }
    for (const auto& p:shuffle.lists) {
        if (p.master) continue;
        memberships+=unsigned(p.tracks.size());
        const auto wav=voice_path(p.id,true);
        expected.insert(lower(wav));
        if (fs::is_regular_file(safe_child(root,fs::u8path(wav)))) ++list_vo;
    }
    for (const auto* group:{L"Tracks",L"Playlists"}) {
        const auto dir=safe_child(root,fs::path(L"iPod_Control/Speakable")/group);
        for (const auto& file:fs::directory_iterator(dir))
            if (file.is_regular_file() && lower(file.path().extension().u8string())==".wav" &&
                !expected.count(path_key(file.path().lexically_relative(root)))) ++outside_ids;
    }
    const auto stats=read_bytes(safe_child(root,L"iPod_Control/iTunes/iTunesStats"));
    const View v(stats);
    require(v.u32(0)==shuffle.tracks.size() && v.size==8+32*shuffle.tracks.size(),
            "Playback statistics do not match the track table");
    for (unsigned i=0;i<v.u32(0);++i) require(v.u32(8+32*i)==32,"Unsupported statistics entry");
    const auto pstate=read_bytes(safe_child(root,L"iPod_Control/iTunes/iTunesPState"));
    std::cout<<"Tracks "<<shuffle.tracks.size()<<", media present "<<media<<", playlists including master "
             <<shuffle.lists.size()<<", regular ordered memberships "<<memberships<<"\n"
             <<"Track announcements "<<track_vo<<", playlist announcements "<<list_vo<<", voice files outside the current ID sets "
             <<outside_ids<<"\n"
             <<"Verified companion paths, IDs, regular order and master membership. Stats entries "<<v.u32(0)
             <<"; opaque playback state bytes "<<pstate.size()<<"\n";
    require(media==shuffle.tracks.size(),"A track referenced by the device is missing its media");
}

fs::path stage_song(Library& library,const fs::path& source) {
    voiceover::Options options;
    options.temp_root=library.cache/L"VoiceOver";
    voiceover::Engine::Shared().Configure(std::move(options));
    const auto report=library.import_files({source});
    require(report.issues.empty(),"The synthetic test song did not import");
    const auto hash=sha256(source);
    for (const auto& track:library.tracks())
        if (sha256(library.music_file(track.relative))==hash) return track.relative;
    throw std::runtime_error("The managed copy of the test song is missing");
}

void verify_import(const fs::path& backup, Library& library) {
    const auto device=simulated_shuffle(backup);
    const auto source=device_library(device);
    const SourceList* smallest=nullptr;
    for (const auto& p:source.playlists)
        if (!p.tracks.empty() && (!smallest || p.tracks.size()<smallest->tracks.size())) smallest=&p;
    require(smallest!=nullptr,"No regular playlist to import");
    const auto report=library.import_itunes(source,{smallest->id},false);
    require(report.playlists==1 && report.added>0 && report.issues.empty(),"Read-only device playlist import had omissions");
    const auto imported=library.playlists();
    require(imported.size()==1 && imported.front().tracks.size()==smallest->tracks.size(),"Device import lost playlist entries");
    for (std::size_t i=0;i<smallest->tracks.size();++i) {
        const auto id=smallest->tracks[i];
        const auto original=std::find_if(source.tracks.begin(),source.tracks.end(),[&](const SourceTrack& t){return t.id==id;});
        require(original!=source.tracks.end() && sha256(original->path)==sha256(library.music_file(imported.front().tracks[i])),
                "Device import changed audio or stored playlist order");
    }
    const auto adoption=fixture_plan(library,device,imported,"");
    for (const auto& c:adoption.changes)
        require(c.source.empty() || (!media_extension(c.relative) && lower(c.relative.extension().u8string())!=".wav"),
                "An already valid media or VoiceOver file was scheduled to be recopied");
    require(adoption.adds==0 && adoption.updates==0,"Unexpected adoption behavior on the Apple-format backup");
    discard_staging(adoption);
    std::cout<<"Imported "<<report.added<<" tracks and "<<imported.front().tracks.size()
             <<" ordered entries from the actual backup. Adoption preview reuses audio and VoiceOver and would remove "
             <<adoption.removes<<" unselected tracks.\n";
}

struct Applied { fs::path backup; unsigned written=0, deleted=0, music=0, voices=0; };

Applied apply_counted(Library& library, const SyncPlan& plan) {
    Applied result;
    std::vector<DeviceWrite> writes;
    result.backup=apply_sync(library,plan,false,&writes);
    discard_staging(plan);
    for (const auto& w:writes) {
        (w.removed?result.deleted:result.written)++;
        if (!w.removed && media_extension(w.relative)) ++result.music;
        if (!w.removed && lower(w.relative.extension().u8string())==".wav") ++result.voices;
    }
    return result;
}

// Full selected-playlist syncs on a writable clone of an iTunes-written shuffle: adoption of
// two imported playlists, an unchanged repeat, one added song, another repeat, then recovery
// of both transactions. The companion databases are kept in OUTPUT for an independent check.
void rehearse_rebuild(const fs::path& clone, Library& library, const fs::path& tone, const fs::path& output) {
    const auto device=simulated_shuffle(clone);
    const auto db=clone/db_path;
    fs::create_directories(output);
    copy_atomic(db,output/L"before-iTunesDB",true);
    const auto source=device_library(device);
    std::vector<const SourceList*> smallest;
    for (const auto& p:source.playlists) if (!p.tracks.empty()) smallest.push_back(&p);
    require(smallest.size()>=2,"Two regular playlists are required");
    std::sort(smallest.begin(),smallest.end(),[](auto a,auto b){return a->tracks.size()<b->tracks.size();});
    const auto report=library.import_itunes(source,{smallest[0]->id,smallest[1]->id},false);
    require(report.playlists==2 && report.issues.empty(),"Read-only device playlist import had omissions");
    auto lists=library.playlists();
    unsigned entries=0;
    for (const auto& p:lists) entries+=unsigned(p.tracks.size());
    const auto adoption=fixture_plan(library,device,lists,"");
    for (const auto& c:adoption.changes)
        require(c.source.empty() || (!media_extension(c.relative) && lower(c.relative.extension().u8string())!=".wav"),
                "An already valid media or VoiceOver file was scheduled to be recopied");
    require(adoption.adoption && adoption.adds==0,"Unexpected adoption plan");
    const auto first=apply_counted(library,adoption);
    inspect(device.root);
    copy_atomic(db,output/L"adopted-iTunesDB",true);
    std::cout<<"Adoption: "<<lists.size()<<" playlists, "<<entries<<" entries, removed "<<adoption.removes
             <<" tracks; "<<first.written<<" files written, "<<first.deleted<<" deleted, "<<first.music<<" music copies\n";
    const auto repeat=fixture_plan(library,device,lists,"");
    require(repeat.changes.empty(),"An unchanged playlist sync would write to the device");
    discard_staging(repeat);
    const auto song=stage_song(library,tone);
    lists.front().tracks.push_back(song);
    library.save_playlist(lists.front());
    const auto grow=fixture_plan(library,device,lists,"");
    require(grow.adds==1 && grow.removes==0,"Expected one added song");
    const auto second=apply_counted(library,grow);
    inspect(device.root);
    copy_atomic(db,output/L"grown-iTunesDB",true);
    std::cout<<"Added one song: "<<second.written<<" files written ("<<second.music<<" music, "<<second.voices
             <<" VoiceOver), "<<second.deleted<<" deleted\n";
    const auto again=fixture_plan(library,device,lists,"");
    require(again.changes.empty(),"Repeating the sync would write to the device");
    discard_staging(again);
    require(recoverable_backups(library,device).empty(),"Committed transaction was retained");
    std::cout<<"Both unchanged repeats wrote nothing.\n";
}

Json preview_record(const SyncPlan& plan) {
    auto changes=Json::array();
    for (const auto& c:plan.changes) {
        require(!c.source.empty(),"Append unexpectedly schedules a deletion");
        auto path=plan.device.root/c.relative;
        changes.push_back({{"path",c.relative.generic_u8string()},
            {"before_bytes",c.before.empty()?0:fs::file_size(path)},{"existed",!c.before.empty()},
            {"after_bytes",fs::file_size(c.source)},
            {"stage",c.source.generic_u8string()}});
    }
    return {{"device_id",plan.device.identity},{"root",plan.device.root.generic_u8string()},
            {"simulated",plan.device.simulated},{"capacity",plan.device.capacity},{"free",plan.device.free},
            {"cluster",plan.device.cluster},{"peak_extra",plan.capacity.peak_needed},{"tracks_to_add",plan.adds},
            {"files",std::move(changes)}};
}

void verify_new_voice(const SyncPlan& plan) {
    unsigned music=0, announcements=0;
    for (const auto& c:plan.changes) {
        if (media_extension(c.relative)) { require(c.before.empty(),"Existing audio would be overwritten"); ++music; }
        if (lower(c.relative.extension().u8string())==".wav") {
            require(c.before.empty(),"Existing VoiceOver would be overwritten");
            const auto bytes=read_bytes(c.source);
            const View wav(bytes);
            require(wav.is(0,"RIFF") && wav.is(8,"WAVE") && wav.is(12,"fmt ") &&
                    wav.u16(20)==1 && wav.u16(22)==1 && wav.u32(24)==22050 && wav.u16(34)==16,
                    "New VoiceOver is not 22,050 Hz mono 16-bit PCM");
            ++announcements;
        }
    }
    require(plan.adds==1 && !plan.removes && !plan.updates && music==1 && announcements==1,
            "Expected one new song and one new VoiceOver clip");
}

void write_preview(const Device& device, Library& library,const fs::path& media,const fs::path& output,bool rehearse) {
    const auto song=stage_song(library,media);
    const auto plan=fixture_append(library,device,{song},"en_US");
    verify_new_voice(plan);
    const auto json=preview_record(plan);
    write_atomic(output,json.dump(2)+"\n");
    for (const auto& f:json["files"])
        std::cout<<(!f["existed"].get<bool>()?"Add ":"Replace ")
                 <<f["path"].get<std::string>()<<" ("<<f["before_bytes"]<<" -> "<<f["after_bytes"]<<" bytes)\n";
    std::cout<<"Peak additional allocation "<<plan.capacity.peak_needed<<" bytes\n";
    if (!rehearse) return;
    require(device.simulated,"The acceptance tool writes only to simulated clones");
    std::vector<DeviceWrite> writes;
    const auto recovery=apply_sync(library,plan,false,&writes);
    require(writes.size()==plan.changes.size(),"Rehearsal device write count differs from plan");
    inspect(device.root);
    const auto repeat=fixture_append(library,device,{song},"en_US");
    std::vector<DeviceWrite> repeat_writes;
    apply_sync(library,repeat,false,&repeat_writes);
    require(repeat_writes.empty(),"Repeating the same direct add wrote to the device");
    require(recovery.empty() && recoverable_backups(library,device).empty(),"Committed transaction was retained");
    inspect(device.root);
    discard_staging(plan);
    std::cout<<"Simulated append was verified with transaction cleanup\n";
}
}

int wmain(int argc,wchar_t** argv) {
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    int code=0;
    try {
        const auto mode=argc>1?std::wstring_view(argv[1]):std::wstring_view{};
        if (mode==L"inspect" && argc==3) inspect(fs::path(argv[2]));
        else if (mode==L"import-backup" && argc==4) {
            require_host_path(argv[3]);
            Library library(argv[3]);
            verify_import(argv[2],library);
        }
        else if (mode==L"preview-connected" && argc==5) {
            const auto devices=connected_shuffles();
            require(devices.size()==1,"Exactly one attached fourth-generation shuffle is required");
            require_host_path(argv[2]); require_host_path(argv[4]);
            Library library(argv[2]);
            write_preview(devices.front(),library,argv[3],argv[4],false);
        } else if (mode==L"rehearse-clone" && argc==6) {
            const auto clone=simulated_shuffle(argv[2]);
            require_host_path(argv[3]); require_host_path(argv[5]);
            Library library(argv[3]);
            write_preview(clone,library,argv[4],argv[5],true);
        } else if (mode==L"rehearse-rebuild" && argc==6) {
            require_host_path(argv[2]); require_host_path(argv[3]); require_host_path(argv[5]);
            Library library(argv[3]);
            rehearse_rebuild(argv[2],library,argv[4],argv[5]);
        } else throw std::runtime_error("Usage: inspect ROOT | import-backup ROOT HOST_LIBRARY | preview-connected HOST_LIBRARY TONE OUTPUT | rehearse-clone CLONE HOST_LIBRARY TONE OUTPUT | rehearse-rebuild CLONE HOST_LIBRARY TONE OUTPUT");
    } catch (const std::exception& e) {
        std::cerr<<e.what()<<'\n';
        code=1;
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return code;
}
