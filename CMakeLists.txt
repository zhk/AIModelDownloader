cmake_minimum_required(VERSION 3.16)
project(amdlg LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(AMDL_CORE
  src/config.cpp
  src/download.cpp
  src/http.cpp
  src/i18n.cpp
  src/json.cpp
  src/log.cpp
  src/sites.cpp
  src/util.cpp)

# 图形界面版（Win32）
add_executable(amdlg WIN32 ${AMDL_CORE} src/gui.cpp res/app.rc)

if(MSVC)
  enable_language(RC)
  target_compile_options(amdlg PRIVATE /EHsc /W3 /MT /utf-8)
  target_compile_definitions(amdlg PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(amdlg PRIVATE -Wall)
endif()

target_compile_definitions(amdlg PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_include_directories(amdlg PRIVATE res)
target_link_libraries(amdlg PRIVATE winhttp bcrypt comctl32 shell32 user32 gdi32 ole32)
set_target_properties(amdlg PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
