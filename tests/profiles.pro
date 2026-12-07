QT += core testlib
QT -= gui
CONFIG += c++20 console testcase
TARGET = profile-tests
INCLUDEPATH += ../src
SOURCES += profile-tests.cpp ../src/profiles.cpp ../src/monitorlayout.cpp
OBJECTS_DIR = objects
