// Development probe for the real Apple VoiceOver Kit; not part of the application.
//
//   voiceover_probe installed [wav-folder]
//       No portable folder. Expects the kit through the registry or default folders.
//   voiceover_probe portable <root> [--isolate <work-folder>] [wav-folder]
//       Loads <root>\VoiceOver and requires every Apple and runtime module from there.
//       --isolate first gives this process an empty private registry (RegLoadAppKey and
//       RegOverridePredefKey; the system registry is not touched) and environment variables
//       that point to no Apple folder, then reports any registry key or file the kit wrote.
//
// Every mode generates a sample in every supported language, checks automatic language
// selection and a call from a second thread, and requires one load and one engine
// initialization. Exit code 77 means no kit was available.
#include "voiceover/apple_voiceover.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using voiceover::Engine;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  ok    " : "  FAIL  ") << what << '\n';
    if (!ok) ++failures;
}

std::string utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

const std::map<std::string, std::string> samples = {
    {"cs", "Dobrý den, toto je zkouška hlasu."}, {"da", "Hej, dette er en stemmeprøve."},
    {"de", "Hallo, dies ist ein Sprachtest."}, {"el", "Γεια σας, αυτή είναι μια δοκιμή φωνής."},
    {"en", "Hello, this is a voice test."}, {"es", "Hola, esta es una prueba de voz."},
    {"fi", "Hei, tämä on äänitesti."}, {"fr", "Bonjour, ceci est un test de voix."},
    {"hu", "Helló, ez egy hangpróba."}, {"it", "Ciao, questa è una prova vocale."},
    {"ja", "こんにちは、これは音声テストです。"}, {"ko", "안녕하세요. 음성 실험입니다."},
    {"nl", "Hallo, dit is een spraaktest."}, {"no", "Hei, dette er en stemmetest."},
    {"nb", "Hei, dette er en stemmetest."}, {"pl", "Dzień dobry, to jest test głosu."},
    {"pt", "Olá, este é um teste de voz."}, {"ru", "Здравствуйте, это проверка голоса."},
    {"sv", "Hej, det här är ett rösttest."}, {"tr", "Merhaba, bu bir ses denemesidir."},
    {"zh_CN", "你好，这是苹果语音测试。"}, {"zh_TW", "你好，這是蘋果語音測試。"},
    {"zh_HK", "你好，呢個係語音測試。"}, {"yue_CN", "你好，呢個係語音測試。"},
    {"sk", "Dobrý deň, toto je skúška hlasu."}, {"ro", "Bună ziua, acesta este un test de voce."},
    {"th", "สวัสดี นี่คือการทดสอบเสียง"}};

std::string sample(const std::string& language) {
    if (const auto it = samples.find(language); it != samples.end()) return it->second;
    if (const auto it = samples.find(language.substr(0, 2)); it != samples.end()) return it->second;
    return "iPod shuffle 1 2 3";
}

// Validates the shuffle WAV layout and returns the duration in milliseconds, or -1.
long long wav_ms(const std::vector<std::uint8_t>& w) {
    const auto u32 = [&](std::size_t at) { return std::uint32_t(w[at] | w[at + 1] << 8 | w[at + 2] << 16 | std::uint32_t(w[at + 3]) << 24); };
    if (w.size() < 4104 || std::memcmp(w.data(), "RIFF", 4) || std::memcmp(w.data() + 8, "WAVE", 4) || u32(4) + 8 != w.size()) return -1;
    if (u32(24) != 22050 || w[22] != 1 || w[34] != 16 || std::memcmp(w.data() + 4088, "data", 4)) return -1;
    const auto bytes = u32(4092);
    bool audible = false;
    for (std::size_t i = 4096; i + 1 < w.size() && !audible; i += 2) audible = std::int16_t(w[i] | w[i + 1] << 8) != 0;
    return audible && bytes ? bytes / 2 * 1000ll / 22050 : -1;
}

constexpr const wchar_t* modules[] = {L"iPodVoiceOver.dll", L"CoreFoundation.dll", L"ASL.dll", L"objc.dll",
                                      L"libdispatch.dll", L"libicuuc.dll", L"libicuin.dll", L"icudt62.dll",
                                      L"vcruntime140.dll", L"msvcp140.dll"};

fs::path module_path(const wchar_t* name) {
    const auto h = GetModuleHandleW(name);
    if (!h) return {};
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(h, path, MAX_PATH);
    return path;
}

HKEY isolated = nullptr;

