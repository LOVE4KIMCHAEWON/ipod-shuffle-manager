#include "library_delete.h"
#include "sync_fixture.h"
#include "voiceover/apple_voiceover.h"
#include "windows_media.h"
#include "json/json.hpp"

#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <mfapi.h>
#include <mfreadwrite.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <thread>

using namespace ipod;

namespace {
void expect(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}
void expect(bool value, const std::string& why) {
    if (!value) throw std::runtime_error(why);
}

void check_voice(const fs::path& path) {
    const auto bytes = read_bytes(path);
    const View v(bytes);
    expect(v.is(0,"RIFF") && v.is(8,"WAVE") && v.u32(4)+8ull==v.size,"VoiceOver is not valid RIFF audio");
    bool pcm=false, audible=false;
    for (std::size_t pos=12;pos<v.size;) {
        const auto size=v.u32(pos+4);
        const auto chunk=v.slice(pos+8,size);
        if (v.is(pos,"fmt ")) pcm=chunk.u16(0)==1 && chunk.u16(2)==1 && chunk.u32(4)==22050 && chunk.u16(14)==16;
        if (v.is(pos,"data")) audible=std::any_of(chunk.data,chunk.data+chunk.size,[](auto byte){return byte!=0;});
        pos+=8ull+size+(size&1u);
        expect(pos<=v.size,"Unaligned VoiceOver chunk");
    }
    expect(pcm && audible,"VoiceOver PCM format or contents are incorrect");
}

void stage_mp3(const fs::path& file, unsigned frames, bool high_bitrate = false) {
    // Silent MPEG-1 Layer III frames at 44.1 kHz for Media Foundation tests.
    Bytes data;
    for (unsigned i = 0; i < frames; ++i) {
        auto start = data.size();
        const bool padding = i % 3 == 1;
        data.resize(start + (high_bitrate?1044:417) + padding, 0);
        data[start] = 0xff; data[start+1] = 0xfb;
        data[start+2] = std::uint8_t((high_bitrate?0xe0:0x90) | (padding?2:0));
        data[start+3] = 0xc0;
    }
    write_atomic(file, data);
}

void playlist_management(const fs::path& root) {
    expect(!fs::exists(root),"Choose a new root for the playlist management fixture");
    const auto source=root/L"Source";
    const std::vector<fs::path> originals{source/L"Solo.mp3",source/L"Shared.mp3",source/L"Internal.mp3"};
    for (std::size_t i=0;i<originals.size();++i) stage_mp3(originals[i],120+unsigned(40*i));
    std::vector<std::string> hashes;
    for (const auto& file:originals) hashes.push_back(sha256(file));
    const auto setup=[&](Library& library) {
        const auto imported=library.import_files(originals);
        expect(imported.added==3 && imported.issues.empty(),"Could not import synthetic music");
        std::map<std::string,fs::path> tracks;
        for (const auto& track:library.tracks()) tracks.emplace(track.tags.title,track.relative);
        auto a=library.new_playlist("A"), b=library.new_playlist("B"), outside=library.new_playlist("Outside");
        a.tracks={tracks.at("Solo"),tracks.at("Shared"),tracks.at("Solo")};
        b.tracks={tracks.at("Shared"),tracks.at("Internal")};
        outside.tracks={tracks.at("Shared"),tracks.at("Shared")};
        for (const auto& p:{a,b,outside}) library.save_playlist(p);
        return std::array<Playlist,3>{a,b,outside};
    };
    const DeleteMusic policies[]={DeleteMusic::keep,DeleteMusic::unshared,DeleteMusic::all};
    for (std::size_t i=0;i<std::size(policies);++i) {
        Library library(root/fs::u8path("Batch-"+std::to_string(i)));
        const auto lists=setup(library);
        const auto outside_hash=sha256(library.lists/lists[2].relative);
        DeleteRequest request;
        request.playlists={lists[0].relative,lists[1].relative};
        const auto plan=plan_delete(library,request);
        expect(plan.present==3 && plan.tracks.size()==3 && plan.shared==1 && plan.other_playlists==1,
               "Batch deduplication or outside-scope reference detection failed");
        expect(library.playlists().size()==3 && library.tracks().size()==3,
               "The confirmation plan modified the library");
        const auto result=execute_delete(library,plan,policies[i]);
        const std::size_t removed[]={0,2,3};
        expect(result.issues.empty() && result.playlists.size()==2 && result.music.size()==removed[i] &&
               library.tracks().size()==3-removed[i],"Batch deletion policy removed the wrong files");
        const auto survivor=library.playlist(lists[2].relative);
        expect(i==2?survivor.tracks.empty():sha256(library.lists/survivor.relative)==outside_hash,
               "The outside playlist did not keep its order or clear all deleted references");
        std::cout<<"Batch policy "<<i<<": two playlists, "<<removed[i]<<" music files recycled\n";
    }
    {
        Library library(root/L"Song entries");
        const auto lists=setup(library);
        DeleteRequest request;
        request.entry_list=lists[0].relative;
        request.entries={{0,lists[0].tracks[0]},{1,lists[0].tracks[1]}};
        const auto cancelled=plan_delete(library,request);
        expect(cancelled.shared==1 && library.playlist(lists[0].relative).tracks==lists[0].tracks,
               "Cancelling a plan changed playlist data");
        auto external=lists[2]; external.tracks.push_back(lists[0].tracks[0]); library.save_playlist(external);
        const auto edited_hash=sha256(library.lists/external.relative);
        bool blocked=false;
        try { execute_delete(library,cancelled,DeleteMusic::all); } catch (const std::exception&) { blocked=true; }
        expect(blocked && library.tracks().size()==3 && sha256(library.lists/external.relative)==edited_hash &&
               library.playlist(lists[0].relative).tracks==lists[0].tracks,"A stale confirmation changed files");
        const auto result=execute_delete(library,plan_delete(library,request),DeleteMusic::keep);
        expect(result.issues.empty() && result.entries.size()==2 && result.music.empty() && library.tracks().size()==3 &&
               library.playlist(lists[0].relative).tracks==std::vector<fs::path>{lists[0].tracks[2]},
               "Removing selected occurrences lost an unselected duplicate");
        std::cout<<"Entry-only deletion, cancelled planning, and rejection after an external edit passed\n";
    }
    {
        Library library(root/L"Partial recycling");
        const auto lists=setup(library);
        const auto locked=library.music_file(lists[0].tracks[1]);
        HANDLE handle=CreateFileW(locked.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
        expect(handle!=INVALID_HANDLE_VALUE,"Could not lock the synthetic track");
        DeleteRequest request;
        request.entry_list=lists[0].relative;
        request.entries={{0,lists[0].tracks[0]},{1,lists[0].tracks[1]}};
        DeleteReport result;
        try { result=execute_delete(library,plan_delete(library,request),DeleteMusic::all); }
        catch (...) { CloseHandle(handle);throw; }
        CloseHandle(handle);
        expect(result.music.size()==1 && result.entries.size()==2 && fs::exists(locked) &&
               library.playlist(lists[2].relative).tracks==lists[2].tracks &&
               library.playlist(lists[0].relative).tracks.empty() &&
               std::any_of(result.issues.begin(),result.issues.end(),[&](const std::string& issue) {
                   return issue.find(locked.u8string())!=std::string::npos;
               }),"A partial recycle did not preserve the failed item and its external references");
        std::cout<<"A locked song was reported and stayed referenced while its unlocked peer was recycled\n";
    }
    {
        Library library(root/L"Folders");
        const auto lists=setup(library);
        const auto pop=library.new_playlist_folder("K-pop");
        const auto nested=library.new_playlist_folder("LE SSERAFIM",pop);
        const auto rock=library.new_playlist_folder("Rock");
        const auto empty=library.new_playlist_folder("Empty",nested);
        const auto moved=library.move_playlist_items({lists[0].relative,lists[1].relative},nested);
        const auto renamed=library.rename_playlist_folder(pop,"Korean Pop");
        const auto branch=renamed.front().to;
        const auto deeper=library.move_playlist_items({branch},rock);
        const auto a=moved_playlist_path(moved_playlist_path(moved[0].to,renamed),deeper);
        expect(library.playlist(a).tracks==lists[0].tracks &&
               library.playlist_folders().size()==4,"Moving a nested folder changed order or lost an empty child");
        bool cycle=false;
        try { library.move_playlist_items({rock},moved_playlist_path(moved_playlist_path(empty,renamed),deeper)); }
        catch (const std::exception&) { cycle=true; }
        expect(cycle,"A folder could be moved into its own child");
        const auto lifted=library.unwrap_playlist_folder(rock);
        expect(!fs::exists(library.lists/rock) && library.playlist(moved_playlist_path(a,lifted)).tracks==lists[0].tracks,
               "Unwrapping a folder changed its nested playlists");
        DeleteRequest request;
        request.folder=branch;
        const auto plan=plan_delete(library,request);
        expect(plan.lists_to_delete.size()==2 && plan.shared==1,"Folder deletion did not use the same batch plan");
        const auto result=execute_delete(library,plan,DeleteMusic::keep);
        expect(result.issues.empty() && !fs::exists(library.lists/branch) && library.tracks().size()==3,
               "Folder-and-playlists deletion removed audio or left the empty tree");
        Settings settings; settings.library_root=library.root; settings.playlists_collapsed=true;
        settings.collapsed_playlist_folders={"k-pop","k-pop/let"};
        const auto config=library.root/L"settings.json";
        save_settings(config,settings);
        const auto saved=load_settings(config,library.root);
        expect(saved.playlists_collapsed && saved.collapsed_playlist_folders==settings.collapsed_playlist_folders,
               "Playlist fold state did not survive loading settings");
        std::cout<<"Nested folder creation, batch move, rename, cycle guard, unwrap, folder deletion and settings passed\n";
    }
    {
        Library library(root/L"Many playlists");
        std::vector<fs::path> media;
        media.reserve(500);
        for (unsigned i=0;i<500;++i) {
            const auto name=std::to_string(i);
            auto path=fs::u8path(name+".mp3");
            write_atomic(library.music/path,"Synthetic payload "+name);
            write_atomic(library.music/fs::u8path(name+".mp3.ipod.json"),"{\"tags\":{\"title\":\"Track "+name+"\"}}");
            media.push_back(std::move(path));
        }
        DeleteRequest request;
        for (unsigned i=0;i<10;++i) {
            auto list=library.new_playlist("Batch "+std::to_string(i+1));
            list.tracks.assign(media.begin()+50*i,media.begin()+50*(i+1));
            list.tracks.push_back(media.front());
            library.save_playlist(list);
            request.playlists.push_back(list.relative);
        }
        auto outside=library.new_playlist("Outside");
        outside.tracks.assign(media.begin(),media.begin()+80);
        library.save_playlist(outside);
        const auto start=std::chrono::steady_clock::now();
        const auto plan=plan_delete(library,request);
        expect(plan.lists_to_delete.size()==10 && plan.present==500 && plan.shared==80 &&
               plan.other_playlists==1,"Large batch failed to deduplicate tracks or counted sharing inside the batch");
        const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start);
        std::cout<<"One read-only plan for 10 playlists, 500 unique tracks and 80 shared tracks in "<<ms.count()<<" ms\n";
    }
    for (std::size_t i=0;i<originals.size();++i)
        expect(sha256(originals[i])==hashes[i],"An original imported music file changed");
}

template<class T> struct Release { void operator()(T* object) const { object->Release(); } };
template<class T> using Com = std::unique_ptr<T, Release<T>>;

void stage_aac(const fs::path& file, bool tone = false) {
    // Build AAC-LC with the existing Windows encoder. The hardware fixture has three notes.
    // This utility is linked only into the test executable.
    expect(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET)), "Start test AAC encoder");
    struct Shutdown { ~Shutdown() { MFShutdown(); } } shutdown;
    IMFSinkWriter* sink = nullptr;
    expect(SUCCEEDED(MFCreateSinkWriterFromURL(file.c_str(), nullptr, nullptr, &sink)), "Create test AAC sink");
    const Com<IMFSinkWriter> sink_owner(sink);
    IMFMediaType* raw_in = nullptr;
    IMFMediaType* raw_out = nullptr;
    expect(SUCCEEDED(MFCreateMediaType(&raw_in)), "Create test PCM type");
    const Com<IMFMediaType> in(raw_in);
    expect(SUCCEEDED(MFCreateMediaType(&raw_out)), "Create test AAC type");
    const Com<IMFMediaType> out(raw_out);
    for (auto* type : {in.get(),out.get()}) {
        expect(SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio)), "Set fixture major type");
        expect(SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2)), "Set fixture channels");
        expect(SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,44100)), "Set fixture rate");
        expect(SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16)), "Set fixture sample size");
    }
    expect(SUCCEEDED(in->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_PCM)), "Set fixture PCM codec");
    expect(SUCCEEDED(in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,4)), "Set fixture PCM frame size");
    expect(SUCCEEDED(in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,44100*4)), "Set fixture PCM bytes per second");
    expect(SUCCEEDED(out->SetGUID(MF_MT_SUBTYPE,MFAudioFormat_AAC)), "Set fixture AAC codec");
    expect(SUCCEEDED(out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,16000)), "Set fixture AAC bitrate");
    expect(SUCCEEDED(out->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION,0x29)), "Set fixture AAC-LC profile");
    DWORD stream=0;
    expect(SUCCEEDED(sink->AddStream(out.get(),&stream)), "Add fixture AAC stream");
    expect(SUCCEEDED(sink->SetInputMediaType(stream,in.get(),nullptr)), "Connect fixture AAC encoder");
    expect(SUCCEEDED(sink->BeginWriting()), "Begin fixture AAC encoding");
    double phase=0;
    for (unsigned i=0;i<(tone?130u:48u);++i) {
        IMFSample* raw_sample=nullptr;
        IMFMediaBuffer* raw_buffer=nullptr;
        expect(SUCCEEDED(MFCreateSample(&raw_sample)), "Allocate fixture sample");
        const Com<IMFSample> sample(raw_sample);
        expect(SUCCEEDED(MFCreateMemoryBuffer(4096,&raw_buffer)), "Allocate fixture PCM frames");
        const Com<IMFMediaBuffer> buffer(raw_buffer);
        BYTE* data=nullptr;
        expect(SUCCEEDED(buffer->Lock(&data,nullptr,nullptr)), "Fill fixture PCM frames");
        std::fill_n(data,4096,0);
        if (tone) {
            const unsigned frequency=i<44?440:i<87?660:880;
            for (unsigned frame=0; frame<1024; ++frame) {
                const auto sample=std::uint16_t(std::int16_t(7000*std::sin(phase)));
                phase+=6.283185307179586*frequency/44100.0;
                for (unsigned channel=0; channel<2; ++channel) {
                    data[frame*4+channel*2]=std::uint8_t(sample);
                    data[frame*4+channel*2+1]=std::uint8_t(sample>>8);
                }
            }
        }
        buffer->Unlock();
        expect(SUCCEEDED(buffer->SetCurrentLength(4096)), "Set fixture sample size");
        sample->AddBuffer(buffer.get());
        const auto start = 10000000ll*1024*i/44100;
        const auto end = 10000000ll*1024*(i+1)/44100;
        sample->SetSampleTime(start);
        sample->SetSampleDuration(end-start);
        expect(SUCCEEDED(sink->WriteSample(stream,sample.get())), "Write fixture AAC sample");
    }
    expect(SUCCEEDED(sink->Finalize()), "Finalize fixture AAC");
}

