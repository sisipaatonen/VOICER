#include "PluginEditor.h"
#include "VoicerPaths.h"

namespace ui = voicer::ui;
namespace colour = voicer::ui::colour;

namespace
{
constexpr int kMargin = 20;
constexpr int kKey = 83;
constexpr int kGap = 8;
constexpr int kColumns = 8;
constexpr int kTop = 50;
constexpr int kScreenHeight = 212;
constexpr int kKeysTop = kTop + kScreenHeight + 14;
constexpr int kWidth = 2 * kMargin + kColumns * kKey + (kColumns - 1) * kGap;
constexpr int kHeight = kKeysTop + kKey + kMargin;
constexpr int kFramesPerSecond = 24;

int spanWidth(int columns)
{
    return columns * kKey + (columns - 1) * kGap;
}

juce::String clock(double seconds)
{
    const auto total = juce::jmax(0, static_cast<int>(seconds));
    return juce::String(total / 60) + ":" + juce::String(total % 60).paddedLeft('0', 2);
}

juce::String semitones(double value, int decimals)
{
    const auto text = juce::String(std::abs(value), decimals);
    return (value > 0.0 ? "+" : (value < 0.0 ? "-" : "")) + text + " st";
}
} // namespace

VoicerRVCAudioProcessorEditor::VoicerRVCAudioProcessorEditor(VoicerRVCAudioProcessor& owner)
    : AudioProcessorEditor(owner), audio(owner)
{
    setLookAndFeel(&lookAndFeel);

    addAndMakeVisible(screen);
    setUpKnob(pitch, *audio.pitch, 0, "Pitch", "Shifts the converted voice. Try +12 or -12 between low and high singers.");
    setUpKnob(formant, *audio.formant, 1, "Formant", "Makes the voice sound smaller or larger without changing the notes.");

    for (auto* key : { &previousKey, &nextKey, &recordKey, &againKey, &clearKey, &addKey, &makerKey })
        addAndMakeVisible(key);
    addAndMakeVisible(copyLogButton);

    previousKey.onClick = [this] { stepVoice(-1); };
    nextKey.onClick = [this] { stepVoice(1); };
    recordKey.onClick = [this] { audio.toggleRecording(); };
    againKey.onClick = [this] { audio.convertAgain(); };
    clearKey.onClick = [this] { confirmClear(); };
    addKey.onClick = [this] { chooseVoiceFile(); };
    makerKey.onClick = [this] { openModelMaker(); };
    copyLogButton.onClick = [this] { copyLog(); };

    againKey.setTooltip("Converts the last take again with the current voice and knobs.");
    clearKey.setTooltip("Removes every converted take from this track.");
    addKey.setTooltip("Adds an RVC voice (.pth) from your Mac.");
    makerKey.setTooltip("Opens Model Maker, where you train a voice from recordings.");
    copyLogButton.setTooltip("Copies the details we need to find a problem.");

    refreshVoices();
    refreshKeys();
    setSize(kWidth, kHeight);
    startTimerHz(kFramesPerSecond);
}

VoicerRVCAudioProcessorEditor::~VoicerRVCAudioProcessorEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
}

void VoicerRVCAudioProcessorEditor::setUpKnob(Knob& knob, juce::RangedAudioParameter& parameter, int decimals,
                                              const juce::String& name, const juce::String& help)
{
    knob.slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    knob.slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    knob.slider.setTitle(name);
    knob.slider.setTooltip(help + " Double-click to reset.");
    addAndMakeVisible(knob.slider);

    knob.name.setText(name, juce::dontSendNotification);
    knob.name.setFont(ui::sans(13.5f, true));
    knob.value.setFont(ui::mono(13.5f));
    for (auto* label : { &knob.name, &knob.value })
    {
        label->setJustificationType(juce::Justification::centred);
        label->setInterceptsMouseClicks(false, false);
        addAndMakeVisible(label);
    }

    knob.attachment = std::make_unique<juce::SliderParameterAttachment>(parameter, knob.slider);
    knob.slider.textFromValueFunction = [decimals] (double value) { return semitones(value, decimals); };
    knob.slider.onValueChange = [&knob]
    {
        knob.value.setText(knob.slider.getTextFromValue(knob.slider.getValue()), juce::dontSendNotification);
    };
    knob.slider.onValueChange();
    knob.slider.setDoubleClickReturnValue(true, 0.0);
}

