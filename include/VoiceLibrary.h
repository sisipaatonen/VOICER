#pragma once

#include <JuceHeader.h>
#include <optional>
#include <vector>

namespace voicer
{
struct Voice
{
    enum class Kind { rvc, onnx, localProfile };

    juce::String name;
    juce::File file;
    Kind kind = Kind::rvc;
    bool isFactory = false;
};

// Finds the voices on disk. A user's voice wins over a factory voice of the same name.
class VoiceLibrary
{
public:
    static std::vector<Voice> list();
    static std::optional<Voice> find(const juce::String& name);

    // Describes the file, or explains in outError why it is not a usable voice.
    static std::optional<Voice> inspect(const juce::File& file, juce::String& outError);

    // Copies a voice into the user's folder. Never replaces a different voice.
    static std::optional<Voice> import(const juce::File& file, juce::String& outError);

    // The .index file of an RVC voice, or the feature encoder of an ONNX voice.
    static juce::File findCompanionFile(const Voice& voice);
};
} // namespace voicer
