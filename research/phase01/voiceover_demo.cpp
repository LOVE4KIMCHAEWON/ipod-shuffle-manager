#include "../../src/voiceover/apple_voiceover.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <exception>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

std::string ToUtf8(const wchar_t* argument) {
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argument, -1, nullptr, 0,
                                          nullptr, nullptr);
    if (!bytes) {
        throw std::runtime_error("Invalid Unicode argument");
    }
    std::string value(bytes, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argument, -1, value.data(), bytes,
                             nullptr, nullptr)) {
        throw std::runtime_error("UTF-8 conversion failed");
    }
    value.pop_back();
    return value;
}

}  // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc != 4 && argc != 5) {
        std::cerr << "Usage: voiceover_demo <installed Apple DLL> <output.wav> <text> [language]\n";
        return 2;
    }
    try {
        const auto result = voiceover::GenerateAnnouncement(
            std::filesystem::path(argv[1]), ToUtf8(argv[3]), argc == 5 ? ToUtf8(argv[4]) : std::string{});
        std::ofstream output(std::filesystem::path(argv[2]), std::ios::binary);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.write(reinterpret_cast<const char*>(result.wav.data()),
                     static_cast<std::streamsize>(result.wav.size()));
        output.close();
        std::cout << "Apple VoiceOver " << result.language << ", " << result.wav.size() << " WAV bytes\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
