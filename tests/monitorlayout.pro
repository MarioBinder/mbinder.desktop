QT += core testlib
QT -= gui
CONFIG += c++20 console testcase
TARGET = monitorlayout-tests
INCLUDEPATH += ../src
SOURCES += layout-test.cpp ../src/monitorlayout.cpp
