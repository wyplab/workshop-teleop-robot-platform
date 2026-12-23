cmake_minimum_required(VERSION 3.20.0)

project(MyProject)

set(CMAKE_CXX_STANDARD 11)

# 信令线上协议单一来源（仓库根 common/teleop_protocol.h），ENET 各子目录经 -I 引用
include_directories(${CMAKE_SOURCE_DIR}/../common)

set(EXECUTABLE_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/bin)
#静态库的输出路径
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/lib)
#动态库的输出路径
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/lib)
#可执行文件的输出路径
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin)


add_subdirectory(${PROJECT_SOURCE_DIR}/EdoyunNet)
add_subdirectory(${PROJECT_SOURCE_DIR}/RtmpServer)
add_subdirectory(${PROJECT_SOURCE_DIR}/SigServer)
add_subdirectory(${PROJECT_SOURCE_DIR}/LoadBanceServer)
add_subdirectory(${PROJECT_SOURCE_DIR}/LoginServer)
add_subdirectory(${PROJECT_SOURCE_DIR}/RobotSim)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()