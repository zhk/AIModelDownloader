cmake_minimum_required(VERSION 3.16)
project(amdl LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(AMDL_CORE
  src/config.cpp
  src/download.cpp
  src/http.cpp
  src/json.cpp
  src/log.cpp
  src/sites.cpp
  src/util.cpp)

# 控制台版
add_executable(amdl ${AMDL_CORE} src/ui.cpp src/main.cpp res/app.rc)
# 图形界面版（Win32）
add_executable(amdlg WIN32 ${AMDL_CORE} src/gui.cpp res/app.rc)

if(MSVC)
  enable_language(RC)
endif()

foreach(tgt amdl amdlg)
  target_compile_definitions(${tgt} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
  target_include_directories(${tgt} PRIVATE res)
  target_link_libraries(${tgt} PRIVATE winhttp bcrypt comctl32 shell32 user32 gdi32 ole32)
  if(MSVC)
    target_compile_options(${tgt} PRIVATE /EHsc /W3 /MT /utf-8)
    target_compile_definitions(${tgt} PRIVATE _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${tgt} PRIVATE -Wall)
  endif()
  set_target_properties(${tgt} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
endforeach()
