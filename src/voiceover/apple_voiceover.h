#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace voiceover {

struct Announcement {
    std::string language;
    std::vector<std::uint8_t> wav;
};

// Where a kit location came from. Candidates are tried in this order.
enum class Source { portable, registry, default_path, user_path };
const char* SourceName(Source source);

struct Candidate {
    std::filesystem::path dll;
    Source source = Source::portable;
};

// A location that was tried and the reason it was not usable.
struct Attempt {
    Candidate candidate;
    std::string reason;
};

// No location held a working kit. Carries one attempt per location that was checked.
class Unavailable : public std::runtime_error {
public:
    explicit Unavailable(std::vector<Attempt> attempts);
    const std::vector<Attempt>& attempts() const { return attempts_; }
    // The most useful single reason: the first location that existed but failed to load,
    // otherwise that no kit was found.
    std::string summary() const;
    // One line per attempt, for logs.
    std::string report() const;

private:
    std::vector<Attempt> attempts_;
};

struct Options {
    // Folder that holds the portable "VoiceOver" folder; empty means the executable's folder.
    std::filesystem::path portable_root;
    // iPodVoiceOver.dll chosen earlier by the user, tried last. Relative paths are resolved
    // against the executable's folder.
    std::filesystem::path user_dll;
    // Registry entries and default install folders. Tests turn this off to model a PC
    // without an installed kit.
    bool system_search = true;
    // Folder for the pronunciation files the engine unpacks while it loads (about 3 MB,
    // deleted by the engine when the process exits). A subfolder per process is used and
    // folders left by processes that ended abnormally are removed. Empty keeps the system
    // temporary folder.
    std::filesystem::path temp_root;
};

std::filesystem::path ExecutableDirectory();
// <root>\VoiceOver, the portable kit folder.
std::filesystem::path PortableDirectory(const std::filesystem::path& root = {});

// The ordered locations to try: portable folder, registry, default install folders, then
// the user's choice. Reads only the named registry values; never scans the disk.
std::vector<Candidate> Candidates(const Options& options);

struct Stats {
    unsigned searches = 0;         // location passes
    unsigned loads = 0;            // LoadLibraryExW calls
    unsigned initializations = 0;  // VVViTSLInitialize calls
    unsigned generated = 0;        // announcements produced
};

// The process-wide Apple engine. Nothing is located or loaded until the first Generate or
// Load. After a successful load the module and engine context are reused for the life of
// the process. A failed search is not remembered, so the next request searches again (for
// example after the kit was installed). All members are thread-safe; calls are serialized.
class Engine {
public:
    static Engine& Shared();
    ~Engine();

    // Applies to the next search. Has no effect once a kit is loaded.
    void Configure(Options options);
    Options Configuration() const;

    // Loads the kit on first use. Throws Unavailable when no location works, and
    // std::runtime_error or std::invalid_argument for a failed generation.
    Announcement Generate(std::string_view text_utf8, std::string_view language = {});
    // The language the engine picks for text, as Generate does without a language (en_US
    // preferred). Loads the kit on first use.
    std::string Detect(std::string_view text_utf8);
    // Searches and loads now if needed. Throws Unavailable.
    void Load();

    bool Loaded() const;
    std::optional<Candidate> Location() const;
    std::vector<std::string> Languages() const;
    Stats Statistics() const;

    struct Kit;

private:
    Engine();
    void LoadLocked();

    mutable std::mutex mutex_;
    Options options_;
    std::unique_ptr<Kit> kit_;
    std::optional<Candidate> location_;
    Stats stats_;
};

// Single-shot generation from an explicit DLL path: loads, generates and unloads. Kept
// for the research demo; the application uses Engine::Shared().
Announcement GenerateAnnouncement(const std::filesystem::path& installed_dll,
                                  std::string_view text_utf8,
                                  std::string_view language = {});

// Official kit installer placed by the user next to the executable.
struct Installer {
    std::filesystem::path package;  // the .msi
    std::wstring command;           // program to start
    std::wstring arguments;
};

// Looks for iPodVoiceOver*.msi in <root>\VoiceOver\Installer and then <root>, without
// recursion. Only a package with a valid Authenticode signature from Apple Inc. is
// returned; a rejected file is described in *rejected. Hashes the file: call off the UI thread.
std::optional<Installer> FindInstaller(const std::filesystem::path& root = {}, std::string* rejected = nullptr);

// Starts the installer (Windows asks for elevation when the package needs it) and waits
// for it to exit. Returns the exit code. Blocks: call from a worker thread.
unsigned long RunInstaller(const Installer& installer, void* owner_window);

}  // namespace voiceover
