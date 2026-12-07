QT += core gui network qml quick quickcontrols2
CONFIG += c++20 release
TEMPLATE = app
TARGET = mbinder.desktop
LIBS += -lLayerShellQtInterface

HEADERS += \
    src/backend.h \
    src/monitorlayout.h \
    src/preview.h \
    src/profiles.h \
    src/theme.h \
    src/translator.h

SOURCES += \
    src/main.cpp \
    src/backend.cpp \
    src/monitorlayout.cpp \
    src/preview.cpp \
    src/profiles.cpp \
    src/theme.cpp \
    src/translator.cpp

RESOURCES += src/resources.qrc
