cmake_minimum_required(VERSION 3.20)

project(WindowsMusicToNote LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(WindowsMusicToNote WIN32
  main.cpp
  MainWindow.cpp
  AudioParser.cpp
  NoteDetector.cpp
  SheetRenderer.cpp
  MidiPlayer.cpp
  AquilaFft.cpp
  app.rc  # 资源文件（包含 manifest）
)

target_include_directories(WindowsMusicToNote PRIVATE 
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

# Win32 Unicode entrypoint (wWinMain) + common MSVC quality-of-life defines
target_compile_definitions(WindowsMusicToNote PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
)

if (MSVC)
  # Ensure UTF-8 source decoding so Chinese comments/strings don't break tokenization on some code pages.
  target_compile_options(WindowsMusicToNote PRIVATE /W4 /permissive- /EHsc /utf-8)
elseif (MINGW)
  # MinGW needs -municode for wWinMain entry point
  target_link_options(WindowsMusicToNote PRIVATE -municode)
endif()

target_link_libraries(WindowsMusicToNote PRIVATE
  user32
  gdi32
  comdlg32
  comctl32   # 现代控件样式
  gdiplus    # GDI+ 抗锯齿绘制
  winmm      # Windows Multimedia API (MIDI)
)

add_executable(NoteDetectorTests
  NoteDetectorTests.cpp
  NoteDetector.cpp
  AquilaFft.cpp
)

target_include_directories(NoteDetectorTests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_compile_definitions(NoteDetectorTests PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
)

if (MSVC)
  target_compile_options(NoteDetectorTests PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

enable_testing()
add_test(NAME NoteDetectorTests COMMAND NoteDetectorTests)
