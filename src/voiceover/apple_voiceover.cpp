#include "apple_voiceover.h"

#if !defined(_M_X64) && !defined(__x86_64__)
#error The verified Apple VoiceOver Kit ABI requires Windows x64.
#endif

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <limits>
#include <set>
#include <sstream>
#include <system_error>
#include <type_traits>

namespace voiceover {
namespace fs = std::filesystem;
namespace {

using CfRef = const void*;
using CfIndex = std::intptr_t;
using Status = std::int32_t;
using Release = void(WINAPI*)(CfRef);

constexpr std::uint32_t utf8_encoding = 0x08000100;
constexpr std::uint32_t tested_engine_version = 0x01438003;
constexpr std::uint32_t shuffle_sample_rate = 22050;
constexpr std::uint32_t pcm_offset = 4096;
constexpr wchar_t kit_dll[] = L"iPodVoiceOver.dll";
// Measured import closure of iPodVoiceOver.dll 1.43.128.3 (iTunes 12.13 layout). The two
// Microsoft runtime DLLs may instead come from System32.
constexpr const wchar_t* apple_closure[] = {L"CoreFoundation.dll", L"ASL.dll", L"objc.dll", L"libdispatch.dll",
                                            L"libicuuc.dll", L"libicuin.dll", L"icudt62.dll"};
constexpr const wchar_t* runtime_closure[] = {L"vcruntime140.dll", L"msvcp140.dll"};
// CoreFoundation reads these Unicode tables from CoreFoundation.resources beside it when it
// first processes text. Without them the first synthesis crashes, so they are checked
// before anything is loaded.
constexpr const wchar_t* core_resources[] = {L"CFCharacterSetBitmaps.bitmap", L"CFUniCharPropertyDatabase.data",
                                             L"CFUnicodeData-L.mapping"};

template <class Function>
Function Resolve(HMODULE module, const char* name) {
    const auto address = GetProcAddress(module, name);
    if (!address) throw std::runtime_error(std::string("missing export ") + name);
    static_assert(sizeof(Function) == sizeof(address));
    Function function;
    std::memcpy(&function, &address, sizeof(function));
    return function;
}

void Check(Status status, const char* name) {
    if (status != 0) {
        throw std::runtime_error(std::string(name) + " returned " + std::to_string(status));
    }
}

std::string Narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string SystemMessage(DWORD error) {
    wchar_t* buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, error, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), reinterpret_cast<wchar_t*>(&buffer), 0,
                   nullptr);
    std::wstring text = buffer ? buffer : L"";
    if (buffer) LocalFree(buffer);
    while (!text.empty() && std::iswspace(text.back())) text.pop_back();
    return Narrow(text) + " (error " + std::to_string(error) + ")";
}

std::wstring Lower(std::wstring text) {
    for (auto& c : text) c = wchar_t(std::towlower(c));
    return text;
}

fs::path ModulePath(HMODULE module) {
    std::wstring path(1024, L'\0');
    for (;;) {
        const auto n = GetModuleFileNameW(module, path.data(), DWORD(path.size()));
        if (!n) return {};
        if (n < path.size()) { path.resize(n); return path; }
        path.resize(path.size() * 2);
    }
}

bool SameDirectory(const fs::path& a, const fs::path& b) {
    return Lower(a.parent_path().lexically_normal().wstring()) == Lower(b.parent_path().lexically_normal().wstring());
}

fs::path SystemDirectory() {
    wchar_t buffer[MAX_PATH]{};
    const auto n = GetSystemDirectoryW(buffer, MAX_PATH);
    return n && n < MAX_PATH ? fs::path(buffer) : fs::path{};
}

