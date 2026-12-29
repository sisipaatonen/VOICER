#include "PluginEditor.h"
#include "VoicerPaths.h"
#include <algorithm>
#include <cmath>

namespace ui = voicer::ui;
namespace colour = voicer::ui::colour;

namespace
{
constexpr int kMargin = 20;
constexpr int kGap = 8;
constexpr int kTop = 50;
constexpr int kWidth = 760;
constexpr int kDisplayHeight = 256;
constexpr int kKeysTop = kTop + kDisplayHeight + 12;
constexpr int kKeyHeight = 76;
constexpr int kVoiceKeyWidth = 252;
constexpr int kHeight = kKeysTop + kKeyHeight + kMargin - 2;

juce::String clock(double seconds)
{
    const auto total = juce::jmax(0, juce::roundToInt(std::floor(seconds)));
    return juce::String(total / 60) + ":" + juce::String(total % 60).paddedLeft('0', 2);
}

juce::String lengthOf(double seconds)
{
    return seconds < 60.0 ? juce::String(seconds, 1) + " seconds" : clock(seconds);
}
} // namespace

VoicerRVCAudioProcessorEditor::VoicerRVCAudioProcessorEditor(VoicerRVCAudioProcessor& owner)
    : AudioProcessorEditor(owner), audio(owner)
{
    setLookAndFeel(&lookAndFeel);

    recordKey.setLarge(true);
    addAndMakeVisible(display);
    addAndMakeVisible(recordKey);
    addAndMakeVisible(voiceKey);
    addAndMakeVisible(copyLogButton);

    recordKey.onClick = [this] { audio.toggleRecording(); };
    voiceKey.onClick = [this] { showVoiceMenu(); };
    copyLogButton.onClick = [this] { copyLog(); };

    setSize(kWidth, kHeight);
    refresh();
    startTimerHz(24);
}

VoicerRVCAudioProcessorEditor::~VoicerRVCAudioProcessorEditor()
{
    stopTimer();
    setLookAndFeel(nullptr);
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
    display.setBounds(kMargin, kTop, kWidth - 2 * kMargin, kDisplayHeight);

    auto keys = juce::Rectangle<int>(kMargin, kKeysTop, kWidth - 2 * kMargin, kKeyHeight);
    voiceKey.setBounds(keys.removeFromRight(kVoiceKeyWidth));
    recordKey.setBounds(keys.withTrimmedRight(kGap));
}

//==============================================================================
// Actions

void VoicerRVCAudioProcessorEditor::timerCallback()
{
    refresh();

    // Scrolling needs more frames than waiting does.
    const auto interval = audio.isPlaying() ? 1000 / 60 : 1000 / 24;
    if (getTimerInterval() != interval)
        startTimer(interval);
}

void VoicerRVCAudioProcessorEditor::refresh()
{
    const auto now = juce::Time::getMillisecondCounter();
    if (voices.empty() || now - lastVoiceCheck > 1000)
    {
        lastVoiceCheck = now;
        refreshVoices();
    }

    switch (audio.getStage())
    {
        case Stage::idle:
        case Stage::ready:      recordKey.setFace("record", "Record"); break;
        case Stage::armed:      recordKey.setFace("x", "Cancel"); break;
        case Stage::recording:  recordKey.setFace("stop", "Stop"); break;
        case Stage::converting: recordKey.setFace("x", "Cancel"); break;
    }

    const auto name = audio.getVoiceName();
    voiceKey.setButtonText(name.isEmpty() ? juce::String("Choose a voice") : name);
    voiceKey.setEnabled(audio.isIdle());

    display.refresh();
    display.setMessage(getMessage());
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

            // Never change a track that already has takes behind the user's back.
            if (audio.isIdle() && audio.getTakes()->empty())
                audio.selectVoice(voice);
            showNotice(voice.name + " is ready. You can choose it with the Voice key.", 12000);
        }
    }
    knownVoices = std::move(current);
}