void VoicerRVCAudioProcessorEditor::paint(juce::Graphics& g)
{
    ui::drawBody(g, getLocalBounds());

    g.setColour(colour::ink);
    g.setFont(ui::sans(21.0f, true));
    g.drawText("VOICER", kMargin, 13, 120, 26, juce::Justification::centredLeft);

    g.setColour(colour::inkSoft);
    g.setFont(ui::sans(12.5f));
    g.drawText(VOICER_VERSION, copyLogButton.getX() - 170, 13, 158, 26, juce::Justification::centredRight);
}

void VoicerRVCAudioProcessorEditor::resized()
{
    copyLogButton.setBounds(kWidth - kMargin - 76, 13, 76, 26);
    screen.setBounds(kMargin, kTop, spanWidth(5), kScreenHeight);

    // Pitch is the knob people reach for, so it is the larger one.
    const auto panelX = kMargin + spanWidth(5) + kGap;
    const auto place = [] (Knob& knob, juce::Rectangle<int> column, int size)
    {
        const auto baseline = kTop + kScreenHeight;
        knob.value.setBounds(column.getX(), baseline - 22, column.getWidth(), 20);
        knob.name.setBounds(column.getX(), baseline - 42, column.getWidth(), 20);
        knob.slider.setBounds(column.getCentreX() - size / 2, baseline - 52 - size, size, size);
    };
    place(pitch, { panelX, 0, 156, 0 }, 156);
    place(formant, { panelX + 156, 0, spanWidth(3) - 156, 0 }, 106);

    auto x = kMargin;
    const auto placeKey = [&x] (juce::Component& key, int columns)
    {
        key.setBounds(x, kKeysTop, spanWidth(columns), kKey);
        x += spanWidth(columns) + kGap;
    };
    placeKey(previousKey, 1);
    placeKey(nextKey, 1);
    placeKey(recordKey, 2);
    placeKey(againKey, 1);
    placeKey(clearKey, 1);
    placeKey(addKey, 1);
    placeKey(makerKey, 1);
}

//==============================================================================
// Actions

void VoicerRVCAudioProcessorEditor::timerCallback()
{
    if (++ticks % kFramesPerSecond == 0)
        refreshVoices();

    refreshKeys();
    screen.repaint();
}

void VoicerRVCAudioProcessorEditor::refreshVoices()
{
    voices = voicer::VoiceLibrary::list();

    std::map<juce::String, juce::int64> current;
    for (const auto& voice : voices)
    {
        const auto path = voice.file.getFullPathName();
        const auto modified = voice.file.getLastModificationTime().toMilliseconds();
        current[path] = modified;

        // Model Maker moves a finished voice into place in one step.
        const auto known = knownVoices.find(path);
        if (waitingForNewVoice && (known == knownVoices.end() || known->second != modified))
        {
            waitingForNewVoice = false;
            audio.selectVoice(voice);
        }
    }
    knownVoices = std::move(current);
}

void VoicerRVCAudioProcessorEditor::refreshKeys()
{
    const auto stage = audio.getStage();
    const auto canEdit = stage == Stage::idle || stage == Stage::ready;

    switch (stage)
    {
        case Stage::idle:
        case Stage::ready:      recordKey.setFace("record", "Record"); break;
        case Stage::armed:      recordKey.setFace("x", "Cancel"); break;
        case Stage::recording:  recordKey.setFace("stop", "Stop"); break;
        case Stage::converting: recordKey.setFace("x", "Cancel"); break;
    }

    previousKey.setEnabled(canEdit && voices.size() > 1);
    nextKey.setEnabled(canEdit && voices.size() > 1);
    againKey.setEnabled(audio.canConvertAgain());
    clearKey.setEnabled(canEdit && audio.getNumTakes() > 0);
    addKey.setEnabled(canEdit);
}

void VoicerRVCAudioProcessorEditor::stepVoice(int direction)
{
    if (voices.empty())
        return;

    const auto name = audio.getVoiceName();
    const auto count = static_cast<int>(voices.size());
    auto index = direction > 0 ? -1 : 0;
    for (int i = 0; i < count; ++i)
        if (voices[static_cast<size_t>(i)].name == name)
            index = i;

    audio.selectVoice(voices[static_cast<size_t>((index + direction + count) % count)]);
}

