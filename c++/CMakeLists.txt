cmake_minimum_required(VERSION 3.16)

project(TestRadioIntenet LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core Network)
find_package(Qt6 REQUIRED COMPONENTS Core Network)

find_path(LIBVLC_INCLUDE_DIR NAMES vlc/vlc.h REQUIRED)
find_library(LIBVLC_LIBRARY NAMES vlc REQUIRED)

add_executable(TestRadioIntenet
  main.cpp

  my_worker.h
)

target_include_directories(TestRadioIntenet PRIVATE
  ${LIBVLC_INCLUDE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_link_libraries(TestRadioIntenet PRIVATE
  Qt${QT_VERSION_MAJOR}::Core
  Qt${QT_VERSION_MAJOR}::Network
  ${LIBVLC_LIBRARY}
)

include(GNUInstallDirs)
install(TARGETS TestRadioIntenet
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
