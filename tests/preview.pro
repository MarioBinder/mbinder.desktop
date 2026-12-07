QT += core network
QT -= gui
CONFIG += c++20 console
TARGET = preview-test

INCLUDEPATH += ../src
HEADERS += ../src/monitorlayout.h ../src/preview.h ../src/profiles.h
SOURCES += preview_driver.cpp ../src/monitorlayout.cpp ../src/preview.cpp ../src/profiles.cpp
