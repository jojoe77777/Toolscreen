#include "common/cursor_file_decoder.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<unsigned char>;

int g_failures = 0;

void Check(bool condition, const std::string& what) {
    if (condition) return;
    std::cerr << "FAILED: " << what << '\n';
    ++g_failures;
}

void Add16(Bytes& bytes, unsigned value) {
    bytes.push_back(static_cast<unsigned char>(value));
    bytes.push_back(static_cast<unsigned char>(value >> 8));
}

void Add32(Bytes& bytes, std::uint32_t value) {
    Add16(bytes, value & 0xFFFF);
    Add16(bytes, value >> 16);
}

struct TestImage {
    int width = 0;
    int height = 0;
    int hotspotX = 0;
    int hotspotY = 0;
    Bytes data;
};

// Rows go from bottom to top and are padded to 4 bytes, as in a file.
Bytes MakeBitmap(int width, int height, int bits, const std::vector<std::uint32_t>& palette, const Bytes& colors, const Bytes& mask) {
    Bytes bytes;
    Add32(bytes, 40);
    Add32(bytes, static_cast<std::uint32_t>(width));
    Add32(bytes, static_cast<std::uint32_t>(height * 2));
    Add16(bytes, 1);
    Add16(bytes, static_cast<unsigned>(bits));
    for (int i = 0; i < 4; ++i) Add32(bytes, 0);
    Add32(bytes, static_cast<std::uint32_t>(palette.size()));
    Add32(bytes, 0);
    for (const std::uint32_t color : palette) Add32(bytes, color);
    bytes.insert(bytes.end(), colors.begin(), colors.end());
    bytes.insert(bytes.end(), mask.begin(), mask.end());
    return bytes;
}

Bytes MakeFile(bool isIcon, const std::vector<TestImage>& images) {
    Bytes bytes;
    Add16(bytes, 0);
    Add16(bytes, isIcon ? 1 : 2);
    Add16(bytes, static_cast<unsigned>(images.size()));
    std::size_t offset = 6 + images.size() * 16;
    for (const TestImage& image : images) {
        bytes.push_back(static_cast<unsigned char>(image.width));
        bytes.push_back(static_cast<unsigned char>(image.height));
        Add16(bytes, 0);
        Add16(bytes, static_cast<unsigned>(image.hotspotX));
        Add16(bytes, static_cast<unsigned>(image.hotspotY));
        Add32(bytes, static_cast<std::uint32_t>(image.data.size()));
        Add32(bytes, static_cast<std::uint32_t>(offset));
        offset += image.data.size();
    }
    for (const TestImage& image : images) bytes.insert(bytes.end(), image.data.begin(), image.data.end());
    return bytes;
}

CursorFileImage Decode(const Bytes& file, int size, const char* what) {
    CursorFileImage image;
    std::string error;
    Check(DecodeCursorFile(file, size, image, error) && error.empty(), std::string(what) + ": " + error);
    Check(image.width == size && image.height == size && image.bgra.size() == static_cast<std::size_t>(size) * size * 4,
          std::string(what) + ": size");
    image.bgra.resize(static_cast<std::size_t>(size) * size * 4);
    return image;
}

std::uint32_t PixelAt(const CursorFileImage& image, int x, int y) {
    const unsigned char* pixel = &image.bgra[(static_cast<std::size_t>(y) * image.width + x) * 4];
    return static_cast<std::uint32_t>(pixel[3]) << 24 | static_cast<std::uint32_t>(pixel[2]) << 16 |
           static_cast<std::uint32_t>(pixel[1]) << 8 | pixel[0];
}

void ExpectPixels(const CursorFileImage& image, const std::vector<std::uint32_t>& expected, const char* what) {
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const std::uint32_t actual = PixelAt(image, x, y);
            const std::uint32_t wanted = expected[static_cast<std::size_t>(y) * image.width + x];
            if (actual != wanted) {
                std::cerr << what << ", pixel " << x << ',' << y << ": " << std::hex << actual << " instead of " << wanted << std::dec << '\n';
                ++g_failures;
            }
        }
    }
}

// Two rows of two pixels in each format. Top row: red, green. Bottom row: blue, and one that the mask hides.
constexpr std::uint32_t kRed = 0xFFFF0000, kGreen = 0xFF00FF00, kBlue = 0xFF0000FF;
const Bytes kMaskBottomRight = { 0x40, 0, 0, 0, 0, 0, 0, 0 };

