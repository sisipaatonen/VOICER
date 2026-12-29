#include "VoicerLookAndFeel.h"
#include "BinaryData.h"
#include <map>

namespace voicer::ui
{
namespace
{
juce::Font font(const char* data, int size, float height)
{
    // Typefaces are cached by JUCE, so asking again is cheap.
    return juce::Font(juce::FontOptions(juce::Typeface::createSystemTypefaceFor(data, static_cast<size_t>(size)))
                          .withPointHeight(height));
}

void drawFocus(juce::Graphics& g, const juce::Component& component, juce::Rectangle<float> face)
{
    if (component.hasKeyboardFocus(true))
    {
        g.setColour(colour::ink);
        g.drawRoundedRectangle(face.reduced(3.0f), corner - 3.0f, 1.5f);
    }
}
} // namespace

juce::Font sans(float height, bool bold)
{
    return bold ? font(BinaryData::GeistBold_ttf, BinaryData::GeistBold_ttfSize, height)
                : font(BinaryData::GeistMedium_ttf, BinaryData::GeistMedium_ttfSize, height);
}

juce::Font mono(float height, bool bold)
{
    return bold ? font(BinaryData::GeistMonoSemiBold_ttf, BinaryData::GeistMonoSemiBold_ttfSize, height)
                : font(BinaryData::GeistMonoMedium_ttf, BinaryData::GeistMonoMedium_ttfSize, height);
}

juce::Path icon(const juce::String& name)
{
    static std::map<juce::String, juce::Path> cache;   // message thread only

    if (const auto found = cache.find(name); found != cache.end())
        return found->second;

    juce::Path path;
    for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
    {
        if (name + ".svg" != BinaryData::originalFilenames[i])
            continue;

        int size = 0;
        const auto* data = BinaryData::getNamedResource(BinaryData::namedResourceList[i], size);
        if (const auto svg = juce::parseXML(juce::String::fromUTF8(data, size)))
            for (const auto* element : svg->getChildWithTagNameIterator("path"))
                path.addPath(juce::Drawable::parseSVGPath(element->getStringAttribute("d")));
    }

    jassert(! path.isEmpty());
    return cache[name] = path;
}

void drawIcon(juce::Graphics& g, const juce::String& name, juce::Rectangle<float> area, juce::Colour colour)
{
    g.setColour(colour);
    g.fillPath(icon(name), juce::RectanglePlacement().getTransformToFit({ 0.0f, 0.0f, 256.0f, 256.0f }, area));
}

void drawBody(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.fillAll(colour::body);
    g.setColour(juce::Colours::white.withAlpha(0.45f));
    g.fillRect(bounds.withHeight(1));
    g.setColour(colour::bodyLine);
    g.fillRect(bounds.withTop(bounds.getBottom() - 1));
}

void drawScreen(juce::Graphics& g, juce::Rectangle<float> bounds)
{
    g.setColour(juce::Colours::white.withAlpha(0.5f));
    g.fillRoundedRectangle(bounds.translated(0.0f, 1.0f), corner);
    g.setColour(colour::screen);
    g.fillRoundedRectangle(bounds, corner);
}

//==============================================================================
Key::Key(const juce::String& iconName, const juce::String& label, bool isMain)
    : Button(label), icon(iconName), main(isMain)
{
    setTitle(label);
}

void Key::setFace(const juce::String& iconName, const juce::String& label)
{
    if (icon == iconName && getButtonText() == label)
        return;

    icon = iconName;
    setButtonText(label);
    setTitle(label);
    repaint();
}

void Key::paintButton(juce::Graphics& g, bool isOver, bool isDown)
{
    const auto enabled = isEnabled();
    const auto face = main ? colour::accent : colour::key;
    const auto travel = 4.0f;
    const auto area = getLocalBounds().toFloat().reduced(1.0f, 0.0f);
    const auto cap = area.withTrimmedBottom(travel).translated(0.0f, isDown ? travel * 0.7f : 0.0f);

    // Side of the key, visible below the cap until it is pressed.
    g.setColour(main ? colour::accent.darker(0.55f) : colour::bodyLine.darker(0.18f));
    g.fillRoundedRectangle(area.withTrimmedTop(travel), corner);

    g.setColour(enabled ? (isOver && ! isDown ? face.brighter(0.08f) : face) : face.interpolatedWith(colour::body, 0.55f));
    g.fillRoundedRectangle(cap, corner);

    const auto shade = enabled ? colour::ink : colour::inkSoft.withAlpha(0.75f);
    auto content = cap.reduced(8.5f, 9.0f);
    const auto label = content.removeFromBottom(15.0f);

    drawIcon(g, icon, content.withSizeKeepingCentre(28.0f, 28.0f).withX(content.getX()), shade);
    g.setFont(sans(12.0f));
    g.setColour(shade);
    g.drawText(getButtonText(), label, juce::Justification::bottomLeft, false);

    drawFocus(g, *this, cap);
}

//==============================================================================
LookAndFeel::LookAndFeel()
{
    setDefaultSansSerifTypeface(sans(14.0f).getTypefacePtr());

    setColour(juce::Label::textColourId, colour::ink);
    setColour(juce::TextButton::textColourOffId, colour::ink);
    setColour(juce::TextButton::textColourOnId, colour::ink);

    setColour(juce::PopupMenu::backgroundColourId, colour::key);
    setColour(juce::PopupMenu::textColourId, colour::ink);
    setColour(juce::PopupMenu::headerTextColourId, colour::inkSoft);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, colour::accent);
    setColour(juce::PopupMenu::highlightedTextColourId, colour::ink);