// Names the measured dependencies that are absent beside the DLL, so a failed load can say
// what to copy or install instead of only "module not found".
std::string MissingDependencies(const fs::path& dll) {
    std::string missing;
    std::error_code ec;
    const auto dir = dll.parent_path();
    const auto add = [&](const wchar_t* name) { missing += (missing.empty() ? "" : ", ") + Narrow(name); };
    for (const auto* name : apple_closure)
        if (!fs::is_regular_file(dir / name, ec)) add(name);
    const auto system = SystemDirectory();
    for (const auto* name : runtime_closure)
        if (!fs::is_regular_file(dir / name, ec) && !fs::is_regular_file(system / name, ec)) add(name);
    return missing;
}

void AppendLittleEndian(std::vector<std::uint8_t>& wav, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        wav.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
}

void AppendTag(std::vector<std::uint8_t>& wav, std::string_view tag) {
    wav.insert(wav.end(), tag.begin(), tag.end());
}

double Sinc(double sample_distance) {
    constexpr double pi = 3.1415926535897932384626433832795;
    const double angle = pi * sample_distance;
    return angle == 0.0 ? 1.0 : std::sin(angle) / angle;
}

void AppendResampledPcm(std::vector<std::uint8_t>& wav, const std::uint8_t* pcm,
                        std::int64_t input_frames, std::uint64_t output_frames,
                        std::uint32_t engine_sample_rate) {
    // Windowed sinc interpolation for the measured mono source.
    constexpr std::int64_t radius = 16;
    for (std::uint64_t i = 0; i < output_frames; ++i) {
        const auto scaled = i * engine_sample_rate;
        const auto center = static_cast<std::int64_t>(scaled / shuffle_sample_rate);
        const auto fraction = static_cast<double>(scaled % shuffle_sample_rate) / shuffle_sample_rate;
        double weighted_sum = 0.0;
        double weight_sum = 0.0;
        const auto first = std::max<std::int64_t>(0, center - radius + 1);
        const auto last = std::min(input_frames - 1, center + radius);
        for (auto frame = first; frame <= last; ++frame) {
            const auto distance = static_cast<double>(center - frame) + fraction;
            const double weight = Sinc(distance) * Sinc(distance / radius);
            const int unsigned_sample = pcm[frame * 2] | (pcm[frame * 2 + 1] << 8);
            const int sample = unsigned_sample < 32768 ? unsigned_sample : unsigned_sample - 65536;
            weighted_sum += weight * sample;
            weight_sum += weight;
        }
        const auto sample = std::lround(weighted_sum / weight_sum);
        AppendLittleEndian(wav, static_cast<std::uint16_t>(std::clamp(sample, -32768L, 32767L)), 2);
    }
}

std::vector<std::uint8_t> MakeWav(const std::uint8_t* pcm, CfIndex byte_count,
                                  std::string_view language) {
    if (!pcm || byte_count <= 0 || byte_count % 2 != 0 ||
        byte_count > std::numeric_limits<std::uint32_t>::max() - pcm_offset) {
        throw std::runtime_error("VoiceOver returned an invalid PCM buffer");
    }
    // Measured with timed pauses on every voice in this kit version.
    const std::uint32_t engine_sample_rate = language == "ko_KR" ? 17000 : 16000;
    const auto input_frames = static_cast<std::uint64_t>(byte_count / 2);
    const auto output_frames = (input_frames * shuffle_sample_rate + engine_sample_rate / 2) /
                               engine_sample_rate;
    if (output_frames > (std::numeric_limits<std::uint32_t>::max() - pcm_offset) / 2) {
        throw std::runtime_error("VoiceOver output exceeds the WAV size limit");
    }
    const auto size = static_cast<std::uint32_t>(output_frames * 2);
    std::vector<std::uint8_t> wav;
    wav.reserve(pcm_offset + size);
    AppendTag(wav, "RIFF");
    AppendLittleEndian(wav, pcm_offset + size - 8, 4);
    AppendTag(wav, "WAVEfmt ");
    AppendLittleEndian(wav, 16, 4);              // fmt chunk bytes
    AppendLittleEndian(wav, 1, 2);               // PCM
    AppendLittleEndian(wav, 1, 2);               // mono
    AppendLittleEndian(wav, shuffle_sample_rate, 4);
    AppendLittleEndian(wav, shuffle_sample_rate * 2, 4); // bytes per second
    AppendLittleEndian(wav, 2, 2);               // block alignment
    AppendLittleEndian(wav, 16, 2);              // bits per sample
    AppendTag(wav, "FLLR");
    AppendLittleEndian(wav, 4044, 4);
    wav.resize(pcm_offset - 8, 0);
    AppendTag(wav, "data");
    AppendLittleEndian(wav, size, 4);
    AppendResampledPcm(wav, pcm, static_cast<std::int64_t>(input_frames), output_frames,
                       engine_sample_rate);
    return wav;
}

