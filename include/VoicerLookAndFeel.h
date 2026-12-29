#pragma once

#include <JuceHeader.h>

// The hardware look shared by the plugin and Model Maker: a grey metal body,
// square keys, a dark display, and one accent colour for the main action.
namespace voicer::ui
{
namespace colour
{
const juce::Colour body      { 0xffd3d7d9 };
const juce::Colour bodyLine  { 0xffb4babd };
const juce::Colour key       { 0xfff1f3f3 };
const juce::Colour ink       { 0xff1b1f21 };
const juce::Colour inkSoft   { 0xff4a5154 };
const juce::Colour screen    { 0xff15191b };
const juce::Colour screenLow { 0xff2c3336 };
const juce::Colour glow      { 0xffe9eded };
const juce::Colour glowSoft  { 0xff98a2a6 };
const juce::Colour accent    { 0xffe4632f };
} // namespace colour

constexpr float corner = 9.0f;

juce::Font sans(float height, bool bold = false);
juce::Font mono(float height, bool bold = false);

// Phosphor icons, filled set. Name is the file name in resources/icons.
juce::Path icon(const juce::String& name);
void drawIcon(juce::Graphics&, const juce::String& name, juce::Rectangle<float> area, juce::Colour);

void drawBody(juce::Graphics&, juce::Rectangle<int> bounds);
void drawScreen(juce::Graphics&, juce::Rectangle<float> bounds);

// The key itself, without a label. Returns the area of its top.
juce::Rectangle<float> drawKeyCap(juce::Graphics&, const juce::Button&, bool isMain, bool isOver, bool isDown);

// A key with an icon and a small label.
class Key final : public juce::Button
{
public:
    Key(const juce::String& iconName, const juce::String& label, bool isMain = false);

    void setFace(const juce::String& iconName, const juce::String& label);
    void setLarge(bool shouldBeLarge) { large = shouldBeLarge; }    // the label goes beside the icon
    void paintButton(juce::Graphics&, bool isOver, bool isDown) override;

private:
    juce::String icon;
    bool main;
    bool large = false;
};

class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();

    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool isOver, bool isDown) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override;
    juce::Font getLabelFont(juce::Label&) override;
    juce::Font getPopupMenuFont() override;
    juce::Font getAlertWindowTitleFont() override;
    juce::Font getAlertWindowMessageFont() override;
    juce::Font getAlertWindowFont() override;
    void fillTextEditorBackground(juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline(juce::Graphics&, int width, int height, juce::TextEditor&) override;
};
} // namespace voicer::ui