void VoicerRVCAudioProcessorEditor::showVoiceMenu()
{
    const auto stage = audio.getStage();
    if (voices.empty() || (stage != Stage::idle && stage != Stage::ready))
        return;

    juce::PopupMenu menu;
    for (const auto& voice : voices)
        menu.addItem(voice.name, true, voice.name == audio.getVoiceName(),
                     [safe = juce::Component::SafePointer(this), voice]
                     {
                         if (safe != nullptr)
                             safe->audio.selectVoice(voice);
                     });

    menu.addSeparator();
    menu.addItem("Show voices in Finder", []
    {
        const auto folder = voicer::paths::userVoicesDir();
        folder.createDirectory();
        folder.startAsProcess();
    });

    menu.setLookAndFeel(&lookAndFeel);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(screen)
                           .withTargetScreenArea(screen.getScreenBounds().withHeight(48)));
}

void VoicerRVCAudioProcessorEditor::chooseVoiceFile()
{
    const auto downloads = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads");
    chooser = std::make_unique<juce::FileChooser>("Add an RVC voice", downloads, "*.pth;*.voicer.json");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [safe = juce::Component::SafePointer(this)] (const juce::FileChooser& result)
                         {
                             if (safe == nullptr || result.getResult() == juce::File())
                                 return;

                             safe->audio.importVoice(result.getResult());
                             safe->refreshVoices();
                         });
}

void VoicerRVCAudioProcessorEditor::openModelMaker()
{
    const juce::String appName("Voicer Model Maker.app");
    const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory);

    for (const auto& app : { juce::File("/Applications").getChildFile(appName),
                             home.getChildFile("Applications").getChildFile(appName) })
    {
        if (app.exists() && app.startAsProcess())
        {
            waitingForNewVoice = true;
            notice = "Model Maker is open. Your new voice appears here when it is done.";
            noticeUntil = juce::Time::getMillisecondCounter() + 8000;
            return;
        }
    }

    notice = "Model Maker is not in Applications. Run the VOICER installer again.";
    noticeUntil = juce::Time::getMillisecondCounter() + 8000;
}

void VoicerRVCAudioProcessorEditor::confirmClear()
{
    const auto count = audio.getNumTakes();
    const auto options = juce::MessageBoxOptions()
                             .withIconType(juce::MessageBoxIconType::NoIcon)
                             .withTitle(count == 1 ? "Clear this take?" : "Clear " + juce::String(count) + " takes?")
                             .withMessage("The track plays its original audio again. This can't be undone.")
                             .withButton("Clear")
                             .withButton("Keep")
                             .withAssociatedComponent(this);

    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer(this)] (int result)
    {
        if (safe != nullptr && result == 1)
            safe->audio.clearTakes();
    });
}

void VoicerRVCAudioProcessorEditor::copyLog()
{
    juce::SystemClipboard::copyTextToClipboard(audio.getDiagnostics());
    notice = "Log copied. Paste it into your bug report.";
    noticeUntil = juce::Time::getMillisecondCounter() + 4000;
}

std::pair<juce::String, juce::String> VoicerRVCAudioProcessorEditor::getMessage() const
{
    const auto stage = audio.getStage();
    const auto canEdit = stage == Stage::idle || stage == Stage::ready;

    if (canEdit && juce::Time::getMillisecondCounter() < noticeUntil)
        return { "Note", notice };

    if (const auto error = audio.getError(); canEdit && error.isNotEmpty())
        return { "Check this", error };

    if (canEdit && audio.getVoiceName().isEmpty())
        return { "No voice yet", "Add an RVC voice, or make one from your own recordings." };

    switch (stage)
    {
        case Stage::idle:
            return { "Ready", "Press Record, then play your track." };
        case Stage::armed:
            return { "Armed", audio.isPlaying() ? "Recording starts now." : "Press play in your DAW to start recording." };
        case Stage::recording:
            return { "Recording " + clock(audio.getTakeSeconds()), "Stop playback when the part is done." };
        case Stage::converting:
            return { "Converting " + clock(audio.getConvertingSeconds()),
                     "Your take is " + clock(audio.getTakeSeconds()) + " long. You can keep working." };
        case Stage::ready:
            if (audio.getPlayPosition() >= 0.0f)
                return { "Playing", "This is the converted voice." };
            return { "Converted " + clock(audio.getTakeSeconds()), "Play the same part again to hear it." };
    }
    return {};
}

//==============================================================================
// Display