std::wstring ReadString(HKEY root, const wchar_t* subkey, const wchar_t* name) {
    DWORD bytes = 0;
    const DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_SUBKEY_WOW6464KEY;
    if (RegGetValueW(root, subkey, name, flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes < sizeof(wchar_t))
        return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey, name, flags, nullptr, value.data(), &bytes) != ERROR_SUCCESS) return {};
    value.resize(wcsnlen(value.c_str(), value.size()));
    return value;
}

// Install folders recorded by Apple installers on this PC (read-only): the VoiceOver Kit's
// Windows Installer entry, then iTunes, then the iPod helper folder.
std::vector<fs::path> RegistryDirectories() {
    std::vector<fs::path> out;
    constexpr wchar_t uninstall[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, uninstall, 0, KEY_READ | KEY_WOW64_64KEY, &key) == ERROR_SUCCESS) {
        wchar_t name[256];
        for (DWORD i = 0;; ++i) {
            DWORD length = 256;
            const auto status = RegEnumKeyExW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr);
            if (status == ERROR_NO_MORE_ITEMS) break;
            if (status != ERROR_SUCCESS) continue;
            if (ReadString(key, name, L"DisplayName") != L"VoiceOver Kit") continue;
            if (ReadString(key, name, L"Publisher").rfind(L"Apple", 0) != 0) continue;
            const auto location = ReadString(key, name, L"InstallLocation");
            if (!location.empty()) out.emplace_back(location);
        }
        RegCloseKey(key);
    }
    const auto itunes = ReadString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Apple Computer, Inc.\\iTunes", L"InstallDir");
    if (!itunes.empty()) out.emplace_back(itunes);
    const auto ipod = ReadString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Apple Computer, Inc.\\iPod\\AppPaths", L"InstallDir");
    if (!ipod.empty()) out.push_back(fs::path(ipod) / L"bin");
    return out;
}

fs::path ProgramFiles() {
    for (const auto* name : {L"ProgramW6432", L"ProgramFiles"}) {
        wchar_t buffer[MAX_PATH]{};
        const auto n = GetEnvironmentVariableW(name, buffer, MAX_PATH);
        if (n && n < MAX_PATH) return buffer;
    }
    return {};
}

// Returns the subject name of a valid Authenticode signature, or an empty string with the
// failure in *reason. Offline only: no revocation or URL retrieval.
std::wstring Signer(const fs::path& file, std::string* reason) {
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof(info);
    info.pcwszFilePath = file.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    std::wstring name;
    if (status == ERROR_SUCCESS) {
        const auto provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        const auto signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        const auto cert = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        if (cert && cert->pCert) {
            wchar_t buffer[256]{};
            CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, buffer, 256);
            name = buffer;
        }
    } else if (reason) {
        *reason = "signature not valid: " + SystemMessage(DWORD(status));
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    return name;
}