void isolate(const fs::path& work) {
    fs::create_directories(work);
    const auto hive = work / L"private.hiv";
    fs::remove(hive);
    LONG status = RegLoadAppKeyW(hive.c_str(), &isolated, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0);
    if (status != ERROR_SUCCESS) throw std::runtime_error("RegLoadAppKey failed: " + std::to_string(status));
    const std::pair<HKEY, const wchar_t*> roots[] = {{HKEY_LOCAL_MACHINE, L"HKLM"}, {HKEY_CURRENT_USER, L"HKCU"},
                                                     {HKEY_CLASSES_ROOT, L"HKCR"}, {HKEY_USERS, L"HKU"}};
    for (const auto& [root, name] : roots) {
        HKEY sub = nullptr;
        RegCreateKeyExW(isolated, name, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &sub, nullptr);
        status = RegOverridePredefKey(root, sub);
        if (status != ERROR_SUCCESS) throw std::runtime_error("RegOverridePredefKey failed: " + std::to_string(status));
        RegCloseKey(sub);
    }
    wchar_t windows[MAX_PATH]{}, system[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    GetSystemDirectoryW(system, MAX_PATH);
    SetEnvironmentVariableW(L"PATH", (std::wstring(system) + L";" + windows).c_str());
    const auto absent = (work / L"absent").wstring();
    for (const auto* name : {L"ProgramFiles", L"ProgramW6432", L"ProgramFiles(x86)", L"CommonProgramFiles",
                             L"CommonProgramW6432", L"CommonProgramFiles(x86)", L"ProgramData", L"ALLUSERSPROFILE"})
        SetEnvironmentVariableW(name, absent.c_str());
    const auto profile = work / L"profile";
    for (const auto* name : {L"APPDATA", L"LOCALAPPDATA", L"TEMP", L"TMP", L"USERPROFILE"}) {
        fs::create_directories(profile / name);
        SetEnvironmentVariableW(name, (profile / name).wstring().c_str());
    }
}

void dump(HKEY key, const std::wstring& path, std::vector<std::string>& out) {
    wchar_t name[512];
    for (DWORD i = 0;; ++i) {
        DWORD n = 512;
        if (RegEnumValueW(key, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        out.push_back(utf8(path + L" : " + name));
    }
    for (DWORD i = 0;; ++i) {
        DWORD n = 512;
        if (RegEnumKeyExW(key, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY sub = nullptr;
        if (RegOpenKeyExW(key, name, 0, KEY_READ, &sub) != ERROR_SUCCESS) continue;
        const auto child = path + L"\\" + name;
        // The four override roots themselves are created by the probe.
        if (!path.empty()) out.push_back(utf8(child));
        dump(sub, child, out);
        RegCloseKey(sub);
    }
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::cout << std::unitbuf;
    if (argc < 2) { std::cerr << "usage: voiceover_probe installed|portable ...\n"; return 2; }
    const std::wstring mode = argv[1];
    if (mode == L"installer" && argc > 3) {
        // voiceover_probe installer <work-folder> <Apple-signed file>: only an Apple-signed
        // iPodVoiceOver*.msi is offered. Nothing is run.
        const fs::path work = fs::absolute(argv[2]), apple = fs::absolute(argv[3]);
        wchar_t system[MAX_PATH]{};
        GetSystemDirectoryW(system, MAX_PATH);
        const auto place = [&](const fs::path& root, const fs::path& from) {
            const auto to = root / L"VoiceOver" / L"Installer" / L"iPodVoiceOver64.msi";
            fs::create_directories(to.parent_path());
            if (from.empty()) std::ofstream(to, std::ios::binary).write(std::string(4096, '\0').data(), 4096);
            else fs::copy_file(from, to, fs::copy_options::overwrite_existing);
            return root;
        };
        std::string rejected;
        check(!voiceover::FindInstaller(place(work / L"unsigned", {}), &rejected) && rejected.find("signature not valid") != std::string::npos,
              "unsigned package rejected: " + rejected);
        rejected.clear();
        check(!voiceover::FindInstaller(place(work / L"other", fs::path(system) / L"msvcp140.dll"), &rejected) &&
                  rejected.find("not Apple Inc.") != std::string::npos,
              "package from another publisher rejected: " + rejected);
        check(!voiceover::FindInstaller(work / L"empty").has_value(), "no package, no installer");
        const auto found = voiceover::FindInstaller(place(work / L"apple", apple));
        check(found && found->package.filename() == L"iPodVoiceOver64.msi" &&
                  found->arguments == L"/i \"" + found->package.wstring() + L"\"" &&
                  fs::path(found->command).filename() == L"msiexec.exe",
              "Apple-signed package offered through msiexec /i");
        std::cout << (failures ? "FAILED" : "PASSED") << '\n';
        return failures ? 1 : 0;
    }
    voiceover::Options options;
    fs::path wav_dir, isolate_dir;
    int next = 2;
    if (mode == L"portable") {
        if (argc < 3) return 2;
        options.portable_root = fs::absolute(argv[2]);
        next = 3;
        if (argc > 4 && std::wstring(argv[3]) == L"--isolate") { isolate_dir = fs::absolute(argv[4]); next = 5; }
    } else {
        // An empty portable root keeps the executable's folder out of the search.
        options.portable_root = fs::temp_directory_path() / L"voiceover-probe-no-portable";
    }
    if (argc > next) wav_dir = fs::absolute(argv[next]);
    if (!wav_dir.empty()) fs::create_directories(wav_dir);

    for (const auto* name : modules)
        if (std::wstring(name).rfind(L"vc", 0) && std::wstring(name).rfind(L"msvcp", 0))
            check(!GetModuleHandleW(name), "not loaded before the first request: " + utf8(name));
    if (!isolate_dir.empty()) {
        options.system_search = false;
        isolate(isolate_dir);
        std::cout << "Isolated: private empty registry for HKLM, HKCU, HKCR and HKU; no Program Files or AppData paths\n";
    }
    auto& engine = Engine::Shared();
    engine.Configure(options);

    const auto start = std::chrono::steady_clock::now();
    try {
        engine.Load();
    } catch (const voiceover::Unavailable& e) {
        std::cout << "Unavailable: " << e.summary() << '\n' << e.report();
        return mode == L"installed" ? 77 : 1;
    }
    const auto load_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    const auto where = *engine.Location();
    std::cout << "Loaded from " << utf8(where.dll.wstring()) << " (" << voiceover::SourceName(where.source) << ") in "
              << load_ms << " ms\n";
    check(where.source == (mode == L"portable" ? voiceover::Source::portable : voiceover::Source::registry),
          std::string("found through the ") + (mode == L"portable" ? "portable folder" : "registry"));
    const auto kit_dir = where.dll.parent_path();
    for (const auto* name : modules) {
        const auto path = module_path(name);
        std::cout << "    " << utf8(name) << " -> " << (path.empty() ? "(not loaded)" : utf8(path.wstring())) << '\n';
        const bool apple = std::wstring(name).rfind(L"vc", 0) && std::wstring(name).rfind(L"msvcp", 0);
        if (apple) check(!path.empty() && path.parent_path() == kit_dir, "Apple module from the kit folder: " + utf8(name));
        else if (mode == L"portable") check(!path.empty() && path.parent_path() == kit_dir, "runtime from the portable folder: " + utf8(name));
    }

    const auto languages = engine.Languages();
    std::cout << languages.size() << " supported languages\n";
    check(languages.size() >= 29, "29 or more voice languages reported");
    unsigned voiced = 0;
    for (const auto& language : languages) {
        const auto t0 = std::chrono::steady_clock::now();
        try {
            const auto a = engine.Generate(sample(language), language);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            const auto length = wav_ms(a.wav);
            std::printf("    %-6s %5lld ms audio  %4lld ms to generate  %s\n", language.c_str(), length, ms, a.language.c_str());
            if (length > 300 && a.language == language) ++voiced;
            if (!wav_dir.empty()) std::ofstream(wav_dir / fs::u8path(language + ".wav"), std::ios::binary)
                                      .write(reinterpret_cast<const char*>(a.wav.data()), std::streamsize(a.wav.size()));
        } catch (const std::exception& e) {
            std::cout << "    " << language << " failed: " << e.what() << '\n';
        }
    }
    check(voiced == languages.size(), std::to_string(voiced) + " of " + std::to_string(languages.size()) + " languages produced valid speech");

    const std::pair<const char*, const char*> automatic[] = {
        {"Deep Purple, Burn", "en_US"}, {"你好，这是苹果语音测试。", "zh_CN"}, {"안녕하세요. 음성 실험입니다.", "ko_KR"}};
    for (const auto& [text, expected] : automatic) {
        const auto a = engine.Generate(text);
        check(a.language == expected && wav_ms(a.wav) > 300, std::string("automatic language ") + a.language + " for " + text);
    }
    std::string thread_language;
    std::thread([&] { thread_language = engine.Generate("Generated on a second thread", "en_US").language; }).join();
    check(thread_language == "en_US", "generation from a second thread");

    const auto stats = engine.Statistics();
    std::cout << "Searches " << stats.searches << ", loads " << stats.loads << ", initializations " << stats.initializations
              << ", announcements " << stats.generated << '\n';
    check(stats.loads == 1 && stats.initializations == 1, "one DLL load and one engine initialization for all announcements");

    if (isolated) {
        std::vector<std::string> written;
        dump(isolated, L"", written);
        std::cout << "Registry keys and values written in the private registry: " << written.size() << '\n';
        for (const auto& line : written) std::cout << "    " << line << '\n';
        unsigned files = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(isolate_dir / L"profile", ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec)) { ++files; std::cout << "    file " << utf8(it->path().wstring()) << '\n'; }
        std::cout << "Files written under the substitute profile folders: " << files << '\n';
    }
    std::cout << (failures ? "FAILED" : "PASSED") << '\n';
    return failures ? 1 : 0;
}
