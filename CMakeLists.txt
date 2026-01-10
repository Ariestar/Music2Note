cmake_minimum_required(VERSION 3.20)

project(WindowsMusicToNote LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# aubio library (minimal build - only tempo/beat tracking)
set(AUBIO_SOURCES
  aubio/src/fvec.c
  aubio/src/cvec.c
  aubio/src/lvec.c
  aubio/src/fmat.c
  aubio/src/mathutils.c
  aubio/src/musicutils.c
  aubio/src/vecutils.c
  aubio/src/temporal/filter.c
  aubio/src/temporal/biquad.c
  aubio/src/temporal/c_weighting.c
  aubio/src/temporal/a_weighting.c
  aubio/src/spectral/fft.c
  aubio/src/spectral/phasevoc.c
  aubio/src/spectral/specdesc.c
  aubio/src/spectral/ooura_fft8g.c
  aubio/src/spectral/statistics.c
  aubio/src/spectral/awhitening.c
  aubio/src/onset/onset.c
  aubio/src/onset/peakpicker.c
  aubio/src/tempo/tempo.c
  aubio/src/tempo/beattracking.c
  aubio/src/utils/log.c
  aubio/src/utils/hist.c
  aubio/src/utils/scale.c
  aubio/src/pitch/pitch.c
  aubio/src/pitch/pitchyin.c
  aubio/src/pitch/pitchyinfft.c
  aubio/src/pitch/pitchyinfast.c
  aubio/src/pitch/pitchmcomb.c
  aubio/src/pitch/pitchfcomb.c
  aubio/src/pitch/pitchschmitt.c
  aubio/src/pitch/pitchspecacf.c
)

add_library(aubio STATIC ${AUBIO_SOURCES})
target_include_directories(aubio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/aubio/src)
target_compile_definitions(aubio PRIVATE 
  HAVE_C99_VARARGS_MACROS
  HAVE_STDLIB_H
  HAVE_STDIO_H
  HAVE_MATH_H
  HAVE_STRING_H
  HAVE_LIMITS_H
  HAVE_STDARG_H
)

add_executable(WindowsMusicToNote WIN32
  main.cpp
  MainWindow.cpp
  AudioParser.cpp
  NoteDetector.cpp
  SheetRenderer.cpp
  MidiPlayer.cpp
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
  aubio
)

add_executable(NoteDetectorTests
  NoteDetectorTests.cpp
  NoteDetector.cpp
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

target_link_libraries(NoteDetectorTests PRIVATE aubio)
