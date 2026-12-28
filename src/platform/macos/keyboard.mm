#include "platform/macos/cocoa.h"

#include "platform/keyboard.h"

#include "common/atomic_shared_ptr.h"
#include "platform/macos/guard.h"
#include "platform/macos/input_dispatch.h"
#include "platform/macos/key_table.h"
#include "platform/macos/keyboard_layout.h"
#include "platform/macos/main_thread.h"
#include "platform/text.h"

#import <Carbon/Carbon.h>

#include <array>
#include <atomic>
#include <iterator>
#include <memory>
#include <string>
#include <utility>

namespace platform::macos {
namespace {

enum TextModifiers : unsigned { kShift = 1, kOption = 2, kCapsLock = 4, kCombinations = 8 };

// Everything that the current layout types, so that other threads never have to ask the system.
struct Layout {
    std::uintptr_t id = 0;
    bool isIso = false;
    // [modifiers][macKeyCode]. 0: nothing, or an accent that waits for the next key
    std::array<LayoutCharacters, kCombinations> text{};
    LayoutCharacters labels{}; // Without modifiers, with the accents
};

AtomicSharedPtr<const Layout> g_layout;
constinit std::atomic<bool> g_isIso{ false };
constinit std::atomic<bool> g_isInputMethod{ false };

// Main thread
bool g_isLayoutOutdated = true;
int g_keyboardType = -1;
std::uintptr_t g_nextLayoutId = 1;

template <typename Ref> class CFOwner {
  public:
    explicit CFOwner(Ref ref) : ref_(ref) {}
    ~CFOwner() {
        if (ref_) CFRelease(ref_);
    }
    CFOwner(const CFOwner&) = delete;
    CFOwner& operator=(const CFOwner&) = delete;
    Ref Get() const { return ref_; }

  private:
    Ref ref_;
};

const UCKeyboardLayout* GetLayoutData(TISInputSourceRef source) {
    if (!source) return nullptr;
    const auto data = static_cast<CFDataRef>(TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData));
    return data ? reinterpret_cast<const UCKeyboardLayout*>(CFDataGetBytePtr(data)) : nullptr;
}

bool TypesLatinLetters(TISInputSourceRef source) {
    const auto isAsciiCapable = static_cast<CFBooleanRef>(TISGetInputSourceProperty(source, kTISPropertyInputSourceIsASCIICapable));
    return isAsciiCapable && CFBooleanGetValue(isAsciiCapable);
}

char32_t Translate(const UCKeyboardLayout* data, int macKeyCode, unsigned modifiers, bool withAccents) {
    const UInt32 state = ((modifiers & kShift) != 0 ? shiftKey : 0) | ((modifiers & kOption) != 0 ? optionKey : 0) |
                         ((modifiers & kCapsLock) != 0 ? alphaLock : 0);
    UInt32 deadKey = 0;
    UniCharCount length = 0;
    UniChar characters[4] = {};
    const OSStatus status = UCKeyTranslate(data, static_cast<UInt16>(macKeyCode), kUCKeyActionDown, (state >> 8) & 0xFF, LMGetKbdType(),
                                           withAccents ? kUCKeyTranslateNoDeadKeysMask : 0, &deadKey, std::size(characters), &length, characters);
    if (status != noErr || deadKey != 0 || length == 0) return 0;
    char32_t character = characters[0];
    if (length == 2 && (characters[0] & 0xFC00) == 0xD800 && (characters[1] & 0xFC00) == 0xDC00) {
        character = 0x10000 + ((characters[0] - 0xD800u) << 10) + (characters[1] - 0xDC00u);
    } else if (length != 1) {
        return 0;
    }
    // Arrows, function keys and the like give control characters.
    return character < 0x20 || (character >= 0x7F && character < 0xA0) || (character >= 0xF700 && character <= 0xF8FF) ? 0 : character;
}

void ReadLayout() {
    const CFOwner input(TISCopyCurrentKeyboardInputSource());
    const void* const type = input.Get() ? TISGetInputSourceProperty(input.Get(), kTISPropertyInputSourceType) : nullptr;
    g_isInputMethod = type && !CFEqual(type, kTISTypeKeyboardLayout);
    const CFOwner source(TISCopyCurrentKeyboardLayoutInputSource());
    const CFOwner asciiSource(TISCopyCurrentASCIICapableKeyboardLayoutInputSource());
    const UCKeyboardLayout* const asciiData = GetLayoutData(asciiSource.Get());
    const UCKeyboardLayout* data = GetLayoutData(source.Get());
    // Keys have Latin letters also when the player writes Russian.
    const UCKeyboardLayout* const keyData = data && TypesLatinLetters(source.Get()) ? data : asciiData;
    if (!data) data = asciiData;
    if (!data) return;

    auto layout = std::make_shared<Layout>();
    layout->id = g_nextLayoutId++;
    layout->isIso = KBGetLayoutType(static_cast<SInt16>(g_keyboardType)) == kKeyboardISO;
    LayoutCharacters keyCharacters{};
    for (int code = 0; code < kMacKeyCodeCount; ++code) {
        // The table counts the positions of the two swapped keys the other way round. CorrectIsoKeyCode is its own inverse.
        const int position = CorrectIsoKeyCode(code, layout->isIso);
        for (unsigned modifiers = 0; modifiers < kCombinations; ++modifiers) layout->text[modifiers][position] = Translate(data, code, modifiers, false);
        layout->labels[position] = Translate(data, code, 0, true);
        if (keyData) keyCharacters[position] = Translate(keyData, code, 0, true);
    }
    SetLayoutCharacters(keyCharacters);
    g_isIso = layout->isIso;
    g_layout.store(std::move(layout));
}

void OnLayoutChanged(CFNotificationCenterRef, void*, CFNotificationName, const void*, CFDictionaryRef) {
    g_isLayoutOutdated = true;
    RunNoThrowObjC("the change of the keyboard layout", [] { RefreshKeyboardLayout(); });
}

std::shared_ptr<const Layout> GetLayout() {
    std::shared_ptr<const Layout> layout = g_layout.load();
    if (!layout && IsMainThread()) {
        RefreshKeyboardLayout();
        layout = g_layout.load();
    }
    return layout;
}

// The keypad types too, but its keys have names.
bool CanType(const KeyEntry& entry) {
    return !entry.name || entry.usKey == Key::Space || (entry.usKey >= Key::Numpad0 && entry.usKey <= Key::NumpadDivide) || entry.usKey == Key::NumpadEqual;
}

char32_t GetText(KeyCode key, unsigned modifiers) {
    switch (key) {
    case Key::Enter: return '\r';
    case Key::Tab: return '\t';
    case Key::Backspace: return '\b';
    case Key::Escape: return 0x1B;
    default: break;
    }
    const KeyEntry* const entry = FindKeyByKey(key);
    if (!entry || !CanType(*entry) || entry->macKeyCode >= kMacKeyCodeCount) return 0;
    const auto layout = GetLayout();
    return layout ? layout->text[modifiers][entry->macKeyCode] : 0;
}

std::string ToUtf8(char32_t character) {
    std::wstring text;
    text += static_cast<wchar_t>(character);
    return WideToUtf8(text);
}

std::string ToUpperCase(const std::string& text) {
    std::string result = text;
    RunNoThrowObjC("a key name", [&] {
        NSString* const string = [NSString stringWithUTF8String:text.c_str()];
        if (const char* const upper = string.uppercaseString.UTF8String) result = upper;
    });
    return result;
}

} // namespace

