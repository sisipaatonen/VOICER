#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include "ModelEngine.h"
#include "VoiceLibrary.h"

// Records a take from the track, converts it on a background thread, and plays
// the result back at the same place on the DAW's timeline.
//
// A track has one voice. Choosing another one converts every take again, from the
// original recordings, so a track never ends up with a mix of voices.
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

    static constexpr int kOverviewSize = 156;
    using Overview = std::array<float, kOverviewSize>;

    // The display divides the timeline into slots of 1/20 s.
    static constexpr int kSlotsPerSecond = 20;

    // A stretch of audio and where it belongs. Never changes once it is shared.
    struct Clip
    {
        juce::String cacheId;
        std::vector<float> audio;
        double sampleRate = 0.0;
        juce::int64 start = 0;
        bool onTimeline = false;    // false when the DAW reported no position
        juce::int64 firstSlot = 0;
        std::vector<float> levels;  // peaks, one per slot

        double startSeconds() const { return static_cast<double>(start) / sampleRate; }
        double seconds() const      { return static_cast<double>(audio.size()) / sampleRate; }
        double endSeconds() const   { return startSeconds() + seconds(); }
        float levelAt(juce::int64 slot) const
        {
            const auto index = slot - firstSlot;
            return index >= 0 && index < static_cast<juce::int64>(levels.size()) ? levels[static_cast<size_t>(index)] : 0.0f;
        }
    };

    struct Take : Clip
    {
        std::shared_ptr<const Clip> original;   // missing in takes made before 1.1
        juce::String voiceStamp;                // which voice file made this
    };

    using TakeList = std::vector<std::shared_ptr<const Take>>;   // later takes play on top

    struct Musical      // where the bars are around the playhead
    {
        double secondsPerBeat = 0.0;    // 0 when the DAW does not tell
        double barStart = 0.0;          // seconds
        double beatsPerBar = 4.0;
        int bar = 1;
    };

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
    voicer::Voice getVoice() const;
    juce::String getVoiceName() const { return getVoice().name; }

    void toggleRecording();     // arm, stop recording, or cancel, depending on the stage
    void removeTake(const juce::String& cacheId);

    // One step back, to the takes and the voice before the last change. A second
    // undo is a redo.
    bool canUndo() const;
    bool isUndoRedo() const;
    void undo();

    // The recording that is being converted, or that is waiting because its
    // conversion failed or was cancelled.
    std::shared_ptr<const Clip> getPendingRecording() const;
    void convertPending();

    Stage getStage() const { return stage.load(); }
    bool isIdle() const { return stage.load() == Stage::idle || stage.load() == Stage::ready; }
    bool isChangingVoice() const { return stage.load() == Stage::converting && job.load() == Job::changeVoice; }
    bool isPlaying() const;
    std::shared_ptr<const TakeList> getTakes() const;
    double getRecordingSeconds() const;
    double getConvertingSeconds() const;
    Overview getRecordingLevels() const;            // the last seconds of the recording in progress
    double getPlayheadSeconds() const;
    Musical getMusical() const;
    float getTrackLevel(juce::int64 slot) const;    // the track itself, wherever it has played

    juce::String getError() const;        // empty when all is well
    juce::String getDiagnostics() const;  // text for a bug report

private:
    static constexpr double kMaxTakeSeconds = 20.0 * 60.0;

    static constexpr int kTrackSlots = 30 * 60 * kSlotsPerSecond;

    enum class Job { recording, pending, changeVoice };

    struct Snapshot
    {
        TakeList takes;
        voicer::Voice voice;
    };

    void run() override;
    void finishRecording();
    void convertRecording(std::shared_ptr<const Clip> recording);
    void changeVoice();
    bool convert(const std::vector<std::shared_ptr<const Clip>>& originals, TakeList& results);
    bool renderWithProfile(voicer::ModelEngine&, const std::vector<float>& in, std::vector<float>& out);

    void processRecording(const juce::AudioBuffer<float>&, bool playing, bool hasPosition, juce::int64 position);
    void playTakes(juce::AudioBuffer<float>&, bool hasPosition, juce::int64 position);
    void measureTrack(const juce::AudioBuffer<float>&, juce::int64 position);

    bool useVoice(const voicer::Voice&);
    void setTakes(TakeList newTakes);
    void rememberForUndo(const voicer::Voice& voiceThen);
    void startJob(Job);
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

    // For the display.
    std::atomic<double> beatLength { 0.0 }, barStart { 0.0 }, beatsPerBar { 4.0 };
    std::atomic<int> barNumber { 1 };
    std::vector<std::atomic<float>> trackLevels = std::vector<std::atomic<float>>(kTrackSlots);
    juce::int64 measuredSlot = -1;

    // Conversion.
    std::atomic<Job> job { Job::recording };
    std::atomic<bool> cancelRequested { false };
    std::atomic<juce::uint32> convertingSince { 0 };

    mutable std::mutex infoMutex;
    voicer::Voice voice;
    voicer::Voice voiceBefore;      // to go back to when changing the voice fails
    std::shared_ptr<const Clip> pending;
    std::optional<Snapshot> undoStep;
    bool undoIsRedo = false;
    juce::String error;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicerRVCAudioProcessor)
};