// Points TMP and TEMP at a private folder while the kit loads, then restores them. The
// engine unpacks its pronunciation rules into the temporary folder during initialization.
class TemporaryFolder {
public:
    explicit TemporaryFolder(const fs::path& root) {
        if (root.empty()) return;
        std::error_code ec;
        const auto self = GetCurrentProcessId();
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            const auto name = it->path().filename().wstring();
            if (name.empty() || name.find_first_not_of(L"0123456789") != name.npos) continue;
            const auto pid = DWORD(std::wcstoul(name.c_str(), nullptr, 10));
            if (pid == self || Running(pid)) continue;
            std::error_code ignored;
            fs::remove_all(it->path(), ignored);
        }
        const auto folder = root / std::to_wstring(self);
        fs::create_directories(folder, ec);
        if (ec) return;
        for (const auto* name : {L"TMP", L"TEMP"}) {
            wchar_t buffer[32768];
            const auto n = GetEnvironmentVariableW(name, buffer, 32768);
            saved_.push_back({name, n && n < 32768 ? std::optional<std::wstring>(buffer) : std::nullopt});
            SetEnvironmentVariableW(name, folder.c_str());
        }
    }
    ~TemporaryFolder() {
        for (const auto& [name, value] : saved_) SetEnvironmentVariableW(name, value ? value->c_str() : nullptr);
    }
    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;

private:
    static bool Running(DWORD pid) {
        const auto process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (!process) return GetLastError() == ERROR_ACCESS_DENIED;
        const bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
        CloseHandle(process);
        return alive;
    }
    std::vector<std::pair<const wchar_t*, std::optional<std::wstring>>> saved_;
};

}  // namespace

const char* SourceName(Source source) {
    switch (source) {
    case Source::portable: return "portable folder";
    case Source::registry: return "registry";
    case Source::default_path: return "default install folder";
    case Source::user_path: return "chosen location";
    }
    return "unknown";
}

namespace {
std::string Summarize(const std::vector<Attempt>& attempts) {
    for (const auto& a : attempts)
        if (a.reason != "not found")
            return a.reason + " (" + Narrow(a.candidate.dll.wstring()) + ")";
    return "No Apple VoiceOver Kit was found in the portable VoiceOver folder, the registry or the default install folders";
}
}  // namespace

Unavailable::Unavailable(std::vector<Attempt> attempts)
    : std::runtime_error(Summarize(attempts)), attempts_(std::move(attempts)) {}

std::string Unavailable::summary() const {
    return Summarize(attempts_);
}

std::string Unavailable::report() const {
    std::string out;
    for (const auto& a : attempts_)
        out += std::string(SourceName(a.candidate.source)) + ": " + Narrow(a.candidate.dll.wstring()) + ": " + a.reason + "\n";
    return out;
}

fs::path ExecutableDirectory() {
    return ModulePath(nullptr).parent_path();
}

fs::path PortableDirectory(const fs::path& root) {
    return (root.empty() ? ExecutableDirectory() : root) / L"VoiceOver";
}

std::vector<Candidate> Candidates(const Options& options) {
    std::vector<Candidate> out;
    std::set<std::wstring> seen;
    const auto add = [&](fs::path dll, Source source) {
        if (dll.empty()) return;
        dll = dll.lexically_normal();
        if (seen.insert(Lower(dll.wstring())).second) out.push_back({dll, source});
    };
    add(PortableDirectory(options.portable_root) / kit_dll, Source::portable);
    if (options.system_search) {
        for (const auto& dir : RegistryDirectories()) add(dir / kit_dll, Source::registry);
        const auto program_files = ProgramFiles();
        if (!program_files.empty()) {
            add(program_files / L"iTunes" / kit_dll, Source::default_path);
            add(program_files / L"iPod" / L"bin" / kit_dll, Source::default_path);
        }
    }
    if (!options.user_dll.empty())
        add(options.user_dll.is_absolute() ? options.user_dll : ExecutableDirectory() / options.user_dll, Source::user_path);
    return out;
}

// A loaded and initialized kit. Construction performs the full check: dependencies,
// exports, engine version, engine initialization and the supported-language list.
struct Engine::Kit {
    HMODULE module = nullptr;
    void* context = nullptr;
    fs::path core;
    std::vector<std::string> languages;

