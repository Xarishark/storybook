# The launcher. Builds the game from the player's dump (sbbuild setup) and plays it in the same window
# (build/libstorybook.so). SDL3 + RmlUi on SDL's GPU API; Linux, Windows (llvm-mingw) and macOS (the game runs as
# build/storybook-game there, as on Windows).
#
#     cmake -S launcher -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
#     cmake --build build/launcher                      -> build/storybook-launcher (Windows: build/storybook-launcher.exe, and
#                                                          storybook-launcher.exe at the top, which starts it)
#
# Needs the system's SDL3 (3.2 or newer) and FreeType. RmlUi is fetched at the pinned tag below, or taken from
# -DRMLUI_SOURCE_DIR=<folder> (an RmlUi checkout of that tag) when there is no network.
cmake_minimum_required(VERSION 3.20)
project(storybook_launcher LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL3 REQUIRED CONFIG)
find_package(Freetype REQUIRED)

set(RMLUI_TAG 6.3)
set(RMLUI_SOURCE_DIR "" CACHE PATH "An RmlUi ${RMLUI_TAG} checkout to use instead of fetching it")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_FONT_ENGINE freetype CACHE STRING "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
include(FetchContent)
if(RMLUI_SOURCE_DIR)
	FetchContent_Declare(rmlui SOURCE_DIR "${RMLUI_SOURCE_DIR}")
else()
	FetchContent_Declare(rmlui GIT_REPOSITORY https://github.com/mikke89/RmlUi.git GIT_TAG ${RMLUI_TAG} GIT_SHALLOW TRUE)
endif()
FetchContent_MakeAvailable(rmlui)
set(RMLUI_BACKENDS "${rmlui_SOURCE_DIR}/Backends")

add_executable(storybook-launcher
	src/main.cpp
	src/app.cpp
	src/build_runner.cpp
	src/config.cpp
	src/game_host.cpp
	src/platform.cpp
	src/ui_render.cpp
	src/update.cpp
	"${RMLUI_BACKENDS}/RmlUi_Platform_SDL.cpp"
	"${RMLUI_BACKENDS}/RmlUi_Renderer_SDL_GPU.cpp")
# src/shim: <SDL3_image/SDL_image.h> for RmlUi's SDL GPU renderer, without the SDL3_image library (ui_render.cpp
# makes every picture the screens use; files are loaded as BMP)
target_include_directories(storybook-launcher PRIVATE src src/shim "${RMLUI_BACKENDS}")
set(SB_VERSION "dev build" CACHE STRING "The version shown in the launcher (release builds pass the tag, e.g. v0.1.0)")
target_compile_definitions(storybook-launcher PRIVATE RMLUI_SDL_VERSION_MAJOR=3 SB_VERSION="${SB_VERSION}")
target_link_libraries(storybook-launcher PRIVATE RmlUi::Core SDL3::SDL3 ${CMAKE_DL_LIBS})
# beside storybook-game, game.so and libstorybook.so: the launcher finds the repository from its own place (build/..)
# $ORIGIN: a release ships libSDL3.so.0 beside it, which libstorybook.so (also $ORIGIN) then shares
if(APPLE)
	set(SB_ORIGIN "@loader_path")
else()
	set(SB_ORIGIN "$ORIGIN")
endif()
set_target_properties(storybook-launcher PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../build"
	BUILD_RPATH "${SB_ORIGIN}")
if(APPLE)
	# build/Storybook.app: the same program in a bundle, for Finder and the Dock (macos/make_app.sh)
	configure_file(macos/Info.plist.in "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)
	add_custom_command(TARGET storybook-launcher POST_BUILD
		COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/macos/make_app.sh" "$<TARGET_FILE:storybook-launcher>" "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
			"${CMAKE_CURRENT_SOURCE_DIR}/ui/img/icon.png" "${CMAKE_CURRENT_SOURCE_DIR}/../build/Storybook.app"
		VERBATIM)
endif()
if(WIN32)
	# a window program (no console), with UTF-8 as its code page (win32/launcher.rc); C++ runtime linked in, so that it
	# needs nothing beside it but SDL3.dll
	target_sources(storybook-launcher PRIVATE win32/launcher.rc)
	set_target_properties(storybook-launcher PROPERTIES WIN32_EXECUTABLE ON)
	target_link_options(storybook-launcher PRIVATE -static)
	target_link_libraries(storybook-launcher PRIVATE ole32 uuid)    # the desktop shortcut (IShellLink, platform.cpp)
	# storybook-launcher.exe at the top of a release: starts build/storybook-launcher.exe (Windows has no symbolic link to ship there)
	add_executable(storybook-launcher-start WIN32 win32/start.c win32/launcher.rc)
	target_compile_options(storybook-launcher-start PRIVATE -municode)
	target_link_options(storybook-launcher-start PRIVATE -static -municode)
	set_target_properties(storybook-launcher-start PROPERTIES OUTPUT_NAME storybook-launcher RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/..")
endif()
