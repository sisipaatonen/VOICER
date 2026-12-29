#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>
#include "ModelEngine.h"
#include "VoiceLibrary.h"

// Records a take from the track, converts it on a background thread, and plays
// the result back at the same place on the DAW's timeline.
class VoicerRVCAudioProcessor final : public juce::AudioProcessor,
                                      private juce::Thread
{
public:
    enum class Stage
    {
        idle,       // nothing recorded yet, or the last attempt was abandoned
        armed,      // recording starts when the DAW plays
        recording,
        converting,
        ready       // at least one converted take is on the timeline
    };

    static constexpr int kOverviewSize = 96;
    using Overview = std::array<float, kOverviewSize>;

    VoicerRVCAudioProcessor();
    ~VoicerRVCAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;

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

    // Everything below is called from the message thread.
    bool selectVoice(const voicer::Voice& voice);
    bool importVoice(const juce::File& file);
    juce::String getVoiceName() const;

    void toggleRecording();     // arm, stop recording, or cancel, depending on the stage
    bool canConvertAgain() const;
    void convertAgain();        // replaces the last take, using the current voice and knobs
    void clearTakes();

    Stage getStage() const { return stage.load(); }
    bool isPlaying() const;
    int getNumTakes() const;
    double getTakeSeconds() const;        // length of the take in progress, or of the last one
    double getConvertingSeconds() const;
    Overview getOverview() const;         // level over time, for the display
    float getPlayPosition() const;        // 0..1 within the last take, or -1

    juce::String getError() const;        // empty when all is well
    juce::String getDiagnostics() const;  // text for a bug report

    juce::AudioParameterInt* pitch = nullptr;
    juce::AudioParameterFloat* formant = nullptr;

private:
    static constexpr double kMaxTakeSeconds = 20.0 * 60.0;

    // A stretch of audio and where it belongs. Never changes once it is shared.
    struct Clip
    {
        std::vector<float> audio;
        double sampleRate = 0.0;
        juce::int64 start = 0;
        bool onTimeline = false;    // false when the DAW reported no position
        Overview overview {};
    };

    struct Take : Clip
    {
        juce::String cacheId;
    };

    using TakeList = std::vector<std::shared_ptr<const Take>>;

    void run() override;
    void finishRecording();
    void convert(std::shared_ptr<const Clip> dry, bool replaceLast);
    bool renderWithProfile(voicer::ModelEngine&, const std::vector<float>& in, std::vector<float>& out);

    void processRecording(const juce::AudioBuffer<float>&, bool playing, bool hasPosition, juce::int64 position);
    void playTakes(juce::AudioBuffer<float>&, bool hasPosition, juce::int64 position);

    std::shared_ptr<const TakeList> getTakes() const;
    void setTakes(TakeList newTakes);
    void setError(const juce::String& text);

    std::atomic<Stage> stage { Stage::idle };
    std::atomic<double> currentSampleRate { 44100.0 };

    // Recording. While the stage is "recording" the audio thread owns the buffer,
    // and recordingLock guards the moment it is handed over.
    juce::SpinLock recordingLock;
    juce::HeapBlock<float> recordingBuffer;
    int recordingCapacity = 0;
    std::atomic<int> recordedSamples { 0 };
    std::atomic<bool> stopRequested { false };
    double recordingSampleRate = 0.0;
    juce::int64 recordingStart = 0;
    juce::int64 expectedPosition = 0;
    bool recordingOnTimeline = false;
    std::atomic<juce::uint32> lastBlockTime { 0 };

    std::array<std::atomic<float>, kOverviewSize> liveLevels {};
    std::atomic<int> liveLevelIndex { 0 };
    float levelPeak = 0.0f;
    int levelSamples = 0;

    // Playback. The audio thread only holds takesLock while it copies the pointer.
    mutable juce::SpinLock takesLock;
    std::shared_ptr<const TakeList> takes = std::make_shared<const TakeList>();
    std::vector<std::shared_ptr<const TakeList>> retiredTakes;   // freed off the audio thread
    std::mutex retiredMutex;
    std::atomic<bool> hostPlaying { false };
    std::atomic<juce::int64> playPosition { 0 };
    juce::int64 samplesSincePlay = 0;

    // Conversion.
    std::atomic<bool> cancelRequested { false };
    std::atomic<bool> convertAgainRequested { false };
    std::atomic<juce::uint32> convertingSince { 0 };

    mutable std::mutex infoMutex;
    voicer::Voice voice;
    std::shared_ptr<const Clip> lastRecording;
    juce::String error;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicerRVCAudioProcessor)
};
