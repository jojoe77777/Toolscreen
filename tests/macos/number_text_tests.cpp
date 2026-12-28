// src/platform/macos/compat/number_text.cpp, which stands in for a part of the C++ library
#include <dlfcn.h>

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iostream>
#include <limits>
#include <random>
#include <string>
#include <string_view>

// The code of this program
extern const char kImageStart __asm("section$start$__TEXT$__text");
extern const char kImageEnd __asm("section$end$__TEXT$__text");

namespace {

int g_failures = 0;

void Check(const std::string& actual, const std::string& expected) {
    if (actual == expected) { return; }
    std::cout << "FAILED: expected " << expected << ", got " << actual << "\n";
    ++g_failures;
}

void Shortest() {
    Check(std::format("{}", 1.0), "1");
    Check(std::format("{}", 0.1), "0.1");
    Check(std::format("{}", 0.1f), "0.1");
    Check(std::format("{}", -2.5), "-2.5");
    Check(std::format("{}", 0.0), "0");
    Check(std::format("{}", -0.0), "-0");
    Check(std::format("{}", 1.0 / 3.0), "0.3333333333333333");
    Check(std::format("{}", 123456.0), "123456");
    Check(std::format("{}", 1000.0), "1000");
    Check(std::format("{}", 10000.0), "10000"); // 1e+04 is as short, and the plain form wins
    Check(std::format("{}", 100000.0), "1e+05");
    Check(std::format("{}", 1000000.0), "1e+06");
    Check(std::format("{}", 0.001), "0.001");
    Check(std::format("{}", 0.0001), "1e-04");
    Check(std::format("{}", 1e23), "1e+23");
    Check(std::format("{}", 9007199254740993.0), "9007199254740992");
    Check(std::format("{}", 0.00001), "1e-05");
    Check(std::format("{}", 1e100), "1e+100");
    Check(std::format("{}", 5e-324), "5e-324");
    Check(std::format("{}", std::numeric_limits<double>::max()), "1.7976931348623157e+308");
    Check(std::format("{}", std::numeric_limits<double>::infinity()), "inf");
    Check(std::format("{}", -std::numeric_limits<double>::infinity()), "-inf");
    Check(std::format("{}", std::nan("")), "nan");
    Check(std::format("{}", 0.5L), "0.5");
}

void Precise() {
    Check(std::format("{:.3f}", 1.0), "1.000");
    Check(std::format("X {:.3f}x / Y {:.3f}x", 0.25f, 12.3456f), "X 0.250x / Y 12.346x");
    Check(std::format("{:.0f}", 2.5), "2");
    Check(std::format("{:8.2f}|", -3.14159), "   -3.14|");
    Check(std::format("{:.2e}", 12345.678), "1.23e+04");
    Check(std::format("{:g}", 0.00001234), "1.234e-05");
    Check(std::format("{:.3g}", 1234.5), "1.23e+03");
    Check(std::format("{:a}", 1.5), "1.8p+0");
    Check(std::format("{:.1f}", 1e300).size() == 303 ? "303" : "wrong length", "303");
}

void NoRoom() {
    char buffer[4] = "xyz";
    const auto result = std::to_chars(buffer, buffer + 2, 0.25);
    Check(result.ec == std::errc::value_too_large && result.ptr == buffer + 2 ? "refused" : "written", "refused");
    const auto exact = std::to_chars(buffer, buffer + 4, 0.25);
    Check(exact.ec == std::errc{} ? std::string(buffer, exact.ptr) : "refused", "0.25");
}

void ReadsBack() {
    std::mt19937_64 random(7);
    for (int i = 0; i < 20000; ++i) {
        const std::uint64_t bits = random();
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof(value));
        if (!std::isfinite(value)) { continue; }
        const std::string text = std::format("{}", value);
        if (std::strtod(text.c_str(), nullptr) != value) { Check(text, std::format("{:.17g}", value)); }
    }
}

// Systems from 13.3 on have the real one, and both have to agree.
void SameAsTheSystem() {
    using Shortest = std::to_chars_result (*)(char*, char*, double);
    using Precise = std::to_chars_result (*)(char*, char*, double, std::chars_format, int);
    void* const library = dlopen("/usr/lib/libc++.1.dylib", RTLD_LAZY);
    const auto shortest = reinterpret_cast<Shortest>(dlsym(library, "_ZNSt3__18to_charsEPcS0_d"));
    const auto precise = reinterpret_cast<Precise>(dlsym(library, "_ZNSt3__18to_charsEPcS0_dNS_12chars_formatEi"));
    if (!shortest || !precise) {
        std::cout << "This system has no std::to_chars for floating-point numbers.\n";
        return;
    }
    std::mt19937_64 random(11);
    for (int i = 0; i < 20000 && g_failures < 5; ++i) {
        const std::uint64_t bits = random();
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof(value));
        // Half of them of an ordinary size
        if (i % 2 == 0) { value = static_cast<double>(static_cast<std::int64_t>(bits) >> (bits % 40)) / 1000000.0; }
        if (!std::isfinite(value)) { continue; }
        char own[512], theirs[512];
        const std::string_view ownText(own, static_cast<std::size_t>(std::to_chars(own, own + 512, value).ptr - own));
        Check(std::string(ownText), std::string(theirs, shortest(theirs, theirs + 512, value).ptr));
        for (const auto format : { std::chars_format::fixed, std::chars_format::scientific, std::chars_format::general }) {
            const int digits = static_cast<int>(bits % 12);
            Check(std::string(own, std::to_chars(own, own + 512, value, format, digits).ptr),
                  std::string(theirs, precise(theirs, theirs + 512, value, format, digits).ptr));
        }
    }
}

void OwnFunction() {
    // The library's own function would end the program on a system that lacks it.
    using Function = std::to_chars_result (*)(char*, char*, double);
    const auto* const address = reinterpret_cast<const char*>(static_cast<Function>(&std::to_chars));
    Check(address >= &kImageStart && address < &kImageEnd ? "own" : "of the system", "own");
}

} // namespace

int main(int argc, char** argv) {
    constexpr std::pair<std::string_view, void (*)()> tests[] = {
        { "shortest", Shortest }, { "precise", Precise }, { "no_room", NoRoom }, { "reads_back", ReadsBack },
        { "same_as_the_system", SameAsTheSystem }, { "own_function", OwnFunction },
    };
    const std::string_view option = argc > 1 ? argv[1] : "";
    const std::string_view wanted = option == "--run" && argc > 2 ? argv[2] : "";
    int ran = 0;
    for (const auto& [name, test] : tests) {
        if (option == "--list") {
            std::cout << name << "\n";
            ++ran;
        } else if (wanted == name) {
            test();
            ++ran;
        }
    }
    return ran > 0 && g_failures == 0 ? 0 : 1;
}