std::uint64_t file_identity(const fs::path& file) {
    const auto handle=CreateFileW(file.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                  nullptr,OPEN_EXISTING,0,nullptr);
    expect(handle!=INVALID_HANDLE_VALUE,"Open device fixture attributes");
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok=GetFileInformationByHandle(handle,&info)!=FALSE;
    CloseHandle(handle);
    expect(ok,"Read device fixture file identity");
    return (std::uint64_t(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
}

void measure_incremental(const Library& library, const fs::path& root, Playlist p, Playlist q,
                         const fs::path& added) {
    fs::create_directories(root);
    const auto device=simulated_shuffle(root);
    using Stamp=std::pair<std::uint64_t,fs::file_time_type>;
    const auto audit=[&](const char* name, const std::vector<Playlist>& selection,
                         unsigned expected_music, unsigned expected_delete, bool no_write=false) {
        const auto before=inspect_shuffle(root);
        std::map<fs::path,Stamp> existing;
        for (const auto& entry:fs::recursive_directory_iterator(root)) {
            const auto path=entry.path();
            if (entry.is_regular_file() && (media_extension(path) || lower(path.extension().u8string())==".wav"))
                existing.emplace(path,Stamp{file_identity(path),fs::last_write_time(path)});
        }
        const auto started=std::chrono::steady_clock::now();
        const auto plan=fixture_plan(library,device,selection,"en_US");
        const auto staged=std::chrono::steady_clock::now();
        std::vector<DeviceWrite> writes;
        apply_sync(library,plan,false,&writes);
        const auto finished=std::chrono::steady_clock::now();
        discard_staging(plan);
        unsigned copied=0, deleted=0, music=0, removed_music=0, voices=0;
        std::uint64_t bytes=0, music_bytes=0;
        for (const auto& entry:writes) {
            if (entry.removed) {
                ++deleted;
                if (media_extension(entry.relative)) ++removed_music;
            } else {
                ++copied; bytes+=entry.bytes;
                if (media_extension(entry.relative)) { ++music; music_bytes+=entry.bytes; }
                if (lower(entry.relative.extension().u8string())==".wav") ++voices;
            }
        }
        expect(music==expected_music && removed_music==expected_delete,"Unexpected incremental audio mutation");
        expect(!no_write || writes.empty(),"No-change synchronization wrote to the simulated device");
        for (const auto& [path,stamp]:existing)
            if (fs::exists(path)) expect(Stamp{file_identity(path),fs::last_write_time(path)}==stamp,
                                          "A surviving audio or voice file was replaced");
        const auto after=inspect_shuffle(root);
        for (const auto& t:before.tracks) {
            const auto found=std::find_if(after.tracks.begin(),after.tracks.end(),[&](const auto& v){return v.relative==t.relative;});
            if (found!=after.tracks.end()) expect(found->id==t.id,"A retained track ID changed");
        }
        const auto ms=[](auto time){return std::chrono::duration_cast<std::chrono::milliseconds>(time).count();};
        std::cout<<"INCREMENTAL "<<name<<" files="<<copied<<" bytes="<<bytes<<" deleted="<<deleted
                 <<" music="<<music<<" music_bytes="<<music_bytes<<" music_deleted="<<removed_music
                 <<" voices="<<voices<<" plan_ms="<<ms(staged-started)<<" apply_ms="<<ms(finished-staged)<<'\n';
    };
    audit("baseline",{p,q},2,0);
    p.tracks.push_back(added);
    audit("add-one",{p,q},1,0);
    q.tracks.push_back(added);
    audit("share",{p,q},0,0);
    std::rotate(p.tracks.begin(),p.tracks.end()-1,p.tracks.end());
    audit("reorder",{p,q},0,0);
    p.tracks.erase(p.tracks.begin());
    q.tracks.pop_back();
    audit("delete-one",{p,q},0,1);
    audit("repeat",{p,q},0,0,true);
    const auto before=inspect_shuffle(root);
    const auto append=fixture_append(library,device,{added},"en_US");
    std::vector<DeviceWrite> writes;
    const auto recovery=apply_sync(library,append,false,&writes);
    expect(append.adds==1 && append.removes==0 && std::none_of(writes.begin(),writes.end(),
           [](const auto& w){return w.removed;}),"Direct add removed existing data");
    const auto after=inspect_shuffle(root);
    for (std::size_t i=1;i<before.lists.size();++i)
        expect(before.lists[i].tracks==after.lists[i].tracks,"Direct add modified a regular playlist");
    expect(recovery.empty() && recoverable_backups(library,device).empty(),"A successful append kept transaction originals");
    discard_staging(append);
}

// Companion sections by kind, in file order.
std::vector<std::pair<unsigned,View>> db_sections(const Bytes& db) {
    std::vector<std::pair<unsigned,View>> result;
    const View v(db);
    for (std::size_t off=v.u32(4); off<v.size; off+=v.u32(off+8)) result.emplace_back(v.u32(off+12),v.slice(off,v.u32(off+8)));
    return result;
}

// The records of an mhlt, mhla or mhlp section.
std::vector<View> db_items(View section) {
    std::vector<View> result;
    std::size_t pos=96+section.u32(100);
    for (unsigned i=0;i<section.u32(104);++i) { result.push_back(section.slice(pos,section.u32(pos+8))); pos+=section.u32(pos+8); }
    return result;
}

Bytes test_record(std::string_view tag, unsigned header, unsigned size = 0) {
    Bytes r(std::max(header,size),0);
    set_tag(r,0,tag); set_le(r,4,header); set_le(r,8,r.size());
    return r;
}

void add_text(Bytes& owner, unsigned type, const std::string& text) {
    const auto w=wide(text);
    auto m=test_record("mhod",24,40+unsigned(w.size())*2);
    set_le(m,12,type); set_le(m,24,1); set_le(m,28,w.size()*2); set_le(m,32,1);
    for (std::size_t i=0;i<w.size();++i) set_le(m,40+2*i,w[i],2);
    owner.insert(owner.end(),m.begin(),m.end());
    set_le(owner,12,View(owner).u32(12)+1);
}

// Turns a database written by this program into the layout iTunes writes on the shuffle:
// album list, view settings in every playlist, a smart list and a Genius identifier.
Bytes apple_shape(const Bytes& ours) {
    std::map<unsigned,View> sections;
    for (const auto& [kind,s]:db_sections(ours)) sections.emplace(kind,s);
    const auto mhsd=[](unsigned kind, std::string_view tag, unsigned count, const Bytes& body) {
        auto s=test_record("mhsd",96);
        set_le(s,12,kind);
        auto list=test_record(tag,92);
        set_le(list,8,count);
        s.insert(s.end(),list.begin(),list.end());
        s.insert(s.end(),body.begin(),body.end());
        set_le(s,8,s.size());
        return s;
    };
    std::map<std::pair<std::string,std::string>,unsigned> albums;
    Bytes tracks, album_list;
    for (const auto& t:db_items(sections.at(1))) {
        std::string album, artist;
        for (std::size_t pos=t.u32(4),n=0;n<t.u32(12);++n,pos+=t.u32(pos+8)) {
            const auto child=t.slice(pos,t.u32(pos+8));
            const auto text=utf16le(child.slice(40,child.u32(28)));
            if (child.u32(12)==3) album=text;
            if (child.u32(12)==4) artist=text;
        }
        const auto [it,added]=albums.emplace(std::make_pair(album,artist),500+unsigned(albums.size()));
        if (added) {
            auto a=test_record("mhia",88);
            set_le(a,16,it->second); set_le(a,20,0x1000+it->second,8); set_le(a,28,2,2);
            add_text(a,200,album); add_text(a,201,artist); add_text(a,202,artist);
            set_le(a,8,a.size());
            album_list.insert(album_list.end(),a.begin(),a.end());
        }
        Bytes copy(t.data,t.data+t.size);
        set_le(copy,288,it->second);
        tracks.insert(tracks.end(),copy.begin(),copy.end());
    }
    Bytes lists;
    for (const auto& p:db_items(sections.at(2))) {
        std::size_t start=p.u32(4);
        for (unsigned n=0;n<p.u32(12);++n) start+=p.u32(start+8);
        Bytes copy(p.data,p.data+start);
        for (const auto& [type,size]:{std::pair<unsigned,unsigned>{100,648},{102,356}}) {
            auto settings=test_record("mhod",24,size);
            set_le(settings,12,type);
            std::fill(settings.begin()+24,settings.end(),std::uint8_t(type));
            copy.insert(copy.end(),settings.begin(),settings.end());
            set_le(copy,12,View(copy).u32(12)+1);
        }
        copy.insert(copy.end(),p.data+start,p.data+p.size);
        set_le(copy,8,copy.size());
        lists.insert(lists.end(),copy.begin(),copy.end());
    }
    auto smart=test_record("mhyp",184);
    set_le(smart,28,0x5a5a5a5a12345678ull,8);
    add_text(smart,1,"Smart rules");
    for (const auto& [type,size]:{std::pair<unsigned,unsigned>{50,96},{51,408}}) {
        auto rule=test_record("mhod",24,size);
        set_le(rule,12,type);
        std::fill(rule.begin()+24,rule.end(),std::uint8_t(type));
        smart.insert(smart.end(),rule.begin(),rule.end());
        set_le(smart,12,View(smart).u32(12)+1);
    }
    set_le(smart,8,smart.size());
    auto genius=test_record("mhsd",96);
    set_le(genius,12,9);
    const std::string cuid="3baa477fa029cfbe9803a4c91e622ba1";
    genius.insert(genius.end(),cuid.begin(),cuid.end());
    set_le(genius,8,genius.size());
    Bytes out(ours.begin(),ours.begin()+244);
    const unsigned list_count=sections.at(2).u32(104);
    for (const auto& s:{mhsd(4,"mhla",unsigned(albums.size()),album_list),mhsd(1,"mhlt",sections.at(1).u32(104),tracks),
                        mhsd(3,"mhlp",list_count,lists),mhsd(2,"mhlp",list_count,lists),mhsd(5,"mhlp",1,smart),genius})
        out.insert(out.end(),s.begin(),s.end());
    set_le(out,20,6);
    set_le(out,8,out.size());
    return out;
}

void capacity_checks(const fs::path& root) {
    expect(!fs::exists(root),"Choose a new root for the capacity fixture");
    const auto volume=root/L"Shuffle";
    fs::create_directories(volume);
    const auto device=simulated_shuffle(volume);
    auto geometry=device;
    geometry.capacity=2016387072;
    geometry.free=12288;
    geometry.cluster=4096;
    geometry.fat32=false;
    const std::vector<Change> changes{
        {L"Replace A",{}, "old", "new", 12288,8192},
        {L"Remove",{}, "old", "", 20480,0},
        {L"Replace B",{}, "old", "new", 20480,16384},
        {L"Add",{}, "", "new", 0,4095}};
    const auto capacity=sync_capacity(geometry,changes);
    expect(capacity.fits() && capacity.peak_needed==12288 && capacity.allocated==28672 &&
        capacity.reclaimed==53248 && capacity.final_used==capacity.used-24576 &&
        capacity.added==4095 && capacity.removed==20480 &&
        capacity.replaced_in==24576 && capacity.replaced_out==32768,
        "Capacity did not account for ordered replacements, deferred removals and cluster rounding");
    expect(!capacity.low_space,"A sync with room for its temporary copies did not write first");
    --geometry.free;
    // One byte short for write-first: the low-space order deletes the removal and the old
    // copies of the shrinking replacements first and needs no extra space.
    const auto short_peak=sync_capacity(geometry,changes);
    expect(short_peak.fits() && short_peak.low_space && short_peak.peak_needed==0 &&
           short_peak.write_first_peak==12288 && short_peak.final_used==short_peak.used-24576,
           "A sync whose final contents fit was not measured in the low-space order");
    // Databases are always replaced beside their old copy, so a shortage for them remains.
    const auto database=sync_capacity(geometry,{{L"iPod_Control/iTunes/iTunesDB",{}, "old", "new", 12288,12288}});
    expect(!database.fits() && !database.low_space && database.final_used<database.total,
           "Final free space hid a staging shortage");
    const auto short_final=sync_capacity(geometry,{{L"Large",{}, "", "new", 0,12288}});
    expect(!short_final.fits() && short_final.final_used>short_final.total,"A full volume accepted extra contents");
    geometry.fat32=true;
    geometry.free=20480;
    const auto fat=sync_capacity(geometry,changes);
    expect(fat.fits() && fat.directory_reserve==8192 && fat.peak_needed==20480 &&
        fat.final_used==fat.used-24576,"FAT directory reserve did not stay separate from file allocation");
    expect(sync_capacity(geometry,{}).peak_needed==0 &&
        sync_capacity(geometry,{changes[1]}).peak_needed==0,"No-op or removal-only capacity requires temporary space");
    std::cout<<"Ordered temporary and final allocation gates passed\n";

    // A synthetic iTunes import and its smaller, already present AAC device copy.
    const std::uint64_t persistent_id=0x315f93244ca98a2bull;
    const Tags tags{"Capacity fixture","Test performer","Test album",1,1};
    const auto source=root/L"Input.mp3";
    stage_mp3(source,116,true);
    Library library(root/L"Library root");
    SourceLibrary imported;
    imported.tracks.push_back({"one",hex_id(persistent_id),source,tags,false});
    expect(library.import_itunes(imported,{},true).added==1,"Could not import capacity fixture");
    const auto song=library.tracks().front().relative;
    auto first=library.new_playlist("First");
    auto second=library.new_playlist("Second");
    first.tracks={song,song};
    second.tracks={song};
    library.save_playlist(first);
    library.save_playlist(second);
    DeviceTrack copy;
    copy.id=persistent_id;
    copy.relative=L"iPod_Control/Music/F00/Fixture.m4a";
    copy.tags=tags;
    const auto track_file=volume/copy.relative;
    fs::create_directories(track_file.parent_path());
    stage_aac(track_file,true);
    copy.media=inspect_media(track_file);
    copy.bytes=std::uint32_t(fs::file_size(track_file));
    Shuffle device_contents;
    device_contents.tracks={copy};
    device_contents.lists={{0,"All Songs",{copy.id},true},{100,"First",{copy.id,copy.id},false},{200,"Second",{copy.id},false}};
    const auto playback_db=volume/L"iPod_Control/iTunes/iTunesSD";
    const auto companion=volume/L"iPod_Control/iTunes/iTunesDB";
    write_atomic(playback_db,make_sd(device_contents));
    auto db=apple_shape(make_itunes_db(device_contents,12345));
    for (const auto& [kind,table]:db_sections(db)) if (kind==1)
        for (const auto& item:db_items(table)) set_le(db,std::size_t(item.data-db.data())+32,4000000000u);
    write_atomic(companion,db);
    const auto original_hash=sha256(track_file);
    const auto original_id=file_identity(track_file);
    const std::atomic_bool cancelled{false};
    const Conversion itunes_setting{true,copy.media.bitrate};
    expect(fixture_estimate(library,device,{first,second},"",true,itunes_setting,cancelled).has_value(),
           "Uncached VoiceOver prevented a metadata estimate");

    Bytes wav(48);
    set_tag(wav,0,"RIFF"); set_le(wav,4,40); set_tag(wav,8,"WAVE"); set_tag(wav,12,"fmt ");
    set_le(wav,16,16); set_le(wav,20,1,2); set_le(wav,22,1,2); set_le(wav,24,22050);
    set_le(wav,28,44100); set_le(wav,32,2,2); set_le(wav,34,16,2);
    set_tag(wav,36,"data"); set_le(wav,40,4);
    for (const auto id:{copy.id,std::uint64_t(100),std::uint64_t(200)})
        write_atomic(volume/fs::u8path(voice_path(id,id!=copy.id)),wav);

    // Without conversion the device must hold the original file, so the smaller copy is replaced.
    const auto originals=fixture_estimate(library,device,{first,second},"",false,{},cancelled);
    auto original_plan=fixture_plan(library,device,{first,second},"",false);
    // A simulated shuffle shares the host volume, whose free space moves; compare the changes.
    expect(originals && original_plan.updates==1 && original_plan.removes==0 && original_plan.converted==0 &&
           original_plan.capacity.added==fs::file_size(source) && originals->added==original_plan.capacity.added &&
           originals->reclaimed>=copy.bytes,
           "Conversion off reused a lower bit rate iTunes copy");
    discard_staging(original_plan);
    // A conversion target the iTunes copy does not match encodes a new copy, which replaces the
    // iTunes copy in place so a full shuffle can change bit rate.
    auto other_rate=fixture_plan(library,device,{first,second},"",false,{true,192});
    const auto in_place=std::find_if(other_rate.changes.begin(),other_rate.changes.end(),[&](const Change& c) {
        return c.relative==copy.relative && !c.before.empty() && !c.after.empty();
    });
    expect(other_rate.adds==0 && other_rate.removes==0 && other_rate.updates==1 && other_rate.converted==1 &&
           other_rate.conversions.size()==1 && other_rate.conversions.front().kbps==192 &&
           in_place!=other_rate.changes.end() && other_rate.capacity.added==0 && other_rate.capacity.removed==0,
           "A copy at another bit rate was reused, or its replacement was not written in place");
    discard_staging(other_rate);
    // Before any copy is recorded, a source with the same iTunes ID but a newer file time is a
    // later revision of the song.
    const auto music=library.music_file(song);
    const auto stamp=fs::last_write_time(music);
    fs::last_write_time(music,fs::file_time_type::clock::now()+std::chrono::hours(24*365*10));
    auto updated=fixture_plan(library,device,{first,second},"",false,itunes_setting);
    expect(updated.updates==1 && updated.removes==0 && updated.converted==1,
        "A source revision was mistaken for the existing converted copy");
    discard_staging(updated);
    fs::last_write_time(music,stamp);

    const auto read_only=fixture_estimate(library,device,{first,second},"",true,itunes_setting,cancelled);
    expect(read_only && fs::is_empty(library.voices),"Passive capacity updated the local speech cache");
    auto plan=fixture_plan(library,device,{first,second},"",true,itunes_setting);
    expect(plan.adds==0 && plan.removes==0 && plan.capacity.fits() && plan.converted==0 &&
           
           read_only->allocated==plan.capacity.allocated && read_only->reclaimed==plan.capacity.reclaimed &&
           read_only->peak_needed==plan.capacity.peak_needed,"Read-only capacity and prepared plan diverged");
    auto blocked=plan;
    blocked.changes.push_back({L"iPod_Control/Music/F00/Too large.mp3",source,"","staged",
                               0,refresh_device(device).free+device.cluster});
    bool capacity_rejected=false;
    try { apply_sync(library,blocked,false); }
    catch (const std::runtime_error& error) {
        capacity_rejected=std::string_view(error.what()).find("space short by")!=std::string_view::npos;
    }
    expect(capacity_rejected && !fs::exists(volume/blocked.changes.back().relative),
           "The apply entry point did not block an over-capacity plan before writing");
    std::vector<DeviceWrite> writes;
    apply_sync(library,plan,false,&writes);
    discard_staging(plan);
    expect(std::none_of(writes.begin(),writes.end(),[](const DeviceWrite& w) {
        return media_extension(w.relative) || w.relative.extension()==L".wav";
    }),"The matching AAC or VoiceOver was written again");
    expect(sha256(track_file)==original_hash && file_identity(track_file)==original_id,
           "Reusing an iTunes copy rewrote the device audio");
    const auto result=inspect_shuffle(volume);
    expect(result.tracks.size()==1 && result.tracks.front().id==copy.id && result.lists.size()==3 &&
           result.lists[1].tracks==std::vector<std::uint64_t>{copy.id,copy.id} &&
           result.lists[2].tracks==std::vector<std::uint64_t>{copy.id},
           "The selected playlists lost a stable device track ID or repeated reference");
    auto repeated=fixture_plan(library,device,{first,second},"",true,itunes_setting);
    expect(repeated.changes.empty() && repeated.capacity.peak_needed==0 && apply_sync(library,repeated,false).empty(),
           "An unchanged repeat allocated space or wrote to the fixture");
    discard_staging(repeated);
    auto append=fixture_append(library,device,{song},"",true,itunes_setting);
    expect(append.changes.empty() && append.capacity.peak_needed==0 && append.issues.empty(),
           "Append charged an existing iTunes copy");
    auto append_other=fixture_append(library,device,{song},"",true);
    expect(append_other.changes.empty() && append_other.issues.size()==1,
           "Append duplicated a song that is on the shuffle at another setting");

    // The device copy is now recorded, so its source content, not its file time, decides reuse:
    // different content with the old file time is not the recorded song.
    expect(fs::is_regular_file(library.cache/L"DeviceSync"/fs::u8path(device.identity)/L"bindings.json"),
           "The reused iTunes copy was not recorded");
    auto changed=read_bytes(music);
    changed[100]^=0x55;  // MP3 main data that the silent frames do not use
    write_atomic(music,changed);
    fs::last_write_time(music,stamp);
    auto edited=fixture_plan(library,device,{first,second},"",false,itunes_setting);
    expect(edited.updates==1 && edited.removes==0 && edited.converted==1,
           "Changed source content was mistaken for the recorded converted copy");
    discard_staging(edited);
    std::cout<<"Conversion-aware iTunes AAC reuse, VoiceOver reuse, duplicate references, append, "
               "newer and changed sources passed\n";
}

// Stereo 16-bit 44.1 kHz noise, which an AAC encoder cannot compress below its target rate.
void stage_noise_wav(const fs::path& file, unsigned seconds) {
    const std::uint32_t frames=44100u*seconds, data=frames*4;
    Bytes wav(44+std::size_t(data));
    set_tag(wav,0,"RIFF"); set_le(wav,4,36+data); set_tag(wav,8,"WAVE"); set_tag(wav,12,"fmt ");
    set_le(wav,16,16); set_le(wav,20,1,2); set_le(wav,22,2,2); set_le(wav,24,44100);
    set_le(wav,28,44100*4); set_le(wav,32,4,2); set_le(wav,34,16,2);
    set_tag(wav,36,"data"); set_le(wav,40,data);
    std::uint32_t state=12345;
    for (std::size_t i=44;i+1<wav.size();i+=2) {
        state=state*1664525u+1013904223u;
        const auto sample=std::int16_t(int(state>>16)%16000-8000);
        wav[i]=std::uint8_t(sample&0xff);
        wav[i+1]=std::uint8_t((std::uint16_t(sample)>>8)&0xff);
    }
    write_atomic(file,wav);
}

// Sync conversion: estimates, encoding, the cache, reuse at the chosen setting, replanning after a
// setting change, cancellation and the apply-time check of the generated files.
void conversion_checks(const fs::path& root) {
    expect(!fs::exists(root),"Choose a new root for the conversion fixture");
    const auto volume=root/L"Shuffle";
    fs::create_directories(volume);
    const auto device=simulated_shuffle(volume);
    const auto inputs=root/L"Input";
    fs::create_directories(inputs);
    // A 320 kbps MP3, a 192 kbps AAC of noise made with the sync encoder, and a 128 kbps MP3.
    stage_mp3(inputs/L"High.mp3",900,true);
    stage_noise_wav(root/L"Noise.wav",20);
    encode_aac(root/L"Noise.wav",inputs/L"Noise.m4a",192);
    stage_mp3(inputs/L"Low.mp3",400);
    const std::vector<fs::path> sources{inputs/L"High.mp3",inputs/L"Noise.m4a",inputs/L"Low.mp3"};
    std::vector<std::string> originals;
    for (const auto& file:sources) originals.push_back(sha256(file));
    Library library(root/L"Library");
    expect(library.import_files(sources).added==3,"Could not import the conversion fixture");
    std::map<std::string,fs::path> songs;
    for (const auto& t:library.tracks()) songs[t.tags.title]=t.relative;
    const auto high=songs.at("High"), noise=songs.at("Noise"), low=songs.at("Low");
    const auto high_media=inspect_media(library.music_file(high)), noise_media=inspect_media(library.music_file(noise));
    expect(high_media.bitrate==320 && noise_media.kind==2 && noise_media.bitrate==192 &&
           inspect_media(library.music_file(low)).bitrate==128,"Unexpected fixture bit rates");
    auto list=library.new_playlist("Mixed");
    list.tracks={high,noise,low};
    library.save_playlist(list);
    std::vector<std::string> library_hashes;
    for (const auto& song:{high,noise,low}) library_hashes.push_back(sha256(library.music_file(song)));
    const auto source_of=[&](const SyncPlan& plan, const fs::path& song) {
        for (const auto& c:plan.changes) if (c.source==library.music_file(song)) return true;
        return false;
    };

    const std::atomic_bool idle{false};
    const Conversion at128{true,128};
    std::atomic_bool stop{false};
    std::size_t reports=0;
    SyncProgress feedback;
    feedback.cancelled=&stop;
    feedback.converting=[&](std::size_t done,std::size_t total,double fraction) {
        expect(total==2 && done<=total && fraction>=0 && fraction<=1,"Conversion progress is out of range");
        ++reports;
    };

    // Cancelled while encoding: nothing is staged, no partial file remains, the device is untouched.
    const auto converted=library.cache/L"Converted";
    {
        SyncProgress cancelling;
        cancelling.cancelled=&stop;
        cancelling.converting=[&](std::size_t,std::size_t,double fraction) { if (fraction>0) stop=true; };
        bool thrown=false;
        try { fixture_plan(library,device,{list},"",false,at128,&cancelling); }
        catch (const Cancelled&) { thrown=true; }
        stop=false;
        bool partial=false, staged=false;
        if (fs::exists(converted))
            for (const auto& entry:fs::directory_iterator(converted))
                partial|=entry.path().extension()!=L".m4a";
        for (const auto& entry:fs::directory_iterator(library.cache))
            staged|=entry.path().filename().u8string().rfind("stage-",0)==0;
        expect(thrown && !partial && !staged && !fs::exists(volume/L"iPod_Control/iTunes/iTunesSD"),
               "A cancelled conversion left files behind or wrote to the device");
        // An encode that finished before the cancellation stays as a usable cache entry.
        if (fs::exists(converted)) fs::remove_all(converted);
    }

    // The estimate charges the expected AAC size; the plan charges the real files.
    const auto estimate=fixture_estimate(library,device,{list},"",false,at128,idle);
    auto plan=fixture_plan(library,device,{list},"",false,at128,&feedback);
    expect(estimate && plan.adds==3 && plan.converted==2 && plan.conversions.size()==2 && reports>=3,
           "The 128 kbps plan did not convert exactly the two higher bit rate songs");
    expect(!source_of(plan,high) && !source_of(plan,noise) && source_of(plan,low),
           "The plan converted a song at the target or kept a higher bit rate original");
    for (const auto& made:plan.conversions) {
        const auto media=inspect_media(made.cache);
        const auto expected=made.source_hash==library_hashes[0]?high_media:noise_media;
        expect(media.kind==2 && media.bitrate==128 && media.rate==44100 &&
               media.milliseconds+100>=expected.milliseconds && media.milliseconds<=expected.milliseconds+100 &&
               lower(made.relative.extension().u8string())==".m4a" && made.bytes==fs::file_size(made.cache),
               "A converted copy is not 128 kbps stereo AAC of the same length: "+std::to_string(media.bitrate)+" kbps, "+
               std::to_string(media.milliseconds)+" of "+std::to_string(expected.milliseconds)+" ms");
        if (made.source_hash==library_hashes[1]) {
            // Noise fills the encoder's budget, as music does.
            const auto predicted=estimated_aac_bytes(noise_media,128);
            expect(predicted==(std::uint64_t(noise_media.milliseconds)*128+7)/8 && predicted>0,
                   "The AAC size estimate does not match the encoder: "+std::to_string(predicted)+" predicted, "+
                   std::to_string(made.bytes)+" encoded");
        }
    }
    expect(estimate->added>0,"Missing estimate for new AAC files");
    const auto exact=fixture_estimate(library,device,{list},"",false,at128,idle);
    expect(exact && exact->added>=plan.conversions[0].bytes+plan.conversions[1].bytes+fs::file_size(library.music_file(low)),
           "The estimate did not use the cached AAC sizes");

    // A second plan reuses the cached copies without encoding.
    std::vector<fs::file_time_type> cache_times;
    for (const auto& made:plan.conversions) cache_times.push_back(fs::last_write_time(made.cache));
    reports=0;
    auto again=fixture_plan(library,device,{list},"",false,at128,&feedback);
    expect(reports==0 && again.capacity.added==plan.capacity.added && again.converted==0,"The cached AAC copies were encoded again");
    for (std::size_t i=0;i<plan.conversions.size();++i)
        expect(fs::last_write_time(plan.conversions[i].cache)==cache_times[i],"A cached AAC copy was rewritten");
    discard_staging(again);

    // A generated file is checked against its plan before anything is written.
    {
        auto tampered=fixture_plan(library,device,{list},"",false,at128);
        const auto file=tampered.conversions.front().cache;
        auto extended=read_bytes(file);
        extended.push_back(0);
        write_atomic(file,extended);
        bool rejected=false;
        try { apply_sync(library,tampered,false); }
        catch (const std::runtime_error& error) { rejected=std::string_view(error.what()).find("source changed")!=std::string_view::npos; }
        discard_staging(tampered);
        expect(rejected && !fs::exists(volume/L"iPod_Control/iTunes/iTunesSD"),"A changed AAC file reached the device");
        extended.pop_back();
        write_atomic(file,extended);
    }

    discard_staging(plan);
    plan=fixture_plan(library,device,{list},"",false,at128);
    apply_sync(library,plan,false);
    discard_staging(plan);
    for (const auto& made:plan.conversions)
        expect(sha256(volume/made.relative)==sha256(made.cache) && fs::exists(made.cache),
               "A converted copy differed from its reusable host cache");
    expect(fs::is_regular_file(library.cache/L"DeviceSync"/fs::u8path(device.identity)/L"bindings.json"),
           "The converted copies were not recorded");

    // The same setting reuses the recorded copies; nothing changes.
    auto repeat=fixture_plan(library,device,{list},"",false,at128);
    expect(repeat.changes.empty() && repeat.converted==0,
           "A repeat sync at the same setting changed the device");
    discard_staging(repeat);
    auto append=fixture_append(library,device,{high,noise},"",false,at128);
    expect(append.changes.empty() && append.issues.empty(),"Append added songs already converted on the device");

    // 192: the MP3 is encoded again and the 192 kbps AAC original replaces its 128 kbps copy,
    // both in place: nothing is added beside the old files or removed after them.
    auto at192=fixture_plan(library,device,{list},"",false,{true,192});
    expect(at192.adds==0 && at192.removes==0 && at192.updates==2 && at192.converted==1 && at192.conversions.size()==1 &&
           inspect_media(at192.conversions.front().cache).bitrate==192 && source_of(at192,noise) &&
           at192.capacity.added==0 && at192.capacity.removed==0 &&
           at192.conversions.front().relative==plan.conversions[plan.conversions.front().source_hash==library_hashes[0]?0:1].relative,
           "Changing the target did not replace the copies in place");
    apply_sync(library,at192,false);
    discard_staging(at192);
    {
        // The playback database describes the new file at the old path.
        const auto& replaced=at192.conversions.front();
        const auto shuffle=inspect_shuffle(volume);
        const auto record=std::find_if(shuffle.tracks.begin(),shuffle.tracks.end(),[&](const DeviceTrack& t) {
            return path_key(t.relative)==path_key(replaced.relative);
        });
        expect(shuffle.tracks.size()==3 && record!=shuffle.tracks.end() && record->media.kind==2 &&
               record->media.bitrate==192 && record->bytes==fs::file_size(volume/replaced.relative) &&
               sha256(volume/replaced.relative)==sha256(replaced.cache),"The databases do not describe the replaced copy");
    }
    // 256: Windows encodes at most 192 kbps, so the 192 kbps copy it made is the 256 setting's copy.
    auto at256=fixture_plan(library,device,{list},"",false,{true,256});
    expect(at256.changes.empty() && at256.converted==0,
           "256 kbps did not keep the 192 kbps copy and the lower bit rate originals");
    discard_staging(at256);
    // Off: the original MP3 goes back on the device.
    auto off=fixture_plan(library,device,{list},"",false,{false,192});
    expect(off.updates==1 && off.removes==0 && off.converted==0 && off.conversions.empty() && source_of(off,high) &&
           off.capacity.added==fs::file_size(library.music_file(high)),"Turning conversion off kept an AAC copy");
    discard_staging(off);

    for (std::size_t i=0;i<sources.size();++i)
        expect(sha256(sources[i])==originals[i],"Conversion changed an original file");
    for (std::size_t i=0;i<library_hashes.size();++i)
        expect(sha256(library.music_file(i==0?high:i==1?noise:low))==library_hashes[i],"Conversion changed a library file");
    std::cout<<"Sync conversion: estimate, encode, cache, cancel, apply check, reuse and setting changes passed\n";
}

// The layout of an AAC file, read from its boxes without the program's writer: what the owner's
// shuffle firmware is known to play is 44.1 kHz in every rate field and iTunes' half-second chunks.
struct AacLayout {
    std::uint32_t timescale = 0, entry_rate = 0, frequency_index = 0, frames = 0, chunks = 0, largest_chunk = 0;
    bool tiled = false;  // chunk after chunk, the frames fill the media data exactly
};

AacLayout aac_layout(const fs::path& file) {
    const auto data = read_bytes(file);
    const auto be = [&](std::size_t at) {
        expect(at + 4 <= data.size(), "An AAC box runs past the end of the file");
        return std::uint32_t(data[at]) << 24 | std::uint32_t(data[at + 1]) << 16 | std::uint32_t(data[at + 2]) << 8 | data[at + 3];
    };
    std::map<std::string, std::pair<std::size_t, std::size_t>> boxes;  // path: offset, size
    std::function<void(std::size_t, std::size_t, const std::string&)> walk = [&](std::size_t begin, std::size_t end,
                                                                                 const std::string& parent) {
        for (auto at = begin; at + 8 <= end;) {
            const std::size_t size = be(at);
            expect(size >= 8 && at + size <= end, "Malformed AAC box");
            const std::string kind(reinterpret_cast<const char*>(&data[at + 4]), 4);
            boxes[parent + kind] = {at, size};
            if (kind == "moov" || kind == "trak" || kind == "mdia" || kind == "minf" || kind == "stbl")
                walk(at + 8, at + size, parent + kind + "/");
            at += size;
        }
    };
    walk(0, data.size(), "");
    const auto box = [&](const char* path) {
        const auto found = boxes.find(path);
        expect(found != boxes.end(), std::string("The AAC file has no ") + path);
        return found->second.first;
    };
    AacLayout layout;
    layout.timescale = be(box("moov/trak/mdia/mdhd") + 20);
    const auto table = std::string("moov/trak/mdia/minf/stbl/");
    const auto entry = box((table + "stsd").c_str()) + 16;
    layout.entry_rate = be(entry + 32) >> 16;
    // esds: ES descriptor (3), decoder configuration (4), decoder specific information (5).
    auto at = entry + 36 + 12;
    const auto descriptor = [&](std::uint8_t tag) {
        expect(at < data.size() && data[at] == tag, "Unexpected AAC descriptor");
        ++at;
        for (int i = 0; i < 4 && at < data.size(); ++i)
            if (!(data[at++] & 0x80)) break;
    };
    descriptor(3); at += 3;
    descriptor(4); at += 13;
    descriptor(5);
    expect(at + 2 <= data.size(), "The AAC configuration is truncated");
    layout.frequency_index = (data[at] & 7) << 1 | data[at + 1] >> 7;
    const auto sizes = box((table + "stsz").c_str()), runs = box((table + "stsc").c_str()), chunks = box((table + "stco").c_str());
    expect(be(sizes + 12) == 0, "Unexpected fixed AAC frame size");
    layout.frames = be(sizes + 16);
    layout.chunks = be(chunks + 12);
    const auto run_count = be(runs + 12);
    const auto mdat = boxes.at("mdat");
    std::uint32_t frame = 0, run = 0;
    std::uint64_t expected = be(chunks + 16);
    layout.tiled = expected >= mdat.first + 8;
    for (std::uint32_t c = 1; c <= layout.chunks; ++c) {
        while (run + 1 < run_count && be(runs + 16 + 12 * (run + 1)) <= c) ++run;
        const auto per = be(runs + 20 + 12 * run);
        layout.largest_chunk = std::max(layout.largest_chunk, per);
        layout.tiled &= be(chunks + 12 + 4 * c) == expected;
        for (std::uint32_t n = 0; n < per && frame < layout.frames; ++n, ++frame) expected += be(sizes + 20 + 4 * frame);
    }
    layout.tiled &= frame == layout.frames && expected == mdat.first + mdat.second;
    return layout;
}

// What the owner's shuffle needs beyond a valid database: converted copies in the layout of the AAC
// files it played, the stop time of every song it keeps, and copies of the first layout replaced.
void shuffle_compatibility_checks(const fs::path& root) {
    expect(!fs::exists(root), "Choose a new root for the shuffle compatibility fixture");
    fs::create_directories(root / L"Input");
    {
        // A 48 kHz source comes out at 44.1 kHz in 21-frame chunks, as iTunes writes AAC.
        const std::uint32_t rate = 48000, frames = rate * 12, bytes = frames * 4;
        Bytes wav(44 + std::size_t(bytes));
        set_tag(wav, 0, "RIFF"); set_le(wav, 4, 36 + bytes); set_tag(wav, 8, "WAVE"); set_tag(wav, 12, "fmt ");
        set_le(wav, 16, 16); set_le(wav, 20, 1, 2); set_le(wav, 22, 2, 2); set_le(wav, 24, rate);
        set_le(wav, 28, rate * 4); set_le(wav, 32, 4, 2); set_le(wav, 34, 16, 2);
        set_tag(wav, 36, "data"); set_le(wav, 40, bytes);
        std::uint32_t state = 99;
        for (std::size_t i = 44; i + 1 < wav.size(); i += 2) {
            state = state * 1664525u + 1013904223u;
            const auto sample = std::int16_t(int(state >> 16) % 16000 - 8000);
            wav[i] = std::uint8_t(sample & 0xff);
            wav[i + 1] = std::uint8_t((std::uint16_t(sample) >> 8) & 0xff);
        }
        write_atomic(root / L"48k.wav", wav);
        const auto output = root / L"48k.m4a";
        encode_aac(root / L"48k.wav", output, 128);
        const auto layout = aac_layout(output);
        const auto media = inspect_media(output);
        expect(layout.timescale == 44100 && layout.entry_rate == 44100 && layout.frequency_index == 4 && media.rate == 44100,
               "A 48 kHz source was not converted to 44.1 kHz in every rate field");
        expect(layout.tiled && layout.largest_chunk == 21 && layout.chunks == (layout.frames + 20) / 21 &&
               layout.frames >= 12 * 44100 / 1024,
               "The AAC copy is not in 21-frame chunks that hold every frame: " + std::to_string(layout.chunks) + " chunks of " +
               std::to_string(layout.frames) + " frames, largest " + std::to_string(layout.largest_chunk));
        expect(media.milliseconds + 100 >= 12000 && media.milliseconds <= 12100, "The 44.1 kHz copy changed the length");
        // iTunes' record of an AAC file without gapless data (R3): 2,112 priming samples, and
        // pregap + samples + postgap equal to the frames x 1,024 the file decodes to. Windows'
        // encoder declares about 486 samples more in mdhd, which the firmware would not play.
        auto timing = media;
        aac_timing(output, timing);
        expect(timing.pregap == 2112 && timing.postgap == 0 &&
               timing.pregap + timing.samples == std::uint64_t(layout.frames) * 1024 &&
               timing.milliseconds == unsigned(timing.samples * 1000 / 44100),
               "The AAC copy's gapless fields do not end at its last frame");
    }
    {
        // A file from iTunes' encoder states its gapless data in an iTunSMPB tag: priming,
        // padding and length, in hexadecimal.
        const auto box = [](const char* kind, const Bytes& body) {
            Bytes b(8);
            const auto size = std::uint32_t(8 + body.size());
            for (int i = 0; i < 4; ++i) { b[i] = std::uint8_t(size >> (24 - 8 * i)); b[4 + i] = std::uint8_t(kind[i]); }
            b.insert(b.end(), body.begin(), body.end());
            return b;
        };
        const auto words = [](std::initializer_list<std::uint32_t> values) {
            Bytes b;
            for (const auto v : values) for (int i = 0; i < 4; ++i) b.push_back(std::uint8_t(v >> (24 - 8 * i)));
            return b;
        };
        const auto join = [](std::initializer_list<Bytes> parts) {
            Bytes b;
            for (const auto& p : parts) b.insert(b.end(), p.begin(), p.end());
            return b;
        };
        const auto text = [](std::uint32_t head, const std::string& s) {
            Bytes b(head, 0);
            b.insert(b.end(), s.begin(), s.end());
            return b;
        };
        const auto mdhd = box("mdhd", words({0, 0, 0, 44100, 102400, 0}));
        const auto stbl = box("stbl", join({box("stts", words({0, 1, 100, 1024})), box("stsz", words({0, 0, 100}))}));
        const auto trak = box("trak", box("mdia", join({mdhd, box("minf", stbl)})));
        const auto tag = box("----", join({box("mean", text(4, "com.apple.iTunes")), box("name", text(4, "iTunSMPB")),
            box("data", text(8, " 00000000 00000840 000001C0 0000000000017E40 00000000 00000000"))}));
        const auto udta = box("udta", box("meta", join({words({0}), box("ilst", tag)})));
        const auto file = root / L"Tagged.m4a";
        write_atomic(file, join({box("ftyp", text(0, "M4A \0\0\0\0")), box("moov", join({trak, udta}))}));
        MediaInfo tagged;
        aac_timing(file, tagged);
        expect(tagged.pregap == 0x840 && tagged.postgap == 0x1C0 && tagged.samples == 0x17E40 &&
               tagged.milliseconds == (0x17E40 + 0x1C0) * 1000 / 44100,
               "The iTunSMPB gapless data was not used");
    }

    const auto volume = root / L"Shuffle";
    fs::create_directories(volume);
    const auto device = simulated_shuffle(volume);
    stage_mp3(root / L"Input/High.mp3", 600, true);
    stage_mp3(root / L"Input/Plain.mp3", 500);
    Library library(root / L"Library");
    expect(library.import_files({root / L"Input/High.mp3", root / L"Input/Plain.mp3"}).added == 2,
           "Could not import the compatibility fixture");
    auto list = library.new_playlist("Both");
    for (const auto& t : library.tracks()) list.tracks.push_back(t.relative);
    library.save_playlist(list);
    const Conversion at128{true, 128};
    auto first = fixture_plan(library, device, {list}, "", false, at128);
    expect(first.adds == 2 && first.converted == 1, "The fixture did not convert exactly the 320 kbps song");
    apply_sync(library, first, false);
    discard_staging(first);
    const auto copy = first.conversions.front();
    expect(aac_layout(volume / copy.relative).largest_chunk == 21, "The device copy is not in 21-frame chunks");
    // iTunes' forms: song files named by four capital letters and a lower-case extension (R1);
    // every record's gapless fields end at the copy's last frame, alike in both databases, with
    // the stop time they imply (R3); a new track record carries iTunes' fields (R6).
    const auto itunes_records = [&](const char* when) {
        const auto sd_bytes = read_bytes(volume / L"iPod_Control/iTunes/iTunesSD");
        const auto db_bytes = read_bytes(volume / L"iPod_Control/iTunes/iTunesDB");
        const View sd_view(sd_bytes), db_view(db_bytes);
        const auto played = read_sd(sd_bytes);
        std::map<std::uint64_t, std::size_t> mhits;
        for (std::size_t i = 0; i + 4 <= db_bytes.size(); ++i)
            if (std::equal(db_bytes.begin() + i, db_bytes.begin() + i + 4, "mhit")) mhits[db_view.u64(i + 112)] = i;
        std::vector<std::size_t> rths;  // in track table order
        for (std::size_t i = 0; i + 4 <= sd_bytes.size(); ++i)
            if (std::equal(sd_bytes.begin() + i, sd_bytes.begin() + i + 4, "rths")) rths.push_back(i);
        const auto library_id = db_view.u64(0x24);
        expect(library_id != 0 && rths.size() == played.tracks.size(), std::string("The databases are incomplete ") + when);
        for (std::size_t n = 0; n < played.tracks.size(); ++n) {
            const auto& t = played.tracks[n];
            const auto name = t.relative.filename().u8string();
            expect(name.size() == 8 && std::all_of(name.begin(), name.begin() + 4, [](char c) { return c >= 'A' && c <= 'Z'; }) &&
                   name.substr(4) == (t.media.kind == 1 ? ".mp3" : ".m4a"),
                   "A song file is not named as iTunes names one: " + name);
            const auto at = mhits.at(t.id);
            const auto r = rths[n];
            expect(sd_view.u32(r + 12) == db_view.u32(at + 40) && sd_view.u32(r + 288) == db_view.u32(at + 0xB8) &&
                   sd_view.u32(r + 296) == db_view.u64(at + 0xBC) && sd_view.u32(r + 292) == db_view.u32(at + 0xC8),
                   std::string("iTunesSD and iTunesDB disagree on a song's timing ") + when);
            expect(db_view.u64(at + 0x124) == library_id && db_view.u32(at + 0x1F4) == db_view.u32(at + 16) + 2 &&
                   db_view.u32(at + 0x68) != 0 && db_view.u32(at + 0x88) == 0x472C4400,
                   std::string("A new track record lacks iTunes' fields ") + when);
            if (t.media.kind != 2) continue;
            const auto frames = aac_layout(volume / t.relative).frames;
            expect(t.media.pregap == 2112 && t.media.pregap + t.media.samples + t.media.postgap == std::uint64_t(frames) * 1024 &&
                   t.media.milliseconds == unsigned((t.media.samples + t.media.postgap) * 1000 / 44100),
                   std::string("The AAC copy's record does not end at its last frame ") + when);
        }
    };
    itunes_records("after the first sync");

    // iTunes records the decoded length of a VBR MP3, which Windows can report at half. A song the
    // device keeps keeps that stop time, in both databases.
    const auto sd = volume / L"iPod_Control/iTunes/iTunesSD", db = volume / L"iPod_Control/iTunes/iTunesDB";
    auto sd_bytes = read_bytes(sd), db_bytes = read_bytes(db);
    const auto find = [](const Bytes& bytes, const char* tag, std::uint32_t at, std::uint32_t value) {
        for (std::size_t i = 0; i + 4 <= bytes.size(); ++i)
            if (std::equal(tag, tag + 4, bytes.begin() + i) && View(bytes).u32(i + at) == value) return i;
        throw std::runtime_error(std::string("No ") + tag + " record for the MP3");
    };
    const auto record = find(sd_bytes, "rths", 20, 1), item = find(db_bytes, "mhit", 24, 0x4d503320);
    const auto exact = View(sd_bytes).u32(record + 12) + 54321;
    set_le(sd_bytes, record + 12, exact);
    set_le(db_bytes, item + 40, exact);
    // iTunes orders All Songs in iTunesSD by stop time, so the fixture is rewritten in that order.
    write_atomic(sd, make_sd(read_sd(sd_bytes)));
    write_atomic(db, db_bytes);
    auto repeat = fixture_plan(library, device, {list}, "", false, at128);
    expect(repeat.changes.empty() && repeat.converted == 0,
           "A repeat sync replaced the length the device records for a kept song");
    discard_staging(repeat);

    // A copy recorded from the first encoder layout is encoded again and replaced in place: same
    // path and ID, nothing added or removed.
    const auto records = library.cache / L"DeviceSync" / fs::u8path(device.identity) / L"bindings.json";
    auto text = read_text(records);
    for (std::size_t at; (at = text.find("windows-aac-lc/2")) != std::string::npos;) text.replace(at, 16, "windows-aac-lc/1");
    write_atomic(records, Bytes(text.begin(), text.end()));
    const auto before = inspect_shuffle(volume);
    auto refresh = fixture_plan(library, device, {list}, "", false, at128);
    expect(refresh.adds == 0 && refresh.removes == 0 && refresh.updates == 1 && refresh.converted == 0 &&
           refresh.conversions.size() == 1 && refresh.conversions.front().relative == copy.relative,
           "A copy from the first encoder layout was kept or not replaced in place");
    apply_sync(library, refresh, false);
    discard_staging(refresh);
    const auto after = inspect_shuffle(volume);
    expect(after.tracks.size() == 2 && after.tracks.size() == before.tracks.size() &&
           std::equal(after.tracks.begin(), after.tracks.end(), before.tracks.begin(),
                      [](const DeviceTrack& a, const DeviceTrack& b) { return a.id == b.id && a.relative == b.relative; }),
           "Replacing the old layout changed a song's ID or path");
    const auto saved = read_text(records);
    expect(saved.find("windows-aac-lc/1") == std::string::npos && saved.find("windows-aac-lc/2") != std::string::npos,
           "The replaced copy was not recorded with the current layout");
    auto settled = fixture_plan(library, device, {list}, "", false, at128);
    expect(settled.changes.empty() && settled.converted == 0, "The replaced copy was not reused by the next sync");
    discard_staging(settled);
    itunes_records("after the copy was replaced");

    // Records an earlier release wrote: no gapless fields in iTunesDB, and in iTunesSD samples
    // from mdhd, past the last frame. One sync rewrites both databases, and nothing else.
    {
        const auto fresh_sd = read_bytes(sd), fresh_db = read_bytes(db);
        auto old_sd = fresh_sd, old_db = fresh_db;
        const auto r = find(old_sd, "rths", 20, 2), m = find(old_db, "mhit", 24, 0x4d344120);
        const auto overshoot = View(old_sd).u32(r + 288) + View(old_sd).u32(r + 296) + 486;
        set_le(old_sd, r + 12, overshoot * 1000ull / 44100); set_le(old_sd, r + 288, 0); set_le(old_sd, r + 292, 0);
        set_le(old_sd, r + 296, overshoot);
        set_le(old_db, m + 40, overshoot * 1000ull / 44100);
        for (unsigned at = 0xB8; at < 0xCC; at += 4) set_le(old_db, m + at, 0);
        write_atomic(sd, make_sd(read_sd(old_sd)));
        write_atomic(db, old_db);
        auto repair = fixture_plan(library, device, {list}, "", false, at128);
        std::set<fs::path> rewritten;
        for (const auto& c : repair.changes) rewritten.insert(c.relative);
        expect(repair.converted == 0 && repair.adds == 0 &&
               rewritten == std::set<fs::path>{L"iPod_Control/iTunes/iTunesDB", L"iPod_Control/iTunes/iTunesSD"},
               "Records of an earlier release were not rewritten alone");
        apply_sync(library, repair, false);
        discard_staging(repair);
        itunes_records("after records of an earlier release were rewritten");
        const auto repaired = read_bytes(sd);
        const auto again = find(repaired, "rths", 20, 2);
        expect(std::equal(repaired.begin() + again + 12, repaired.begin() + again + 16, fresh_sd.begin() + r + 12) &&
               std::equal(repaired.begin() + again + 288, repaired.begin() + again + 300, fresh_sd.begin() + r + 288),
               "The rewritten record differs from a fresh sync's");
        auto quiet = fixture_plan(library, device, {list}, "", false, at128);
        expect(quiet.changes.empty(), "The rewritten records were rewritten again");
        discard_staging(quiet);
    }
    std::cout << "Shuffle compatibility: 44.1 kHz 21-frame chunks, kept stop times and old-layout replacement passed\n";
}

// iTunes' VoiceOverDB update (research/device-behavior/VOICEOVERDB.md, R4) on a synthetic file:
// records of removed items go, items without a record of their current phrase get one, and
// every other record stays byte for byte, in its tag's block.
void voiceover_db_checks() {
    expect(phrase_hash(" Title , Artist ") == 0xc0ef2e265eae9990ull && phrase_hash("Mix") == 0xd847cd186b318eb5ull,
           "The VoiceOverDB phrase hash is not FNV-1");
    expect(voice_path(0x00000000abcdef12ull, false) == "iPod_Control/Speakable/Tracks/00000000ABCDEF12.wav",
           "Announcement files are not named by their ID in capital hexadecimal");
    const auto keyed = [](const char* tag, std::uint64_t id, const std::string& phrase, std::uint8_t language,
                          const std::string& text = {}) {
        Bytes r;
        add_le(r, 25 + text.size(), 2); add_le(r, text.size(), 2);
        r.insert(r.end(), tag, tag + 4);
        add_le(r, id, 8); add_le(r, phrase_hash(phrase), 8);
        r.push_back(language);
        r.insert(r.end(), text.begin(), text.end());
        return r;
    };
    const auto number = [] {  // a record without a tag, kept as it is
        Bytes r;
        add_le(r, 9, 2); add_le(r, 0, 2); r.insert(r.end(), {'1', '2', '3', '4', 0});
        return r;
    }();
    const auto kept = keyed("SSRT", 1, " One , A ", 0, "One"), stale = keyed("SSRT", 2, " Old , B ", 7),
               gone = keyed("SSRT", 3, " Three , C ", 7), dot = keyed("SSRT", 4, " Four . D ", 20),
               list = keyed("SSLP", 9, "Mix", 7);
    Bytes file(46 + 108, 0);
    set_le(file, 0, 3); set_le(file, 4, 46); set_le(file, 40, 1); set_le(file, 44, 7, 2);
    file[46] = 0x5a;  // the voice entry is carried over
    for (const auto* r : {&kept, &stale, &gone, &dot, &list, &number}) file.insert(file.end(), r->begin(), r->end());
    const std::vector<VoiceItem> items{{1, false, " One , A ", " One . A "}, {2, false, " New , B ", " New . B "},
                                       {4, false, " Four , D ", " Four . D "}, {5, false, " Five , E ", " Five . E "},
                                       {9, true, "Mix", "Mix"}, {10, true, "Road", "Road"}};
    std::vector<std::uint64_t> asked;
    const auto updated = update_voiceover_db(file, {3}, {}, items, [&](const VoiceItem& item) {
        asked.push_back(item.id);
        return item.id == 5 ? 21 : -1;
    });
    Bytes expected(file.begin(), file.begin() + 46 + 108);
    const auto renewed = keyed("SSRT", 2, " New , B ", 7), added = keyed("SSRT", 5, " Five , E ", 21),
               road = keyed("SSLP", 10, "Road", 7);
    for (const auto* r : {&kept, &dot, &renewed, &added, &list, &road, &number}) expected.insert(expected.end(), r->begin(), r->end());
    set_le(expected, 8, std::uint32_t(kept.size() + dot.size() + renewed.size() + added.size() + list.size() + road.size() + 6));
    set_le(expected, 12, std::uint32_t(number.size() + 1)); set_le(expected, 16, 6); set_le(expected, 20, 1);
    expect(updated == expected, "VoiceOverDB was not updated as iTunes updates it");
    expect(asked == std::vector<std::uint64_t>{2, 5}, "The language was asked for a song that keeps its record");
    expect(update_voiceover_db(updated, {}, {}, items, [](const VoiceItem&) { return 0; }) == updated,
           "An unchanged VoiceOverDB was rewritten");
    std::cout << "VoiceOverDB records, phrase hashes and announcement names passed\n";
}

std::uint64_t bytes_read() {
    IO_COUNTERS io{};
    expect(GetProcessIoCounters(GetCurrentProcess(), &io) != FALSE, "Could not read the process I/O counters");
    return io.ReadTransferCount;
}

// The layout iTunes writes, measured on its own syncs (research/device-behavior/FIELDS.md): the
// track table keeps the order of the tracks that stay and appends new ones, iTunesSD lists All
// Songs longest first, regular playlists come in name order, iTunesSD repeats each track's album
// and artist numbers from iTunesDB, and the play state keeps only the volume.
void itunes_order_checks(const fs::path& root) {
    const auto volume=root/L"Shuffle";
    fs::create_directories(volume);
    const auto device=simulated_shuffle(volume);
    std::vector<fs::path> inputs;
    for (unsigned i=0;i<3;++i) {
        inputs.push_back(root/fs::u8path("Input/Song "+std::to_string(i)+".mp3"));
        stage_mp3(inputs.back(),100+150*i);
    }
    Library library(root/L"Library");
    expect(library.import_files(inputs).added==3,"Could not import the order fixture");
    auto songs=library.tracks();
    std::sort(songs.begin(),songs.end(),[](const Track& a,const Track& b) { return a.media.milliseconds<b.media.milliseconds; });
    const auto shortest=songs[0].relative, middle=songs[1].relative, longest=songs[2].relative;
    auto zeta=library.new_playlist("Zeta");
    zeta.tracks={shortest,middle};
    library.save_playlist(zeta);
    auto first=fixture_plan(library,device,{zeta},"",false);
    apply_sync(library,first,false);
    discard_staging(first);

    // The device as iTunes leaves it: album list, an artist number on every track, a play state.
    const auto itunes=volume/L"iPod_Control/iTunes";
    auto db=apple_shape(read_bytes(itunes/L"iTunesDB"));
    for (const auto& [kind,table]:db_sections(db)) if (kind==1)
        for (const auto& item:db_items(table)) set_le(db,std::size_t(item.data-db.data())+480,5227);
    write_atomic(itunes/L"iTunesDB",db);
    Bytes state(136,0);
    set_le(state,0,17); set_le(state,4,8); set_le(state,28,1); set_le(state,32,0xec64a85fu);
    write_atomic(itunes/L"iTunesPState",state);

    // Selected out of name order, with the kept songs first met in reverse table order.
    zeta.tracks={middle,shortest};
    library.save_playlist(zeta);
    auto alpha=library.new_playlist("Alpha");
    alpha.tracks={longest,middle};
    library.save_playlist(alpha);
    auto second=fixture_plan(library,device,{zeta,alpha},"",false);
    apply_sync(library,second,false);
    discard_staging(second);
    const auto sd=read_bytes(itunes/L"iTunesSD");
    const auto check=read_sd(sd);
    auto linked=check;
    read_itunes_db(read_bytes(itunes/L"iTunesDB"),linked,true);
    expect(check.tracks.size()==3 && check.tracks[0].media.milliseconds<check.tracks[1].media.milliseconds &&
           check.tracks[1].media.milliseconds<check.tracks[2].media.milliseconds,
           "The track table did not keep the order of the kept tracks and append the new one");
    expect(check.lists.size()==3 && check.lists[0].master &&
           check.lists[0].tracks==std::vector<std::uint64_t>{check.tracks[2].id,check.tracks[1].id,check.tracks[0].id},
           "iTunesSD All Songs is not longest first");
    expect(linked.lists[1].name=="Alpha" && linked.lists[2].name=="Zeta" &&
           linked.lists[1].tracks==std::vector<std::uint64_t>{check.tracks[2].id,check.tracks[1].id},
           "Regular playlists are not in name order with their own member order");
    for (std::size_t i=0;i<check.tracks.size();++i)
        expect(check.tracks[i].album_link && check.tracks[i].album_link==linked.tracks[i].album_link &&
               check.tracks[i].artist_link==5227 && linked.tracks[i].artist_link==5227,
               "iTunesSD album or artist numbers disagree with iTunesDB");
    const auto reset=read_bytes(itunes/L"iTunesPState");
    expect(reset.size()==136 && View(reset).u32(0)==17 &&
           std::all_of(reset.begin()+4,reset.end(),[](std::uint8_t b) { return b==0; }),
           "The play state was not reset to the volume alone");

    auto repeat=fixture_plan(library,device,{zeta,alpha},"",false);
    expect(repeat.changes.empty(),"An unchanged sync rewrote the device");
    discard_staging(repeat);
    // A playback database written in table order by an earlier version is rewritten.
    auto earlier=sd;
    const auto master=std::size_t(std::search(earlier.begin(),earlier.end(),"lphs","lphs"+4)-earlier.begin());
    for (unsigned i=0;i<3;++i) set_le(earlier,master+44+4*i,i);
    write_atomic(itunes/L"iTunesSD",earlier);
    auto heal=fixture_plan(library,device,{zeta,alpha},"",false);
    expect(heal.changes.size()==1 && heal.changes.front().relative==fs::path(L"iPod_Control/iTunes/iTunesSD"),
           "A playback database in table order was not the only file rewritten");
    apply_sync(library,heal,false);
    discard_staging(heal);
    expect(read_bytes(itunes/L"iTunesSD")==sd,"The rewritten playback database differs from a fresh sync");
    std::cout<<"iTunes track table, All Songs, playlist order, album links and play state passed\n";
}

void io_checks(const fs::path& root) {
    expect(!fs::exists(root), "Choose a new root for the I/O fixture");
    const auto volume = root / L"Shuffle", inputs = root / L"Input";
    fs::create_directories(volume);
    fs::create_directories(inputs);
    std::vector<fs::path> sources;
    for (unsigned i = 1; i <= 6; ++i) {
        sources.push_back(inputs / fs::u8path("歌 " + std::to_string(i) + ".mp3"));
        stage_mp3(sources.back(), 3000 + i);  // above the 1 MiB below which library files are not recorded
    }
    const auto setup = [&](Library& library, std::initializer_list<int> picked) {
        expect(library.import_files(sources).added == sources.size(), "Could not import the I/O fixture");
        std::map<std::string, fs::path> songs;
        for (const auto& t : library.tracks()) songs[t.tags.title] = t.relative;
        auto list = library.new_playlist("List " + std::to_string(*picked.begin()));
        for (const auto i : picked) list.tracks.push_back(songs.at("歌 " + std::to_string(i)));
        library.save_playlist(list);
        return list;
    };
    const auto size = [&](std::initializer_list<int> picked) {
        std::uint64_t total = 0;
        for (const auto i : picked) total += fs::file_size(sources[std::size_t(i - 1)]);
        return total;
    };
    constexpr std::uint64_t slack = 512 * 1024;  // databases, records, playlists and settings
    const auto device = simulated_shuffle(volume);

    Library library(root / L"Library");
    const auto first = setup(library, {1, 2, 3, 4});
    auto second = library.new_playlist("List 3");
    for (const auto& t : library.tracks())
        if (t.tags.title == "歌 3" || t.tags.title == "歌 4" || t.tags.title == "歌 5" || t.tags.title == "歌 6")
            second.tracks.push_back(t.relative);
    library.save_playlist(second);
    auto plan = fixture_plan(library, device, {first}, "", false);
    apply_sync(library, plan, false);
    discard_staging(plan);

    auto start = bytes_read();
    auto repeat = fixture_plan(library, device, {first}, "", false);
    const auto repeat_read = bytes_read() - start;
    discard_staging(repeat);
    expect(repeat.changes.empty() && repeat_read < slack,
           "A repeat plan read songs again: " + std::to_string(repeat_read) + " bytes");

    // Media Foundation also reads part of a song it has not measured yet.
    start = bytes_read();
    auto next = fixture_plan(library, device, {second}, "", false);
    const auto plan_read = bytes_read() - start;
    expect(next.adds == 2 && next.removes == 2 && plan_read < 2 * size({5, 6}) + slack,
           "A plan read more than the songs it had not seen: " + std::to_string(plan_read) + " bytes");
    start = bytes_read();
    apply_sync(library, next, false);
    const auto apply_read = bytes_read() - start;
    discard_staging(next);
    // Write-first: each new song is read once. Songs 1 and 2 are deleted after the commit, so
    // nothing reads them.
    expect(apply_read < size({5, 6}) + slack,
           "A sync read more than its new songs: " + std::to_string(apply_read) + " bytes for " +
           std::to_string(size({5, 6})) + " bytes copied");

    expect(recoverable_backups(library,device).empty(), "Committed transaction was retained");

    // A failed Windows call names the file in UTF-8 with Windows' own message and code.
    std::string missing;
    try { copy_atomic(inputs / L"不存在 ノ 없음.mp3", root / L"copy.mp3"); }
    catch (const std::exception& error) { missing = error_text(error); }
    expect(missing.find(u8"不存在 ノ 없음.mp3") != std::string::npos && missing.find("(Windows error 2)") != std::string::npos,
           "A copy failure did not name the file and the Windows error: " + missing);
    std::cout << "I/O: repeat plan " << repeat_read << " bytes, plan " << plan_read << ", sync " << apply_read
              << " bytes\n";
}

std::map<std::string,std::string> device_files(const fs::path& volume) {
    std::map<std::string,std::string> files;
    for (const auto& item:fs::recursive_directory_iterator(volume))
        if (item.is_regular_file()) files[path_key(item.path().lexically_relative(volume))]=sha256(item.path());
    return files;
}

// A nearly full shuffle whose final contents fit, but not beside temporary copies. A simulation
// with a capacity file holds exactly the low-space peak; the preview, the review and the sync
// measure and run the same order. A failure after the deletions, a restoration and an
// interrupted transaction each bring back the earlier device files from the backup on this PC.
void low_space_checks(const fs::path& root) {
    expect(!fs::exists(root),"Choose a new root for the low-space fixture");
    const auto volume=root/L"Shuffle";
    const auto inputs=root/L"Input";
    fs::create_directories(volume);
    fs::create_directories(inputs);
    // 128 kbps MP3s stay originals at a 128 kbps setting; the 192 kbps AAC noise songs are converted.
    std::vector<fs::path> sources;
    for (unsigned i=1;i<=7;++i) {
        sources.push_back(inputs/fs::u8path("Song "+std::to_string(i)+".mp3"));
        stage_mp3(sources.back(),1800+i);
    }
    for (unsigned i=1;i<=2;++i) {
        const auto wav=root/fs::u8path("Noise "+std::to_string(i)+".wav");
        stage_noise_wav(wav,11+i);
        sources.push_back(inputs/fs::u8path("Noise "+std::to_string(i)+".m4a"));
        encode_aac(wav,sources.back(),192);
    }
    Library library(root/L"Library");
    expect(library.import_files(sources).added==sources.size(),"Could not import the low-space fixture");
    std::map<std::string,fs::path> songs;
    for (const auto& t:library.tracks()) songs[t.tags.title]=t.relative;
    const auto song=[&](const char* name) { return songs.at(name); };
    auto before=library.new_playlist("Before");
    before.tracks={song("Song 1"),song("Song 2"),song("Song 3"),song("Song 7"),song("Noise 1"),song("Noise 2")};
    library.save_playlist(before);
    auto after=library.new_playlist("After");
    after.tracks={song("Song 4"),song("Song 5"),song("Song 6"),song("Song 7"),song("Noise 1"),song("Noise 2")};
    library.save_playlist(after);
    const auto device_path=[&](const SyncPlan& plan, const char* name) {
        for (const auto& c:plan.changes) if (c.source==library.music_file(song(name))) return c.relative;
        throw std::runtime_error(std::string("The plan does not write ")+name);
    };

    // The first sync has room to spare. The noise songs go on as 128 kbps copies.
    auto first=fixture_plan(library,simulated_shuffle(volume),{before},"",false,{true,128});
    expect(!first.capacity.low_space && first.converted==2,"The first low-space fixture sync was not a plain sync");
    apply_sync(library,first,false);
    discard_staging(first);
    const auto kept=volume/device_path(first,"Song 7");
    const auto kept_time=fs::last_write_time(kept);

    // Then the shuffle is nearly full: 1 MiB free, as the simulation measures it.
    auto limit=volume;
    limit+=L".capacity";
    const auto occupied=[&] {
        std::uint64_t used=0;
        for (const auto& item:fs::recursive_directory_iterator(volume))
            used+=item.is_directory()?8192:(item.file_size()+8191)/8192*8192;
        return used;
    };
    const auto leave=[&](std::uint64_t free) {
        write_atomic(limit,std::to_string(occupied()+free)+" 8192");
        const auto device=simulated_shuffle(volume);
        expect(device.free==free && device.cluster==8192,"The simulated capacity file was ignored");
        return device;
    };
    auto device=leave(1048576);
    const auto original=device_files(volume);

    // Conversion off: three songs leave, three arrive, and the 192 kbps AAC originals replace
    // their 128 kbps copies in place. Write-first would need room for every new file at once.
    const Conversion off{false,128};
    const std::atomic_bool idle{false};
    const auto estimate=fixture_estimate(library,device,{after},"",false,off,idle);
    auto plan=fixture_plan(library,device,{after},"",false,off);
    const auto& space=plan.capacity;
    expect(plan.adds==3 && plan.removes==3 && plan.updates==2 && space.fits() && space.low_space &&
           space.write_first_peak>space.free && space.peak_needed<space.write_first_peak && space.final_used<=space.total,
           "A nearly full shuffle whose final contents fit was not planned in the low-space order");
    expect(estimate && estimate->low_space && estimate->fits(),
           "The device page measured a different order or peak than the sync review");

    // A failure after the deletions: the device's iTunesSD, replaced last, cannot be replaced.
    // The sync puts every earlier file back from the backup on this PC.
    {
        // A reader that shares only reading: hashing and the backup still work, replacing does not.
        const auto lock=CreateFileW((volume/L"iPod_Control/iTunes/iTunesSD").c_str(),GENERIC_READ,FILE_SHARE_READ,
                                    nullptr,OPEN_EXISTING,0,nullptr);
        expect(lock!=INVALID_HANDLE_VALUE,"Could not hold the device iTunesSD");
        std::string failure;
        try { apply_sync(library,plan,false); }
        catch (const std::exception& error) { failure=error.what(); }
        CloseHandle(lock);
        expect(failure.find("The affected device files were restored")!=std::string::npos,
               "A low-space sync that failed after its deletions was not restored: "+failure);
    }
    const auto none_pending=[&] {
        const auto all=recoverable_backups(library,device);
        return std::none_of(all.begin(),all.end(),[](const Backup& b) { return b.state=="pending"; });
    };
    expect(device_files(volume)==original && none_pending(),
           "The failed low-space sync did not leave the earlier device files");
    discard_staging(plan);

    // The low-space peak is exact: a cluster less is refused, exactly that much syncs.
    const auto peak=space.peak_needed;
    auto tight=fixture_plan(library,leave(peak-8192),{after},"",false,off);
    expect(!tight.capacity.fits() && tight.capacity.final_used<=tight.capacity.total,
           "A low-space sync was accepted without room for its peak");
    discard_staging(tight);
    device=leave(peak);
    auto exact=fixture_plan(library,device,{after},"",false,off);
    expect(exact.capacity.fits() && exact.capacity.low_space && exact.capacity.peak_needed==peak,
           "The low-space peak changed between plans");
    std::vector<DeviceWrite> writes;
    const auto backup=apply_sync(library,exact,false,&writes);
    discard_staging(exact);
    // Deletions first, then the songs, then the databases with iTunesSD last.
    const auto first_write=std::find_if(writes.begin(),writes.end(),[](const DeviceWrite& w) { return !w.removed; });
    const auto removals=std::count_if(exact.changes.begin(),exact.changes.end(),[](const Change& c) { return c.after.empty(); });
    expect(removals==3 && first_write-writes.begin()==removals && std::none_of(first_write,writes.end(),
           [](const DeviceWrite& w) { return w.removed; }) && path_key(writes.back().relative)=="ipod_control/itunes/itunessd",
           "The low-space sync did not delete first and commit the databases last");
    expect(backup.empty() && none_pending(),"A committed sync retained transaction originals");
    const auto shuffle=inspect_shuffle(volume);
    expect(shuffle.tracks.size()==6 && fs::last_write_time(kept)==kept_time && device_files(volume).at(path_key(kept.lexically_relative(volume)))==original.at(path_key(kept.lexically_relative(volume))),
           "The low-space sync rewrote an unchanged song or produced the wrong database");
    for (const char* gone:{"Song 1","Song 2","Song 3"})
        expect(!fs::exists(volume/device_path(first,gone)),"A removed song stayed on the shuffle");

    std::cout<<"Low-space sync: scheduling, rollback, capacity and transfer order passed\n";
}

// A full playlist sync on a database written by iTunes keeps the auxiliary sections, the
// unchanged track records and the playlist settings, keeps album links consistent and does
// not rewrite anything when nothing changed.
void check_apple_rebuild(const Library& library, const fs::path& root, Playlist p, Playlist q, const fs::path& added) {
    fs::create_directories(root);
    const auto device=simulated_shuffle(root);
    const auto db_file=root/L"iPod_Control/iTunes/iTunesDB";
    const auto sync=[&](const std::vector<Playlist>& lists) {
        auto plan=fixture_plan(library,device,lists,"en_US");
        std::vector<DeviceWrite> writes;
        apply_sync(library,plan,false,&writes);
        discard_staging(plan);
        return std::make_pair(plan,writes);
    };
    sync({p,q});
    const auto shaped=apple_shape(read_bytes(db_file));
    {
        auto check=read_sd(read_bytes(root/L"iPod_Control/iTunes/iTunesSD"));
        read_itunes_db(shaped,check,true);
    }
    write_atomic(db_file,shaped);
    auto [same,none]=sync({p,q});
    expect(same.changes.empty() && none.empty(),"An unchanged sync rewrote a database written by iTunes");
    p.tracks.push_back(added);
    auto [grow,grow_writes]=sync({p,q});
    expect(grow.adds==1 && grow.removes==0,"The rebuild did not add exactly one track");
    const auto grown=read_bytes(db_file);
    const auto before=db_sections(shaped), after=db_sections(grown);
    expect(before.size()==after.size(),"The rebuild changed the number of companion sections");
    expect(std::equal(shaped.begin()+12,shaped.begin()+244,grown.begin()+12),"The rebuild changed the database header");
    std::map<std::uint64_t,View> old_tracks;
    for (const auto& t:db_items(before[1].second)) old_tracks.emplace(t.u64(112),t);
    std::set<unsigned> referenced, listed;
    unsigned kept=0;
    for (std::size_t i=0;i<after.size();++i) {
        const auto [kind,s]=after[i];
        expect(kind==before[i].first,"The rebuild reordered companion sections");
        if (kind==5 || kind==9)
            expect(std::equal(s.data,s.data+s.size,before[i].second.data,before[i].second.data+before[i].second.size),
                   "The rebuild changed an auxiliary section");
        if (kind==1) for (const auto& t:db_items(s)) {
            if (t.u32(288)) referenced.insert(t.u32(288));
            const auto old=old_tracks.find(t.u64(112));
            if (old!=old_tracks.end()) {
                expect(old->second.size==t.size && std::equal(t.data,t.data+t.size,old->second.data),
                       "An unchanged track record was rewritten");
                ++kept;
            } else expect(t.u32(288)!=0,"A new track has no album link");
        }
        if (kind==4) for (const auto& a:db_items(s)) expect(listed.insert(a.u32(16)).second,"Repeated album");
        if (kind==2 || kind==3) for (const auto& list:db_items(s))
            expect(list.u32(12)==3,"The settings of a retained playlist were dropped");
    }
    expect(kept==2 && referenced==listed,"Album list and track album links disagree");
    const auto two=std::find_if(after.begin(),after.end(),[](const auto& s){return s.first==2;})->second;
    const auto three=std::find_if(after.begin(),after.end(),[](const auto& s){return s.first==3;})->second;
    expect(std::equal(two.data+16,two.data+two.size,three.data+16,three.data+three.size),"The two playlist tables differ");
    auto [repeat,repeat_writes]=sync({p,q});
    expect(repeat.changes.empty() && repeat_writes.empty(),"Repeating the rebuild wrote to the device");
    auto [shrink,shrink_writes]=sync({q});
    expect(shrink.removes>0,"Dropping a playlist removed nothing");
    std::set<unsigned> left, left_listed;
    for (const auto& [kind,s]:db_sections(read_bytes(db_file))) {
        if (kind==1) for (const auto& t:db_items(s)) if (t.u32(288)) left.insert(t.u32(288));
        if (kind==4) for (const auto& a:db_items(s)) left_listed.insert(a.u32(16));
    }
    expect(left==left_listed,"Albums of removed tracks remained in the album list");
    std::cout<<"Rebuilt an iTunes-written companion database: "<<kept<<" track records kept, "<<listed.size()
             <<" albums, sections 5 and 9 unchanged, unchanged syncs wrote nothing\n";
}

// Portable migration check (development tool). Builds a library in an application folder,
// with Unicode and unsafe names, missing tags, a nested playlist and a repeated entry, saves
// UI settings, and syncs it to a simulated shuffle using only the folder's own VoiceOver kit.
void portable_fixture(const fs::path& app, const fs::path& shuffle) {
    expect(fs::is_regular_file(voiceover::PortableDirectory(app)/L"iPodVoiceOver.dll"),"The application folder has no portable VoiceOver kit");
    Library library(app);
    const auto sources=app.parent_path()/L"migration sources";
    struct Song { const char* title; const char* artist; const char* album; unsigned track, frames; };
    const Song songs[]={{"Burn","Deep Purple","Burn",1,180},{"旅行的意义","陈绮贞","华丽的冒险",2,190},
                        {"밤편지","아이유","Palette",3,200},{"ANTIFRAGILE","LE SSERAFIM","ANTIFRAGILE",2,210},
                        {"Untitled: \"Mix\" / Part?","","",0,220}};
    std::vector<fs::path> rel;
    for (const auto& s:songs) {
        const auto file=sources/fs::u8path(std::to_string(rel.size())+".mp3");
        stage_mp3(file,s.frames);
        expect(library.import_files({file}).added==1,"A migration fixture song did not import");
        const auto hash=sha256(file);
        const auto tracks=library.tracks();
        const auto found=std::find_if(tracks.begin(),tracks.end(),[&](const Track& t){return sha256(library.music_file(t.relative))==hash;});
        expect(found!=tracks.end(),"The imported migration song is missing");
        rel.push_back(library.edit_track(*found,{s.title,s.artist,s.album,s.track,1}).relative);
    }
    auto mix=library.new_playlist("Daily Mix");
    mix.tracks={rel[3],rel[0],rel[1],rel[3]};
    library.save_playlist(mix);
    auto nested=library.new_playlist("K-pop",fs::u8path("Folder 文件夹"));
    nested.tracks={rel[2],rel[3],rel[4]};
    library.save_playlist(nested);
    const auto config=app/L"settings.json";
    auto settings=load_settings(config,app);
    settings.ui_language="zh"; settings.voice_language=""; settings.sidebar_width=252;
    settings.selected={mix.relative.generic_u8string(),nested.relative.generic_u8string()};
    save_settings(config,settings);
    voiceover::Options options;
    options.portable_root=app; options.system_search=false; options.temp_root=library.cache/L"VoiceOver";
    auto& engine=voiceover::Engine::Shared();
    engine.Configure(options);
    fs::create_directories(shuffle);
    auto plan=fixture_plan(library,simulated_shuffle(shuffle),{library.playlist(mix.relative),library.playlist(nested.relative)},"");
    apply_sync(library,plan,false);
    discard_staging(plan);
    const auto where=engine.Location();
    expect(engine.Loaded() && where && where->source==voiceover::Source::portable,"The portable VoiceOver kit was not used");
    std::cout<<"Built "<<rel.size()<<" songs and 2 playlists; "<<engine.Statistics().generated<<" announcements from "
             <<where->dll.parent_path().u8string()<<"\n";
}

// Everything a migration must preserve, without the folder's own location.
std::string portable_digest(const fs::path& app) {
    std::ostringstream out;
    const auto config=app/L"settings.json";
    const auto settings=load_settings(config,app);
    const auto raw=read_text(config);
    expect(raw.find(":/")==std::string::npos && raw.find(":\\\\")==std::string::npos,"settings.json contains an absolute path");
    expect(path_key(settings.library_root)==path_key(app),"The library did not move with the application folder");
    out<<"library root "<<(path_key(settings.library_root)==path_key(app)?"is the application folder":"ELSEWHERE")<<"\n"
       <<"ui "<<settings.ui_language<<", voice '"<<settings.voice_language<<"', enabled "<<settings.voice_enabled
       <<", sidebar "<<settings.sidebar_width<<"\n";
    for (const auto& s:settings.selected) out<<"selected "<<s<<"\n";
    const Library library(app);
    for (const auto& t:library.tracks())
        out<<"track "<<t.relative.generic_u8string()<<" | "<<t.tags.title<<" | "<<t.tags.artist<<" | "<<t.tags.album<<" | "
           <<t.tags.track<<"/"<<t.tags.disc<<" | "<<sha256(library.music_file(t.relative)).substr(0,16)<<"\n";
    for (const auto& p:library.playlists()) {
        const auto text=read_text(library.lists/p.relative);
        expect(text.find(":/")==std::string::npos && text.find(":\\")==std::string::npos,"A playlist contains an absolute path");
        out<<"playlist "<<p.relative.generic_u8string()<<"\n";
        for (const auto& e:p.tracks) out<<"  "<<e.generic_u8string()<<(fs::is_regular_file(library.music_file(e))?"":" MISSING")<<"\n";
    }
    std::vector<std::string> voices;
    for (const auto& f:fs::directory_iterator(library.voices))
        if (f.is_regular_file()) voices.push_back(f.path().filename().u8string()+" "+sha256(f.path()).substr(0,16));
    std::sort(voices.begin(),voices.end());
    for (const auto& v:voices) out<<"voice "<<v<<"\n";
    return out.str();
}

// A migrated folder syncs from its VoiceOver cache: no kit is reachable and none is searched for.
void portable_sync(const fs::path& app, const fs::path& shuffle) {
    auto& engine=voiceover::Engine::Shared();
    engine.Configure({app/L"no kit here",{},false});
    const Library library(app);
    const auto settings=load_settings(app/L"settings.json",app);
    std::vector<Playlist> lists;
    for (const auto& s:settings.selected) lists.push_back(library.playlist(fs::u8path(s)));
    fs::create_directories(shuffle);
    const auto device=simulated_shuffle(shuffle);
    auto plan=fixture_plan(library,device,lists,settings.voice_language);
    apply_sync(library,plan,false);
    discard_staging(plan);
    expect(engine.Statistics().searches==0 && !engine.Loaded() && !GetModuleHandleW(L"iPodVoiceOver.dll"),
           "The migrated library needed the VoiceOver Kit");
    const auto db=inspect_shuffle(shuffle);
    std::size_t entries=0;
    for (const auto& l:db.lists) if (!l.master) entries+=l.tracks.size();
    expect(db.lists.size()==lists.size()+1,"A migrated playlist is missing on the device");
    for (std::size_t i=0;i<lists.size();++i) {
        const auto& ids=db.lists[i+1].tracks;
        expect(ids.size()==lists[i].tracks.size(),"A migrated playlist lost entries on the device");
        for (std::size_t n=0;n<ids.size();++n) {
            const auto t=std::find_if(db.tracks.begin(),db.tracks.end(),[&](const DeviceTrack& d){return d.id==ids[n];});
            expect(sha256(shuffle/t->relative)==sha256(library.music_file(lists[i].tracks[n])),
                   "A migrated playlist changed order or audio on the device");
        }
    }
    std::cout<<"Synced "<<db.tracks.size()<<" tracks and "<<lists.size()<<" playlists ("<<entries
             <<" entries) from the cache without loading the VoiceOver Kit\n";
}

// Memory that loading the portable Apple engine adds to a process (development measurement).
void engine_memory(const fs::path& app) {
    const auto sample=[](const char* what) {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb=sizeof(counters);
        K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),sizeof(counters));
        std::cout<<what<<": working set "<<counters.WorkingSetSize/1024<<" KiB, private "<<counters.PrivateUsage/1024<<" KiB\n";
    };
    auto& engine=voiceover::Engine::Shared();
    engine.Configure({app,{},false,app/L"Cache/VoiceOver"});
    sample("Before loading");
    const auto started=std::chrono::steady_clock::now();
    const auto first=engine.Generate("Deep Purple, Burn","");
    const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
    std::cout<<"Load and first announcement: "<<ms<<" ms, "<<first.wav.size()<<" bytes\n";
    sample("After the first announcement");
    for (const auto* text:{"陈绮贞, 旅行的意义","아이유, 밤편지","LE SSERAFIM, ANTIFRAGILE"}) engine.Generate(text,"");
    sample("After four announcements");
    SetProcessWorkingSetSize(GetCurrentProcess(),SIZE_T(-1),SIZE_T(-1));
    sample("After trimming the working set");
}

