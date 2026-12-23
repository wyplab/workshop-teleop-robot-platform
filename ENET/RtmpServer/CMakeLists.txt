project(RtmpSvr)
set(CMAKE_CXX_STANDARD 17)
find_package(Threads REQUIRED)

include_directories(${CMAKE_SOURCE_DIR}/RtmpServer)

aux_source_directory(. RTMP_SRC)

add_executable(
    RtmpSvr
    ${RTMP_SRC}
)

target_link_libraries(
    RtmpSvr
    Threads::Threads
    EdoyunNet
)