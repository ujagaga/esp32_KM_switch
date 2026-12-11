cmake_minimum_required(VERSION 3.16)
# Client source is shared with the other client: ../common/km_client
set(EXTRA_COMPONENT_DIRS ../common/km_link ../common/km_client)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(km_client_s2)
