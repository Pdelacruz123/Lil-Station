# Antes de project(), para que rija la política CMP0091 (CMAKE_MSVC_RUNTIME_LIBRARY).
# 3.28: FetchContent_Declare(... EXCLUDE_FROM_ALL) existe desde esa versión.
cmake_minimum_required(VERSION 3.28)
project(LilStation LANGUAGES C CXX)

if(NOT MSVC)
  message(FATAL_ERROR "Lil Station se compila con Visual Studio (MSVC).")
endif()

# Runtime de C++ estático (/MT): los .exe arrancan sin instalar el Visual C++ Redistributable.
# Va antes de traer dependencias para que todo el árbol use el mismo runtime.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
option(BUILD_SHARED_LIBS "Compilar las dependencias como DLL" OFF)

# --- whisper.cpp (Parakeet + ggml), compilado dentro de lilstation-parakeet.exe -------------
# Release estable fijo, comprobado por hash: actualizarlo = cambiar URL y hash juntos.
# Opciones de CPU (Claude.md, "Transcripción"): AVX2 fijo para que corra en otras PCs, no
# solo en la que compila. La app revisa AVX2 antes de transcribir. BMI2 apagado: la revisión
# es solo de AVX2 y BMI2 casi no cambia la velocidad.
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
set(GGML_AVX ON CACHE BOOL "" FORCE)
set(GGML_AVX2 ON CACHE BOOL "" FORCE)
set(GGML_FMA ON CACHE BOOL "" FORCE)
set(GGML_F16C ON CACHE BOOL "" FORCE)
set(GGML_BMI2 OFF CACHE BOOL "" FORCE)
set(GGML_AVX512 OFF CACHE BOOL "" FORCE)
# Con MSVC, OpenMP necesita vcomp140.dll, que es parte del Redistributable.
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(whisper
  URL https://github.com/ggml-org/whisper.cpp/archive/refs/tags/v1.9.6.tar.gz
  URL_HASH SHA256=7ab15dc88022d2425ad94dcffd8abbf1b6d7018089b4e48d6b40780738e0b445
  EXCLUDE_FROM_ALL  # se compila solo lo que se enlaza (parakeet + ggml)
)
FetchContent_MakeAvailable(whisper)

# Opciones comunes de nuestros .exe.
function(lilstation_options target)
  target_compile_features(${target} PRIVATE cxx_std_17)
  # NOMINMAX: windows.h define min/max como macros y rompen std::min/std::max.
  target_compile_definitions(${target} PRIVATE UNICODE _UNICODE NOMINMAX)
  # /utf-8: los fuentes tienen acentos; sin esto MSVC los lee con la página de códigos local.
  target_compile_options(${target} PRIVATE /utf-8 /W4)
endfunction()

# --- La app ----------------------------------------------------------------------------------
add_executable(LilStation WIN32
  src/main.cpp
  src/player.cpp
  src/wsola.cpp
  src/config.cpp
  src/library.cpp
  src/process.cpp
  src/jobs.cpp
  src/theme.cpp
  src/transcript.cpp
  src/libraryview.cpp
  src/popup.cpp
  src/about.cpp
  src/appearance.cpp
  src/scrollbar.cpp
  res/app.manifest
  res/app.rc
)
lilstation_options(LilStation)
target_link_libraries(LilStation PRIVATE
  mfplat mfreadwrite mfuuid  # Media Foundation (decodificar)
  mmdevapi avrt              # WASAPI (activar el dispositivo) y MMCSS
  bcrypt                     # SHA-256 de lo que se baja
  dwmapi                     # barra de título oscura
  windowscodecs              # GUID de WIC (miniaturas); la DLL la carga COM desde System32
  comdlg32 shell32 ole32
  delayimp                   # necesario para /DELAYLOAD
)
# Seguridad: estas DLL no son "KnownDLLs", así que Windows las buscaría primero junto al .exe
# (una DLL plantada en Descargas se cargaría antes que nuestro código). En diferido se cargan
# recién al usarlas, después de que main.cpp limita la búsqueda a System32.
target_link_options(LilStation PRIVATE
  /DELAYLOAD:mfplat.dll
  /DELAYLOAD:mfreadwrite.dll
  /DELAYLOAD:mmdevapi.dll
  /DELAYLOAD:avrt.dll
  /DELAYLOAD:bcrypt.dll
  /DELAYLOAD:dwmapi.dll
)

# --- El transcriptor (proceso aparte, sin ventana) ------------------------------------------
add_executable(lilstation-parakeet
  src/parakeet_main.cpp
  src/resampler.cpp
  src/process.cpp
)
lilstation_options(lilstation-parakeet)
target_link_libraries(lilstation-parakeet PRIVATE parakeet mfplat mfreadwrite mfuuid ole32 delayimp)
# Mismo motivo que arriba. CONSOLE: sin ventana propia; la app lo lanza con CREATE_NO_WINDOW.
target_link_options(lilstation-parakeet PRIVATE
  /SUBSYSTEM:CONSOLE
  /DELAYLOAD:mfplat.dll
  /DELAYLOAD:mfreadwrite.dll
)
# La app lo busca junto a LilStation.exe.
add_dependencies(LilStation lilstation-parakeet)

# Licencia y avisos de terceros junto al .exe, para distribuirlos juntos.
add_custom_command(TARGET LilStation POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE
          ${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt
          $<TARGET_FILE_DIR:LilStation>
)
