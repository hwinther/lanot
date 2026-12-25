# Sets PROJECT_VER from the tags of the firmware, v1.2.3. The repository has others: hub-v1.2.3 for lanot-hub, and old ones
# such as v0.2.4-mpy1.20-fix. The SDKs would take the nearest tag of any kind, and a device cannot order such versions.
#
# Include it between the project.cmake of the SDK, which has git_describe(), and project(). -DPROJECT_VER and a version.txt
# go first, as they do in the SDKs. Without git this sets nothing, and the SDK decides; without a tag it is the commit.
if(NOT DEFINED PROJECT_VER AND NOT EXISTS "${CMAKE_SOURCE_DIR}/version.txt")
    git_describe(lanot_version "${CMAKE_SOURCE_DIR}" --match "v[0-9]*.[0-9]*.[0-9]*" --exclude "*-*")
    if(lanot_version)
        set(PROJECT_VER "${lanot_version}")
    endif()
endif()
