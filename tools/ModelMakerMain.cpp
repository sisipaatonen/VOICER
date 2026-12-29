#include <JuceHeader.h>
#include "VoicerLookAndFeel.h"
#include "VoicerPaths.h"

namespace ui = voicer::ui;
namespace paths = voicer::paths;
namespace colour = voicer::ui::colour;

namespace
{
constexpr int kEpochs = 12;
constexpr int kMargin = 20;
constexpr int kKey = 83;
constexpr int kGap = 8;
constexpr int kColumns = 6;
constexpr int kWidth = 2 * kMargin + kColumns * kKey + (kColumns - 1) * kGap;
constexpr int kHeight = 476;

juce::String sanitizeVoiceName(const juce::String& input)
{
    juce::String out;
    for (auto c : input.trim())
        out += juce::CharacterFunctions::isLetterOrDigit(c) || c == '-' ? juce::String::charToString(c) : juce::String("_");

    while (out.contains("__"))
        out = out.replace("__", "_");
    return out.trimCharactersAtStart("_").trimCharactersAtEnd("_");
}

// Keep in step with prepare_dataset() in engine/rvc_train_bridge.py.
int countRecordings(const juce::File& folder)
{
    return folder.findChildFiles(juce::File::findFiles | juce::File::ignoreHiddenFiles, true,
                                 "*.wav;*.flac;*.mp3;*.ogg;*.aif;*.aiff;*.m4a;*.caf").size();
}

juce::String duration(double seconds)
{
    const auto minutes = juce::roundToInt(seconds / 60.0);
    if (minutes < 1)
        return "less than a minute";
    if (minutes < 60)
        return juce::String(minutes) + " min";
    return juce::String(minutes / 60) + " h " + juce::String(minutes % 60) + " min";
}

//==============================================================================
// Reads rvc-cli's log and works out how far the training is.
class TrainingProgress
{
public:
    void reset()
    {
        fraction = 0.0;
        phase = "Starting";
        training = false;
        startMs = juce::Time::getMillisecondCounterHiRes();
    }

    void update(const juce::String& log)
    {
        readPhase(log, "Starting preprocess", "Preprocess completed", "Preparing recordings", 0.02, 0.23);
        readPhase(log, "Starting pitch extraction", "Pitch extraction completed", "Reading the melody", 0.25, 0.17);
        readPhase(log, "Starting embedding extraction", "Embedding extraction completed", "Reading the speech", 0.42, 0.18);

        const auto start = log.lastIndexOfIgnoreCase("Starting training");
        training = training || start >= 0 || log.contains("epoch=");
        if (! training)
            return;

        const auto text = start >= 0 ? log.substring(start) : log;
        const auto epoch = lastNumberAfter(text, "epoch=");
        const auto percent = juce::jmax(0, lastPercent(text));
        const auto done = (epoch + percent / 100.0) / kEpochs;
        fraction = juce::jmax(fraction, juce::jlimit(0.62, 0.995, 0.62 + 0.375 * done));
        phase = "Learning the voice, round " + juce::String(juce::jlimit(1, kEpochs, epoch + 1)) + " of " + juce::String(kEpochs);
    }

    double getFraction() const        { return fraction; }
    juce::String getPhase() const     { return phase; }

    juce::String getTimeLeft() const
    {
        const auto elapsed = (juce::Time::getMillisecondCounterHiRes() - startMs) / 1000.0;
        if (! training || elapsed < 20.0 || fraction <= 0.63)
            return "This takes from 20 minutes to a few hours. Keep this window open.";
        return "About " + duration(elapsed * (1.0 - fraction) / fraction) + " left. Keep this window open.";
    }

private:
    void readPhase(const juce::String& log, const char* startTag, const char* endTag,
                   const char* name, double from, double span)
    {
        const auto start = log.lastIndexOfIgnoreCase(startTag);
        if (start < 0)
            return;

        const auto percent = log.containsIgnoreCase(endTag) ? 100 : juce::jmax(0, lastPercent(log.substring(start)));
        const auto now = from + span * juce::jlimit(0, 100, percent) / 100.0;
        if (now >= fraction)
        {
            fraction = now;
            phase = name;
        }
    }

