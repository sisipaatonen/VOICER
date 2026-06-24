#pragma once

#include <JuceHeader.h>
#include <map>
#include <vector>
#include "PluginProcessor.h"
#include "VoicerLookAndFeel.h"

class VoicerRVCAudioProcessorEditor final : public juce::AudioProcessorEditor,
                                            private juce::Button::Listener,
                                            private juce::Timer
{
public:
    explicit VoicerRVCAudioProcessorEditor(VoicerRVCAudioProcessor&);
    ~VoicerRVCAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void buttonClicked(juce::Button* button) override;
    void timerCallback() override;
    void refreshRecentModels(bool resetSelectionIfMissing);
    juce::int64 getModelLastModifiedMs(const juce::String& modelName) const;
    bool isModelReadyForAutoload(const juce::String& modelName) const;
    void checkForModelMakerAutoload();

    VoicerRVCAudioProcessor& pluginProcessor;

    VoicerLookAndFeel laf;

    juce::Label titleLabel;
    juce::Label subtitleLabel;
    juce::Label statusLabel;
    juce::Label transferLabel;
    juce::Label transferStateChip;
    juce::TextButton loadButton { "Load Model" };
    juce::TextButton modelMakerButton { "Model Maker" };
    juce::TextButton transferButton { "Start Transfer" };
    juce::TextButton copyStatusButton { "Copy" };
    juce::ComboBox recentModelsBox;
    juce::TextEditor modelInfoBox;
    std::unique_ptr<juce::FileChooser> modelChooser;
    bool refreshingRecentModels = false;
    bool waitingForModelMakerAutoload = false;
    std::map<juce::String, juce::int64> knownModelTimes;
    juce::String pendingAutoloadModel;
    juce::int64 pendingAutoloadSize = -1;
    int pendingAutoloadStableTicks = 0;
    std::vector<juce::String> recentModelsInBox;
    int recentRefreshTick = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VoicerRVCAudioProcessorEditor)
};