std::string uri(const fs::path& path) {
    std::string out = "file://localhost/";
    for (const char c : path.generic_u8string()) {
        if (c == ' ') out += "%20";
        else if (c == '+') out += "%2B";
        else if (c == '&') out += "&amp;";
        else out += c;
    }
    return out;
}

// Runs this test executable again with the given arguments and returns its exit code.
DWORD run_self(const std::wstring& arguments) {
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr,self,MAX_PATH);
    std::wstring line=L"\""+std::wstring(self)+L"\" "+arguments;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    expect(CreateProcessW(nullptr,line.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&process),"Could not start the test child");
    WaitForSingleObject(process.hProcess,INFINITE);
    DWORD code=1;
    GetExitCodeProcess(process.hProcess,&code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code;
}

bool staged(const Library& library) {
    std::error_code ec;
    for (fs::directory_iterator it(library.cache,ec),end; !ec && it!=end; it.increment(ec))
        if (it->path().filename().u8string().rfind("stage-",0)==0) return true;
    return false;
}

// Without a usable kit, a sync that needs new announcements fails before staging, writes
// nothing to the device and loads no Apple module. A file that only has the right name is
// rejected for what it is.
void check_missing_kit(const Library& library, const Device& device, const std::vector<Playlist>& lists,
                       const fs::path& root, const fs::path& sim) {
    auto& engine=voiceover::Engine::Shared();
    auto defaults=engine.Configuration();
    defaults.temp_root=root/L"engine-temp";
    const auto reason=[&](const fs::path& portable) {
        engine.Configure({portable,{},false});
        try { fixture_plan(library,device,lists,"en_US"); }
        catch (const voiceover::Unavailable& e) {
            expect(e.attempts().size()==1 && e.attempts()[0].candidate.source==voiceover::Source::portable,
                   "The kit search did not stay inside the configured portable folder");
            return e.attempts()[0].reason;
        }
        throw std::runtime_error("A sync without a VoiceOver Kit did not fail");
    };
    expect(reason(root/L"no-kit")=="not found","A missing kit was not reported as missing");
    // CoreFoundation's Unicode tables are checked before any load.
    write_atomic(root/L"bare-kit/VoiceOver/iPodVoiceOver.dll",Bytes(4096,0));
    expect(reason(root/L"bare-kit").rfind("missing CoreFoundation.resources",0)==0,"A kit without CoreFoundation.resources was not rejected");
    const auto tables=[&](const fs::path& kit) {
        for (const auto* name:{L"CFCharacterSetBitmaps.bitmap",L"CFUniCharPropertyDatabase.data",L"CFUnicodeData-L.mapping"})
            write_atomic(kit/L"VoiceOver/CoreFoundation.resources"/name,Bytes(1,0));
    };
    tables(root/L"zero-kit");
    tables(root/L"other-kit");
    write_atomic(root/L"zero-kit/VoiceOver/iPodVoiceOver.dll",Bytes(4096,0));
    expect(reason(root/L"zero-kit")=="not a Windows x64 DLL","An invalid DLL was not rejected");
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system,MAX_PATH);
    fs::create_directories(root/L"other-kit/VoiceOver");
    fs::copy_file(fs::path(system)/L"version.dll",root/L"other-kit/VoiceOver/iPodVoiceOver.dll");
    expect(reason(root/L"other-kit").find("CoreFoundation did not load")!=std::string::npos,
           "A DLL that is not the Apple engine was accepted");
    expect(!engine.Loaded() && !GetModuleHandleW(L"CoreFoundation.dll"),"A failed kit search left Apple modules loaded");
    expect(!fs::exists(sim/L"iPod_Control/iTunes/iTunesSD") && !staged(library),"A sync without VoiceOver staged or wrote files");
    engine.Configure(defaults);
}