    // Finds the last tqdm percentage, as in " 42%|####   |".
    static int lastPercent(const juce::String& text)
    {
        const auto end = text.lastIndexOf("%|");
        auto begin = end;
        while (begin > 0 && juce::CharacterFunctions::isDigit(text[begin - 1]))
            --begin;
        return end > begin && begin >= 0 ? text.substring(begin, end).getIntValue() : -1;
    }

    static int lastNumberAfter(const juce::String& text, const juce::String& tag)
    {
        const auto position = text.lastIndexOf(tag);
        return position < 0 ? 0 : text.substring(position + tag.length()).trimStart().getIntValue();
    }

    double fraction = 0.0;
    double startMs = 0.0;
    bool training = false;
    juce::String phase;
};

//==============================================================================
class ModelMakerComponent final : public juce::Component,
                                  private juce::Timer
{
public:
    ModelMakerComponent()
    {
        setLookAndFeel(&lookAndFeel);

        for (auto* label : { &folderLabel, &nameLabel })
        {
            label->setFont(ui::sans(13.5f, true));
            label->setBorderSize({});
            addAndMakeVisible(label);
        }

        folderText.setReadOnly(true);
        folderText.setCaretVisible(false);
        folderText.setTitle("Recordings folder");
        nameText.setTitle("Voice name");
        for (auto* editor : { &folderText, &nameText })
        {
            editor->setFont(ui::sans(15.0f));
            editor->setIndents(12, 9);
            addAndMakeVisible(editor);
        }

        addAndMakeVisible(chooseButton);
        addAndMakeVisible(trainKey);
        addAndMakeVisible(cancelKey);
        addAndMakeVisible(copyLogButton);

        chooseButton.onClick = [this] { chooseFolder(); };
        trainKey.onClick = [this] { startTraining(); };
        cancelKey.onClick = [this] { cancelTraining(); };
        copyLogButton.onClick = [this]
        {
            juce::SystemClipboard::copyTextToClipboard(getDiagnostics());
            detail = "Log copied. Paste it into your bug report.";
            repaint(screenArea);
        };
        cancelKey.setEnabled(false);

        if (! paths::isEngineInstalled())
            showProblem(paths::engineMissingMessage());

        setSize(kWidth, kHeight);
    }

    ~ModelMakerComponent() override
    {
        // The training script notices that this app is gone and cleans up after itself.
        setLookAndFeel(nullptr);
    }

    bool isTraining() const { return process != nullptr; }

    void paint(juce::Graphics& g) override
    {
        ui::drawBody(g, getLocalBounds());
        g.setColour(colour::ink);
        g.setFont(ui::sans(21.0f, true));
        g.drawText("Model Maker", kMargin, 13, 240, 26, juce::Justification::centredLeft);

        ui::drawScreen(g, screenArea.toFloat());
        auto area = screenArea.toFloat().reduced(18.0f, 14.0f);

        g.setColour(isProblem ? colour::accent : colour::glow);
        g.setFont(ui::mono(16.0f, true));
        g.drawText(headline, area.removeFromTop(20.0f), juce::Justification::centredLeft, true);

        auto meter = area.removeFromBottom(18.0f);
        constexpr int cells = 48;
        const auto step = meter.getWidth() / cells;
        for (int i = 0; i < cells; ++i)
        {
            const auto lit = isDone || (isTraining() && progress.getFraction() * cells > i);
            g.setColour(lit ? (isDone ? colour::glow : colour::accent) : colour::screenLow.brighter(0.15f));
            g.fillRect(meter.getX() + static_cast<float>(i) * step, meter.getY(), step * 0.56f, meter.getHeight());
        }

        g.setColour(colour::glowSoft.brighter(0.2f));
        g.setFont(ui::sans(13.5f));
        g.drawFittedText(detail, area.withTrimmedTop(6.0f).withTrimmedBottom(10.0f).toNearestInt(),
                         juce::Justification::topLeft, 3, 1.0f);
    }

    void resized() override
    {
        copyLogButton.setBounds(kWidth - kMargin - 76, 13, 76, 26);

        auto area = getLocalBounds().reduced(kMargin, 0).withTop(56);
        folderLabel.setBounds(area.removeFromTop(20));
        area.removeFromTop(4);
        auto row = area.removeFromTop(38);
        chooseButton.setBounds(row.removeFromRight(110));
        folderText.setBounds(row.withTrimmedRight(kGap));

        area.removeFromTop(14);
        nameLabel.setBounds(area.removeFromTop(20));
        area.removeFromTop(4);
        nameText.setBounds(area.removeFromTop(38));

        area.removeFromTop(16);
        screenArea = area.removeFromTop(136);
        area.removeFromTop(14);

        auto keys = area.removeFromTop(kKey);
        trainKey.setBounds(keys.removeFromLeft(2 * kKey + kGap));
        keys.removeFromLeft(kGap);
        cancelKey.setBounds(keys.removeFromLeft(kKey));
    }

private:
    void show(const juce::String& newHeadline, const juce::String& newDetail)
    {
        headline = newHeadline;
        detail = newDetail;
        isProblem = false;
        repaint(screenArea);
    }

    void showProblem(const juce::String& text)
    {
        show("Check this", text);
        isProblem = true;
    }

    void chooseFolder()
    {
        chooser = std::make_unique<juce::FileChooser>("Choose a folder of recordings", folder);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                             [safe = juce::Component::SafePointer(this)] (const juce::FileChooser& result)
                             {
                                 if (safe != nullptr && result.getResult().isDirectory())
                                     safe->setFolder(result.getResult());
                             });
    }