void VoicerRVCAudioProcessorEditor::showVoiceMenu()
{
    if (! audio.isIdle())
        return;

    refreshVoices();
    const auto safe = juce::Component::SafePointer(this);
    juce::PopupMenu menu;
    for (const auto& voice : voices)
        menu.addItem(voice.name, true, voice.name == audio.getVoiceName(),
                     [safe, voice]
                     {
                         if (safe != nullptr)
                             safe->audio.selectVoice(voice);
                     });

    if (! voices.empty())
        menu.addSeparator();
    menu.addItem("Make a voice...", [safe] { if (safe != nullptr) safe->openModelMaker(); });
    menu.addItem("Add a voice file...", [safe] { if (safe != nullptr) safe->chooseVoiceFile(); });
    menu.addItem("Show voices in Finder", []
    {
        const auto folder = voicer::paths::userVoicesDir();
        folder.createDirectory();
        folder.startAsProcess();
    });

    menu.setLookAndFeel(&lookAndFeel);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(voiceKey)
                           .withMinimumWidth(voiceKey.getWidth()));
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
            showNotice("Model Maker is open. Your new voice appears here when it is done.", 8000);
            return;
        }
    }

    showNotice("Model Maker is not in Applications. Run the VOICER installer again.", 8000);
}

void VoicerRVCAudioProcessorEditor::copyLog()
{
    juce::SystemClipboard::copyTextToClipboard(audio.getDiagnostics());
    showNotice("Log copied. Paste it into your bug report.", 4000);
}

void VoicerRVCAudioProcessorEditor::showNotice(const juce::String& text, int milliseconds)
{
    notice = text;
    noticeUntil = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(milliseconds);
}

ui::TimelineDisplay::Message VoicerRVCAudioProcessorEditor::getMessage() const
{
    const auto takes = audio.getTakes();
    const auto count = static_cast<int>(takes->size());
    const auto voice = audio.getVoiceName();

    if (audio.isIdle())
    {
        if (juce::Time::getMillisecondCounter() < noticeUntil)
            return { "Note", notice };
        if (const auto error = audio.getError(); error.isNotEmpty())
            return { "Check this", error, true };
        if (voice.isEmpty())
            return { "No voice yet", "Use the Voice key to add a voice or to make one." };
    }

    switch (audio.getStage())
    {
        case Stage::armed:
            return { "Armed", "Start playback a little before the part. VOICER cuts the silence." };
        case Stage::recording:
            return { "Recording " + clock(audio.getRecordingSeconds()), "Stop playback when the part is done.", true };
        case Stage::converting:
            if (audio.isChangingVoice())
                return { "Changing voice " + clock(audio.getConvertingSeconds()),
                         "Converting the takes on this track with " + voice + ". You can keep working." };
            return { "Converting " + clock(audio.getConvertingSeconds()), "You can keep working." };
        case Stage::idle:
        case Stage::ready:
            break;
    }

    if (audio.isPlaying() && count > 0)
        return display.isPlayheadInTake() ? ui::TimelineDisplay::Message { voice, "This part is converted." }
                                          : ui::TimelineDisplay::Message { "Original", "This part is not converted." };

    if (audio.getPendingRecording() != nullptr)
        return { "Not converted", "Press Convert to try again, or record a new take." };

    if (const auto selected = display.getSelectedTake())
    {
        const auto number = 1 + std::count_if(takes->begin(), takes->end(), [&selected] (const auto& take)
                                              { return take->startSeconds() < selected->startSeconds(); });
        return { count == 1 ? juce::String("Converted") : "Take " + juce::String(static_cast<int>(number)) + " of " + juce::String(count),
                 lengthOf(selected->seconds()) + ". Record over it to replace it." };
    }

    if (count > 0)
        return { count == 1 ? juce::String("1 take") : juce::String(count) + " takes", "Click a take to select it, or record another part." };

    return { "Ready", "Press Record, then play your track and sing the part." };
}

//==============================================================================
VoicerRVCAudioProcessorEditor::VoiceKey::VoiceKey() : Button("Voice")
{
    setTitle("Voice");
}

void VoicerRVCAudioProcessorEditor::VoiceKey::paintButton(juce::Graphics& g, bool isOver, bool isDown)
{
    const auto cap = ui::drawKeyCap(g, *this, false, isOver, isDown);
    const auto shade = isEnabled() ? colour::ink : colour::inkSoft.withAlpha(0.75f);
    auto content = cap.reduced(12.0f, 9.0f);

    g.setColour(shade);
    g.setFont(ui::sans(12.0f));
    g.drawText("Voice", content.removeFromBottom(15.0f), juce::Justification::bottomLeft, false);

    ui::drawIcon(g, "caret-down", content.removeFromRight(18.0f).withSizeKeepingCentre(16.0f, 16.0f), shade);
    g.setFont(ui::sans(21.0f, true));
    g.drawText(getButtonText(), content.withTrimmedRight(8.0f), juce::Justification::centredLeft, true);
}
