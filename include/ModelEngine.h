#pragma once

#include <JuceHeader.h>
#include <atomic>

namespace voicer
{
class ModelEngine
{
public:
    virtual ~ModelEngine() = default;

    struct RuntimeOptions
    {
        int speakerId = 0;
        int profile = 0;
        double sampleRate = 44100.0;
        int pitchSemitones = 0;
        float formantShiftSemitones = 0.0f;
    };

    virtual bool loadModel(const juce::File& file, double sampleRate) = 0;
    virtual void reset(double sampleRate, int maxBlockSize) = 0;
    virtual void setRuntimeOptions(const RuntimeOptions& options) = 0;
    virtual void setAuxModels(const juce::File& featureEncoderModel)
    {
        juce::ignoreUnused(featureEncoderModel);
    }

    // A long processFrame() returns false soon after the flag becomes true.
    virtual void setCancelFlag(const std::atomic<bool>* flag)
    {
        juce::ignoreUnused(flag);
    }

    // in/out are mono, frame-sized spans.
    virtual bool processFrame(const juce::AudioBuffer<float>& in,
                              juce::AudioBuffer<float>& out) = 0;

    virtual int getAlgorithmicLatencySamples() const = 0;
    virtual juce::String getName() const = 0;
    virtual juce::String getLastError() const = 0;
    virtual juce::String getModelInfo() const = 0;
};

std::unique_ptr<ModelEngine> createPassThroughEngine();
std::unique_ptr<ModelEngine> createRvcOnnxEngine();
std::unique_ptr<ModelEngine> createRvcPthEngine();
std::unique_ptr<ModelEngine> createLocalProfileEngine();
} // namespace voicer