    void setFolder(const juce::File& newFolder)
    {
        folder = newFolder;
        folderText.setText(folder.getFullPathName(), false);
        isDone = false;

        const auto count = countRecordings(folder);
        if (count == 0)
            showProblem("No recordings in this folder. Use WAV, AIFF, FLAC, MP3 or M4A files.");
        else
            show("Ready", juce::String(count) + (count == 1 ? " recording" : " recordings") + " found. Name the voice, then press Train.");
    }

    void startTraining()
    {
        const auto name = sanitizeVoiceName(nameText.getText());

        if (! paths::isEngineInstalled())
            return showProblem(paths::engineMissingMessage());
        if (! folder.isDirectory())
            return showProblem("Choose a folder of recordings first.");
        if (countRecordings(folder) == 0)
            return showProblem("No recordings in this folder. Use WAV, AIFF, FLAC, MP3 or M4A files.");
        if (name.isEmpty())
            return showProblem("Give the voice a name. Letters, numbers and dashes work.");
        if (paths::userVoicesDir().getChildFile(name + ".pth").exists())
            return showProblem("You already have a voice called " + name + ". Choose another name.");

        nameText.setText(name, false);
        voiceName = name;
        logFile = paths::logsDir().getChildFile("train-" + name + ".log");
        cancelFile = paths::trainingDir().getChildFile(name + ".cancel");
        paths::userVoicesDir().createDirectory();
        paths::trainingDir().createDirectory();
        cancelFile.deleteFile();
        logFile.deleteFile();

        auto command = paths::engineCommand(logFile, "rvc_profile_bridge.py");
        command.addArray({ "--dataset_path", folder.getFullPathName(),
                           "--model_name",   name,
                           "--models_dir",   paths::userVoicesDir().getFullPathName(),
                           "--workspace",    paths::trainingDir().getChildFile(name).getFullPathName(),
                           "--cancel_file",  cancelFile.getFullPathName(),
                           "--epochs",       juce::String(kEpochs) });

        process = std::make_unique<juce::ChildProcess>();
        if (! process->start(command, 0))
        {
            process.reset();
            return showProblem("Could not start the voice engine.");
        }

        isDone = false;
        cancelling = false;
        progress.reset();
        setControlsEnabled(false);
        startTimerHz(4);
        timerCallback();
    }

    void cancelTraining()
    {
        cancelling = true;
        cancelKey.setEnabled(false);
        cancelFile.create();
        show("Stopping", "Cleaning up the training files.");
    }

