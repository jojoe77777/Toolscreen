#include "platform/macos/import_rebinding.h"

#include "platform/macos/symbol_hooks.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
#include <mach/mach.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>

void Log(const std::string& message); // common/utils.h

namespace platform::macos {
namespace {

// The JVM looks up every native method through here, so this has to stay cheap.
bool CanHaveWrapper(const char* name) {
    switch (name[0]) {
    case 'g': return name[1] == 'l';
    case 'S': return name[1] == 'D' && name[2] == 'L' && name[3] == '_';
    case 'v': return name[1] == 'k';
    case 'd': return std::strcmp(name, "dlsym") == 0;
    case 'C': return std::strcmp(name, "CFBundleGetFunctionPointerForName") == 0;
    default: return false;
    }
}

void* AnswerLookup(const char* name, void* real, const void* caller);

void* DlsymReplacement(void* handle, const char* name) {
    // RTLD_NEXT and RTLD_SELF depend on the return address, so the real function has to see that of the caller.
    if (handle == RTLD_NEXT || handle == RTLD_SELF || !name || !CanHaveWrapper(name)) [[clang::musttail]] return dlsym(handle, name);
    return AnswerLookup(name, dlsym(handle, name), __builtin_return_address(0));
}

void* BundleFunctionReplacement(CFBundleRef bundle, CFStringRef functionName) {
    void* const real = CFBundleGetFunctionPointerForName(bundle, functionName);
    if (!real) return nullptr;
    char buffer[128];
    const char* name = CFStringGetCStringPtr(functionName, kCFStringEncodingUTF8);
    if (!name) {
        if (!CFStringGetCString(functionName, buffer, sizeof(buffer), kCFStringEncodingUTF8)) return real;
        name = buffer;
    }
    return CanHaveWrapper(name) ? AnswerLookup(name, real, __builtin_return_address(0)) : real;
}

struct Import {
    const char* symbol; // As in the symbol table, with its underscore
    void* real;
    void* replacement;
};

const Import kImports[] = {
    { "_dlsym", reinterpret_cast<void*>(&dlsym), reinterpret_cast<void*>(&DlsymReplacement) },
    { "_CFBundleGetFunctionPointerForName", reinterpret_cast<void*>(&CFBundleGetFunctionPointerForName),
      reinterpret_cast<void*>(&BundleFunctionReplacement) },
};

void* AnswerLookup(const char* name, void* real, const void* caller) {
    if (!real) return nullptr;
    // Newer LWJGL versions look dlsym up first and call the result.
    for (const Import& import : kImports) {
        if (real == import.real) return import.replacement;
    }
    return FindWrapper(name, real, caller);
}

struct ImageRecord {
    char name[64];
    int changed;
    int failed;
    std::atomic<bool> complete;
};

constinit ImageRecord g_records[256]{};
constinit std::atomic<std::size_t> g_recordCount{ 0 };
constinit const void* g_ownImage = nullptr;

bool StartsWith(const char* text, const char* prefix) { return std::strncmp(text, prefix, std::strlen(prefix)) == 0; }

bool ShouldRebind(const mach_header* header, const char* path) {
    if (header == g_ownImage || header->magic != MH_MAGIC_64 || (header->flags & MH_DYLIB_IN_CACHE)) return false;
    // Only macOS has arm64e code. Its pointers are signed.
    if (header->cputype == CPU_TYPE_ARM64 && (header->cpusubtype & 0x00ffffff) == CPU_SUBTYPE_ARM64E) return false;
    if (StartsWith(path, "/System/") || StartsWith(path, "/usr/lib/") || StartsWith(path, "/Library/Apple/")) return false;
    const char* const slash = std::strrchr(path, '/');
    return !StartsWith(slash ? slash + 1 : path, "libawt");
}

bool WriteSlot(void** slot, void* value, bool readOnlySegment) {
    const auto address = reinterpret_cast<vm_address_t>(slot);
    if (readOnlySegment &&
        vm_protect(mach_task_self(), address, sizeof(*slot), false, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY) != KERN_SUCCESS) {
        return false;
    }
    __atomic_store_n(slot, value, __ATOMIC_RELEASE);
    if (readOnlySegment) { vm_protect(mach_task_self(), address, sizeof(*slot), false, VM_PROT_READ); }
    return true;
}

// The names of the imports that the pointer slots of an image belong to.
class ImportNames {
  public:
    ImportNames(const mach_header_64* header, std::intptr_t slide) {
        const segment_command_64* linkedit = nullptr;
        const symtab_command* symtab = nullptr;
        const dysymtab_command* dysymtab = nullptr;
        auto* command = reinterpret_cast<const load_command*>(header + 1);
        for (std::uint32_t i = 0; i < header->ncmds; ++i) {
            if (command->cmd == LC_SEGMENT_64) {
                const auto* const segment = reinterpret_cast<const segment_command_64*>(command);
                if (std::strncmp(segment->segname, SEG_LINKEDIT, sizeof(segment->segname)) == 0) linkedit = segment;
            } else if (command->cmd == LC_SYMTAB) {
                symtab = reinterpret_cast<const symtab_command*>(command);
            } else if (command->cmd == LC_DYSYMTAB) {
                dysymtab = reinterpret_cast<const dysymtab_command*>(command);
            }
            command = reinterpret_cast<const load_command*>(reinterpret_cast<const char*>(command) + command->cmdsize);
        }
        if (!linkedit || !symtab || !dysymtab) return;
        const char* const file = reinterpret_cast<const char*>(linkedit->vmaddr + slide - linkedit->fileoff);
        symbols_ = reinterpret_cast<const nlist_64*>(file + symtab->symoff);
        symbolCount_ = symtab->nsyms;
        strings_ = file + symtab->stroff;
        stringsSize_ = symtab->strsize;
        indirect_ = reinterpret_cast<const std::uint32_t*>(file + dysymtab->indirectsymoff);
        indirectCount_ = dysymtab->nindirectsyms;
    }

