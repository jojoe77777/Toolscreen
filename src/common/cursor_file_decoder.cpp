#include "common/cursor_file_decoder.h"

#include "third_party/stb_image.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace {

constexpr std::size_t kMaxFileBytes = 32 * 1024 * 1024;
constexpr std::size_t kMaxImages = 256;
constexpr int kMaxSide = 1024;

struct Bytes {
    const unsigned char* data = nullptr;
    std::size_t size = 0;

    bool Has(std::size_t offset, std::size_t count) const { return offset <= size && count <= size - offset; }
    // 0 past the end
    std::uint32_t U8(std::size_t offset) const { return offset < size ? data[offset] : 0; }
    std::uint32_t U16(std::size_t offset) const { return U8(offset) | U8(offset + 1) << 8; }
    std::uint32_t U32(std::size_t offset) const { return U16(offset) | U16(offset + 2) << 16; }
};

struct Candidate {
    Bytes data;
    bool isPng = false;
    int width = 0;
    int height = 0;
    int bitsPerPixel = 0;
    int hotspotX = 0;
    int hotspotY = 0;
};

bool ReadHeader(Candidate& candidate) {
    const Bytes& data = candidate.data;
    static constexpr unsigned char kPngSignature[] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (data.size >= 24 && std::equal(std::begin(kPngSignature), std::end(kPngSignature), data.data)) {
        const auto big = [&](std::size_t offset) {
            return data.U8(offset) << 24 | data.U8(offset + 1) << 16 | data.U8(offset + 2) << 8 | data.U8(offset + 3);
        };
        const std::uint32_t width = big(16);
        const std::uint32_t height = big(20);
        if (width == 0 || height == 0 || width > kMaxSide || height > kMaxSide) { return false; }
        candidate.isPng = true;
        candidate.width = static_cast<int>(width);
        candidate.height = static_cast<int>(height);
        candidate.bitsPerPixel = 32;
        return true;
    }

    // BITMAPINFOHEADER. The height counts the mask below the picture too.
    if (!data.Has(0, 40) || data.U32(0) < 40 || data.U32(16) != 0) { return false; }
    const std::uint32_t width = data.U32(4);
    const std::uint32_t doubleHeight = data.U32(8);
    const std::uint32_t bits = data.U16(14);
    if (width == 0 || width > kMaxSide || doubleHeight < 2 || doubleHeight > 2 * kMaxSide) { return false; }
    if (bits != 1 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32) { return false; }
    candidate.width = static_cast<int>(width);
    candidate.height = static_cast<int>(doubleHeight / 2);
    candidate.bitsPerPixel = static_cast<int>(bits);
    return true;
}

bool DecodePng(const Candidate& candidate, CursorFileImage& image) {
    stbi_set_flip_vertically_on_load_thread(0);
    int width = 0;
    int height = 0;
    int channels = 0;
    const std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
        stbi_load_from_memory(candidate.data.data, static_cast<int>(candidate.data.size), &width, &height, &channels, 4), stbi_image_free);
    if (!pixels || width != candidate.width || height != candidate.height) { return false; }
    image.bgra.assign(pixels.get(), pixels.get() + static_cast<std::size_t>(width) * height * 4);
    for (std::size_t i = 0; i < image.bgra.size(); i += 4) { std::swap(image.bgra[i], image.bgra[i + 2]); }
    return true;
}

