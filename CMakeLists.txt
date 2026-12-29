cmake_minimum_required(VERSION 3.28)

project(toml-editor VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT MSVC)
	add_compile_options(-Wall -Wextra)
endif()

# libtoml (https://github.com/brglng/libtoml, MPL 2.0), pinned so a parser
# change cannot alter behaviour silently. Its own CMake links pthread, which
# on mingw would pull in libwinpthread-1.dll; the code never calls pthread,
# so src/toml.c is compiled into the core library directly instead.
include(FetchContent)
FetchContent_Declare(libtoml
	GIT_REPOSITORY https://github.com/brglng/libtoml.git
	GIT_TAG ad9d34a73fff2a297235fef6219c4036c5f60bf5
	EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(libtoml)

set_source_files_properties(${libtoml_SOURCE_DIR}/src/toml.c PROPERTIES COMPILE_OPTIONS "-w")

# Portable core: everything except the UI. The tests link it natively.
add_library(toml_editor_core STATIC
	src/util.c
	src/scan.c
	src/sourcemap.c
	src/model.c
	src/edit.c
	${libtoml_SOURCE_DIR}/src/toml.c
)
target_include_directories(toml_editor_core PUBLIC
	${CMAKE_CURRENT_SOURCE_DIR}/src
	${libtoml_SOURCE_DIR}/include
)

if(WIN32)
	enable_language(RC)

	# GUI subsystem: WinMain, no console window.
	add_executable(toml-editor WIN32
		src/main.c
		src/winui.c
		src/splash.c
		src/toml-editor.rc
	)
	target_include_directories(toml-editor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
	target_link_libraries(toml-editor PRIVATE
		toml_editor_core
		comctl32
		shell32
		ole32
		uxtheme
		dwmapi
		gdiplus
		gdi32
		user32
	)
	if(NOT MSVC)
		# Self-contained exe: no libgcc / libwinpthread DLL next to it.
		target_link_options(toml-editor PRIVATE -static)
	endif()
	if(MINGW)
		# The code uses %zu and vsnprintf(NULL, 0, ...): pin the C99
		# printf implementation instead of relying on the toolchain default.
		target_compile_definitions(toml-editor PRIVATE __USE_MINGW_ANSI_STDIO=1)
	endif()
endif()

include(CTest)
if(BUILD_TESTING AND NOT CMAKE_CROSSCOMPILING)
	set(TOML_EDITOR_FIXTURE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/config)
	foreach(name scan sourcemap edit)
		add_executable(test_${name} tests/test_${name}.c)
		target_link_libraries(test_${name} PRIVATE toml_editor_core)
	endforeach()
	add_test(NAME scan COMMAND test_scan ${TOML_EDITOR_FIXTURE_DIR})
	add_test(NAME sourcemap COMMAND test_sourcemap ${TOML_EDITOR_FIXTURE_DIR})
	add_test(NAME edit COMMAND test_edit ${TOML_EDITOR_FIXTURE_DIR}
		${CMAKE_CURRENT_BINARY_DIR}/edit_write_test.toml)
endif()
