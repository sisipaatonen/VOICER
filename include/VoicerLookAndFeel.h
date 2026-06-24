#pragma once
#include <JuceHeader.h>

//==============================================================================
// Shared VOICER visual identity — used by both the AU plugin editor and
// the Model Maker standalone application.
//==============================================================================

class VoicerLookAndFeel : public juce::LookAndFeel_V4
{
public:
    //-- Brand colours (ARGB) --------------------------------------------------
    static constexpr juce::uint32 colBackground   = 0xFF080C14;  // outer bg
    static constexpr juce::uint32 colCard         = 0xFF11162A;  // main card
    static constexpr juce::uint32 colCardInner    = 0xFF0E1220;  // inner panels
    static constexpr juce::uint32 colBorder       = 0xFF222A3E;  // subtle borders
    static constexpr juce::uint32 colBorderBright = 0xFF2E3A55;  // hover borders
    static constexpr juce::uint32 colAccentPurple = 0xFF7B5CF0;  // primary action
    static constexpr juce::uint32 colAccentTeal   = 0xFF22D3A0;  // secondary / live
    static constexpr juce::uint32 colTextPrimary  = 0xFFDDE2F2;  // main text
    static constexpr juce::uint32 colTextMuted    = 0xFF5A6480;  // secondary text
    static constexpr juce::uint32 colButtonBg     = 0xFF181E30;  // default btn bg
    static constexpr juce::uint32 colButtonHover  = 0xFF202840;  // btn hover bg
    static constexpr juce::uint32 colStatusGreen  = 0xFF30C88A;  // success / ready
    static constexpr juce::uint32 colStatusOrange = 0xFFFF9840;  // warning / busy

    //--------------------------------------------------------------------------
    VoicerLookAndFeel()
    {
        using C = juce::Colour;

        // TextButton
        setColour (juce::TextButton::buttonColourId,    C (colButtonBg));
        setColour (juce::TextButton::buttonOnColourId,  C (colAccentPurple));
        setColour (juce::TextButton::textColourOffId,   C (colTextPrimary));
        setColour (juce::TextButton::textColourOnId,    C (colTextPrimary));

        // ComboBox
        setColour (juce::ComboBox::backgroundColourId, C (colButtonBg));
        setColour (juce::ComboBox::textColourId,        C (colTextPrimary));
        setColour (juce::ComboBox::arrowColourId,       C (colTextMuted));
        setColour (juce::ComboBox::outlineColourId,     C (colBorder));

        // PopupMenu (ComboBox dropdown)
        setColour (juce::PopupMenu::backgroundColourId,                   C (0xFF141828));
        setColour (juce::PopupMenu::textColourId,                         C (colTextPrimary));
        setColour (juce::PopupMenu::highlightedBackgroundColourId,        C (colAccentPurple).withAlpha (0.55f));
        setColour (juce::PopupMenu::highlightedTextColourId,              C (colTextPrimary));

        // TextEditor
        setColour (juce::TextEditor::backgroundColourId,      C (colCardInner));
        setColour (juce::TextEditor::textColourId,            C (colTextMuted));
        setColour (juce::TextEditor::outlineColourId,         C (colBorder));
        setColour (juce::TextEditor::focusedOutlineColourId,  C (colAccentPurple));
        setColour (juce::CaretComponent::caretColourId,       C (colAccentPurple));

        // ScrollBar
        setColour (juce::ScrollBar::thumbColourId,            C (colBorder));
        setColour (juce::ScrollBar::trackColourId,            C (colCardInner));

        // ProgressBar
        setColour (juce::ProgressBar::backgroundColourId,    C (colButtonBg));
        setColour (juce::ProgressBar::foregroundColourId,    C (colAccentPurple));

        // Label defaults
        setColour (juce::Label::textColourId,                C (colTextPrimary));
        setColour (juce::Label::backgroundColourId,          C (0x00000000));

        // AlertWindow
        setColour (juce::AlertWindow::backgroundColourId,    C (0xFF141828));
        setColour (juce::AlertWindow::textColourId,          C (colTextPrimary));
        setColour (juce::AlertWindow::outlineColourId,       C (colBorder));
    }