    setColour(juce::TextEditor::textColourId, colour::ink);
    setColour(juce::TextEditor::highlightColourId, colour::accent.withAlpha(0.45f));
    setColour(juce::TextEditor::highlightedTextColourId, colour::ink);
    setColour(juce::CaretComponent::caretColourId, colour::accent);

    setColour(juce::AlertWindow::backgroundColourId, colour::key);
    setColour(juce::AlertWindow::textColourId, colour::ink);
    setColour(juce::AlertWindow::outlineColourId, colour::bodyLine);

    setColour(juce::TooltipWindow::backgroundColourId, colour::ink);
    setColour(juce::TooltipWindow::textColourId, colour::glow);
    setColour(juce::TooltipWindow::outlineColourId, colour::ink);
}

void LookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float position,
                                   float startAngle, float endAngle, juce::Slider& slider)
{
    const auto area = juce::Rectangle<int>(x, y, width, height).toFloat();
    const auto centre = area.getCentre();
    const auto radius = juce::jmin(area.getWidth(), area.getHeight()) * 0.5f;
    const auto capRadius = radius - 12.0f;

    // One mark per detent, with longer marks at both ends and in the middle.
    constexpr int marks = 24;
    for (int i = 0; i <= marks; ++i)
    {
        const auto angle = startAngle + (endAngle - startAngle) * static_cast<float>(i) / marks;
        const auto isLong = i % (marks / 2) == 0;
        g.setColour(isLong ? colour::ink : colour::inkSoft.withAlpha(0.6f));
        g.drawLine({ centre.getPointOnCircumference(capRadius + 5.0f, angle),
                     centre.getPointOnCircumference(capRadius + (isLong ? 12.0f : 9.0f), angle) },
                   isLong ? 1.6f : 1.0f);
    }

    const auto cap = juce::Rectangle<float>(capRadius * 2.0f, capRadius * 2.0f).withCentre(centre);
    g.setColour(colour::bodyLine.darker(0.25f));
    g.fillEllipse(cap.translated(0.0f, 3.0f));
    g.setColour(slider.isMouseOverOrDragging() ? colour::key.brighter(0.3f) : colour::key);
    g.fillEllipse(cap);
    g.setColour(colour::bodyLine);
    g.drawEllipse(cap.reduced(capRadius * 0.2f), 1.0f);

    const auto angle = startAngle + (endAngle - startAngle) * position;
    g.setColour(colour::accent);
    g.drawLine({ centre.getPointOnCircumference(capRadius * 0.38f, angle),
                 centre.getPointOnCircumference(capRadius * 0.92f, angle) }, 4.0f);

    if (slider.hasKeyboardFocus(true))
    {
        g.setColour(colour::ink);
        g.drawEllipse(cap.reduced(2.0f), 1.5f);
    }
}

void LookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour&,
                                       bool isOver, bool isDown)
{
    const auto area = button.getLocalBounds().toFloat().reduced(0.5f);
    g.setColour(isDown ? colour::bodyLine : (isOver ? colour::key : colour::key.withAlpha(0.6f)));
    g.fillRoundedRectangle(area, corner);
    g.setColour(colour::bodyLine);
    g.drawRoundedRectangle(area, corner, 1.0f);
    drawFocus(g, button, area);
}

juce::Font LookAndFeel::getTextButtonFont(juce::TextButton&, int)  { return sans(12.5f); }
juce::Font LookAndFeel::getLabelFont(juce::Label& label)           { return label.getFont(); }
juce::Font LookAndFeel::getPopupMenuFont()                         { return sans(14.0f); }
juce::Font LookAndFeel::getAlertWindowTitleFont()                  { return sans(17.0f, true); }
juce::Font LookAndFeel::getAlertWindowMessageFont()                { return sans(14.0f); }
juce::Font LookAndFeel::getAlertWindowFont()                       { return sans(13.0f); }

void LookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor&)
{
    g.setColour(colour::key);
    g.fillRoundedRectangle(juce::Rectangle<int>(width, height).toFloat(), corner);
}

void LookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    const auto focused = editor.hasKeyboardFocus(true);
    g.setColour(focused ? colour::ink : colour::bodyLine);
    g.drawRoundedRectangle(juce::Rectangle<int>(width, height).toFloat().reduced(0.75f), corner, focused ? 1.5f : 1.0f);
}
} // namespace voicer::ui
