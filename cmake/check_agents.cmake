# cmake -P check_agents.cmake <DLL>...
# toolscreen-wrapper.exe gives these DLLs to Java, which can only load them with this export.
math(EXPR LAST "${CMAKE_ARGC} - 1")
foreach(INDEX RANGE 3 ${LAST})
    set(DLL "${CMAKE_ARGV${INDEX}}")
    file(STRINGS "${DLL}" FOUND REGEX "^Agent_OnLoad$" LIMIT_COUNT 1)
    if(NOT FOUND)
        message(FATAL_ERROR "${DLL} has no Agent_OnLoad export, so Java cannot load it. If it is a published liblogger, run the workflow \"Build Liblogger\".")
    endif()
endforeach()