    Status(WINAPI* close)(void*) = nullptr;
    Status(WINAPI* detect)(void*, CfRef, CfRef, CfRef, CfRef*) = nullptr;
    Status(WINAPI* is_supported)(void*, CfRef) = nullptr;
    Status(WINAPI* generate)(void*, CfRef, CfRef, CfRef, CfRef*) = nullptr;
    Release release = nullptr;
    CfRef(WINAPI* create_string)(CfRef, const char*, std::uint32_t) = nullptr;
    unsigned char(WINAPI* get_string)(CfRef, char*, CfIndex, std::uint32_t) = nullptr;
    const std::uint8_t*(WINAPI* get_bytes)(CfRef) = nullptr;
    CfIndex(WINAPI* get_length)(CfRef) = nullptr;

    Kit(const fs::path& dll, Stats& stats) {
        if (!dll.is_absolute()) throw std::invalid_argument("Pass an absolute path to iPodVoiceOver.dll");
        std::string absent;
        std::error_code ec;
        for (const auto* name : core_resources)
            if (!fs::is_regular_file(dll.parent_path() / L"CoreFoundation.resources" / name, ec))
                absent += (absent.empty() ? "" : ", ") + Narrow(name);
        if (!absent.empty()) throw std::runtime_error("missing CoreFoundation.resources\\" + absent);
        ++stats.loads;
        module = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) {
            const auto error = GetLastError();
            if (error == ERROR_MOD_NOT_FOUND) {
                const auto missing = MissingDependencies(dll);
                throw std::runtime_error(missing.empty() ? "a dependency of iPodVoiceOver.dll could not be loaded"
                                                         : "missing " + missing);
            }
            if (error == ERROR_BAD_EXE_FORMAT) throw std::runtime_error("not a Windows x64 DLL");
            throw std::runtime_error("cannot load iPodVoiceOver.dll: " + SystemMessage(error));
        }
        try {
            Open(dll, stats);
        } catch (...) {
            Shutdown();
            throw;
        }
    }
    ~Kit() { Shutdown(); }
    Kit(const Kit&) = delete;
    Kit& operator=(const Kit&) = delete;

    void Shutdown() {
        if (context && close) close(context);
        context = nullptr;
        if (module) FreeLibrary(module);
        module = nullptr;
    }

    void Open(const fs::path& dll, Stats& stats) {
        const auto core_module = GetModuleHandleW(L"CoreFoundation.dll");
        if (!core_module) throw std::runtime_error("Apple CoreFoundation did not load with iPodVoiceOver.dll");
        core = ModulePath(core_module);
        // A kit must use the CoreFoundation beside it. Another copy can remain loaded after a
        // failed attempt elsewhere; mixing the two is not supported.
        if (!SameDirectory(core, dll))
            throw std::runtime_error("CoreFoundation.dll from another folder is already loaded (" + Narrow(core.wstring()) +
                                     "); restart iPod Manager to use this location");

        const auto version = Resolve<Status(WINAPI*)(std::uint32_t*)>(module, "VVViTSLGetVersionNumber");
        close = Resolve<Status(WINAPI*)(void*)>(module, "VVViTSLClose");
        const auto initialize = Resolve<Status(WINAPI*)(void**)>(module, "VVViTSLInitialize");
        const auto supported = Resolve<Status(WINAPI*)(void*, CfRef*)>(module, "VVViTSLCopySupportedLanguages");
        detect = Resolve<decltype(detect)>(module, "VVViTSLCopyLanguageForString");
        is_supported = Resolve<decltype(is_supported)>(module, "VVViTSLIsSupportedLanguage");
        generate = Resolve<decltype(generate)>(module, "VVViTSLGeneratePCM");
        release = Resolve<Release>(core_module, "CFRelease");
        create_string = Resolve<decltype(create_string)>(core_module, "CFStringCreateWithCString");
        get_string = Resolve<decltype(get_string)>(core_module, "CFStringGetCString");
        get_bytes = Resolve<decltype(get_bytes)>(core_module, "CFDataGetBytePtr");
        get_length = Resolve<decltype(get_length)>(core_module, "CFDataGetLength");
        const auto array_count = Resolve<CfIndex(WINAPI*)(CfRef)>(core_module, "CFArrayGetCount");
        const auto array_value = Resolve<CfRef(WINAPI*)(CfRef, CfIndex)>(core_module, "CFArrayGetValueAtIndex");

        std::uint32_t build = 0;
        Check(version(&build), "VVViTSLGetVersionNumber");
        if (build != tested_engine_version) {
            std::ostringstream text;
            text << "unsupported VoiceOver engine version 0x" << std::hex << build << " (verified: 0x" << tested_engine_version << ")";
            throw std::runtime_error(text.str());
        }
        ++stats.initializations;
        Check(initialize(&context), "VVViTSLInitialize");
        if (!context) throw std::runtime_error("VVViTSLInitialize returned no engine context");

        CfRef list = nullptr;
        Check(supported(context, &list), "VVViTSLCopySupportedLanguages");
        if (!list) throw std::runtime_error("the engine returned no language list");
        const std::unique_ptr<const void, Release> owned(list, release);
        for (CfIndex i = 0, n = array_count(list); i < n; ++i) {
            char id[64]{};
            if (get_string(array_value(list, i), id, sizeof(id), utf8_encoding)) languages.emplace_back(id);
        }
        if (languages.empty()) throw std::runtime_error("the engine reported no voice languages; its resources may be missing");
    }

    Announcement Generate(std::string_view text_utf8, std::string_view language, bool detect_only = false) {
        if (text_utf8.empty() || text_utf8.find('\0') != text_utf8.npos || text_utf8.find('\x1b') != text_utf8.npos) {
            throw std::invalid_argument("VoiceOver requires nonempty plain UTF-8 text");
        }
        if (language.find('\0') != language.npos) throw std::invalid_argument("Invalid VoiceOver language identifier");
        using Object = std::unique_ptr<const void, Release>;
        const std::string text_copy(text_utf8);
        const std::string locale(language.empty() ? "en_US" : language);
        const Object text(create_string(nullptr, text_copy.c_str(), utf8_encoding), release);
        const Object preferred(create_string(nullptr, locale.c_str(), utf8_encoding), release);
        if (!text || !preferred) throw std::invalid_argument("Could not decode the supplied UTF-8 text or language");

        Object detected(nullptr, release);
        if (language.empty()) {
            CfRef result = nullptr;
            const auto status = detect(context, text.get(), preferred.get(), nullptr, &result);
            detected.reset(result);
            Check(status, "VVViTSLCopyLanguageForString");
            if (!detected) throw std::runtime_error("VoiceOver did not return a language");
        }
        const auto selected = detected ? detected.get() : preferred.get();
        Check(is_supported(context, selected), "VVViTSLIsSupportedLanguage");
        char language_id[64]{};
        if (!get_string(selected, language_id, sizeof(language_id), utf8_encoding)) {
            throw std::runtime_error("VoiceOver returned an unreadable language identifier");
        }
        if (detect_only) return {language_id, {}};
        CfRef output = nullptr;
        const auto status = generate(context, text.get(), selected, nullptr, &output);
        const Object pcm(output, release);
        Check(status, "VVViTSLGeneratePCM");
        if (!pcm) throw std::runtime_error("VoiceOver did not return PCM");
        return {language_id, MakeWav(get_bytes(pcm.get()), get_length(pcm.get()), language_id)};
    }
};

