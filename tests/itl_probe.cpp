// Development probe: prints the playlist classification read_itunes derives from a
// library file. It only reads the file. Usage: itl_probe <iTunes Library.itl|xml>
#include "itunes.h"

#include <cstdio>

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) { std::fputs("usage: itl_probe <library>\n", stderr); return 2; }
    try {
        const auto source = ipod::read_itunes(argv[1]);
        std::printf("tracks=%zu playlists=%zu\n", source.tracks.size(), source.playlists.size());
        for (const auto& p : source.playlists)
            std::printf("kind=%3u folder=%d smart=%d unsupported=%d count=%4zu parent=%s name=%s\n", p.kind, p.folder,
                        p.smart, p.unsupported, p.tracks.size(), p.parent.empty() ? "-" : "set", p.name.c_str());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return 0;
}
