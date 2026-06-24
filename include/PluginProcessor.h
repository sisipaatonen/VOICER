#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <mutex>
#include <thread>
#include "ModelEngine.h"

class VoicerRVCAudioProcessor final : public juce::AudioProcessor
{
public:
    VoicerRVCAudioProcessor();
    ~VoicerRVCAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    bool loadModel(const juce::File& file);
    bool loadModelByName(const juce::String& modelName);
    juce::StringArray getAvailableModelNames() const;
    juce::StringArray getRecentModelNames(int maxCount = 12) const;
    juce::File getModelsRootDirectory() const;
    juce::String getStatusText() const;
    juce::String getModelInfoText() const;
    juce::String getTransferStateText() const;
    double getCapturedSeconds() const;
    double getRenderedSeconds() const;
    bool hasLoadedModel() const { return loadedModelPath.existsAsFile(); }
    bool isTransferEnabled() const { return transferArmed.load(); }

    void startTransfer();
    bool launchModelMaker();

private:
    enum class TransferState
    {
        live,
        capturing,
        rendering,
        ready,
        playing
    };

    enum class LoadedModelKind
    {
        none,
        localProfile,
        onnxRvc,
        rvcPth
    };

    struct RenderSegment
    {
        std::vector<float> mono;
        double sampleRate = 0.0;
        juce::int64 startSamplePos = 0;
        bool timelineValid = false;
        int playbackReadPos = 0;
        juce::String cacheId;
    };

    void updateReportedLatency();
    bool isHostTransportPlaying() const;
    bool getHostTransportSamplePosition(juce::int64& outSamplePos, bool* outIsPlaying = nullptr) const;
    void updateAutoTransferState(bool hostPlaying, bool hasHostSamplePos, juce::int64 hostSamplePos);
    void renderCapturedAudioAsync();
    void cancelRenderThread();
    juce::String transferStateToString(TransferState state) const;
    void setStatusText(const juce::String& text);
    void setModelInfoText(const juce::String& text);

    std::unique_ptr<voicer::ModelEngine> activeEngine;
    std::unique_ptr<voicer::ModelEngine> fallbackEngine;

    juce::AudioBuffer<float> frameIn;
    juce::AudioBuffer<float> frameOut;

    std::vector<float> inputFifo;
    std::vector<float> outputFifo;

    int frameSize = 4096;
    int hopSize = 128;
    double currentSampleRate = 44100.0;

    juce::File loadedModelPath;
    juce::File loadedAuxModelPath;
    LoadedModelKind loadedModelKind = LoadedModelKind::none;
    juce::String loadedModelName;
    std::atomic<TransferState> transferState { TransferState::live };
    std::atomic<bool> transferArmed { false };
    std::atomic<bool> cancelRender { false };
    bool wasHostPlaying = false;

    mutable std::mutex transferMutex;
    std::vector<float> capturedMono;
    std::vector<RenderSegment> renderedSegments;
    juce::int64 captureStartSamplePos = 0;
    bool captureTimelineValid = false;
    std::thread renderThread;

    mutable std::mutex statusMutex;
    juce::String statusText = "No model loaded. Using pass-through.";
    juce::String modelInfoText = "No model loaded.";

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicerRVCAudioProcessor)
};