Engine::Engine() = default;
Engine::~Engine() = default;

Engine& Engine::Shared() {
    // Never destroyed: the Apple libraries keep threads of their own, so the module stays
    // loaded until the process exits instead of being released during static teardown.
    static Engine* engine = new Engine();
    return *engine;
}

void Engine::Configure(Options options) {
    const std::lock_guard<std::mutex> lock(mutex_);
    options_ = std::move(options);
}

Options Engine::Configuration() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return options_;
}

void Engine::LoadLocked() {
    if (kit_) return;
    ++stats_.searches;
    const TemporaryFolder temporary(options_.temp_root);
    std::vector<Attempt> attempts;
    for (auto& candidate : Candidates(options_)) {
        std::error_code ec;
        if (!fs::is_regular_file(candidate.dll, ec)) {
            attempts.push_back({candidate, "not found"});
            continue;
        }
        try {
            kit_ = std::make_unique<Kit>(candidate.dll, stats_);
            location_ = candidate;
            return;
        } catch (const std::exception& e) {
            attempts.push_back({candidate, e.what()});
        }
    }
    throw Unavailable(std::move(attempts));
}

void Engine::Load() {
    const std::lock_guard<std::mutex> lock(mutex_);
    LoadLocked();
}

Announcement Engine::Generate(std::string_view text_utf8, std::string_view language) {
    const std::lock_guard<std::mutex> lock(mutex_);
    LoadLocked();
    auto announcement = kit_->Generate(text_utf8, language);
    ++stats_.generated;
    return announcement;
}