Bytes MakeAlphaBitmap(int side, std::uint32_t color) {
    Bytes colors;
    for (int i = 0; i < side * side; ++i) Add32(colors, color);
    return MakeBitmap(side, side, 32, {}, colors, Bytes(static_cast<std::size_t>((side + 31) / 32 * 4 * side)));
}

void MonochromeMasks() {
    // Top row: clear, black. Bottom row: inverted, white.
    const Bytes data = MakeBitmap(2, 2, 1, { 0, 0xFFFFFF }, { 0xC0, 0, 0, 0, 0x00, 0, 0, 0 }, { 0x80, 0, 0, 0, 0x80, 0, 0, 0 });
    const CursorFileImage image = Decode(MakeFile(false, { { 2, 2, 1, 1, data } }), 2, "monochrome");
    ExpectPixels(image, { 0, 0xFF000000, 0, 0xFFFFFFFF }, "monochrome");
    Bytes invert(16, 0);
    std::fill(invert.begin() + 8, invert.begin() + 12, static_cast<unsigned char>(255));
    Check(image.invertBgra == invert, "the bottom left pixel inverts the screen");
    Check(image.hotspotX == 1 && image.hotspotY == 1, "hotspot of the cursor");

    const Bytes plain = MakeBitmap(2, 2, 1, { 0, 0xFFFFFF }, { 0x40, 0, 0, 0, 0x00, 0, 0, 0 }, { 0x80, 0, 0, 0, 0x80, 0, 0, 0 });
    Check(Decode(MakeFile(false, { { 2, 2, 0, 0, plain } }), 2, "nothing inverted").invertBgra.empty(), "no picture when nothing inverts");
}

void ColorFormats() {
    const std::vector<std::uint32_t> expected = { kRed, kGreen, kBlue, 0 };
    const std::vector<std::uint32_t> palette = { 0, 0xFF0000, 0x00FF00, 0x0000FF };
    const auto check = [&](int bits, const std::vector<std::uint32_t>& colorsOfPalette, const Bytes& colors, const char* what) {
        const Bytes data = MakeBitmap(2, 2, bits, colorsOfPalette, colors, kMaskBottomRight);
        ExpectPixels(Decode(MakeFile(false, { { 2, 2, 0, 0, data } }), 2, what), expected, what);
    };
    check(4, palette, { 0x30, 0, 0, 0, 0x12, 0, 0, 0 }, "4 bits");
    check(8, palette, { 3, 0, 0, 0, 1, 2, 0, 0 }, "8 bits");
    check(16, {}, { 0x1F, 0x00, 0, 0, 0x00, 0x7C, 0xE0, 0x03 }, "16 bits");
    check(24, {}, { 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 0, 255, 0, 0, 0 }, "24 bits");
    check(32, {}, { 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 0, 0, 255, 0, 0 }, "32 bits without alpha");
}

void AlphaWinsOverTheMask() {
    const Bytes colors = { 1, 2, 3, 128, 0, 0, 0, 0, 0, 0, 255, 255, 0, 255, 0, 64 };
    const std::vector<std::uint32_t> expected = { kRed, 0x4000FF00, 0x80030201, 0 };
    const Bytes data = MakeBitmap(2, 2, 32, {}, colors, Bytes(8, 0xFF));
    ExpectPixels(Decode(MakeFile(false, { { 2, 2, 0, 0, data } }), 2, "alpha"), expected, "alpha");
    const Bytes withoutMask = MakeBitmap(2, 2, 32, {}, colors, {});
    ExpectPixels(Decode(MakeFile(false, { { 2, 2, 0, 0, withoutMask } }), 2, "no mask"), expected, "no mask");
}

void PngImages() {
    const Bytes png = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xB6, 0x0D,
        0x24, 0x00, 0x00, 0x00, 0x17, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0xF8, 0xCF, 0xC0, 0xF0,
        0x1F, 0x08, 0x1B, 0x18, 0x80, 0xF4, 0x7F, 0x4E, 0x4E, 0x4E, 0x06, 0x00, 0x3B, 0x2D, 0x05, 0x97,
        0xC4, 0x76, 0x2B, 0xD7, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82
    };
    const CursorFileImage image = Decode(MakeFile(true, { { 2, 2, 1, 32, png } }), 2, "PNG");
    Check(PixelAt(image, 0, 0) == kRed && PixelAt(image, 1, 0) == 0x8000FF00 && PixelAt(image, 0, 1) == kBlue &&
              PixelAt(image, 1, 1) >> 24 == 0,
          "pixels of the PNG");
    Check(image.hotspotX == 1 && image.hotspotY == 1, "an icon points with its centre");
}

