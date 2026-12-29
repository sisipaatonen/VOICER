cmake_minimum_required(VERSION 3.22)

# VERSION holds the full release name, for example 1.1.0-beta.1.
file(STRINGS VERSION VOICER_VERSION LIMIT_COUNT 1)
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" VOICER_VERSION_NUMBER "${VOICER_VERSION}")

# Without these two, the plugin only loads on Macs with the same processor and at
# least the same macOS version as the Mac that built it. They have to be set
# before project().
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Oldest supported macOS")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal build")

project(VoicerRVC VERSION ${VOICER_VERSION_NUMBER} LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---- JUCE ----
# Set JUCE_DIR to use a local copy.
if(JUCE_DIR)
  add_subdirectory(${JUCE_DIR} juce)
else()
  include(FetchContent)
  FetchContent_Declare(juce
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.15
    GIT_SHALLOW TRUE
  )
  FetchContent_MakeAvailable(juce)
endif()

option(VOICER_USE_ONNX_RUNTIME "Enable ONNX Runtime-backed RVC inference" OFF)
set(VOICER_ONNX_RUNTIME_ROOT "" CACHE PATH "Path to ONNX Runtime root directory")
option(VOICER_BUILD_TESTS "Build the test host" ON)

juce_add_binary_data(VoicerResources SOURCES
  resources/fonts/Geist-Medium.ttf
  resources/fonts/Geist-Bold.ttf
  resources/fonts/GeistMono-Medium.ttf
  resources/fonts/GeistMono-SemiBold.ttf
  resources/icons/arrow-clockwise.svg
  resources/icons/caret-down.svg
  resources/icons/caret-left.svg
  resources/icons/caret-right.svg
  resources/icons/microphone.svg
  resources/icons/plus.svg
  resources/icons/record.svg
  resources/icons/stop.svg
  resources/icons/trash.svg
  resources/icons/x.svg
)
set_target_properties(VoicerResources PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

set(VOICER_DEFINITIONS
  VOICER_VERSION="${VOICER_VERSION}"
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
)

# ---- Plugin ----
juce_add_plugin(VoicerRVC
  COMPANY_NAME "VOICER"
  BUNDLE_ID "com.voicer.plugin"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
  PLUGIN_MANUFACTURER_CODE VOCR
  PLUGIN_CODE VCRV
  FORMATS AU Standalone
  PRODUCT_NAME "Voicer RVC"
)

juce_generate_juce_header(VoicerRVC)

target_sources(VoicerRVC PRIVATE
  src/ModelEngine.cpp
  src/PluginEditor.cpp
  src/PluginProcessor.cpp
  src/RvcPthEngine.cpp
  src/VoiceLibrary.cpp
  src/VoicerLookAndFeel.cpp
)

target_include_directories(VoicerRVC PUBLIC include)

if(VOICER_USE_ONNX_RUNTIME)
  if(NOT VOICER_ONNX_RUNTIME_ROOT)
    message(FATAL_ERROR "VOICER_USE_ONNX_RUNTIME is ON but VOICER_ONNX_RUNTIME_ROOT is not set")
  endif()

  target_include_directories(VoicerRVC PRIVATE ${VOICER_ONNX_RUNTIME_ROOT}/include)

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

target_compile_definitions(VoicerRVC PUBLIC
  ${VOICER_DEFINITIONS}
  VOICER_USE_ONNX_RUNTIME=$<BOOL:${VOICER_USE_ONNX_RUNTIME}>
)

target_link_libraries(VoicerRVC
  PRIVATE
    VoicerResources
    juce::juce_audio_utils
    juce::juce_dsp
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# ---- Model Maker ----
juce_add_gui_app(VoicerModelMaker
  PRODUCT_NAME "Voicer Model Maker"
  COMPANY_NAME "VOICER"
  BUNDLE_ID "com.voicer.modelmaker"
)

juce_generate_juce_header(VoicerModelMaker)

target_sources(VoicerModelMaker PRIVATE
  src/VoicerLookAndFeel.cpp
  tools/ModelMakerMain.cpp
)

target_include_directories(VoicerModelMaker PRIVATE include)
target_compile_definitions(VoicerModelMaker PUBLIC ${VOICER_DEFINITIONS})

target_link_libraries(VoicerModelMaker
  PRIVATE
    VoicerResources
    juce::juce_gui_extra
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# ---- Tests ----
# Loads the plugin the way a DAW does and takes it through a whole session.
if(VOICER_BUILD_TESTS)
  add_executable(VoicerTestHost tests/TestHost.cpp)
  set_target_properties(VoicerTestHost PROPERTIES OUTPUT_NAME voicer-test-host)
  target_link_libraries(VoicerTestHost PRIVATE VoicerRVC)
  # The plugin links JUCE privately; the test sees exactly the same setup.
  target_include_directories(VoicerTestHost PRIVATE $<TARGET_PROPERTY:VoicerRVC,INCLUDE_DIRECTORIES>)
  target_compile_definitions(VoicerTestHost PRIVATE $<TARGET_PROPERTY:VoicerRVC,COMPILE_DEFINITIONS>)
endif()