    const char* Get(std::uint64_t indirectIndex) const {
        if (indirectIndex >= indirectCount_) return "";
        const std::uint32_t symbol = indirect_[indirectIndex]; // Past symbolCount_ for the special values INDIRECT_SYMBOL_LOCAL and _ABS
        if (symbol >= symbolCount_ || symbols_[symbol].n_un.n_strx >= stringsSize_) return "";
        return strings_ + symbols_[symbol].n_un.n_strx;
    }

  private:
    const nlist_64* symbols_ = nullptr;
    const char* strings_ = nullptr;
    const std::uint32_t* indirect_ = nullptr;
    std::uint32_t symbolCount_ = 0;
    std::uint32_t stringsSize_ = 0;
    std::uint32_t indirectCount_ = 0;
};

void RebindSection(const section_64& section, std::intptr_t slide, bool readOnlySegment, const ImportNames& names, ImageRecord& record) {
    const std::uint32_t type = section.flags & SECTION_TYPE;
    if (type != S_NON_LAZY_SYMBOL_POINTERS && type != S_LAZY_SYMBOL_POINTERS) return;
    void** const slots = reinterpret_cast<void**>(section.addr + slide);
    for (std::uint64_t i = 0; i < section.size / sizeof(void*); ++i) {
        const char* const name = names.Get(section.reserved1 + i);
        for (const Import& import : kImports) {
            // The address finds the import in images without names.
            if (std::strcmp(name, import.symbol) != 0 && slots[i] != import.real) continue;
            if (slots[i] != import.replacement) { ++(WriteSlot(&slots[i], import.replacement, readOnlySegment) ? record.changed : record.failed); }
            break;
        }
    }
}

// dyld calls this with its lock held: no allocation, no log, no lock of ours.
void OnImageAdded(const mach_header* image, std::intptr_t slide) {
    Dl_info info{};
    if (!dladdr(image, &info) || !info.dli_fname || !ShouldRebind(image, info.dli_fname)) return;

    const auto* const header = reinterpret_cast<const mach_header_64*>(image);
    const ImportNames names(header, slide);
    ImageRecord found{};
    auto* command = reinterpret_cast<const load_command*>(header + 1);
    for (std::uint32_t i = 0; i < header->ncmds; ++i) {
        if (command->cmd == LC_SEGMENT_64) {
            const auto* const segment = reinterpret_cast<const segment_command_64*>(command);
            const auto* const sections = reinterpret_cast<const section_64*>(segment + 1);
            if (segment->initprot & VM_PROT_WRITE) {
                for (std::uint32_t s = 0; s < segment->nsects; ++s) {
                    RebindSection(sections[s], slide, (segment->flags & SG_READ_ONLY) != 0, names, found);
                }
            }
        }
        command = reinterpret_cast<const load_command*>(reinterpret_cast<const char*>(command) + command->cmdsize);
    }
    if (found.changed == 0 && found.failed == 0) return;

    const std::size_t index = g_recordCount.fetch_add(1);
    if (index >= std::size(g_records)) return;
    ImageRecord& record = g_records[index];
    const char* const slash = std::strrchr(info.dli_fname, '/');
    strlcpy(record.name, slash ? slash + 1 : info.dli_fname, sizeof(record.name));
    record.changed = found.changed;
    record.failed = found.failed;
    record.complete.store(true, std::memory_order_release);
}

} // namespace

void InstallImportRebinding() {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<const void*>(&InstallImportRebinding), &info) || !info.dli_fbase) {
        Log("[HOOKS] ERROR: Toolscreen could not find its own image. It stays without hooks.");
        return;
    }
    g_ownImage = info.dli_fbase;
    _dyld_register_func_for_add_image(&OnImageAdded);
}

void LogReboundImages() {
    static std::mutex mutex;
    static std::size_t next = 0;
    const std::lock_guard<std::mutex> lock(mutex);
    const std::size_t end = std::min(g_recordCount.load(), std::size(g_records));
    std::string changed;
    for (; next < end && g_records[next].complete.load(std::memory_order_acquire); ++next) {
        const ImageRecord& record = g_records[next];
        if (record.changed > 0) { changed += (changed.empty() ? "" : ", ") + std::string(record.name); }
        if (record.failed > 0) { Log("[HOOKS] ERROR: The imports of " + std::string(record.name) + " are write-protected."); }
    }
    if (!changed.empty()) { Log("[HOOKS] Toolscreen answers the function lookups of " + changed + "."); }
}

} // namespace platform::macos