VoicerRVCAudioProcessorEditor::Screen::Screen(VoicerRVCAudioProcessorEditor& owner)
    : Button("Voice"), editor(owner)
{
    setTitle("Choose a voice");
    onClick = [this] { editor.showVoiceMenu(); };
}

void VoicerRVCAudioProcessorEditor::Screen::paintButton(juce::Graphics& g, bool isOver, bool)
{
    ui::drawScreen(g, getLocalBounds().toFloat());
    auto area = getLocalBounds().toFloat().reduced(18.0f, 14.0f);

    // Voice name
    auto header = area.removeFromTop(30.0f);
    const auto name = editor.audio.getVoiceName();
    const auto count = static_cast<int>(editor.voices.size());

    if (count > 1)
    {
        auto index = 0;
        for (int i = 0; i < count; ++i)
            if (editor.voices[static_cast<size_t>(i)].name == name)
                index = i + 1;

        if (index > 0)
        {
            g.setColour(colour::glowSoft);
            g.setFont(ui::mono(13.0f));
            g.drawText(juce::String(index) + "/" + juce::String(count), header.removeFromRight(52.0f),
                       juce::Justification::centredRight);
        }
    }

    const auto nameFont = ui::mono(24.0f, true);
    const auto shownName = name.isEmpty() ? juce::String("No voice") : name;
    const auto nameWidth = juce::jmin(header.getWidth() - 24.0f,
                                      juce::GlyphArrangement::getStringWidth(nameFont, shownName) + 4.0f);
    g.setColour(name.isEmpty() ? colour::glowSoft : colour::glow);
    g.setFont(nameFont);
    g.drawText(shownName, header.removeFromLeft(nameWidth), juce::Justification::centredLeft, true);
    if (count > 0)
        ui::drawIcon(g, "caret-down", header.removeFromLeft(20.0f).withSizeKeepingCentre(14.0f, 14.0f).translated(2.0f, 1.0f),
                     isOver ? colour::glow : colour::glowSoft);

    // What is going on, and what to do next
    const auto [headline, detail] = editor.getMessage();
    auto message = area.removeFromBottom(56.0f);
    g.setColour(editor.audio.getStage() == Stage::recording || headline == "Check this" ? colour::accent : colour::glow);
    g.setFont(ui::mono(16.0f, true));
    g.drawText(headline, message.removeFromTop(20.0f), juce::Justification::centredLeft, true);
    g.setColour(colour::glowSoft.brighter(0.2f));
    g.setFont(ui::sans(13.5f));
    g.drawFittedText(detail, message.withTrimmedTop(2.0f).toNearestInt(), juce::Justification::topLeft, 2, 1.0f);

    drawOverview(g, area.reduced(0.0f, 10.0f));
}

void VoicerRVCAudioProcessorEditor::Screen::drawOverview(juce::Graphics& g, juce::Rectangle<float> area) const
{
    const auto levels = editor.audio.getOverview();
    const auto stage = editor.audio.getStage();
    const auto count = static_cast<float>(levels.size());
    const auto step = area.getWidth() / count;
    const auto position = editor.audio.getPlayPosition();

    // While converting, a band of light moves across the take.
    const auto sweep = static_cast<float>(std::fmod(editor.audio.getConvertingSeconds() * 0.45, 1.0));

    for (size_t i = 0; i < levels.size(); ++i)
    {
        const auto where = (static_cast<float>(i) + 0.5f) / count;
        const auto height = juce::jmax(2.0f, std::sqrt(juce::jlimit(0.0f, 1.0f, levels[i])) * area.getHeight());

        auto shade = levels[i] > 0.0f ? colour::glow : colour::screenLow.brighter(0.25f);
        if (stage == Stage::recording)
        {
            if (levels[i] > 0.0f)
                shade = colour::accent;
        }
        else if (stage == Stage::converting)
        {
            const auto distance = std::abs(where - sweep);
            shade = colour::screenLow.brighter(0.4f)
                        .interpolatedWith(colour::accent, juce::jmax(0.0f, 1.0f - distance * 7.0f));
        }
        else if (position >= 0.0f && where <= position)
        {
            shade = colour::accent;
        }

        g.setColour(shade);
        g.fillRect(juce::Rectangle<float>(juce::jmax(1.5f, step * 0.56f), height)
                       .withCentre({ area.getX() + (static_cast<float>(i) + 0.5f) * step, area.getCentreY() }));
    }
}
