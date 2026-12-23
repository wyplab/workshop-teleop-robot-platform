INCLUDEPATH += $$PWD

HEADERS += \
    $$PWD/IControlledAgent.h \
    $$PWD/GamepadInput.h \
    $$PWD/TeleopController.h

SOURCES += \
    $$PWD/GamepadInput.cpp \
    $$PWD/TeleopController.cpp

LIBS += -lwinmm
