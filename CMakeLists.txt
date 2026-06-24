cmake_minimum_required(VERSION 3.22)
project(VoicerRVC VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(APPLE)
  execute_process(
    COMMAND xcrun --show-sdk-path
    OUTPUT_VARIABLE APPLE_SDK_PATH
    OUTPUT_STRIP_TRAILING_WHITESPACE
  )

  if(APPLE_SDK_PATH)
    add_compile_options(
      $<$<COMPILE_LANGUAGE:CXX>:-stdlib=libc++>
      $<$<COMPILE_LANGUAGE:CXX>:-isysroot>
      $<$<COMPILE_LANGUAGE:CXX>:${APPLE_SDK_PATH}>
      $<$<COMPILE_LANGUAGE:CXX>:-I${APPLE_SDK_PATH}/usr/include/c++/v1>
    )
    add_link_options(
      -stdlib=libc++
      -isysroot ${APPLE_SDK_PATH}
    )
  endif()
endif()

# ---- JUCE ----
# Set JUCE_DIR externally or use FetchContent fallback.
if(NOT JUCE_DIR)
  include(FetchContent)
  FetchContent_Declare(
    juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.6
  )
  FetchContent_MakeAvailable(juce)
else()
  add_subdirectory(${JUCE_DIR} juce)
endif()

option(VOICER_USE_ONNX_RUNTIME "Enable ONNX Runtime-backed RVC inference" OFF)
set(VOICER_ONNX_RUNTIME_ROOT "" CACHE PATH "Path to ONNX Runtime root directory")

juce_add_plugin(VoicerRVC
  COMPANY_NAME "VOICER"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  COPY_PLUGIN_AFTER_BUILD TRUE
  PLUGIN_MANUFACTURER_CODE VOCR
  PLUGIN_CODE VCRV
  FORMATS AU Standalone
  PRODUCT_NAME "Voicer RVC"
)

juce_generate_juce_header(VoicerRVC)

target_sources(VoicerRVC
  PRIVATE
    src/PluginProcessor.cpp
    src/PluginEditor.cpp
    src/ModelEngine.cpp
)

target_include_directories(VoicerRVC
  PRIVATE
    include
)

if(VOICER_USE_ONNX_RUNTIME)
  if(NOT VOICER_ONNX_RUNTIME_ROOT)
    message(FATAL_ERROR "VOICER_USE_ONNX_RUNTIME is ON but VOICER_ONNX_RUNTIME_ROOT is not set")
  endif()

  target_include_directories(VoicerRVC PRIVATE
    ${VOICER_ONNX_RUNTIME_ROOT}/include
  )

  if(APPLE)
    find_library(VOICER_ONNXRUNTIME_LIB
      NAMES onnxruntime
      PATHS ${VOICER_ONNX_RUNTIME_ROOT}/lib
      NO_DEFAULT_PATH
      REQUIRED
    )
    target_link_libraries(VoicerRVC PUBLIC ${VOICER_ONNXRUNTIME_LIB})
  endif()
endif()

target_compile_definitions(VoicerRVC
  PRIVATE
    VOICER_USE_ONNX_RUNTIME=$<BOOL:${VOICER_USE_ONNX_RUNTIME}>
  PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
)

target_link_libraries(VoicerRVC
  PRIVATE
    juce::juce_audio_utils
    juce::juce_dsp
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# Code-sign the AU plugin after building for M1 compatibility
if(APPLE)
  add_custom_command(TARGET VoicerRVC_AU POST_BUILD
    COMMAND /usr/bin/codesign --force --deep --sign -
      "$<TARGET_BUNDLE_DIR:VoicerRVC_AU>"
    VERBATIM
    COMMENT "Code-signing AU plugin for macOS"
  )
endif()

juce_add_gui_app(VoicerModelMaker
  PRODUCT_NAME "Voicer Model Maker"
)

juce_generate_juce_header(VoicerModelMaker)

target_sources(VoicerModelMaker
  PRIVATE
    tools/ModelMakerMain.cpp
)

target_include_directories(VoicerModelMaker
  PRIVATE
    include
)

target_link_libraries(VoicerModelMaker
  PRIVATE
    juce::juce_audio_formats
    juce::juce_dsp
    juce::juce_gui_extra
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

target_compile_definitions(VoicerModelMaker
  PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
)