bool DecodeBitmap(const Candidate& candidate, CursorFileImage& image) {
    const Bytes& data = candidate.data;
    const int width = candidate.width;
    const int height = candidate.height;
    const int bits = candidate.bitsPerPixel;

    std::size_t colorCount = bits <= 8 ? data.U32(32) : 0;
    if (bits <= 8 && (colorCount == 0 || colorCount > std::size_t{ 1 } << bits)) { colorCount = std::size_t{ 1 } << bits; }
    const std::size_t palette = data.U32(0);
    if (!data.Has(palette, colorCount * 4)) { return false; }

    const std::size_t colors = palette + colorCount * 4;
    const std::size_t colorRow = (static_cast<std::size_t>(width) * bits + 31) / 32 * 4;
    const std::size_t mask = colors + colorRow * height;
    const std::size_t maskRow = (static_cast<std::size_t>(width) + 31) / 32 * 4;
    if (!data.Has(colors, colorRow * height)) { return false; }
    const bool hasMask = data.Has(mask, maskRow * height);
    if (!hasMask && bits != 32) { return false; }

    const auto paletteColor = [&](std::size_t index) { return index < colorCount ? data.U32(palette + index * 4) & 0xFFFFFF : 0; };
    // Both bitmaps start with the bottom row.
    const auto readColor = [&](int x, int y) -> std::uint32_t {
        const std::size_t row = colors + colorRow * static_cast<std::size_t>(height - 1 - y);
        switch (bits) {
        case 1:
            return paletteColor(data.U8(row + x / 8) >> (7 - x % 8) & 1);
        case 4:
            return paletteColor(data.U8(row + x / 2) >> (x % 2 == 0 ? 4 : 0) & 15);
        case 8:
            return paletteColor(data.U8(row + x));
        case 16: {
            const std::uint32_t value = data.U16(row + static_cast<std::size_t>(x) * 2);
            const auto widen = [](std::uint32_t channel) { return channel << 3 | channel >> 2; };
            return widen(value & 31) | widen(value >> 5 & 31) << 8 | widen(value >> 10 & 31) << 16;
        }
        case 24:
            return data.U16(row + static_cast<std::size_t>(x) * 3) | data.U8(row + static_cast<std::size_t>(x) * 3 + 2) << 16;
        default:
            return data.U32(row + static_cast<std::size_t>(x) * 4);
        }
    };
    const auto isMasked = [&](int x, int y) {
        return hasMask && (data.U8(mask + maskRow * static_cast<std::size_t>(height - 1 - y) + x / 8) >> (7 - x % 8) & 1) != 0;
    };

    const std::size_t pixelCount = static_cast<std::size_t>(width) * height;
    std::vector<std::uint32_t> source(pixelCount);
    bool hasAlpha = false;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::uint32_t color = readColor(x, y);
            source[static_cast<std::size_t>(y) * width + x] = color;
            hasAlpha = hasAlpha || (bits == 32 && color >> 24 != 0);
        }
    }

    const std::uint32_t first = paletteColor(0);
    const std::uint32_t second = paletteColor(1);
    const bool isMonochrome = bits == 1 && ((first == 0 && second == 0xFFFFFF) || (first == 0xFFFFFF && second == 0));

    image.bgra.assign(pixelCount * 4, 0);
    if (isMonochrome) { image.invertBgra.assign(pixelCount * 4, 0); }
    bool inverts = false;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t pixel = static_cast<std::size_t>(y) * width + x;
            const std::uint32_t color = source[pixel];
            const bool masked = isMasked(x, y);
            unsigned char* const target = &image.bgra[pixel * 4];
            if (isMonochrome && masked) {
                // A white pixel behind the mask inverts what is below the cursor.
                if (color != 0) {
                    std::fill_n(&image.invertBgra[pixel * 4], 4, static_cast<unsigned char>(255));
                    inverts = true;
                }
                continue;
            }
            target[0] = static_cast<unsigned char>(color);
            target[1] = static_cast<unsigned char>(color >> 8);
            target[2] = static_cast<unsigned char>(color >> 16);
            target[3] = hasAlpha ? static_cast<unsigned char>(color >> 24) : masked ? 0 : 255;
        }
    }
    if (!inverts) { image.invertBgra.clear(); }
    return true;
}

std::vector<unsigned char> Scale(const std::vector<unsigned char>& source, int width, int height, int size) {
    if (source.empty() || (width == size && height == size)) { return source; }
    std::vector<unsigned char> result(static_cast<std::size_t>(size) * size * 4);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const std::size_t from = static_cast<std::size_t>(y * height / size) * width + x * width / size;
            std::copy_n(&source[from * 4], 4, &result[(static_cast<std::size_t>(y) * size + x) * 4]);
        }
    }
    return result;
}

// An image of the wanted size, else the smallest larger one, else the largest. Then the one with more colours.
bool IsBetter(const Candidate& a, const Candidate& b, int size) {
    const int sideA = (std::max)(a.width, a.height);
    const int sideB = (std::max)(b.width, b.height);
    if (sideA == sideB) { return a.bitsPerPixel > b.bitsPerPixel; }
    if ((sideA >= size) != (sideB >= size)) { return sideA >= size; }
    return sideA >= size ? sideA < sideB : sideA > sideB;
}

} // namespace

bool DecodeCursorFile(const std::vector<unsigned char>& file, int size, CursorFileImage& image, std::string& error) {
    image = {};
    error.clear();
    if (size <= 0 || size > kMaxSide) {
        error = "Invalid size";
        return false;
    }
    const Bytes bytes{ file.data(), file.size() };
    const bool isIcon = bytes.U16(2) == 1;
    const std::size_t count = bytes.U16(4);
    if (file.size() > kMaxFileBytes || !bytes.Has(0, 6) || bytes.U16(0) != 0 || (!isIcon && bytes.U16(2) != 2) || count == 0 ||
        count > kMaxImages || !bytes.Has(6, count * 16)) {
        error = "Not a cursor or icon file";
        return false;
    }

    std::vector<Candidate> candidates;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t entry = 6 + i * 16;
        const std::size_t length = bytes.U32(entry + 8);
        const std::size_t offset = bytes.U32(entry + 12);
        if (!bytes.Has(offset, length)) { continue; }
        Candidate candidate;
        candidate.data = { file.data() + offset, length };
        if (!ReadHeader(candidate)) { continue; }
        candidate.hotspotX = isIcon ? candidate.width / 2 : static_cast<int>(bytes.U16(entry + 4));
        candidate.hotspotY = isIcon ? candidate.height / 2 : static_cast<int>(bytes.U16(entry + 6));
        candidates.push_back(candidate);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [size](const Candidate& a, const Candidate& b) { return IsBetter(a, b, size); });

    for (const Candidate& candidate : candidates) {
        CursorFileImage decoded;
        if (!(candidate.isPng ? DecodePng(candidate, decoded) : DecodeBitmap(candidate, decoded))) { continue; }
        image.bgra = Scale(decoded.bgra, candidate.width, candidate.height, size);
        image.invertBgra = Scale(decoded.invertBgra, candidate.width, candidate.height, size);
        image.width = image.height = size;
        image.hotspotX = candidate.hotspotX * size / candidate.width;
        image.hotspotY = candidate.hotspotY * size / candidate.height;
        return true;
    }
    error = "No usable image in the file";
    return false;
}
