# cmake -DSOURCE=<Toolscreen-<version>-macos.zip> -DDESTINATION=<file for the JAR> -P stage_macos_package.cmake
if(EXISTS "${SOURCE}")
    configure_file("${SOURCE}" "${DESTINATION}" COPYONLY)
else()
    file(REMOVE "${DESTINATION}")
    message("The JAR will not install on macOS: there is no ${SOURCE}.")
endif()
