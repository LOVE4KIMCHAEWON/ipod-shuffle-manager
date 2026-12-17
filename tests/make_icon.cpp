// Development tool: renders the shuffle illustration from win32_visuals into a
// multi-size Windows icon. Usage: make_icon <output.ico>
#include "win32_visuals.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
std::vector<std::uint8_t> render(int size, COLORREF background) {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB};
    void* bits = nullptr;
    const auto dc = CreateCompatibleDC(nullptr);
    const auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const auto old = SelectObject(dc, bitmap);
    const RECT all{0, 0, size, size};
    visuals::fill(dc, all, background);
    {
        visuals::Canvas canvas(dc, all);
        const int inset = size <= 20 ? 0 : size / 32;
        visuals::shuffle(canvas, {inset, inset, size - inset, size - inset - std::max(1, size / 40)});
    }
    GdiFlush();
    std::vector<std::uint8_t> pixels(static_cast<std::uint8_t*>(bits), static_cast<std::uint8_t*>(bits) + size * size * 4);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return pixels;
}

void put(std::vector<std::uint8_t>& out, std::uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(std::uint8_t(value >> (8 * i)));
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) { std::fputs("usage: make_icon <output.ico>\n", stderr); return 2; }
    const int sizes[] = {16, 20, 24, 32, 40, 48, 64, 96};
    std::vector<std::vector<std::uint8_t>> images;
    for (const int size : sizes) {
        const auto black = render(size, RGB(0, 0, 0)), white = render(size, RGB(255, 255, 255));
        std::vector<std::uint8_t> image;
        put(image, 40, 4); put(image, std::uint32_t(size), 4); put(image, std::uint32_t(size * 2), 4);
        put(image, 1, 2); put(image, 32, 2); put(image, 0, 4);
        const int mask_stride = ((size + 31) / 32) * 4;
        put(image, std::uint32_t(size * size * 4 + mask_stride * size), 4);
        for (int i = 0; i < 4; ++i) put(image, 0, 4);
        for (int y = size - 1; y >= 0; --y) {
            for (int x = 0; x < size; ++x) {
                const auto* b = &black[(y * size + x) * 4];
                const auto* w = &white[(y * size + x) * 4];
                const int alpha = 255 - ((w[0] - b[0]) + (w[1] - b[1]) + (w[2] - b[2])) / 3;
                for (int c = 0; c < 3; ++c)
                    image.push_back(std::uint8_t(alpha ? std::min(255, b[c] * 255 / alpha) : 0));
                image.push_back(std::uint8_t(std::max(0, std::min(255, alpha))));
            }
        }
        image.insert(image.end(), std::size_t(mask_stride * size), 0);
        images.push_back(std::move(image));
    }
    std::vector<std::uint8_t> file;
    put(file, 0, 2); put(file, 1, 2); put(file, std::uint32_t(images.size()), 2);
    std::uint32_t offset = 6 + 16 * std::uint32_t(images.size());
    for (std::size_t i = 0; i < images.size(); ++i) {
        file.push_back(std::uint8_t(sizes[i] >= 256 ? 0 : sizes[i]));
        file.push_back(std::uint8_t(sizes[i] >= 256 ? 0 : sizes[i]));
        file.push_back(0); file.push_back(0);
        put(file, 1, 2); put(file, 32, 2);
        put(file, std::uint32_t(images[i].size()), 4); put(file, offset, 4);
        offset += std::uint32_t(images[i].size());
    }
    for (const auto& image : images) file.insert(file.end(), image.begin(), image.end());
    std::ofstream(argv[1], std::ios::binary).write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    return 0;
}