void RefreshKeyboardLayout() {
    static bool isWatching = false;
    if (!isWatching) {
        isWatching = true;
        CFNotificationCenterAddObserver(CFNotificationCenterGetDistributedCenter(), &g_layout, &OnLayoutChanged,
                                        kTISNotifySelectedKeyboardInputSourceChanged, nullptr, CFNotificationSuspensionBehaviorDeliverImmediately);
    }
    const int keyboardType = LMGetKbdType();
    if (!g_isLayoutOutdated && keyboardType == g_keyboardType) return;
    g_isLayoutOutdated = false;
    g_keyboardType = keyboardType;
    ReadLayout();
}

bool IsIsoKeyboard() { return g_isIso; }

bool IsInputMethodActive() { return g_isInputMethod; }

bool ReadCapsLock() { return (NSEvent.modifierFlags & NSEventModifierFlagCapsLock) != 0; }

} // namespace platform::macos

namespace platform {

using namespace macos;

KeyCode CharacterToKey(char character) {
    const char32_t wanted = static_cast<unsigned char>(character);
    for (const unsigned modifiers : { 0u, static_cast<unsigned>(kShift) }) {
        for (const KeyEntry& entry : GetKeyTable()) {
            if (entry.name && entry.usKey != Key::Space) continue; // Not the keypad
            const KeyCode key = GetKeyOf(entry);
            if (GetText(key, modifiers) == wanted) return key;
        }
    }
    return Key::None;
}

std::string GetScanCodeName(ScanCode scanCode, bool upperCase) {
    const KeyEntry* const entry = FindKeyByScanCode(scanCode);
    if (!entry) return {};
    std::string name;
    if (entry->name) {
        name = entry->name;
    } else {
        const auto layout = GetLayout();
        const char32_t label = layout && entry->macKeyCode < kMacKeyCodeCount ? layout->labels[entry->macKeyCode] : 0;
        if (label != 0) return ToUpperCase(ToUtf8(label)); // As printed on the key
        if (entry->usKey < 'A' || entry->usKey > 'Z') return {};
        name = static_cast<char>(entry->usKey);
    }
    return upperCase ? ToUpperCase(name) : name;
}

std::uintptr_t GetKeyboardLayoutId() {
    const auto layout = GetLayout();
    return layout ? layout->id : 0;
}

KeyboardLayoutInfo GetKeyboardLayoutInfo(bool withLabels) {
    KeyboardLayoutInfo info;
    const auto layout = GetLayout();
    if (!layout) return info;
    info.iso = layout->isIso;
    if (!withLabels) return info;
    for (const KeyEntry& entry : GetKeyTable()) {
        // The two extra keys of Japanese keyboards would replace the US keys whose KeyCode they share.
        if (entry.name || &entry != FindKeyByScanCode(entry.scanCode) || entry.macKeyCode >= 0x5D) continue;
        const KeyCode key = GetKeyOf(entry);
        if (key != entry.usKey) info.usToLayout[entry.usKey] = key;
        const bool isLetterOrDigit = (entry.usKey >= 'A' && entry.usKey <= 'Z') || (entry.usKey >= '0' && entry.usKey <= '9');
        if (const char32_t label = layout->labels[entry.macKeyCode]; !isLetterOrDigit && label != 0) {
            info.punctuationLabels[entry.usKey] = ToUtf8(label);
        }
    }
    return info;
}

char32_t GetKeyText(KeyCode key, bool shift) { return GetText(key, shift ? kShift : 0); }

char32_t GetRebindText(const RebindTextRequest& request) {
    const auto isHeld = [&](KeyCode family, KeyCode left, KeyCode right) {
        const KeyCode ignored = request.ignoredModifier;
        return ignored != family && ignored != left && ignored != right && IsKeyDown(family);
    };
    const bool shift = request.shift.value_or(isHeld(Key::Shift, Key::LeftShift, Key::RightShift));
    // As on Windows: Ctrl and a letter give a control character, which no text field takes.
    if (isHeld(Key::Control, Key::LeftControl, Key::RightControl) && request.key >= 'A' && request.key <= 'Z') return request.key - 'A' + 1;

    unsigned modifiers = shift ? kShift : 0;
    if (isHeld(Key::Alt, Key::LeftAlt, Key::RightAlt)) modifiers |= kOption;
    if (IsCapsLockOn() && !request.ignoreCapsLock) modifiers |= kCapsLock;
    if (const char32_t text = GetText(request.key, modifiers)) return text;
    if (const char32_t text = GetText(request.key, request.preferShifted ? kShift : 0)) return text;
    return GetText(request.key, request.preferShifted ? 0 : kShift);
}

} // namespace platform
