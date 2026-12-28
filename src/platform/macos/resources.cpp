#include "platform/resources.h"

#include <cstdint>

// cmake/macos/embed_resources.cmake writes this table. A row with id 0 ends it.
struct ToolscreenEmbeddedResource {
    std::uint64_t id;
    const unsigned char* data;
    std::uint64_t size;
};
extern "C" const ToolscreenEmbeddedResource toolscreen_resource_table[];

namespace platform {

std::span<const unsigned char> GetEmbeddedResource(int id) {
    for (const ToolscreenEmbeddedResource* row = toolscreen_resource_table; row->id != 0; ++row) {
        if (row->id == static_cast<std::uint64_t>(id)) { return { row->data, static_cast<std::size_t>(row->size) }; }
    }
    return {};
}

} // namespace platform
