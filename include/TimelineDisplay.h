#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "VoicerLookAndFeel.h"

namespace voicer::ui
{
// The dark display. It follows the DAW's playhead and shows which parts of the
// track are converted (bright, on a panel) and which are the original (dim).
// Below that is the whole track in one narrow strip.
class TimelineDisplay final : public juce::Component
{
public:
    struct Message
    {
        juce::String headline, detail;
        bool important = false;
    };

    explicit TimelineDisplay(VoicerRVCAudioProcessor&);

    void refresh();
    void setMessage(const Message&);

    // The take the user clicked, or the newest one. Null when none is chosen.
    std::shared_ptr<const VoicerRVCAudioProcessor::Take> getSelectedTake() const;
    bool isPlayheadInTake() const;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    using Processor = VoicerRVCAudioProcessor;
    using Stage = Processor::Stage;

    // A small button on the display, visible only when it can do something.
    class Action final : public juce::Button
    {
    public:
        Action(const juce::String& iconName, const juce::String& label);
        void setFace(const juce::String& iconName, const juce::String& label);
        int getIdealWidth() const;
        void paintButton(juce::Graphics&, bool isOver, bool isDown) override;

    private:
        juce::String icon;
    };

    void layOutActions();
    void lookAt(const Processor::Clip&);
    void select(const std::shared_ptr<const Processor::Take>&);

    float xOf(double seconds) const;
    double secondsAt(float x) const;
    double secondsInView() const;
    double trackSeconds() const;

    void drawRecording(juce::Graphics&) const;
    void drawRuler(juce::Graphics&) const;
    void drawWaveform(juce::Graphics&) const;
    void drawStrip(juce::Graphics&) const;

    Processor& audio;
    Message message;
    juce::String selectedId;

    juce::Rectangle<float> ruler, wave, strip, text;
    double viewStart = 0.0;         // seconds, at the left edge
    double viewTarget = 0.0;
    bool followsPlayhead = true;
    double lastPlayhead = 0.0;
    double furthestPlayhead = 0.0;
    Stage lastStage = Stage::idle;
    bool wasChangingVoice = false;

    Action convertAction { "arrow-clockwise", "Convert" };
    Action removeAction { "trash", "Remove" };
    Action undoAction { "arrow-counter-clockwise", "Undo" };
};
} // namespace voicer::ui