std::string Engine::Detect(std::string_view text_utf8) {
    const std::lock_guard<std::mutex> lock(mutex_);
    LoadLocked();
    return kit_->Generate(text_utf8, {}, true).language;
}

bool Engine::Loaded() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return kit_ != nullptr;
}

std::optional<Candidate> Engine::Location() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return location_;
}

std::vector<std::string> Engine::Languages() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return kit_ ? kit_->languages : std::vector<std::string>{};
}

Stats Engine::Statistics() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

Announcement GenerateAnnouncement(const fs::path& installed_dll, std::string_view text_utf8, std::string_view language) {
    static std::mutex single_shot;
    const std::lock_guard<std::mutex> lock(single_shot);
    Stats unused;
    Engine::Kit kit(installed_dll, unused);
    return kit.Generate(text_utf8, language);
}

std::optional<Installer> FindInstaller(const fs::path& root, std::string* rejected) {
    const auto base = root.empty() ? ExecutableDirectory() : root;
    for (const auto& dir : {PortableDirectory(base) / L"Installer", base}) {
        std::error_code ec;
        std::vector<fs::path> packages;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            const auto name = Lower(it->path().filename().wstring());
            if (it->is_regular_file(ec) && name.rfind(L"ipodvoiceover", 0) == 0 && name.size() > 4 && name.compare(name.size() - 4, 4, L".msi") == 0)
                packages.push_back(it->path());
        }
        std::sort(packages.begin(), packages.end());
        for (const auto& package : packages) {
            std::string reason;
            const auto signer = Signer(package, &reason);
            if (signer == L"Apple Inc.") {
                wchar_t system[MAX_PATH]{};
                GetSystemDirectoryW(system, MAX_PATH);
                return Installer{package, (fs::path(system) / L"msiexec.exe").wstring(), L"/i \"" + package.wstring() + L"\""};
            }
            if (rejected)
                *rejected = Narrow(package.filename().wstring()) + ": " +
                            (reason.empty() ? "signed by " + Narrow(signer) + ", not Apple Inc." : reason);
        }
    }
    return std::nullopt;
}

unsigned long RunInstaller(const Installer& installer, void* owner_window) {
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.hwnd = static_cast<HWND>(owner_window);
    info.lpVerb = L"open";
    info.lpFile = installer.command.c_str();
    info.lpParameters = installer.arguments.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) throw std::runtime_error("Could not start the installer: " + SystemMessage(GetLastError()));
    if (!info.hProcess) return 0;
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return code;
}

}  // namespace voiceover
