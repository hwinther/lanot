# Read by src/firmware/CMakeLists.txt before project(). Only what main needs is built: none of the servers, the network
# component or the updates, and so no web page either.
idf_build_set_property(MINIMAL_BUILD ON)

# The device cannot fetch updates yet, so there is no .ota.bin either
set(LANOT_NO_UPDATES ON)
