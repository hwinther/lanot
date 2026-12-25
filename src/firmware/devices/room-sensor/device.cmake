# Read by src/firmware/CMakeLists.txt before project(). Only what main needs is built, and the linker leaves out what is not
# used of that: none of the servers, and so no web page either.
idf_build_set_property(MINIMAL_BUILD ON)
set(LANOT_WEB_UI "OFF" CACHE STRING "Not for this device")
