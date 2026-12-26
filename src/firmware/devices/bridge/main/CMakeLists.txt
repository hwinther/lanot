# The program of nodetest with prometheus_bridge and another configuration. A device of its own and not an option of nodetest:
# updates are only accepted from the same device, so an image of nodetest cannot take the place of the bridge by mistake.
set(LANOT_WITH_BRIDGE "${CMAKE_CURRENT_LIST_DIR}/../bridge.conf")
include("${CMAKE_CURRENT_LIST_DIR}/../../nodetest/main/CMakeLists.txt")