    void timerCallback() override
    {
        if (process->isRunning())
        {
            if (! cancelling)
            {
                progress.update(readLogTail(18000));
                show(juce::String(juce::roundToInt(progress.getFraction() * 100.0)) + "%",
                     progress.getPhase() + ".\n" + progress.getTimeLeft());
            }
            return;
        }

        stopTimer();
        const auto succeeded = process->getExitCode() == 0
                            && paths::userVoicesDir().getChildFile(voiceName + ".pth").existsAsFile();
        process.reset();
        cancelFile.deleteFile();
        setControlsEnabled(true);

        if (cancelling)
            show("Cancelled", "Nothing was saved. Press Train to start over.");
        else if (succeeded)
        {
            isDone = true;
            show("Done", voiceName + " is ready. Open VOICER in your DAW and choose it there.");
        }
        else
            showProblem("Training stopped. Press Copy log and send us the details.");
    }

    void setControlsEnabled(bool enabled)
    {
        chooseButton.setEnabled(enabled);
        nameText.setEnabled(enabled);
        trainKey.setEnabled(enabled);
        cancelKey.setEnabled(! enabled);
    }

    // The log can reach many megabytes, so only the end is read.
    juce::String readLogTail(int bytes) const
    {
        juce::FileInputStream stream(logFile);
        if (! stream.openedOk())
            return {};
        stream.setPosition(juce::jmax(juce::int64 { 0 }, stream.getTotalLength() - bytes));
        juce::MemoryBlock data;
        stream.readIntoMemoryBlock(data);
        return data.toString();
    }

    juce::String getDiagnostics() const
    {
        juce::String text;
        text << "VOICER Model Maker " << VOICER_VERSION << "\n"
             << juce::SystemStats::getOperatingSystemName() << ", " << juce::SystemStats::getCpuModel()
             << ", " << juce::SystemStats::getMemorySizeInMegabytes() << " MB\n"
             << "Engine: " << (paths::isEngineInstalled() ? "installed" : "missing") << "\n"
             << headline << ": " << detail << "\n\n" << readLogTail(8000);
        return text.replace(juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName(), "~");
    }

    ui::LookAndFeel lookAndFeel;
    juce::Label folderLabel { {}, "Recordings" };
    juce::Label nameLabel { {}, "Voice name" };
    juce::TextEditor folderText, nameText;
    juce::TextButton chooseButton { "Choose folder" };
    juce::TextButton copyLogButton { "Copy log" };
    ui::Key trainKey { "microphone", "Train", true };
    ui::Key cancelKey { "x", "Cancel" };
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Rectangle<int> screenArea;
    juce::String headline { "Ready" };
    juce::String detail { "Choose a folder with recordings of one voice, without music. Ten minutes or more works best." };
    bool isProblem = false;
    bool isDone = false;
    bool cancelling = false;

    juce::File folder, logFile, cancelFile;
    juce::String voiceName;
    std::unique_ptr<juce::ChildProcess> process;
    TrainingProgress progress;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModelMakerComponent)
};

//==============================================================================
class ModelMakerWindow final : public juce::DocumentWindow
{
public:
    ModelMakerWindow()
        : DocumentWindow("Voicer Model Maker", colour::body, minimiseButton | closeButton)
    {
        setUsingNativeTitleBar(true);
        setResizable(false, false);
        setContentOwned(new ModelMakerComponent(), true);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }

    bool isTraining() const
    {
        return static_cast<const ModelMakerComponent*>(getContentComponent())->isTraining();
    }
};

class ModelMakerApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override       { return "Voicer Model Maker"; }
    const juce::String getApplicationVersion() override    { return VOICER_VERSION; }
    bool moreThanOneInstanceAllowed() override             { return false; }

    void initialise(const juce::String&) override          { window = std::make_unique<ModelMakerWindow>(); }
    void shutdown() override                               { window.reset(); }

    void systemRequestedQuit() override
    {
        if (window == nullptr || ! window->isTraining())
            return quit();

        const auto options = juce::MessageBoxOptions()
                                 .withTitle("Stop training?")
                                 .withMessage("The voice is not finished. Quitting discards it.")
                                 .withButton("Quit")
                                 .withButton("Keep training");
        juce::AlertWindow::showAsync(options, [] (int result)
        {
            if (result == 1)
                quit();
        });
    }

private:
    std::unique_ptr<ModelMakerWindow> window;
};
} // namespace

START_JUCE_APPLICATION(ModelMakerApplication)
