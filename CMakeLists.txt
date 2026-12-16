cmake_minimum_required(VERSION 3.22)
project(AfroGuitar VERSION 0.1.0)

include(FetchContent)
FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG 8.0.4
  GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(AfroGuitar
  COMPANY_NAME meloboyz7
  IS_SYNTH TRUE
  NEEDS_MIDI_INPUT TRUE
  PLUGIN_MANUFACTURER_CODE Melo
  PLUGIN_CODE Afgt
  FORMATS VST3
  PRODUCT_NAME "Afro Guitar")

target_sources(AfroGuitar PRIVATE
  Source/Plugin.cpp
  Source/SfzEngine.h
  Source/GuitarSvg.h)

target_compile_definitions(AfroGuitar PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_USE_FLAC=1
  JUCE_USE_WAV=1)

target_link_libraries(AfroGuitar
  PRIVATE juce::juce_audio_utils
  PUBLIC juce::juce_recommended_config_flags)