void BestSizeIsPicked() {
    const Bytes file = MakeFile(false, { { 4, 4, 1, 2, MakeAlphaBitmap(4, kRed) },
                                         { 16, 16, 8, 4, MakeAlphaBitmap(16, kGreen) },
                                         { 8, 8, 2, 3, MakeAlphaBitmap(8, kBlue) } });
    Check(PixelAt(Decode(file, 8, "same size"), 7, 7) == kBlue, "the image of the same size");
    Check(PixelAt(Decode(file, 4, "small"), 0, 0) == kRed, "the small image");
    const CursorFileImage between = Decode(file, 6, "between");
    Check(PixelAt(between, 5, 5) == kBlue && between.hotspotX == 1 && between.hotspotY == 2, "the next larger image, with a scaled hotspot");
    const CursorFileImage large = Decode(file, 32, "large");
    Check(PixelAt(large, 31, 31) == kGreen && large.hotspotX == 16 && large.hotspotY == 8, "the largest image, with a scaled hotspot");

    const Bytes gray = MakeBitmap(4, 4, 8, { 0x808080 }, Bytes(16), Bytes(16));
    Check(PixelAt(Decode(MakeFile(false, { { 4, 4, 0, 0, gray }, { 4, 4, 0, 0, MakeAlphaBitmap(4, kRed) } }), 4, "colours"), 0, 0) == kRed,
          "the image with more colours");
    Check(PixelAt(Decode(MakeFile(false, { { 4, 4, 0, 0, Bytes(50, 7) }, { 16, 16, 0, 0, MakeAlphaBitmap(16, kGreen) } }), 4, "one broken"),
                  0, 0) == kGreen,
          "a broken image does not hide the others");
}

void BrokenFilesAreRefused() {
    CursorFileImage image;
    std::string error;
    Check(!DecodeCursorFile({}, 32, image, error) && !error.empty(), "an empty file");

    const Bytes palette = MakeBitmap(2, 2, 8, { 0, 0xFF0000 }, { 1, 1, 0, 0, 1, 1, 0, 0 }, Bytes(8));
    const Bytes file = MakeFile(false, { { 2, 2, 0, 0, palette } });
    Check(!DecodeCursorFile(file, 0, image, error) && !error.empty(), "size 0");
    for (std::size_t length = 0; length < file.size(); ++length) {
        Check(!DecodeCursorFile(Bytes(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(length)), 2, image, error) && !error.empty(),
              "the first " + std::to_string(length) + " bytes");
    }
    // Any single damaged byte may give another picture, but never one of another size.
    for (std::size_t i = 0; i < file.size(); ++i) {
        for (const unsigned char value : { 0x00, 0x7F, 0x80, 0xFF }) {
            Bytes damaged = file;
            damaged[i] = value;
            const bool decoded = DecodeCursorFile(damaged, 2, image, error);
            Check(decoded ? image.bgra.size() == 16 : !error.empty(), "damaged byte " + std::to_string(i));
        }
    }
    Bytes compressed = palette;
    compressed[16] = 3;
    Check(!DecodeCursorFile(MakeFile(false, { { 2, 2, 0, 0, compressed } }), 2, image, error), "a compressed bitmap");
}

struct TestCase { const char* name; std::function<void()> run; };

const std::vector<TestCase>& Registry() {
    static const std::vector<TestCase> cases = {
        {"monochrome_masks", &MonochromeMasks},
        {"color_formats", &ColorFormats},
        {"alpha_wins_over_the_mask", &AlphaWinsOverTheMask},
        {"png_images", &PngImages},
        {"best_size_is_picked", &BestSizeIsPicked},
        {"broken_files_are_refused", &BrokenFilesAreRefused},
    };
    return cases;
}

int RunNamed(const std::string& name) {
    for (const auto& test : Registry()) {
        if (name != test.name) continue;
        g_failures = 0;
        test.run();
        return g_failures == 0 ? 0 : 1;
    }
    std::cerr << "Unknown test case: " << name << '\n';
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
        for (const auto& test : Registry()) std::cout << test.name << '\n';
        return 0;
    }
    if (argc == 3 && std::strcmp(argv[1], "--run") == 0) return RunNamed(argv[2]);
    std::cerr << "Usage: " << argv[0] << " --run <case> | --list\n";
    return 2;
}