    //--------------------------------------------------------------------------
    // Buttons
    //--------------------------------------------------------------------------
    void drawButtonBackground (juce::Graphics& g,
                               juce::Button& button,
                               const juce::Colour& backgroundColour,
                               bool isMouseOverButton,
                               bool isButtonDown) override
    {
        const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
        constexpr float corner = 6.0f;

        auto col = isButtonDown        ? backgroundColour.darker (0.18f)
                 : isMouseOverButton   ? backgroundColour.brighter (0.14f)
                                       : backgroundColour;

        g.setColour (col);
        g.fillRoundedRectangle (bounds, corner);

        const auto borderCol = isMouseOverButton
                               ? juce::Colour (colBorderBright)
                               : juce::Colour (colBorder);
        g.setColour (borderCol);
        g.drawRoundedRectangle (bounds, corner, 1.0f);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override
    {
        return juce::Font (juce::FontOptions (juce::jmin (13.5f, (float) buttonHeight * 0.55f)));
    }

    //--------------------------------------------------------------------------
    // ComboBox
    //--------------------------------------------------------------------------
    void drawComboBox (juce::Graphics& g,
                       int width, int height,
                       bool /*isButtonDown*/,
                       int buttonX, int buttonY, int buttonW, int buttonH,
                       juce::ComboBox& box) override
    {
        const juce::Rectangle<float> bounds (0.f, 0.f, (float) width, (float) height);
        constexpr float corner = 6.0f;

        g.setColour (box.findColour (juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle (bounds, corner);

        g.setColour (box.findColour (juce::ComboBox::outlineColourId));
        g.drawRoundedRectangle (bounds.reduced (0.5f), corner, 1.0f);

        // Down-arrow
        const juce::Rectangle<float> arrowZone ((float) buttonX, (float) buttonY,
                                                (float) buttonW, (float) buttonH);
        const float cx = arrowZone.getCentreX();
        const float cy = arrowZone.getCentreY() + 1.0f;
        juce::Path arrow;
        arrow.addTriangle (cx - 4.5f, cy - 2.5f, cx + 4.5f, cy - 2.5f, cx, cy + 3.0f);
        g.setColour (box.findColour (juce::ComboBox::arrowColourId));
        g.fillPath (arrow);
    }

    juce::Font getComboBoxFont (juce::ComboBox& box) override
    {
        return juce::Font (juce::FontOptions (juce::jmin (13.5f, (float) box.getHeight() * 0.55f)));
    }

    //--------------------------------------------------------------------------
    // ProgressBar
    //--------------------------------------------------------------------------
    void drawProgressBar (juce::Graphics& g,
                          juce::ProgressBar& bar,
                          int width, int height,
                          double progress,
                          const juce::String& textToShow) override
    {
        const auto bounds = juce::Rectangle<float> (0.f, 0.f, (float) width, (float) height);
        constexpr float corner = 4.0f;

        g.setColour (bar.findColour (juce::ProgressBar::backgroundColourId));
        g.fillRoundedRectangle (bounds, corner);

        if (progress > 0.0 && progress <= 1.0)
        {
            auto fill = bounds.withWidth (bounds.getWidth() * (float) progress);
            // Gradient fill for the bar
            juce::ColourGradient grad (juce::Colour (colAccentTeal).withAlpha (0.85f), fill.getX(), 0.f,
                                       juce::Colour (colAccentPurple),               fill.getRight(), 0.f,
                                       false);
            g.setGradientFill (grad);
            g.fillRoundedRectangle (fill, corner);
        }

        if (textToShow.isNotEmpty())
        {
            g.setColour (juce::Colour (colTextMuted));
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (textToShow, bounds, juce::Justification::centred);
        }
    }

    //--------------------------------------------------------------------------
    // Scrollbar
    //--------------------------------------------------------------------------
    void drawScrollbar (juce::Graphics& g,
                        juce::ScrollBar& /*scrollbar*/,
                        int x, int y, int width, int height,
                        bool isScrollbarVertical,
                        int thumbStartPosition,
                        int thumbSize,
                        bool /*isMouseOver*/,
                        bool /*isMouseDown*/) override
    {
        // Track (invisible)
        g.setColour (juce::Colour (0x00000000));
        g.fillRect (x, y, width, height);

        // Thumb
        juce::Rectangle<float> thumbBounds;
        if (isScrollbarVertical)
            thumbBounds = { (float) x + 2.f, (float)(y + thumbStartPosition),
                            (float) width - 4.f, (float) thumbSize };
        else
            thumbBounds = { (float)(x + thumbStartPosition), (float) y + 2.f,
                            (float) thumbSize, (float) height - 4.f };

        g.setColour (juce::Colour (colBorderBright).withAlpha (0.7f));
        g.fillRoundedRectangle (thumbBounds, 3.0f);
    }

    //--------------------------------------------------------------------------
    // Helper: paint a standard VOICER background + card onto a component
    //--------------------------------------------------------------------------
    static void paintBackground (juce::Graphics& g,
                                 juce::Rectangle<int> componentBounds,
                                 bool drawGlow = true)
    {
        const auto w = (float) componentBounds.getWidth();
        const auto h = (float) componentBounds.getHeight();

        // Outer fill
        g.setColour (juce::Colour (colBackground));
        g.fillRect (componentBounds);

        // Card
        const auto card = componentBounds.toFloat().reduced (10.f);
        g.setColour (juce::Colour (colCard));
        g.fillRoundedRectangle (card, 12.f);

        // Border
        g.setColour (juce::Colour (colBorder));
        g.drawRoundedRectangle (card.reduced (0.5f), 12.f, 1.f);

        if (drawGlow)
        {
            // Subtle purple radial glow near top-left
            juce::ColourGradient glow (juce::Colour (colAccentPurple).withAlpha (0.12f),
                                       20.f, 20.f,
                                       juce::Colour (colCard).withAlpha (0.f),
                                       juce::jmin (w, h) * 0.7f, juce::jmin (w, h) * 0.6f,
                                       true);
            g.setGradientFill (glow);
            g.fillRoundedRectangle (card, 12.f);
        }
    }

    //--------------------------------------------------------------------------
    // Helper: paint logo marks (two dots: purple + teal)
    //--------------------------------------------------------------------------
    static void paintLogoMarks (juce::Graphics& g, float x, float y)
    {
        g.setColour (juce::Colour (colAccentPurple));
        g.fillEllipse (x, y, 9.f, 9.f);
        g.setColour (juce::Colour (colAccentTeal));
        g.fillEllipse (x + 12.f, y + 3.f, 6.f, 6.f);
    }

    //--------------------------------------------------------------------------
    // Helper: paint a horizontal divider
    //--------------------------------------------------------------------------
    static void paintDivider (juce::Graphics& g, float y, float x1, float x2)
    {
        g.setColour (juce::Colour (colBorder));
        g.drawLine (x1, y, x2, y, 1.f);
    }

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VoicerLookAndFeel)
};
