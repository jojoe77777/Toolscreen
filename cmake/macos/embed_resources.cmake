# Builds the files of platform/resource.h into Toolscreen. Defines TOOLSCREEN_EMBEDDED_RESOURCES_ASM, an assembler file with
# the table that src/platform/macos/resources.cpp reads:
#   struct Resource { std::uint64_t id; const unsigned char* data; std::uint64_t size; };   ends with an id of 0
#   extern "C" const Resource toolscreen_resource_table[];

set(TOOLSCREEN_MACOS_RESOURCES
    IDR_DEFAULT_CONFIG src/config/default.toml
    IDR_TOAST2_PNG src/assets/images/ui/toast2.png
    IDR_DISCORD_PNG src/assets/images/ui/discord.png
    IDR_LANGUAGE_PNG src/assets/images/ui/language.png
    IDR_EDITOR_PNG src/assets/images/ui/editor.png
    IDR_LANG_LANGS lang/langs.json
    IDR_LANG_EN lang/en.json
    IDR_LANG_ZH_CN lang/zh_CN.json
    IDR_LANG_ZH_TW lang/zh_TW.json
    IDR_LANG_PT_BR lang/pt_BR.json
    IDR_REBIND_ON_PNG src/assets/images/ui/rebind_indicator_on.png
    IDR_REBIND_OFF_PNG src/assets/images/ui/rebind_indicator_off.png
    IDR_ICON_DELETE src/assets/images/icons/icon_delete.png
    IDR_ICON_RENAME src/assets/images/icons/icon_rename.png
    IDR_ICON_DUPLICATE src/assets/images/icons/icon_duplicate.png
    IDR_ICON_ADD src/assets/images/icons/icon_add.png
    IDR_BOAT_GRAY src/assets/images/ninjabrainbot/boat_gray.png
    IDR_BOAT_BLUE src/assets/images/ninjabrainbot/boat_blue.png
    IDR_BOAT_GREEN src/assets/images/ninjabrainbot/boat_green.png
    IDR_BOAT_RED src/assets/images/ninjabrainbot/boat_red.png
    IDR_NINJABRAIN_INFO_ICON src/assets/images/ninjabrainbot/info_icon.png
    IDR_NINJABRAIN_LOCK_ICON src/assets/images/ninjabrainbot/lock_icon.png
    IDR_NINJABRAIN_WARNING_ICON src/assets/images/ninjabrainbot/warning_icon.png
    IDR_NINJABRAIN_PRESET_COMPACT src/config/ninjabrain_preset_compact.toml
    IDR_NINJABRAIN_PRESET_NINJABRAINBOT src/config/ninjabrain_preset_ninjabrainbot.toml
    IDR_MINECRAFT_FONT src/assets/fonts/Minecraft.ttf
    IDR_OPENSANS_FONT src/assets/fonts/OpenSans-Regular.ttf
    IDR_MONOCRAFT_FONT src/assets/fonts/Monocraft.ttf
)

set(resource_header "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/resource.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${resource_header}")
file(STRINGS "${resource_header}" resource_defines REGEX "^#define[ \t]+IDR_")

set(resource_data "    .section __TEXT,__const\n")
set(resource_table "    .section __DATA,__const\n    .private_extern _toolscreen_resource_table\n    .globl _toolscreen_resource_table\n    .p2align 3\n_toolscreen_resource_table:\n")
set(resource_files)

foreach(resource_define IN LISTS resource_defines)
    if(NOT resource_define MATCHES "^#define[ \t]+(IDR_[A-Z0-9_]+)[ \t]+([0-9]+)")
        message(FATAL_ERROR "Cannot read this line of resource.h: ${resource_define}")
    endif()
    set(resource_name "${CMAKE_MATCH_1}")
    set(resource_id "${CMAKE_MATCH_2}")

    list(FIND TOOLSCREEN_MACOS_RESOURCES "${resource_name}" resource_index)
    if(resource_index EQUAL -1)
        message(FATAL_ERROR "${resource_name} is in resource.h but not in cmake/macos/embed_resources.cmake.")
    endif()
    math(EXPR resource_index "${resource_index} + 1")
    list(GET TOOLSCREEN_MACOS_RESOURCES ${resource_index} resource_path)
    set(resource_path "${CMAKE_CURRENT_SOURCE_DIR}/${resource_path}")
    if(NOT EXISTS "${resource_path}")
        message(FATAL_ERROR "${resource_name}: ${resource_path} does not exist.")
    endif()
    list(APPEND resource_files "${resource_path}")

    # The labels have names that the assembler keeps. It cannot make the table's pointers to L labels on arm64.
    set(label "_toolscreen_resource_${resource_id}")
    string(APPEND resource_data
        "    .private_extern ${label}\n    .private_extern ${label}_end\n    .p2align 4\n${label}:\n    .incbin \"${resource_path}\"\n${label}_end:\n    .byte 0\n")
    string(APPEND resource_table "    .quad ${resource_id}\n    .quad ${label}\n    .quad ${label}_end - ${label}\n")
endforeach()
string(APPEND resource_table "    .quad 0\n    .quad 0\n    .quad 0\n")

set(TOOLSCREEN_EMBEDDED_RESOURCES_ASM "${TOOLSCREEN_GENERATED_DIR}/embedded_resources.S")
file(CONFIGURE OUTPUT "${TOOLSCREEN_EMBEDDED_RESOURCES_ASM}" CONTENT "${resource_data}\n${resource_table}" @ONLY)
set_source_files_properties("${TOOLSCREEN_EMBEDDED_RESOURCES_ASM}" PROPERTIES OBJECT_DEPENDS "${resource_files}")
