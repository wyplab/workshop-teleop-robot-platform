QT       += core gui network multimedia opengl openglwidgets

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

CONFIG += c++20
win32-msvc*:QMAKE_CXXFLAGS += /utf-8
HEADERS += Puller/UI/PlaybackHealth.h

# You can make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

SOURCES += \
    main.cpp \
    ECloudAssistant.cpp

HEADERS += \
    ECloudAssistant.h


#引入UI模块

include($$PWD/UI/UI.pri)
include($$PWD/Net/Net.pri)
include($$PWD/Teleop/Teleop.pri)
include($$PWD/Codec/Codec.pri)
include($$PWD/Pusher/Pusher.pri)
include($$PWD/Puller/Puller.pri)

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

RESOURCES += \
    res.qrc

HEADERS += Preview/TeleopPreview.h