void exercise(const fs::path& requested) {
    const auto root = fs::absolute(requested);
    if (fs::exists(root)) throw std::runtime_error("Test destination already exists");
    fs::create_directories(root);
    {
        // A library in the settings folder is stored as "." and must come back as that same folder.
        Settings portable; portable.library_root=root/L"Portable app"; portable.voiceover_kit=L"VoiceOver\\iPodVoiceOver.dll";
        fs::create_directories(portable.library_root);
        save_settings(portable.library_root/L"settings.json",portable);
        const auto raw=read_text(portable.library_root/L"settings.json");
        expect(raw.find("\"library\": \".\"")!=std::string::npos && raw.find("\"voiceOverKit\": \"VoiceOver/iPodVoiceOver.dll\"")!=std::string::npos,
               "Settings did not store portable relative paths");
        const auto loaded=load_settings(portable.library_root/L"settings.json",root);
        expect(loaded.library_root==portable.library_root,"A library stored as \".\" did not load as the settings folder");
        expect(loaded.voiceover_kit==portable.voiceover_kit,"A kit inside the settings folder did not load back");
    }
    low_space_checks(root/L"Low space");
    voiceover_db_checks();
    shuffle_compatibility_checks(root/L"Compatibility");
    itunes_order_checks(root/L"iTunes order");
    io_checks(root/L"IO");
    const auto a = root / fs::u8path("Source music/原曲 + one.mp3"), b = root / L"Source music/Two.mp3";
    stage_mp3(a, 180); stage_mp3(b, 220);
    const auto orig = sha256(a);
    expect(inspect_media(a).kind == 1, "Media Foundation did not identify test MP3");
    Playback playback;
    playback.play(a);
    for (int i = 0; i < 50 && !playback.duration(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    expect(playback.duration() > 3000, "Playback did not open the MP3");
    playback.toggle(); playback.seek(1200); playback.stop();
    expect(!playback.active(), "Playback did not release the player");
    const auto aac = root / L"Source music/Test AAC.m4a";
    stage_aac(aac);
    expect(inspect_media(aac).kind == 2, "Media Foundation did not identify AAC in an MP4 container");
    playback.play(aac);
    for (int i = 0; i < 50 && !playback.duration(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    expect(playback.duration() >= 900, "Playback did not open the AAC fixture");
    playback.stop();

    Library library(root / L"Portable");
    const auto xml = root / L"Source music/Library.xml";
    write_atomic(xml, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">"
        "<plist version=\"1.0\"><dict><key>Tracks</key><dict><key>1</key><dict>"
        "<key>Track ID</key><integer>1</integer><key>Location</key><string>" + uri(a) + "</string>"
        "<key>Name</key><string>第一首</string><key>Artist</key><string>测试</string>"
        "<key>Album</key><string>唱片</string><key>Track Number</key><integer>1</integer></dict>"
        "<key>2</key><dict><key>Track ID</key><integer>2</integer><key>Location</key><string>" + uri(b) + "</string>"
        "<key>Name</key><string>Second</string></dict></dict><key>Playlists</key><array><dict>"
        "<key>Name</key><string>Folder</string><key>Folder</key><true/><key>Playlist Persistent ID</key><string>AA</string></dict>"
        "<dict><key>Name</key><string>Sequence</string><key>Parent Persistent ID</key><string>AA</string>"
        "<key>Playlist Persistent ID</key><string>BB</string><key>Playlist Items</key><array>"
        "<dict><key>Track ID</key><integer>2</integer></dict><dict><key>Track ID</key><integer>1</integer></dict>"
        "<dict><key>Track ID</key><integer>2</integer></dict></array></dict>"
        "<dict><key>Name</key><string>Library</string><key>Master</key><true/><key>Playlist Persistent ID</key><string>CC</string>"
        "<key>Playlist Items</key><array><dict><key>Track ID</key><integer>1</integer></dict></array></dict>"
        "<dict><key>Name</key><string>Music</string><key>Distinguished Kind</key><integer>4</integer>"
        "<key>Playlist Persistent ID</key><string>DD</string><key>Smart Criteria</key><data>AA==</data>"
        "<key>Playlist Items</key><array><dict><key>Track ID</key><integer>1</integer></dict></array></dict>"
        "</array></dict></plist>");
    const auto source = read_itunes(xml);
    expect(source.tracks.size() == 2 && source.tracks[0].path == a, "XML URL or track identity failed");
    expect(source.playlists.size() == 4 && source.playlists[3].kind == 4 && source.playlists[2].unsupported,
           "XML built-in playlist kind was not recognised");
    expect(source.playlists[1].tracks == std::vector<std::string>{"2","1","2"}, "XML stored order or duplicates lost");
    Library selection(root / L"Selected import");
    const auto selected=selection.import_itunes(source,{source.playlists[1].id},false);
    expect(selected.added==2 && selected.playlists==1,"Selected iTunes playlist failed to import");
    const auto m3u=root/L"Source music/M3U sample.m3u8";
    write_atomic(m3u,"#EXTM3U\r\nTwo.mp3\r\n原曲 + one.mp3\r\nTwo.mp3\r\nmissing.mp3\r\n");
    const auto imported_m3u=selection.import_m3u(m3u);
    const auto entries=selection.playlist(L"M3U sample.m3u8").tracks;
    expect(imported_m3u.reused==3 && imported_m3u.issues.size()==1 && entries.size()==3 && entries.front()==entries.back(),
           "M3U import changed the order or failed to report missing music");
    auto reordered=selection.playlist(L"M3U sample.m3u8");
    reorder_playlist_entries(reordered,{0,2},1);
    expect(reordered.tracks==std::vector<fs::path>{entries[1],entries[0],entries[2]},
           "A multi-row move corrupted playlist order or duplicate entries");
    const auto folder=root/L"Recursive import";
    const auto folder_mp3=folder/L"Sub/Nested.mp3";
    stage_mp3(folder_mp3,131);
    write_atomic(folder/L"Protected.m4p","fixture");
    write_atomic(folder/L"Unsupported.flac","fixture");
    const auto local_folder=selection.import_files({folder});
    expect(local_folder.added==1 && local_folder.issues.size()==2 &&
           fs::is_regular_file(folder_mp3),"Recursive import failed to copy or report a nested music file");
    const auto mix=selection.import_files({folder_mp3,a,root/L"Missing.mp3"});
    expect(mix.reused==2 && mix.issues.size()==1,"Multiple-file import failed to report a missing path");
    SourceLibrary unavailable;
    unavailable.tracks={{"1",{},a,{"Protected","","",0,0},true},
                        {"2",{},{},{"Cloud","","",0,0},false},
                        {"3",{},root/L"Missing.mp3",{"Missing","","",0,0},false},
                        {"4",{},folder/L"Unsupported.flac",{"Unsupported","","",0,0},false}};
    const auto skipped=selection.import_itunes(unavailable,{},true);
    expect(skipped.issues.size()==4 && skipped.added==0 &&
           skipped.text().find("DRM-protected")!=std::string::npos &&
           skipped.text().find("cloud-only")!=std::string::npos &&
           skipped.text().find("Source file is missing")!=std::string::npos &&
           skipped.text().find("Unsupported format")!=std::string::npos,
           "iTunes import did not explain protected, cloud, missing and incompatible entries");
    auto cached=selection.playlist(L"M3U sample.m3u8");
    selection.refresh_playlist(cached);
    expect(cached.tracks==entries,"An unchanged playlist lost its stored order");
    auto changed=cached;
    changed.tracks={entries[1],entries[0],entries[1]};
    selection.save_playlist(changed);
    fs::last_write_time(selection.lists/changed.relative,cached.modified+std::chrono::seconds(2));
    selection.refresh_playlist(cached);
    expect(cached.tracks==changed.tracks,"An external playlist edit did not invalidate the cached order");
    DeleteRequest remove_list;
    remove_list.playlists={cached.relative};
    expect(execute_delete(selection,plan_delete(selection,remove_list),DeleteMusic::keep).issues.empty(),
           "Could not recycle the selected playlist");
    expect(!fs::exists(selection.lists/cached.relative) && fs::is_regular_file(selection.music_file(entries[0])),
           "Playlist deletion affected music");
    const auto imported = library.import_itunes(source, {}, true);
    if (imported.added != 2) throw std::runtime_error(imported.text());
    expect(imported.playlists == 1 && imported.issues.empty() && library.playlists().size() == 1,
           "Entire-library import copied iTunes built-in lists or reported them");
    expect(library.import_files({a,a}).reused == 2, "Exact-file deduplication failed");
    expect(library.import_files({aac}).added == 1, "Compatible AAC could not be imported");
    auto p = library.playlist(L"Folder/Sequence.m3u8");
    expect(p.tracks.size() == 3 && p.tracks[0] == p.tracks[2], "Nested playlist order was changed");
    const auto edit_before = library.track(p.tracks[1]);
    auto tags = edit_before.tags;
    tags.album = "Moved album";
    const auto edited = library.edit_track(edit_before,tags);
    p = library.playlist(p.relative);
    expect(p.tracks[1] == edited.relative && sha256(library.music_file(edited.relative)) == orig,
           "Managed metadata relocation failed or changed source audio");
    expect(sha256(a) == orig && fs::is_regular_file(xml), "An original import file changed");
    auto q = library.new_playlist("Shared");
    q.tracks.push_back(p.tracks[0]);
    library.save_playlist(q);
    const auto renamed = library.rename_playlist(q,"Shared Track");
    expect(library.playlist(renamed.relative).tracks == q.tracks, "Playlist rename changed contents");
    q=renamed;
    const auto imported_tracks=library.tracks();
    const auto aac_track=std::find_if(imported_tracks.begin(),imported_tracks.end(),
        [](const Track& track){return lower(track.relative.extension().u8string())==".m4a";});
    expect(aac_track!=imported_tracks.end(),"No compatible AAC fixture to add");

    const auto sim = root / L"Shuffle";
    fs::create_directories(sim);
    const auto preserved = sim / L"iPod_Control/Speakable/System/keep.txt";
    const auto stats = sim / L"iPod_Control/iTunes/iTunesStats";
    write_atomic(preserved,"preserved");
    write_atomic(stats,Bytes(8,0));
    // A VoiceOverDB with no records, as a shuffle restored by iTunes holds one: default language 7.
    const auto voice_db=sim/L"iPod_Control/Speakable/VoiceOverDB";
    {
        Bytes empty(46,0);
        set_le(empty,0,3); set_le(empty,4,46); set_le(empty,44,7,2);
        write_atomic(voice_db,empty);
    }
    const auto device=simulated_shuffle(sim);
    bool root_rejected=false;
    try { simulated_shuffle(root.root_path()); }
    catch (const std::exception&) { root_rejected=true; }
    expect(root_rejected,"Simulation permitted a volume root");
    check_missing_kit(library,device,{p,q},root,sim);
    auto& engine=voiceover::Engine::Shared();
    const auto before_load=engine.Statistics();
    auto first=fixture_plan(library,device,{p,q},"en_US");
    expect(first.adoption && first.adds==2 && first.capacity.peak_needed>0,"Initial sync plan lacks adoption or shared-track deduplication");
    const auto backup=apply_sync(library,first,false);
    discard_staging(first);
    expect(backup.empty() && fs::is_empty(library.backups),"A complete device backup was created");
    auto db=inspect_shuffle(sim);
    expect(db.tracks.size()==2 && db.lists.size()==3 && db.lists[1].tracks[0]==db.lists[1].tracks[2],
        "Committed database order, counts or repeated entries are incorrect");
    for (const auto& t : db.tracks) check_voice(sim/fs::u8path(voice_path(t.id,false)));
    for (const auto& list : db.lists) if (!list.master) check_voice(sim/fs::u8path(voice_path(list.id,true)));
    {
        // iTunes speaks a song title first: " title , artist ". That text goes to the engine and
        // its hash to VoiceOverDB, with the song's language code; a playlist speaks its name.
        std::map<std::pair<std::string,std::uint64_t>,std::pair<std::uint64_t,std::uint8_t>> records;
        const auto v=read_bytes(voice_db);
        const View view(v);
        for (std::size_t at=46+108ull*view.u32(40); at+4<=v.size(); at+=view.u16(at))
            records[{view.str(at+4,4),view.u64(at+8)}]={view.u64(at+16),v[at+24]};
        expect(view.u32(16)==records.size() && records.size()==db.tracks.size()+db.lists.size()-1,
               "VoiceOverDB does not hold one record per song and playlist");
        for (const auto& t:db.tracks) {
            const auto phrase=" "+t.tags.title+" , "+t.tags.artist+" ";
            expect(fs::exists(voice_cache_file(library,phrase,"en_US")),"A song was not spoken title first: "+phrase);
            const auto r=records.find({"SSRT",t.id});
            expect(r!=records.end() && r->second==std::make_pair(phrase_hash(phrase),std::uint8_t(0)),
                   "A song's VoiceOverDB record is not its English title-first phrase");
        }
        for (const auto& list:db.lists) if (!list.master) {
            const auto r=records.find({"SSLP",list.id});
            expect(r!=records.end() && r->second==std::make_pair(phrase_hash(list.name),std::uint8_t(7)),
                   "A playlist's VoiceOverDB record is not its name in the default language");
        }
        // A song whose clip iTunes made gets its record's language from the engine's detection.
        expect(voiceover_language_code(engine.Detect(" Yesterday , The Beatles "))==0 &&
               voiceover_language_code(engine.Detect(u8" 晴天 , 周杰伦 "))==7,
               "The engine's language detection does not map to VoiceOverDB codes");
    }
    auto counters=read_bytes(stats);
    expect(View(counters).u32(0)==2 && counters.size()==72,"Sync did not create shuffle stats records");
    set_le(counters,16,5);
    write_atomic(stats,counters);
    auto unchanged=fixture_plan(library,device,{p,q},"en_US");
    expect(!unchanged.adoption && unchanged.adds==0 && unchanged.removes==0 && unchanged.changes.empty(),
           "Unchanged sync staged needless writes");
    discard_staging(unchanged);
    {
        // Releases before December 2026 recorded songs under the artist-first text. A clip this
        // program generated is made again; a clip iTunes made (not in the speech cache) is kept.
        using nlohmann::json;
        const auto bindings=library.cache/L"DeviceSync"/fs::u8path(device.identity)/L"bindings.json";
        const auto sizes=library.cache/L"speech-sizes.json";
        auto j=json::parse(read_text(bindings));
        auto known=json::parse(read_text(sizes));
        std::map<std::uint64_t,const DeviceTrack*> by_id;
        for (const auto& t:db.tracks) by_id[t.id]=&t;
        fs::path generated;
        bool first_song=true;
        for (auto& song:j.at("tracks")) {
            const auto& t=*by_id.at(song.at("id").get<std::uint64_t>());
            const auto legacy=std::string("en_US\n")+(t.tags.artist.empty()?t.tags.title:t.tags.artist+", "+t.tags.title);
            if (first_song) {
                known[legacy]=known.at(song.at("voice").get<std::string>());
                generated=fs::u8path(voice_path(t.id,false));
                first_song=false;
            }
            song["voice"]=legacy;
        }
        write_atomic(bindings,j.dump());
        write_atomic(sizes,known.dump());
        auto migrate=fixture_plan(library,device,{p,q},"en_US");
        expect(migrate.adds==0 && migrate.removes==0 && migrate.changes.size()==1 &&
               migrate.changes.front().relative==generated,
               "Artist-first announcements were not migrated: generated ones made again, iTunes' kept");
        apply_sync(library,migrate,false);
        discard_staging(migrate);
        auto settled=fixture_plan(library,device,{p,q},"en_US");
        expect(settled.changes.empty(),"Migrated announcements were changed again");
        discard_staging(settled);
    }
    auto delta=fixture_plan(library,device,{q},"en_US");
    expect(delta.adds==0 && delta.removes==1,"Incremental sync did not reuse shared audio");
    {
        auto insufficient = delta;
        const auto replacement=std::find_if(insufficient.changes.begin(),insufficient.changes.end(),
            [](const Change& c){return !c.after.empty();});
        expect(replacement!=insufficient.changes.end(),"Capacity gate fixture lacks a staged write");
        replacement->after_bytes=refresh_device(device).free+device.cluster;
        bool rejected = false;
        try { apply_sync(library,insufficient,false); }
        catch (const std::exception&) { rejected = true; }
        expect(rejected && inspect_shuffle(sim).tracks.size()==2,"Capacity gate allowed an unsafe write");
    }
    const auto delta_backup=apply_sync(library,delta,false);
    discard_staging(delta);
    expect(inspect_shuffle(sim).tracks.size()==1 && read_text(preserved)=="preserved","Incremental sync damaged the device content");
    const auto remaining_stats=read_bytes(stats);
    expect(View(remaining_stats).u32(0)==1 && View(remaining_stats).u32(16)==5,"Play counts did not follow the retained track");
    auto readd=fixture_plan(library,device,{p,q},"en_US");
    apply_sync(library,readd,false); discard_staging(readd);
    const auto language=fixture_plan(library,device,{p,q},"zh_CN");
    expect(language.adds==0 && language.removes==0 && std::count_if(language.changes.begin(),language.changes.end(),[](const auto& c){return c.relative.extension()==L".wav";})==4,"Locale change recopied music or missed regenerated speech");
    const auto localized=apply_sync(library,language,false);
    discard_staging(language);
    const auto after=inspect_shuffle(sim);
    expect(after.tracks[0].relative==db.tracks[0].relative && after.tracks[0].id==db.tracks[0].id &&
           after.lists[1].id==db.lists[1].id,"Locale change did not update voice associations for reused audio");
    for (const auto& t:after.tracks) check_voice(sim/fs::u8path(voice_path(t.id,false)));
    for (const auto& list:after.lists) if (!list.master) check_voice(sim/fs::u8path(voice_path(list.id,true)));
    const auto warm=fixture_plan(library,device,{p,q},"zh_CN");
    expect(warm.changes.empty(),"Cached announcements were not reused on a second localized sync");
    discard_staging(warm);
    {
        // Two languages and every clip so far came from one load and one engine context.
        const auto used=engine.Statistics();
        expect(used.loads-before_load.loads==1 && used.initializations-before_load.initializations==1 &&
               used.generated-before_load.generated>=6,"The VoiceOver Kit was loaded or initialized more than once");
        // A fresh process with no kit plans the same sync from the cache without loading anything.
        expect(run_self(L"--cached-plan \""+library.root.wstring()+L"\" \""+sim.wstring()+L"\" \""+p.relative.wstring()+
                        L"\" \""+q.relative.wstring()+L"\"")==0,"A fully cached sync needed the VoiceOver Kit");
    }
    measure_incremental(library,root/L"Incremental Shuffle",p,q,aac_track->relative);
    check_apple_rebuild(library,root/L"iTunes-written Shuffle",p,q,aac_track->relative);
    auto interrupted=fixture_plan(library,device,{q},"en_US");
    const auto sd=sim/L"iPod_Control/iTunes/iTunesSD";
    const auto hash=sha256(sd);
    const auto index=sim/L"iPod_Control/iTunes/iTunesDB";
    const auto index_hash=sha256(index);
    HANDLE lock=CreateFileW(sd.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    expect(lock!=INVALID_HANDLE_VALUE,"Could not simulate a locked database");
    bool rejected=false;
    try { apply_sync(library,interrupted,false); }
    catch (const std::exception&) { rejected=true; }
    CloseHandle(lock);
    discard_staging(interrupted);
    expect(rejected && sha256(sd)==hash && sha256(index)==index_hash && inspect_shuffle(sim).tracks.size()==2,
        "Failed commit did not preserve the original database");
    expect(read_text(preserved)=="preserved","Recovery modified unrelated files");
    DeleteRequest remove_audio;
    remove_audio.music={edited.relative};
    expect(execute_delete(library,plan_delete(library,remove_audio),DeleteMusic::all).issues.empty(),
           "Could not recycle the selected track");
    expect(library.playlist(p.relative).tracks.size()==2 && fs::exists(a),"Track deletion did not update managed references safely");
    eject(device);
    std::cout << "Integration fixture: " << root.u8string() << '\n';
}
}  // namespace

int main(int argc, char** argv) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = 0;
    try {
        if (argc>2 && std::string_view(argv[1])=="--playlist-management") {
            playlist_management(fs::absolute(fs::u8path(argv[2])));
        } else if (argc>2 && std::string_view(argv[1])=="--capacity") {
            capacity_checks(fs::absolute(fs::u8path(argv[2])));
        } else if (argc>2 && std::string_view(argv[1])=="--conversion") {
            conversion_checks(fs::absolute(fs::u8path(argv[2])));
        } else if (argc>2 && std::string_view(argv[1])=="--low-space") {
            low_space_checks(fs::absolute(fs::u8path(argv[2])));
        } else if (argc>2 && std::string_view(argv[1])=="--compatibility") {
            shuffle_compatibility_checks(fs::absolute(fs::u8path(argv[2])));
        } else if (argc>2 && std::string_view(argv[1])=="--io") {
            io_checks(fs::absolute(fs::u8path(argv[2])));
        } else if (argc>4 && std::string_view(argv[1])=="--encode") {
            // Development check of the sync converter on a local file: SOURCE OUTPUT KBPS.
            int count=0;
            const auto wide=CommandLineToArgvW(GetCommandLineW(),&count);
            const fs::path source=wide[2], output=wide[3];
            const auto kbps=unsigned(std::stoul(argv[4]));
            LocalFree(wide);
            expect(!fs::exists(output),"The encode output already exists");
            const auto started=std::chrono::steady_clock::now();
            encode_aac(source,output,kbps);
            const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
            const auto out=inspect_media(output);
            try {
                const auto in=inspect_media(source);
                std::cout<<"source "<<in.bitrate<<" kbps "<<in.rate<<" Hz "<<in.milliseconds<<" ms ";
            } catch (const std::exception&) { std::cout<<"source (not a sync format) "; }
            std::cout<<fs::file_size(source)<<" bytes\n"
                     <<"output "<<out.bitrate<<" kbps "<<out.rate<<" Hz "<<out.milliseconds<<" ms "<<fs::file_size(output)
                     <<" bytes, kind "<<out.kind<<", encoded in "<<ms<<" ms\n";
        } else if (argc>2 && std::string_view(argv[1])=="--tone") {
            const auto file=fs::u8path(argv[2]);
            if (fs::exists(file)) throw std::runtime_error("Acceptance fixture already exists");
            stage_aac(file,true);
            const auto media=inspect_media(file);
            expect(media.kind==2 && media.milliseconds>=2900,"Generated hardware tone is not a playable AAC fixture");
        } else if (argc>2 && std::string_view(argv[1])=="--itl") {
            const auto i = read_itunes(fs::u8path(argv[2]));
            unsigned count=0;
            std::string order;
            for(const auto& p:i.playlists) {
                count+=unsigned(p.tracks.size());
                order+=p.id;
                for (const auto& t:p.tracks) order+=':'+t;
                order+='\n';
            }
            std::cout << "ITL: " << i.tracks.size() << " tracks, " << i.playlists.size() << " playlists, " << count << " ordered entries\n";
            std::cout << "Stored order digest: " << hash_text(order) << '\n';
        } else if(argc>5 && std::string_view(argv[1])=="--cached-plan") {
            // Child of the integration test: every announcement is cached, no kit is reachable.
            int count=0;
            const auto wide=CommandLineToArgvW(GetCommandLineW(),&count);
            expect(wide && count>5,"Could not read the child arguments");
            const fs::path library_root=wide[2], shuffle=wide[3], first=wide[4], second=wide[5];
            LocalFree(wide);
            auto& engine=voiceover::Engine::Shared();
            engine.Configure({library_root/L"no-kit",{},false});
            Library library(library_root);
            const auto device=simulated_shuffle(shuffle);
            const auto plan=fixture_plan(library,device,{library.playlist(first),library.playlist(second)},"zh_CN");
            discard_staging(plan);
            expect(plan.changes.empty() && engine.Statistics().searches==0 && !engine.Loaded() &&
                   !GetModuleHandleW(L"iPodVoiceOver.dll") && !GetModuleHandleW(L"CoreFoundation.dll"),
                   "A cached sync searched for or loaded the VoiceOver Kit");
            std::cout << "Cached announcements were used without loading the VoiceOver Kit\n";
        } else if(argc>3 && (std::string_view(argv[1])=="--portable-fixture" || std::string_view(argv[1])=="--portable-sync")) {
            int count=0;
            const auto wide=CommandLineToArgvW(GetCommandLineW(),&count);
            expect(wide && count>3,"Could not read the portable check arguments");
            const fs::path app=fs::absolute(wide[2]), shuffle=fs::absolute(wide[3]);
            LocalFree(wide);
            if (std::string_view(argv[1])=="--portable-fixture") portable_fixture(app,shuffle);
            else portable_sync(app,shuffle);
        } else if(argc>2 && std::string_view(argv[1])=="--engine-memory") {
            engine_memory(fs::absolute(fs::u8path(argv[2])));
        } else if(argc>2 && std::string_view(argv[1])=="--portable-digest") {
            int count=0;
            const auto wide=CommandLineToArgvW(GetCommandLineW(),&count);
            expect(wide && count>2,"Could not read the portable check arguments");
            const fs::path app=fs::absolute(wide[2]);
            LocalFree(wide);
            const auto digest=portable_digest(app);
            std::cout<<digest<<"digest "<<hash_text(digest)<<"\n";
        } else if(argc>2 && std::string_view(argv[1])=="--device") {
            const auto s=inspect_shuffle(fs::u8path(argv[2]));
            expect(!s.tracks.empty()&&!s.lists.empty(),"Empty shuffle snapshot");
            const auto bytes=read_bytes(fs::u8path(argv[2])/L"iPod_Control/iTunes/iTunesSD");
            expect(make_sd(read_sd(bytes))==bytes,"Fourth-generation playback database did not round-trip byte for byte");
            std::cout << "Snapshot: " << s.tracks.size() << " tracks, " << s.lists.size()
                      << " playlists; playback database matches byte for byte\n";
        } else exercise(argc>1 ? fs::u8path(argv[1]) : fs::current_path()/fs::u8path("TestRun-"+file_token()));
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n';result=1; }
    CoUninitialize();
    return result;
}
