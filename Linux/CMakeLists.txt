cmake_minimum_required(VERSION 3.22)
project(lgtv-companion CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()
option(STATIC_DEPS "Link OpenSSL and the C++ runtime statically, so that the binaries run on other distributions" ON)
if(STATIC_DEPS)
	set(OPENSSL_USE_STATIC_LIBS ON)
	set(STATIC_RUNTIME -static-libstdc++ -static-libgcc)
endif()

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Boost REQUIRED)
find_package(nlohmann_json REQUIRED)
find_library(SYSTEMD_LIBRARY systemd REQUIRED)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
add_library(core STATIC
	${ROOT}/Common/event.cpp
	${ROOT}/Common/log.cpp
	${ROOT}/Common/preferences.cpp
	${ROOT}/Common/tools.cpp
	ipc_v2_linux.cpp
	tools_linux.cpp
	transient_arp_linux.cpp)
target_link_libraries(core PUBLIC Boost::headers OpenSSL::SSL OpenSSL::Crypto nlohmann_json::nlohmann_json Threads::Threads)

add_executable(lgtv-companiond
	daemon.cpp
	address_keeper.cpp
	"${ROOT}/LGTV Companion Service/button_client.cpp"
	"${ROOT}/LGTV Companion Service/companion.cpp"
	"${ROOT}/LGTV Companion Service/web_os_client.cpp")
target_link_libraries(lgtv-companiond core ${SYSTEMD_LIBRARY} ${STATIC_RUNTIME})

add_executable(lgtvcli "${ROOT}/LGTV Companion Console/Console.cpp")
target_link_libraries(lgtvcli core ${STATIC_RUNTIME})

# The settings window uses the Qt 6 of the system, which is part of KDE Plasma
find_package(Qt6 REQUIRED COMPONENTS Widgets Network)
add_library(gui STATIC gui/main_window.cpp)
target_link_libraries(gui PUBLIC Qt6::Widgets Qt6::Network)
target_compile_features(gui PUBLIC cxx_std_20)
add_executable(lgtv-companion gui/main.cpp)
target_link_libraries(lgtv-companion gui)
add_executable(gui_test tests/gui_test.cpp)
target_link_libraries(gui_test gui)

install(TARGETS lgtv-companiond lgtvcli lgtv-companion RUNTIME DESTINATION bin)
