cmake_minimum_required(VERSION 3.20.0)

project(RobotSim)

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED libavformat libavcodec libavutil)

pkg_check_modules(WORKSHOP_GL REQUIRED IMPORTED_TARGET egl gl glu)
find_package(OpenCV REQUIRED COMPONENTS core imgproc)

set(PUBLISHER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../ECloudAssistant/Pusher/rtmp")
add_library(RobotRtmp STATIC
    ${PUBLISHER_DIR}/amf.cpp
    ${PUBLISHER_DIR}/RtmpHandshake.cpp
    ${PUBLISHER_DIR}/RtmpChunk.cpp
    ${PUBLISHER_DIR}/RtmpConnection.cpp
    ${PUBLISHER_DIR}/RtmpPublisher.cpp
)
target_compile_definitions(RobotRtmp PRIVATE ENET_PUBLISHER)
target_include_directories(RobotRtmp PUBLIC ${PUBLISHER_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../EdoyunNet)
target_link_libraries(RobotRtmp PUBLIC EdoyunNet)

add_library(RobotEndpoint STATIC
    WorkshopWorld.cpp
    WorkshopRenderer.cpp
    TeleopSafety.cpp
    SimRobot.cpp
    RobotCameraPusher.cpp
    RobotSigClient.cpp
    RobotPosix.cpp
)
target_include_directories(RobotEndpoint PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_libraries(RobotEndpoint PRIVATE RobotRtmp PkgConfig::WORKSHOP_GL ${OpenCV_LIBS})
target_link_libraries(RobotEndpoint PUBLIC EdoyunNet ${FFMPEG_LIBRARIES} pthread)
add_executable(RobotSim main.cpp)
target_link_libraries(RobotSim PRIVATE RobotEndpoint)

option(BUILD_ROS_ROBOT "Build the ROS 2 camera and motion endpoint" OFF)
if(BUILD_ROS_ROBOT)
    find_package(rclcpp REQUIRED)
    find_package(geometry_msgs REQUIRED)
    find_package(sensor_msgs REQUIRED)
    find_package(cv_bridge REQUIRED)
    add_executable(RosRobot RosRobot.cpp)
    target_compile_features(RosRobot PRIVATE cxx_std_17)
    target_include_directories(RosRobot PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_libraries(RosRobot PRIVATE RobotEndpoint rclcpp::rclcpp cv_bridge::cv_bridge
        ${geometry_msgs_TARGETS} ${sensor_msgs_TARGETS} ${OpenCV_LIBS})
endif()
