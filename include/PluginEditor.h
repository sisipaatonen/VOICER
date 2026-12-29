#pragma once

#include <JuceHeader.h>
#include <map>
#include "PluginProcessor.h"
#include "VoicerLookAndFeel.h"

class VoicerRVCAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                            private juce::Timer
{
public:
    explicit VoicerRVCAudioProcessorEditor(VoicerRVCAudioProcessor&);
    ~VoicerRVCAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    using Stage = VoicerRVCAudioProcessor::Stage;

    // The display: voice name, level overview, and what to do next.
    class Screen final : public juce::Button
    {
    public:
        explicit Screen(VoicerRVCAudioProcessorEditor&);
        void paintButton(juce::Graphics&, bool isOver, bool isDown) override;

    private:
        void drawOverview(juce::Graphics&, juce::Rectangle<float> area) const;
        VoicerRVCAudioProcessorEditor& editor;
    };

    struct Knob
    {
        juce::Slider slider;
        juce::Label name;
        juce::Label value;
        std::unique_ptr<juce::SliderParameterAttachment> attachment;
    };

    void timerCallback() override;
    void refreshVoices();
    void refreshKeys();
    void stepVoice(int direction);
    void showVoiceMenu();
    void chooseVoiceFile();
    void openModelMaker();
    void confirmClear();
    void copyLog();
    void setUpKnob(Knob&, juce::RangedAudioParameter&, int decimals, const juce::String& name, const juce::String& help);

    std::pair<juce::String, juce::String> getMessage() const;   // headline, detail

    VoicerRVCAudioProcessor& audio;
    voicer::ui::LookAndFeel lookAndFeel;
    juce::TooltipWindow tooltips { this, 600 };

    std::vector<voicer::Voice> voices;
    std::map<juce::String, juce::int64> knownVoices;    // file path, modification time
    bool waitingForNewVoice = false;
    juce::uint32 noticeUntil = 0;
    juce::String notice;
    int ticks = 0;

    Screen screen { *this };
    Knob pitch, formant;
    voicer::ui::Key previousKey { "caret-left", "Previous" };
    voicer::ui::Key nextKey { "caret-right", "Next" };
    voicer::ui::Key recordKey { "record", "Record", true };
    voicer::ui::Key againKey { "arrow-clockwise", "Redo" };
    voicer::ui::Key clearKey { "trash", "Clear" };
    voicer::ui::Key addKey { "plus", "Add voice" };
    voicer::ui::Key makerKey { "microphone", "Make voice" };
    juce::TextButton copyLogButton { "Copy log" };
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicerRVCAudioProcessorEditor)
};
