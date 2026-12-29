#pragma once

#include <JuceHeader.h>
#include <map>
#include "PluginProcessor.h"
#include "TimelineDisplay.h"
#include "VoicerLookAndFeel.h"

class VoicerRVCAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                            private juce::Timer
{
public:
    explicit VoicerRVCAudioProcessorEditor(VoicerRVCAudioProcessor&);
    ~VoicerRVCAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

    void refresh();     // brings the window up to date; the timer calls this

private:
    using Stage = VoicerRVCAudioProcessor::Stage;

    // Shows the track's voice. A click opens the list of voices.
    class VoiceKey final : public juce::Button
    {
    public:
        VoiceKey();
        void paintButton(juce::Graphics&, bool isOver, bool isDown) override;
    };

    void timerCallback() override;
    void refreshVoices();
    void showVoiceMenu();
    void chooseVoiceFile();
    void openModelMaker();
    void copyLog();
    void showNotice(const juce::String& text, int milliseconds);

    voicer::ui::TimelineDisplay::Message getMessage() const;

    VoicerRVCAudioProcessor& audio;
    voicer::ui::LookAndFeel lookAndFeel;

    std::vector<voicer::Voice> voices;
    std::map<juce::String, juce::int64> knownVoices;    // file path, modification time
    bool waitingForNewVoice = false;
    juce::uint32 lastVoiceCheck = 0;
    juce::uint32 noticeUntil = 0;
    juce::String notice;

    voicer::ui::TimelineDisplay display { audio };
    voicer::ui::Key recordKey { "record", "Record", true };
    VoiceKey voiceKey;
    juce::TextButton copyLogButton { "Copy log" };
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicerRVCAudioProcessorEditor)
};
