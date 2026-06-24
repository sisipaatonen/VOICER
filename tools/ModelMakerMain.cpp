#include <JuceHeader.h>
#include "VoicerLookAndFeel.h"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <set>
#include <thread>

namespace
{
constexpr int kFftOrder = 12;
constexpr int kFftSize = 1 << kFftOrder;
constexpr int kHopSize = 128;
constexpr int kNumBins = kFftSize / 2 + 1;
constexpr int kPostNetInputSize = 4;
constexpr int kPostNetHiddenSize = 48;
constexpr int kPostNetFrameStride = 2;
constexpr int kPostNetMaxFrames = 2000;
constexpr int kPostNetMaxSamples = 600000;
constexpr int kPostNetEpochs = 48;
constexpr float kPostNetLearningRate = 0.0018f;

juce::File getModelsDirectory()
{
    auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                    .getChildFile("VOICER")
                    .getChildFile("models");
    dir.createDirectory();
    return dir;
}

juce::String sanitizeModelName(const juce::String& input)
{
    juce::String out;
    for (auto c : input)
    {
        if (juce::CharacterFunctions::isLetterOrDigit(c) || c == '_' || c == '-')
            out += c;
        else if (juce::CharacterFunctions::isWhitespace(c))
            out += '_';
    }

    while (out.contains("__"))
        out = out.replace("__", "_");

    return out.trimCharactersAtStart("_").trimCharactersAtEnd("_");
}

juce::String tailText(const juce::String& text, int maxChars)
{
    if (text.length() <= maxChars)
        return text;
    return text.substring(text.length() - maxChars);
}

juce::String resolvePythonExecutable(const juce::File& projectRoot)
{
    auto canExecute = [] (const juce::String& executable) -> bool
    {
        if (executable.trim().isEmpty())
            return false;

        juce::ChildProcess probe;
        juce::StringArray args;
        args.add(executable);
        args.add("--version");
        if (! probe.start(args))
            return false;

        return probe.waitForProcessToFinish(3000) && probe.getExitCode() == 0;
    };

    auto hasModule = [] (const juce::String& executable, const juce::String& module) -> bool
    {
        if (executable.trim().isEmpty() || module.trim().isEmpty())
            return false;

        juce::ChildProcess probe;
        juce::StringArray args;
        args.add(executable);
        args.add("-c");
        args.add("import importlib.util,sys;sys.exit(0 if importlib.util.find_spec('" + module + "') else 1)");
        if (! probe.start(args))
            return false;

        return probe.waitForProcessToFinish(3000) && probe.getExitCode() == 0;
    };

    auto resolveWithWhich = [&canExecute] (const juce::String& name) -> juce::String
    {
        juce::ChildProcess whichProc;
        juce::StringArray args;
        args.add("/usr/bin/which");
        args.add(name);
        if (! whichProc.start(args))
            return {};

        if (! whichProc.waitForProcessToFinish(2000) || whichProc.getExitCode() != 0)
            return {};

        const auto resolved = whichProc.readAllProcessOutput().trim();
        return canExecute(resolved) ? resolved : juce::String {};
    };

    juce::StringArray candidates;
    auto addCandidate = [&candidates] (const juce::String& executable)
    {
        const auto trimmed = executable.trim();
        if (trimmed.isNotEmpty())
            candidates.addIfNotAlreadyThere(trimmed);
    };

    if (const auto* envPython = std::getenv("VOICER_PYTHON"))
        addCandidate(juce::String(envPython));

    juce::File runtimeRoot;
    if (const auto* envRuntime = std::getenv("VOICER_RUNTIME_ROOT"))
        runtimeRoot = juce::File(envRuntime);
    else
        runtimeRoot = juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                        .getChildFile("Library")
                        .getChildFile("VOICER")
                        .getChildFile("runtime");
    addCandidate(runtimeRoot.getChildFile("miniforge3").getChildFile("bin").getChildFile("python3").getFullPathName());

    const auto legacyRuntimeRoot = juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                                     .getChildFile("Library")
                                     .getChildFile("Application Support")
                                     .getChildFile("VOICER")
                                     .getChildFile("runtime");
    addCandidate(legacyRuntimeRoot.getChildFile("miniforge3").getChildFile("bin").getChildFile("python3").getFullPathName());

    if (projectRoot.isDirectory())
    {
        addCandidate(projectRoot.getChildFile(".runtime").getChildFile("miniforge3").getChildFile("bin").getChildFile("python3").getFullPathName());
        addCandidate(projectRoot.getChildFile("runtime").getChildFile("miniforge3").getChildFile("bin").getChildFile("python3").getFullPathName());
    }

    const juce::StringArray preferredAbsolute
    {
        "/Library/Frameworks/Python.framework/Versions/3.11/bin/python3",
        "/opt/homebrew/bin/python3",
        "/usr/local/bin/python3",
        "/usr/bin/python3"
    };

    for (const auto& path : preferredAbsolute)
        addCandidate(path);

    for (const auto& candidate : { juce::String("python3"), juce::String("python") })
    {
        const auto resolved = resolveWithWhich(candidate);
        if (resolved.isNotEmpty())
            addCandidate(resolved);
    }

    for (const auto& fallback : { juce::String("python3"), juce::String("python") })
        addCandidate(fallback);

    for (const auto& candidate : candidates)
    {
        if (canExecute(candidate) && hasModule(candidate, "torch"))
            return candidate;
    }

    if (projectRoot.isDirectory())
    {
        const auto bootstrapScript = projectRoot.getChildFile("tools").getChildFile("ensure_python_runtime.sh");
        if (bootstrapScript.existsAsFile())
        {
            juce::ChildProcess bootstrap;
            juce::StringArray args;
            args.add("/bin/bash");
            args.add(bootstrapScript.getFullPathName());
            args.add("--project_root");
            args.add(projectRoot.getFullPathName());

            if (bootstrap.start(args))
            {
                constexpr int kBootstrapTimeoutMs = 45 * 60 * 1000;
                if (bootstrap.waitForProcessToFinish(kBootstrapTimeoutMs) && bootstrap.getExitCode() == 0)
                {
                    const auto output = bootstrap.readAllProcessOutput();
                    const auto lines = juce::StringArray::fromLines(output);
                    for (int i = lines.size() - 1; i >= 0; --i)
                    {
                        const auto line = lines[i].trim();
                        if (line.isNotEmpty() && canExecute(line))
                            return line;
                    }
                }
            }
        }
    }

    for (const auto& candidate : candidates)
    {
        if (canExecute(candidate))
            return candidate;
    }

    return {};
}

int readPositiveEnvInt(const char* envName, int fallbackValue, int minValue, int maxValue)
{
    if (const auto* raw = std::getenv(envName))
    {
        const auto value = juce::String(raw).trim().getIntValue();
        if (value >= minValue && value <= maxValue)
            return value;
    }

    return fallbackValue;
}

void findAudioFiles(const juce::File& root, juce::Array<juce::File>& files)
{
    static const char* patterns[] = { "*.wav", "*.aif", "*.aiff", "*.flac", "*.mp3", "*.m4a" };

    files.clearQuick();
    juce::Array<juce::File> collected;
    for (const auto* pattern : patterns)
        collected.addArray(root.findChildFiles(juce::File::findFiles, true, pattern));

    std::set<juce::String> seenPaths;
    for (const auto& file : collected)
    {
        const auto path = file.getFullPathName();
        if (seenPaths.insert(path).second)
            files.add(file);
    }
}

class ModelMakerComponent final : public juce::Component,
                                  private juce::Button::Listener,
                                  private juce::Timer
{
public:
    ModelMakerComponent()
        : trainingProgressBar(trainingProgressValue),
          fft(kFftOrder),
          window(kFftSize, juce::dsp::WindowingFunction<float>::hann, false)
    {
        setLookAndFeel(&laf);

        // Title
        title.setText("VOICER", juce::dontSendNotification);
        title.setFont(juce::FontOptions(19.0f, juce::Font::bold));
        title.setColour(juce::Label::textColourId, juce::Colour(VoicerLookAndFeel::colTextPrimary));
        addAndMakeVisible(title);

        // Subtitle
        subtitle.setText("Model Maker", juce::dontSendNotification);
        subtitle.setFont(juce::FontOptions(11.0f));
        subtitle.setColour(juce::Label::textColourId, juce::Colour(VoicerLookAndFeel::colTextMuted));
        addAndMakeVisible(subtitle);

        // Source folder
        sourceFolderHeading.setText("Source Audio Folder", juce::dontSendNotification);
        sourceFolderHeading.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        sourceFolderHeading.setColour(juce::Label::textColourId, juce::Colour(VoicerLookAndFeel::colTextMuted));
        addAndMakeVisible(sourceFolderHeading);

        sourceLabel.setText("(none selected)", juce::dontSendNotification);
        sourceLabel.setFont(juce::FontOptions(12.5f));
        sourceLabel.setColour(juce::Label::textColourId, juce::Colour(VoicerLookAndFeel::colTextPrimary));
        addAndMakeVisible(sourceLabel);

        sourceButton.addListener(this);
        addAndMakeVisible(sourceButton);

        // Model name
        modelNameLabel.setText("Model Name", juce::dontSendNotification);
        modelNameLabel.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        modelNameLabel.setColour(juce::Label::textColourId, juce::Colour(VoicerLookAndFeel::colTextMuted));
        addAndMakeVisible(modelNameLabel);

        modelNameEditor.setTextToShowWhenEmpty("e.g. my_voice", juce::Colour(VoicerLookAndFeel::colTextMuted));
        modelNameEditor.setFont(juce::FontOptions(13.0f));
        addAndMakeVisible(modelNameEditor);

        // Train button — primary accent
        buildRvcProfileButton.addListener(this);
        buildRvcProfileButton.setColour(juce::TextButton::buttonColourId,  juce::Colour(VoicerLookAndFeel::colAccentPurple));
        buildRvcProfileButton.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        addAndMakeVisible(buildRvcProfileButton);

        // Cancel button — subtle
        cancelTrainingButton.addListener(this);
        cancelTrainingButton.setEnabled(false);
        cancelTrainingButton.setColour(juce::TextButton::buttonColourId,  juce::Colour(VoicerLookAndFeel::colCardInner));
        cancelTrainingButton.setColour(juce::TextButton::textColourOffId, juce::Colour(VoicerLookAndFeel::colTextMuted));
        addAndMakeVisible(cancelTrainingButton);

        // Progress
        trainingProgressLabel.setText("Progress: idle", juce::dontSendNotification);
        trainingProgressLabel.setJustificationType(juce::Justification::centredLeft);
        trainingProgressLabel.setFont(juce::FontOptions(12.0f));
        trainingProgressLabel.setColour(juce::Label::textColourId, juce::Colour(VoicerLookAndFeel::colTextMuted));
        addAndMakeVisible(trainingProgressLabel);

        trainingProgressValue = 0.0;
        addAndMakeVisible(trainingProgressBar);

        // Log / status
        status.setMultiLine(true);
        status.setReadOnly(true);
        status.setFont(juce::FontOptions(11.5f));
        status.setText("Select a folder containing your voice recordings.\n"
                       "Click 'Train Model' to begin — output saved to:\n"
                       "~/Documents/VOICER/models/", false);
        addAndMakeVisible(status);

        setSize(760, 430);
    }

    ~ModelMakerComponent() override
    {
        stopTimer();
        requestCancelTraining();
        if (trainingThread.joinable())
            trainingThread.join();

        setLookAndFeel(nullptr);
        sourceButton.removeListener(this);
        buildRvcProfileButton.removeListener(this);
        cancelTrainingButton.removeListener(this);
    }

    void paint(juce::Graphics& g) override
    {
        VoicerLookAndFeel::paintBackground(g, getLocalBounds(), true);
        VoicerLookAndFeel::paintLogoMarks(g, 22.f, 26.f);
        VoicerLookAndFeel::paintDivider(g, 66.f, 20.f, (float) getWidth() - 20.f);
        VoicerLookAndFeel::paintDivider(g, (float) status.getY() - 8.f, 20.f, (float) getWidth() - 20.f);
    }

    void resized() override
    {
        const int padX = 22;
        const int padY = 18;
        auto area = getLocalBounds().reduced(padX, padY);

        // Header
        auto header = area.removeFromTop(44);
        header.removeFromLeft(26);
        auto titleCol = header.removeFromLeft(220);
        title.setBounds(titleCol.removeFromTop(24));
        subtitle.setBounds(titleCol.removeFromTop(16));

        area.removeFromTop(10);

        // Source folder row
        auto srcHeadRow = area.removeFromTop(18);
        sourceFolderHeading.setBounds(srcHeadRow);
        area.removeFromTop(4);
        auto srcRow = area.removeFromTop(34);
        sourceLabel.setBounds(srcRow.removeFromLeft(500));
        srcRow.removeFromLeft(8);
        sourceButton.setBounds(srcRow.removeFromLeft(168));

        area.removeFromTop(10);

        // Model name row
        auto nameHeadRow = area.removeFromTop(18);
        modelNameLabel.setBounds(nameHeadRow.removeFromLeft(120));
        area.removeFromTop(4);
        auto nameRow = area.removeFromTop(34);
        modelNameEditor.setBounds(nameRow.removeFromLeft(320));

        area.removeFromTop(10);

        // Action buttons
        auto buttonRow = area.removeFromTop(36);
        buildRvcProfileButton.setBounds(buttonRow.removeFromLeft(160));
        buttonRow.removeFromLeft(8);
        cancelTrainingButton.setBounds(buttonRow.removeFromLeft(148));

        area.removeFromTop(12);

        // Progress
        trainingProgressLabel.setBounds(area.removeFromTop(20));
        area.removeFromTop(6);
        trainingProgressBar.setBounds(area.removeFromTop(16));

        area.removeFromTop(14);

        // Log output
        status.setBounds(area);
    }

private:
    static juce::String formatDuration(double seconds)
    {
        if (!(seconds > 0.0) || ! std::isfinite(seconds))
            return "unknown";

        const int total = static_cast<int>(std::round(seconds));
        const int hours = total / 3600;
        const int minutes = (total % 3600) / 60;
        const int secs = total % 60;

        if (hours > 0)
            return juce::String(hours) + "h " + juce::String(minutes) + "m";
        if (minutes > 0)
            return juce::String(minutes) + "m " + juce::String(secs) + "s";
        return juce::String(secs) + "s";
    }

    static int parseLastIntegerAfterTag(const juce::String& text, const juce::String& tag)
    {
        int found = 0;
        int searchStart = 0;
        while (true)
        {
            const int pos = text.indexOf(searchStart, tag);
            if (pos < 0)
                break;

            int idx = pos + tag.length();
            while (idx < text.length() && juce::CharacterFunctions::isWhitespace(text[idx]))
                ++idx;

            const int start = idx;
            while (idx < text.length() && juce::CharacterFunctions::isDigit(text[idx]))
                ++idx;

            if (idx > start)
                found = text.substring(start, idx).getIntValue();

            searchStart = idx;
        }

        return found;
    }

    static int parseLastProgressPercent(const juce::String& text)
    {
        int found = -1;
        int searchStart = 0;
        while (true)
        {
            const int pos = text.indexOf(searchStart, "%|");
            if (pos < 0)
                break;

            int start = pos - 1;
            while (start >= 0 && juce::CharacterFunctions::isDigit(text[start]))
                --start;
            ++start;

            if (start < pos)
            {
                const int value = text.substring(start, pos).getIntValue();
                if (value >= 0 && value <= 100)
                    found = value;
            }

            searchStart = pos + 2;
        }

        return found;
    }

    static int parseLastProgressPercentAfterTag(const juce::String& text, const juce::String& tag)
    {
        const int startPos = text.lastIndexOfIgnoreCase(tag);
        if (startPos < 0)
            return -1;
        return parseLastProgressPercent(text.substring(startPos));
    }

    void setTrainingUiEnabled(bool enabled)
    {
        sourceButton.setEnabled(enabled);
        modelNameEditor.setEnabled(enabled);
        buildRvcProfileButton.setEnabled(enabled);
        cancelTrainingButton.setEnabled(! enabled);
    }

    void updateTrainingProgressFromLog()
    {
        if (! activeLogFile.existsAsFile())
            return;

        auto logTail = tailText(activeLogFile.loadFileAsString(), 18000);
        if (logTail.isEmpty())
            return;

        double progress = trainingProgressValue > 0.0 ? trainingProgressValue : 0.02;
        juce::String phase = lastProgressPhase.isNotEmpty() ? lastProgressPhase : "Preparing dataset";
        bool sawProgressSignal = false;

        const bool preprocessStarted = logTail.containsIgnoreCase("Starting preprocess");
        const bool preprocessDone = logTail.containsIgnoreCase("Preprocess completed");
        if (preprocessStarted)
        {
            sawProgressSignal = true;
            int preprocessPercent = parseLastProgressPercentAfterTag(logTail, "Starting preprocess");
            if (preprocessDone)
                preprocessPercent = 100;
            const double preprocessFraction = juce::jlimit(0.0, 1.0,
                                                           static_cast<double>(juce::jmax(0, preprocessPercent)) / 100.0);
            progress = juce::jmax(progress, 0.02 + (0.23 * preprocessFraction));
            phase = "Preparing dataset";
            if (preprocessPercent >= 0)
                phase << " (" << juce::String(preprocessPercent) << "%)";
        }

        const bool pitchStarted = logTail.containsIgnoreCase("Starting pitch extraction");
        const bool pitchDone = logTail.containsIgnoreCase("Pitch extraction completed");
        if (pitchStarted)
        {
            sawProgressSignal = true;
            int pitchPercent = parseLastProgressPercentAfterTag(logTail, "Starting pitch extraction");
            if (pitchDone)
                pitchPercent = 100;
            const double pitchFraction = juce::jlimit(0.0, 1.0,
                                                      static_cast<double>(juce::jmax(0, pitchPercent)) / 100.0);
            progress = juce::jmax(progress, 0.25 + (0.17 * pitchFraction));
            phase = "Extracting pitch";
            if (pitchPercent >= 0)
                phase << " (" << juce::String(pitchPercent) << "%)";
        }

        const bool embeddingStarted = logTail.containsIgnoreCase("Starting embedding extraction");
        const bool embeddingDone = logTail.containsIgnoreCase("Embedding extraction completed");
        if (embeddingStarted)
        {
            sawProgressSignal = true;
            int embeddingPercent = parseLastProgressPercentAfterTag(logTail, "Starting embedding extraction");
            if (embeddingDone)
                embeddingPercent = 100;
            const double embeddingFraction = juce::jlimit(0.0, 1.0,
                                                          static_cast<double>(juce::jmax(0, embeddingPercent)) / 100.0);
            progress = juce::jmax(progress, 0.42 + (0.18 * embeddingFraction));
            phase = "Extracting embeddings";
            if (embeddingPercent >= 0)
                phase << " (" << juce::String(embeddingPercent) << "%)";
        }

        if (embeddingDone)
        {
            sawProgressSignal = true;
            progress = juce::jmax(progress, 0.60);
            phase = "Preparing training";
        }

        const int trainingStartPos = logTail.lastIndexOfIgnoreCase("Starting training");
        if (trainingStartPos >= 0 || logTail.contains("epoch="))
            hasSeenTrainingStage = true;

        if (hasSeenTrainingStage)
        {
            sawProgressSignal = true;
            auto trainingText = logTail;
            if (trainingStartPos >= 0)
                trainingText = logTail.substring(trainingStartPos);

            const int completedEpoch = parseLastIntegerAfterTag(trainingText, "epoch=");
            int epochPercent = parseLastProgressPercent(trainingText);
            if (epochPercent < 0)
                epochPercent = parseLastProgressPercent(logTail);

            if (completedEpoch > 0 || epochPercent >= 0)
            {
                const double epochFraction = juce::jlimit(0.0, 1.0, static_cast<double>(juce::jmax(0, epochPercent)) / 100.0);
                const double epochProgress = (static_cast<double>(juce::jmax(0, completedEpoch)) + epochFraction)
                                              / static_cast<double>(juce::jmax(1, expectedEpochs));
                progress = juce::jlimit(0.62, 0.995, 0.62 + (0.375 * epochProgress));
            }
            else
            {
                progress = juce::jmax(progress, 0.62);
            }

            const double elapsedSec = (juce::Time::getMillisecondCounterHiRes() - trainingStartMs) / 1000.0;
            juce::String etaText = "estimating";
            if (progress > 0.02 && elapsedSec > 5.0)
            {
                const double etaSec = elapsedSec * (1.0 - progress) / progress;
                etaText = formatDuration(etaSec);
            }

            const int shownEpoch = juce::jlimit(0, expectedEpochs, completedEpoch + (epochPercent >= 100 ? 1 : 0));
            phase = "Training epoch " + juce::String(juce::jlimit(1, expectedEpochs, juce::jmax(1, shownEpoch)))
                  + "/" + juce::String(expectedEpochs)
                  + " | ETA " + etaText;
        }

        if (! sawProgressSignal)
            return;

        progress = juce::jlimit(0.0, 0.995, progress);
        progress = juce::jmax(trainingProgressValue, progress);
        trainingProgressValue = progress;
        lastProgressPhase = phase;
        trainingProgressLabel.setText("Progress: " + juce::String(juce::roundToInt(progress * 100.0)) + "% | " + phase,
                                      juce::dontSendNotification);
    }

    void timerCallback() override
    {
        updateTrainingProgressFromLog();

        if (! trainingFinished.load())
            return;

        stopTimer();
        if (trainingThread.joinable())
            trainingThread.join();

        const bool ok = trainingSucceeded.load();
        const bool cancelled = trainingCancelled.load();
        juce::String message;
        {
            std::scoped_lock<std::mutex> lock(trainingResultMutex);
            message = trainingResultMessage;
        }

        trainingProgressValue = ok ? 1.0 : trainingProgressValue;
        if (ok)
            trainingProgressLabel.setText("Progress: 100% | Completed", juce::dontSendNotification);
        else if (cancelled)
            trainingProgressLabel.setText("Progress: canceled", juce::dontSendNotification);
        else
            trainingProgressLabel.setText("Progress: failed", juce::dontSendNotification);

        status.setText((ok ? "Success\n\n" : (cancelled ? "Cancelled\n\n" : "Failed\n\n")) + message, false);

        trainingFinished.store(false);
        trainingRunning.store(false);
        cancelRequested.store(false);
        trainingCancelled.store(false);
        hasSeenTrainingStage = false;
        lastProgressPhase.clear();
        setTrainingUiEnabled(true);
    }

    void beginProfileTraining(const juce::File& folder, const juce::String& modelName)
    {
        if (trainingRunning.load())
            return;

        if (trainingThread.joinable())
            trainingThread.join();

        const auto modelsDir = getModelsDirectory();
        activeLogFile = modelsDir.getChildFile(modelName + ".rvc_profile.log");
        expectedEpochs = readPositiveEnvInt("VOICER_RVC_PROFILE_EPOCHS", 12, 1, 250);
        trainingStartMs = juce::Time::getMillisecondCounterHiRes();
        trainingProgressValue = 0.0;
        hasSeenTrainingStage = false;
        lastProgressPhase = "Starting training";
        trainingProgressLabel.setText("Progress: 0% | Starting training...", juce::dontSendNotification);

        setTrainingUiEnabled(false);
        trainingRunning.store(true);
        trainingFinished.store(false);
        trainingSucceeded.store(false);
        trainingCancelled.store(false);
        cancelRequested.store(false);
        {
            std::scoped_lock<std::mutex> lock(trainingResultMutex);
            trainingResultMessage.clear();
        }

        trainingThread = std::thread([this, folder, modelName]()
        {
            juce::String message;
            const bool ok = buildRvcProfileFromFolder(folder, modelName, message);

            {
                std::scoped_lock<std::mutex> lock(trainingResultMutex);
                trainingResultMessage = message;
            }
            trainingSucceeded.store(ok);
            trainingFinished.store(true);
        });

        startTimerHz(4);
    }

    void requestCancelTraining()
    {
        if (! trainingRunning.load())
            return;

        cancelRequested.store(true);
        std::scoped_lock<std::mutex> lock(trainingProcessMutex);
        if (activeTrainingProcess != nullptr)
            activeTrainingProcess->kill();
    }

    bool buildModelFromFolder(const juce::File& folder, const juce::String& modelName, juce::String& outMessage)
    {
        juce::Array<juce::File> audioFiles;
        findAudioFiles(folder, audioFiles);

        if (audioFiles.isEmpty())
        {
            outMessage = "No supported audio files found in folder.";
            return false;
        }

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();

        std::array<double, kNumBins> accumLogMag {};
        double rmsSum = 0.0;
        size_t rmsCount = 0;
        int frameCount = 0;
        double centroidSum = 0.0;
        int centroidCount = 0;
        double datasetSeconds = 0.0;
        std::vector<std::vector<float>> trainingFrames;
        trainingFrames.reserve(kPostNetMaxFrames);

        std::vector<float> fftData(static_cast<size_t>(2 * kFftSize), 0.0f);

        for (const auto& file : audioFiles)
        {
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (reader == nullptr || reader->lengthInSamples <= 0)
                continue;

            const auto fileSamples = static_cast<int>(reader->lengthInSamples);
            const auto effectiveSampleRate = reader->sampleRate > 100.0 ? reader->sampleRate : 44100.0;
            datasetSeconds += static_cast<double>(fileSamples) / effectiveSampleRate;

            juce::AudioBuffer<float> fileBuffer(static_cast<int>(reader->numChannels), fileSamples);
            reader->read(&fileBuffer, 0, fileSamples, 0, true, true);

            std::vector<float> mono(static_cast<size_t>(fileSamples), 0.0f);
            for (int ch = 0; ch < fileBuffer.getNumChannels(); ++ch)
            {
                const float* src = fileBuffer.getReadPointer(ch);
                for (int i = 0; i < fileSamples; ++i)
                    mono[static_cast<size_t>(i)] += src[i] / static_cast<float>(fileBuffer.getNumChannels());
            }

            if (fileSamples < kFftSize)
            {
                mono.resize(static_cast<size_t>(kFftSize), 0.0f);
            }

            for (int pos = 0; pos + kFftSize <= static_cast<int>(mono.size()); pos += kHopSize)
            {
                std::fill(fftData.begin(), fftData.end(), 0.0f);

                for (int i = 0; i < kFftSize; ++i)
                {
                    const float sample = mono[static_cast<size_t>(pos + i)];
                    fftData[static_cast<size_t>(i)] = sample;
                    rmsSum += static_cast<double>(sample * sample);
                    ++rmsCount;
                }

                window.multiplyWithWindowingTable(fftData.data(), static_cast<size_t>(kFftSize));
                fft.performRealOnlyForwardTransform(fftData.data());

                double frameCentroidNum = 0.0;
                double frameCentroidDen = 0.0;
                for (int bin = 0; bin < kNumBins; ++bin)
                {
                    const int reIdx = 2 * bin;
                    const int imIdx = reIdx + 1;
                    const double re = fftData[static_cast<size_t>(reIdx)];
                    const double im = fftData[static_cast<size_t>(imIdx)];
                    const double mag = std::sqrt((re * re) + (im * im)) + 1.0e-8;
                    accumLogMag[static_cast<size_t>(bin)] += std::log(mag);
                    frameCentroidNum += static_cast<double>(bin) * mag;
                    frameCentroidDen += mag;
                }

                if (frameCentroidDen > 1.0e-8)
                {
                    centroidSum += frameCentroidNum / frameCentroidDen;
                    ++centroidCount;
                }

                if ((frameCount % kPostNetFrameStride) == 0
                    && static_cast<int>(trainingFrames.size()) < kPostNetMaxFrames)
                {
                    std::vector<float> frame(static_cast<size_t>(kFftSize), 0.0f);
                    for (int i = 0; i < kFftSize; ++i)
                        frame[static_cast<size_t>(i)] = mono[static_cast<size_t>(pos + i)];
                    trainingFrames.push_back(std::move(frame));
                }

                ++frameCount;
            }
        }

        if (frameCount == 0)
        {
            outMessage = "Could not read enough audio frames to build model.";
            return false;
        }

        if (datasetSeconds <= 0.0)
        {
            outMessage = "Dataset duration is zero. Check source files are valid audio and readable.";
            return false;
        }

        double logMean = 0.0;
        for (double v : accumLogMag)
            logMean += v / static_cast<double>(frameCount);
        logMean /= static_cast<double>(kNumBins);

        juce::Array<juce::var> gains;
        std::array<float, kNumBins> gainTable {};
        for (int i = 0; i < kNumBins; ++i)
        {
            const double avgLog = accumLogMag[static_cast<size_t>(i)] / static_cast<double>(frameCount);
            const double gain = juce::jlimit(0.35, 3.2, std::exp(avgLog - logMean));
            gains.add(gain);
            gainTable[static_cast<size_t>(i)] = static_cast<float>(gain);
        }

        const double datasetRms = rmsCount > 0 ? std::sqrt(rmsSum / static_cast<double>(rmsCount)) : 0.1;
        const double targetCentroidBin = centroidCount > 0
                                            ? centroidSum / static_cast<double>(centroidCount)
                                            : 0.22 * static_cast<double>(kNumBins);

        auto synthProfileFrame = [this, &gainTable, targetCentroidBin] (const std::vector<float>& frame, juce::Random& rng)
        {
            std::vector<float> localFft(static_cast<size_t>(2 * kFftSize), 0.0f);
            std::array<float, kNumBins> sourceMag {};
            std::array<float, kNumBins> sourcePhase {};
            std::array<float, kNumBins> sourceEnv {};

            const int copyCount = juce::jmin(static_cast<int>(frame.size()), kFftSize);
            std::copy(frame.begin(), frame.begin() + copyCount, localFft.begin());

            window.multiplyWithWindowingTable(localFft.data(), static_cast<size_t>(kFftSize));
            fft.performRealOnlyForwardTransform(localFft.data());

            double centroidNum = 0.0;
            double centroidDen = 0.0;
            for (int bin = 0; bin < kNumBins; ++bin)
            {
                const int reIdx = 2 * bin;
                const int imIdx = reIdx + 1;
                const float re = localFft[static_cast<size_t>(reIdx)];
                const float im = localFft[static_cast<size_t>(imIdx)];
                const float mag = std::sqrt((re * re) + (im * im)) + 1.0e-8f;
                sourceMag[static_cast<size_t>(bin)] = mag;
                sourcePhase[static_cast<size_t>(bin)] = std::atan2(im, re);
                centroidNum += static_cast<double>(bin) * static_cast<double>(mag);
                centroidDen += static_cast<double>(mag);
            }

            constexpr int envRadius = 12;
            for (int bin = 0; bin < kNumBins; ++bin)
            {
                const int start = juce::jmax(0, bin - envRadius);
                const int end = juce::jmin(kNumBins - 1, bin + envRadius);
                double sum = 0.0;
                for (int i = start; i <= end; ++i)
                    sum += sourceMag[static_cast<size_t>(i)];

                sourceEnv[static_cast<size_t>(bin)] = juce::jmax(1.0e-5f, static_cast<float>(sum / static_cast<double>(end - start + 1)));
            }

            const float sourceCentroid = centroidDen > 1.0e-8
                                           ? static_cast<float>(centroidNum / centroidDen)
                                           : static_cast<float>(targetCentroidBin);
            const float centroidRatio = static_cast<float>(targetCentroidBin) / juce::jmax(2.0f, sourceCentroid);
            float warp = juce::jlimit(0.78f, 1.30f, std::pow(centroidRatio, 1.08f));
            warp = juce::jlimit(0.78f, 1.30f, warp * (0.97f + (0.06f * rng.nextFloat())));

            const float targetNorm = static_cast<float>(targetCentroidBin) / static_cast<float>(kNumBins);
            const float tilt = juce::jlimit(0.75f, 1.35f, 0.9f + 1.2f * (targetNorm - 0.25f));

            std::fill(localFft.begin(), localFft.end(), 0.0f);
            for (int bin = 0; bin < kNumBins; ++bin)
            {
                const float srcBinFloat = juce::jlimit(0.0f,
                                                       static_cast<float>(kNumBins - 1),
                                                       static_cast<float>(bin) / warp);
                const int lo = juce::jlimit(0, kNumBins - 1, static_cast<int>(std::floor(srcBinFloat)));
                const int hi = juce::jmin(kNumBins - 1, lo + 1);
                const float frac = srcBinFloat - static_cast<float>(lo);

                const float warpedEnv = juce::jmap(frac,
                                                   sourceEnv[static_cast<size_t>(lo)],
                                                   sourceEnv[static_cast<size_t>(hi)]);
                const float sourceEnvAtBin = sourceEnv[static_cast<size_t>(bin)];
                const float residual = std::pow(sourceMag[static_cast<size_t>(bin)] / juce::jmax(1.0e-5f, sourceEnvAtBin), 0.72f);
                const float binNorm = static_cast<float>(bin) / static_cast<float>(kNumBins - 1);
                const float tiltGain = juce::jlimit(0.5f, 1.6f, 1.0f + ((tilt - 1.0f) * binNorm));
                const float g = gainTable[static_cast<size_t>(bin)];
                const float gStrong = std::pow(juce::jlimit(0.2f, 4.0f, g), 1.10f);
                const float targetMag = warpedEnv * residual * gStrong * tiltGain;
                const float phase = sourcePhase[static_cast<size_t>(bin)];

                const int reIdx = 2 * bin;
                const int imIdx = reIdx + 1;
                localFft[static_cast<size_t>(reIdx)] = targetMag * std::cos(phase);
                if (imIdx < static_cast<int>(localFft.size()))
                    localFft[static_cast<size_t>(imIdx)] = targetMag * std::sin(phase);
            }

            fft.performRealOnlyInverseTransform(localFft.data());

            std::vector<float> out(static_cast<size_t>(kFftSize), 0.0f);
            for (int i = 0; i < kFftSize; ++i)
            {
                const float y = localFft[static_cast<size_t>(i)] / static_cast<float>(kFftSize);
                out[static_cast<size_t>(i)] = std::tanh(y * 1.02f);
            }
            return out;
        };

        std::array<std::array<float, kPostNetInputSize>, kPostNetHiddenSize> postW1 {};
        std::array<float, kPostNetHiddenSize> postB1 {};
        std::array<float, kPostNetHiddenSize> postW2 {};
        float postB2 = 0.0f;
        float postTrainLoss = 0.0f;
        int postTrainSamples = 0;
        double postTrainMs = 0.0;

        if (! trainingFrames.empty())
        {
            const double trainStartMs = juce::Time::getMillisecondCounterHiRes();
            juce::Random rng(0x6ca72f31);

            std::vector<std::array<float, kPostNetInputSize>> trainX;
            std::vector<float> trainY;
            trainX.reserve(static_cast<size_t>(kPostNetMaxSamples));
            trainY.reserve(static_cast<size_t>(kPostNetMaxSamples));

            for (const auto& frame : trainingFrames)
            {
                auto degraded = synthProfileFrame(frame, rng);
                float prevIn = degraded.empty() ? 0.0f : degraded[0];

                for (int i = 1; i < kFftSize; i += 2)
                {
                    const float inSample = degraded[static_cast<size_t>(i)];
                    const float outSample = frame[static_cast<size_t>(i)];

                    std::array<float, kPostNetInputSize> features
                    {
                        inSample,
                        inSample - prevIn,
                        std::abs(inSample),
                        prevIn
                    };

                    trainX.push_back(features);
                    trainY.push_back(juce::jlimit(-1.0f, 1.0f, outSample - inSample));
                    prevIn = inSample;

                    if (static_cast<int>(trainX.size()) >= kPostNetMaxSamples)
                        break;
                }

                if (static_cast<int>(trainX.size()) >= kPostNetMaxSamples)
                    break;
            }

            if (! trainX.empty())
            {
                for (int h = 0; h < kPostNetHiddenSize; ++h)
                {
                    for (int i = 0; i < kPostNetInputSize; ++i)
                        postW1[static_cast<size_t>(h)][static_cast<size_t>(i)] = rng.nextFloat() * 0.16f - 0.08f;

                    postB1[static_cast<size_t>(h)] = 0.0f;
                    postW2[static_cast<size_t>(h)] = rng.nextFloat() * 0.16f - 0.08f;
                }

                postB2 = 0.0f;

                for (int epoch = 0; epoch < kPostNetEpochs; ++epoch)
                {
                    std::array<std::array<float, kPostNetInputSize>, kPostNetHiddenSize> gradW1 {};
                    std::array<float, kPostNetHiddenSize> gradB1 {};
                    std::array<float, kPostNetHiddenSize> gradW2 {};
                    float gradB2 = 0.0f;
                    double loss = 0.0;

                    for (size_t n = 0; n < trainX.size(); ++n)
                    {
                        const auto& x = trainX[n];
                        const float target = trainY[n];

                        std::array<float, kPostNetHiddenSize> hidden {};
                        for (int h = 0; h < kPostNetHiddenSize; ++h)
                        {
                            float acc = postB1[static_cast<size_t>(h)];
                            for (int i = 0; i < kPostNetInputSize; ++i)
                                acc += postW1[static_cast<size_t>(h)][static_cast<size_t>(i)] * x[static_cast<size_t>(i)];
                            hidden[static_cast<size_t>(h)] = std::tanh(acc);
                        }

                        float outAcc = postB2;
                        for (int h = 0; h < kPostNetHiddenSize; ++h)
                            outAcc += postW2[static_cast<size_t>(h)] * hidden[static_cast<size_t>(h)];

                        const float pred = std::tanh(outAcc);
                        const float err = pred - target;
                        loss += static_cast<double>(err * err);

                        const float dOut = 2.0f * err * (1.0f - (pred * pred));
                        gradB2 += dOut;

                        for (int h = 0; h < kPostNetHiddenSize; ++h)
                        {
                            const float hVal = hidden[static_cast<size_t>(h)];
                            gradW2[static_cast<size_t>(h)] += dOut * hVal;

                            const float dHidden = dOut * postW2[static_cast<size_t>(h)] * (1.0f - (hVal * hVal));
                            gradB1[static_cast<size_t>(h)] += dHidden;
                            for (int i = 0; i < kPostNetInputSize; ++i)
                                gradW1[static_cast<size_t>(h)][static_cast<size_t>(i)] += dHidden * x[static_cast<size_t>(i)];
                        }
                    }

                    const float invN = 1.0f / static_cast<float>(trainX.size());
                    const float lr = kPostNetLearningRate * std::pow(0.92f, static_cast<float>(epoch));
                    for (int h = 0; h < kPostNetHiddenSize; ++h)
                    {
                        for (int i = 0; i < kPostNetInputSize; ++i)
                            postW1[static_cast<size_t>(h)][static_cast<size_t>(i)] -= lr * gradW1[static_cast<size_t>(h)][static_cast<size_t>(i)] * invN;
                        postB1[static_cast<size_t>(h)] -= lr * gradB1[static_cast<size_t>(h)] * invN;
                        postW2[static_cast<size_t>(h)] -= lr * gradW2[static_cast<size_t>(h)] * invN;
                    }
                    postB2 -= lr * gradB2 * invN;

                    postTrainLoss = static_cast<float>(loss * invN);
                }

                postTrainSamples = static_cast<int>(trainX.size());
                postTrainMs = juce::Time::getMillisecondCounterHiRes() - trainStartMs;
            }
        }

        if (postTrainSamples < 2000)
        {
            outMessage = "Model build failed: insufficient neural training samples (" + juce::String(postTrainSamples)
                       + "). Add more clean source audio and try again.";
            return false;
        }

        juce::DynamicObject::Ptr obj = new juce::DynamicObject();
        obj->setProperty("format", "voicer_profile_v4");
        obj->setProperty("schemaVersion", 4);
        obj->setProperty("name", modelName);
        obj->setProperty("fftSize", kFftSize);
        obj->setProperty("hopSize", kHopSize);
        obj->setProperty("datasetRmsIn", datasetRms);
        obj->setProperty("datasetRmsOut", datasetRms);
        obj->setProperty("datasetSeconds", datasetSeconds);
        obj->setProperty("sourceFileCount", audioFiles.size());
        obj->setProperty("createdUtc", juce::Time::getCurrentTime().toISO8601(true));
        obj->setProperty("targetCentroidBin", targetCentroidBin);
        obj->setProperty("gains", juce::var(gains));

        if (postTrainSamples > 0)
        {
            juce::DynamicObject::Ptr postObj = new juce::DynamicObject();
            postObj->setProperty("enabled", true);
            postObj->setProperty("inputSize", kPostNetInputSize);
            postObj->setProperty("hiddenSize", kPostNetHiddenSize);
            postObj->setProperty("trainSamples", postTrainSamples);
            postObj->setProperty("trainLoss", postTrainLoss);

            juce::Array<juce::var> w1Rows;
            w1Rows.ensureStorageAllocated(kPostNetHiddenSize);
            for (int h = 0; h < kPostNetHiddenSize; ++h)
            {
                juce::Array<juce::var> row;
                row.ensureStorageAllocated(kPostNetInputSize);
                for (int i = 0; i < kPostNetInputSize; ++i)
                    row.add(postW1[static_cast<size_t>(h)][static_cast<size_t>(i)]);
                w1Rows.add(juce::var(row));
            }

            juce::Array<juce::var> b1Arr;
            juce::Array<juce::var> w2Arr;
            b1Arr.ensureStorageAllocated(kPostNetHiddenSize);
            w2Arr.ensureStorageAllocated(kPostNetHiddenSize);
            for (int h = 0; h < kPostNetHiddenSize; ++h)
            {
                b1Arr.add(postB1[static_cast<size_t>(h)]);
                w2Arr.add(postW2[static_cast<size_t>(h)]);
            }

            postObj->setProperty("w1", juce::var(w1Rows));
            postObj->setProperty("b1", juce::var(b1Arr));
            postObj->setProperty("w2", juce::var(w2Arr));
            postObj->setProperty("b2", postB2);

            obj->setProperty("postnet", juce::var(postObj));
        }

        const auto modelsDir = getModelsDirectory();
        const auto modelPath = modelsDir.getChildFile(modelName + ".voicer.json");

        const auto jsonText = juce::JSON::toString(juce::var(obj), true);
        if (! modelPath.replaceWithText(jsonText))
        {
            outMessage = "Failed to write model file: " + modelPath.getFullPathName();
            return false;
        }

        outMessage = "Model created:\n" + modelPath.getFullPathName()
                   + "\n\nFiles used: " + juce::String(audioFiles.size())
                   + "\nFrames analyzed: " + juce::String(frameCount)
                   + "\nDataset duration: " + juce::String(datasetSeconds, 1) + " s"
                   + "\nTarget centroid bin: " + juce::String(targetCentroidBin, 1)
                   + "\nSchema: voicer_profile_v4";

        if (postTrainSamples > 0)
        {
            outMessage += "\nPostNet samples: " + juce::String(postTrainSamples)
                       + "\nPostNet loss: " + juce::String(postTrainLoss, 5)
                       + "\nPostNet train time: " + juce::String(postTrainMs / 1000.0, 2) + " s";
        }
        else
        {
            outMessage += "\nPostNet training skipped (insufficient usable frames).";
        }

        if (datasetSeconds < 20.0)
            outMessage += "\n\nWarning: very short dataset (<20s) gives weaker voice identity.";

        return true;
    }

    juce::File pickNewestFile(const juce::Array<juce::File>& files) const
    {
        juce::File newest;
        juce::Time newestTime;
        bool found = false;

        for (const auto& file : files)
        {
            if (! file.existsAsFile())
                continue;

            const auto modified = file.getLastModificationTime();
            if (! found || modified > newestTime)
            {
                newest = file;
                newestTime = modified;
                found = true;
            }
        }

        return newest;
    }

    juce::File findLatestModelCheckpoint(const juce::File& expDir, const juce::String& modelName) const
    {
        auto bestEpoch = expDir.findChildFiles(juce::File::findFiles, false, modelName + "_*best_epoch.pth");
        auto checkpoint = pickNewestFile(bestEpoch);
        if (checkpoint.existsAsFile())
            return checkpoint;

        auto epochCheckpoints = expDir.findChildFiles(juce::File::findFiles, false, modelName + "_*e_*s*.pth");
        checkpoint = pickNewestFile(epochCheckpoints);
        if (checkpoint.existsAsFile())
            return checkpoint;

        auto anyPth = expDir.findChildFiles(juce::File::findFiles, false, "*.pth");
        juce::Array<juce::File> filtered;
        filtered.ensureStorageAllocated(anyPth.size());
        for (const auto& file : anyPth)
        {
            const auto name = file.getFileName();
            if (! name.startsWith("G_") && ! name.startsWith("D_"))
                filtered.add(file);
        }

        return pickNewestFile(filtered);
    }

    juce::File findLatestModelIndex(const juce::File& expDir, const juce::String& modelName) const
    {
        const auto direct = expDir.getChildFile(modelName + ".index");
        if (direct.existsAsFile())
            return direct;

        auto indices = expDir.findChildFiles(juce::File::findFiles, false, "*.index");
        return pickNewestFile(indices);
    }

    bool runRvcIndexCommand(const juce::File& rvcRoot,
                            const juce::String& pythonExe,
                            const juce::String& modelName,
                            const juce::String& indexAlgorithm,
                            juce::String& outLogs) const
    {
        if (! rvcRoot.isDirectory())
        {
            outLogs = "Missing rvc root directory: " + rvcRoot.getFullPathName();
            return false;
        }

        const auto rvcCli = rvcRoot.getChildFile("rvc_cli.py");
        if (! rvcCli.existsAsFile())
        {
            outLogs = "Missing rvc_cli.py: " + rvcCli.getFullPathName();
            return false;
        }

        auto shellDoubleQuote = [] (const juce::String& value) -> juce::String
        {
            auto quoted = value;
            quoted = quoted.replace("\\", "\\\\");
            quoted = quoted.replace("\"", "\\\"");
            return "\"" + quoted + "\"";
        };

        const auto script = "cd " + shellDoubleQuote(rvcRoot.getFullPathName())
                          + " && "
                          + shellDoubleQuote(pythonExe)
                          + " "
                          + shellDoubleQuote(rvcCli.getFullPathName())
                          + " index --model_name "
                          + shellDoubleQuote(modelName)
                          + " --index_algorithm "
                          + shellDoubleQuote(indexAlgorithm);

        juce::ChildProcess process;
        juce::StringArray args;
        args.add("/bin/bash");
        args.add("-lc");
        args.add(script);

        if (! process.start(args))
        {
            outLogs = "Failed to start index command.\nscript: " + script;
            return false;
        }

        constexpr int kMaxIndexMs = 30 * 60 * 1000;
        const bool finished = process.waitForProcessToFinish(kMaxIndexMs);
        if (! finished)
        {
            process.kill();
            outLogs = process.readAllProcessOutput();
            outLogs += "\n[voicer] index generation timed out.";
            return false;
        }

        outLogs = process.readAllProcessOutput();
        return process.getExitCode() == 0;
    }

    bool writeRecoveredProfileMetadata(const juce::File& metadataPath,
                                       const juce::String& modelName,
                                       const juce::File& datasetFolder,
                                       int profileEpochs) const
    {
        juce::DynamicObject::Ptr obj = new juce::DynamicObject();
        obj->setProperty("format", "voicer_rvc_profile_v1");
        obj->setProperty("model_name", modelName);
        obj->setProperty("created_utc", juce::Time::getCurrentTime().toISO8601(true));
        obj->setProperty("dataset_path", datasetFolder.getFullPathName());
        obj->setProperty("sample_rate", 40000);
        obj->setProperty("f0_method", "rmvpe");
        obj->setProperty("index_algorithm", "Auto");
        obj->setProperty("mode", "quick_train_profile_timeout_recovery");
        obj->setProperty("profile_epochs", profileEpochs);

        return metadataPath.replaceWithText(juce::JSON::toString(juce::var(obj), true));
    }

    bool recoverTimedOutRvcProfile(const juce::File& datasetFolder,
                                   const juce::File& modelsDir,
                                   const juce::File& rvcRoot,
                                   const juce::String& pythonExe,
                                   const juce::String& modelName,
                                   int profileEpochs,
                                   juce::String& outDetails) const
    {
        const auto expDir = rvcRoot.getChildFile("logs").getChildFile(modelName);
        if (! expDir.isDirectory())
        {
            outDetails = "Missing training folder: " + expDir.getFullPathName();
            return false;
        }

        const auto pthSrc = findLatestModelCheckpoint(expDir, modelName);
        if (! pthSrc.existsAsFile())
        {
            outDetails = "No recoverable checkpoint found in:\n" + expDir.getFullPathName();
            return false;
        }

        auto indexSrc = findLatestModelIndex(expDir, modelName);
        if (! indexSrc.existsAsFile())
        {
            juce::String indexLogs;
            const bool autoOk = runRvcIndexCommand(rvcRoot, pythonExe, modelName, "Auto", indexLogs);
            indexSrc = findLatestModelIndex(expDir, modelName);

            if ((! autoOk || ! indexSrc.existsAsFile())
                && ! runRvcIndexCommand(rvcRoot, pythonExe, modelName, "KMeans", indexLogs))
            {
                outDetails = "Index generation failed.\n" + tailText(indexLogs, 1400);
                return false;
            }

            indexSrc = findLatestModelIndex(expDir, modelName);
            if (! indexSrc.existsAsFile())
            {
                outDetails = "Index generation finished but no .index file was found.";
                return false;
            }
        }

        const auto pthDst = modelsDir.getChildFile(modelName + ".pth");
        const auto indexDst = modelsDir.getChildFile(modelName + ".index");
        const auto metadataPath = modelsDir.getChildFile(modelName + ".rvc_profile.json");

        if (pthDst.existsAsFile() && ! pthDst.deleteFile())
        {
            outDetails = "Failed to replace existing file:\n" + pthDst.getFullPathName();
            return false;
        }

        if (indexDst.existsAsFile() && ! indexDst.deleteFile())
        {
            outDetails = "Failed to replace existing file:\n" + indexDst.getFullPathName();
            return false;
        }

        if (! pthSrc.copyFileTo(pthDst))
        {
            outDetails = "Failed to copy checkpoint to:\n" + pthDst.getFullPathName();
            return false;
        }

        if (! indexSrc.copyFileTo(indexDst))
        {
            outDetails = "Failed to copy index to:\n" + indexDst.getFullPathName();
            return false;
        }

        const bool wroteMetadata = writeRecoveredProfileMetadata(metadataPath, modelName, datasetFolder, profileEpochs);

        outDetails = pthDst.getFullPathName()
                   + "\n"
                   + indexDst.getFullPathName();

        if (wroteMetadata)
            outDetails += "\n" + metadataPath.getFullPathName();
        else
            outDetails += "\n(metadata write skipped)";

        outDetails += "\n\nRecovered checkpoint source:\n" + pthSrc.getFileName();
        return true;
    }

    bool trainRvcModelFromFolder(const juce::File& folder, const juce::String& modelName, juce::String& outMessage)
    {
        const auto modelsDir = getModelsDirectory();
        const auto projectRoot = modelsDir.getParentDirectory();
        const auto rvcRoot = projectRoot.getChildFile(".tmp").getChildFile("rvc-cli");
        const auto trainerScript = projectRoot.getChildFile("tools").getChildFile("rvc_train_bridge.py");
        const auto pythonExe = resolvePythonExecutable(projectRoot);

        if (! trainerScript.existsAsFile())
        {
            outMessage = "Missing trainer bridge script:\n" + trainerScript.getFullPathName();
            return false;
        }

        if (! rvcRoot.isDirectory())
        {
            outMessage = "RVC training repo not found:\n" + rvcRoot.getFullPathName()
                       + "\n\nClone or place rvc-cli there, then retry.";
            return false;
        }

        if (pythonExe.isEmpty())
        {
            outMessage = "Python runtime not available.\nSet VOICER_PYTHON or run:\n"
                       + projectRoot.getChildFile("tools").getChildFile("ensure_python_runtime.sh").getFullPathName();
            return false;
        }

        juce::StringArray command;
        command.add(pythonExe);
        command.add(trainerScript.getFullPathName());
        command.add("--dataset_path");
        command.add(folder.getFullPathName());
        command.add("--model_name");
        command.add(modelName);
        command.add("--models_dir");
        command.add(modelsDir.getFullPathName());
        command.add("--rvc_root");
        command.add(rvcRoot.getFullPathName());

        const auto logFile = modelsDir.getChildFile(modelName + ".rvc_train.log");
        if (logFile.existsAsFile())
            logFile.deleteFile();
        command.add("--log_file");
        command.add(logFile.getFullPathName());

        juce::ChildProcess process;
        if (! process.start(command))
        {
            outMessage = "Failed to start RVC training process.";
            return false;
        }

        constexpr int kMaxTrainingMs = 24 * 60 * 60 * 1000;
        const bool finished = process.waitForProcessToFinish(kMaxTrainingMs);
        const auto logs = logFile.existsAsFile() ? logFile.loadFileAsString()
                                                 : process.readAllProcessOutput();
        if (! finished)
        {
            process.kill();
            outMessage = "RVC training timed out (24h).";
            return false;
        }

        if (process.getExitCode() != 0)
        {
            outMessage = "RVC training failed.\n\n"
                       + tailText(logs, 2200);
            return false;
        }

        const auto pthPath = modelsDir.getChildFile(modelName + ".pth");
        const auto indexPath = modelsDir.getChildFile(modelName + ".index");

        if (! pthPath.existsAsFile() || ! indexPath.existsAsFile())
        {
            outMessage = "Training finished but output files are missing.\nExpected:\n"
                       + pthPath.getFullPathName() + "\n"
                       + indexPath.getFullPathName() + "\n\n"
                       + tailText(logs, 2200);
            return false;
        }

        outMessage = "RVC model trained:\n"
                   + pthPath.getFullPathName()
                   + "\n"
                   + indexPath.getFullPathName()
                   + "\n\nLoad the .pth in Voicer RVC plugin."
                   + "\n\nLog tail:\n"
                   + tailText(logs, 1400);
        return true;
    }

    bool buildRvcProfileFromFolder(const juce::File& folder, const juce::String& modelName, juce::String& outMessage)
    {
        const auto modelsDir = getModelsDirectory();
        const auto projectRoot = modelsDir.getParentDirectory();
        const auto rvcRoot = projectRoot.getChildFile(".tmp").getChildFile("rvc-cli");
        const auto profileScript = projectRoot.getChildFile("tools").getChildFile("rvc_profile_bridge.py");
        const auto pythonExe = resolvePythonExecutable(projectRoot);
        const int profileEpochs = readPositiveEnvInt("VOICER_RVC_PROFILE_EPOCHS", 12, 1, 250);
        const int profileTimeoutHours = readPositiveEnvInt("VOICER_RVC_PROFILE_TIMEOUT_HOURS", 4, 1, 24);
        const int profileTimeoutMs = profileTimeoutHours * 60 * 60 * 1000;

        if (! profileScript.existsAsFile())
        {
            outMessage = "Missing profile bridge script:\n" + profileScript.getFullPathName();
            return false;
        }

        if (! rvcRoot.isDirectory())
        {
            outMessage = "RVC profile repo not found:\n" + rvcRoot.getFullPathName()
                       + "\n\nClone or place rvc-cli there, then retry.";
            return false;
        }

        if (pythonExe.isEmpty())
        {
            outMessage = "Python runtime not available.\nSet VOICER_PYTHON or run:\n"
                       + projectRoot.getChildFile("tools").getChildFile("ensure_python_runtime.sh").getFullPathName();
            return false;
        }

        juce::StringArray command;
        command.add(pythonExe);
        command.add(profileScript.getFullPathName());
        command.add("--dataset_path");
        command.add(folder.getFullPathName());
        command.add("--model_name");
        command.add(modelName);
        command.add("--models_dir");
        command.add(modelsDir.getFullPathName());
        command.add("--rvc_root");
        command.add(rvcRoot.getFullPathName());
        command.add("--epochs");
        command.add(juce::String(profileEpochs));

        const auto logFile = modelsDir.getChildFile(modelName + ".rvc_profile.log");
        if (logFile.existsAsFile())
            logFile.deleteFile();
        command.add("--log_file");
        command.add(logFile.getFullPathName());

        juce::ChildProcess process;
        if (! process.start(command))
        {
            outMessage = "Failed to start RVC profile process.";
            return false;
        }

        {
            std::scoped_lock<std::mutex> lock(trainingProcessMutex);
            activeTrainingProcess = &process;
        }

        bool finished = false;
        bool timedOut = false;
        const double launchMs = juce::Time::getMillisecondCounterHiRes();
        while (! finished)
        {
            if (cancelRequested.load())
            {
                process.kill();
                process.waitForProcessToFinish(5000);
                {
                    std::scoped_lock<std::mutex> lock(trainingProcessMutex);
                    if (activeTrainingProcess == &process)
                        activeTrainingProcess = nullptr;
                }
                trainingCancelled.store(true);
                outMessage = "RVC profile training canceled by user.";
                return false;
            }

            finished = process.waitForProcessToFinish(500);
            if (finished)
                break;

            const double elapsedMs = juce::Time::getMillisecondCounterHiRes() - launchMs;
            if (elapsedMs >= static_cast<double>(profileTimeoutMs))
            {
                timedOut = true;
                break;
            }
        }

        {
            std::scoped_lock<std::mutex> lock(trainingProcessMutex);
            if (activeTrainingProcess == &process)
                activeTrainingProcess = nullptr;
        }

        const auto logs = logFile.existsAsFile() ? logFile.loadFileAsString()
                                                 : process.readAllProcessOutput();
        if (timedOut)
        {
            process.kill();

            juce::String recovered;
            if (recoverTimedOutRvcProfile(folder, modelsDir, rvcRoot, pythonExe, modelName, profileEpochs, recovered))
            {
                outMessage = "RVC profile build timed out ("
                           + juce::String(profileTimeoutHours)
                           + "h), but latest checkpoint was recovered:\n"
                           + recovered
                           + "\n\nLoad the .pth in Voicer RVC plugin."
                           + "\n\nLog tail:\n"
                           + tailText(logs, 1400);
                return true;
            }

            outMessage = "RVC profile build timed out ("
                       + juce::String(profileTimeoutHours)
                       + "h).\n\nRecovery failed:\n"
                       + recovered
                       + "\n\nLog tail:\n"
                       + tailText(logs, 2200);
            return false;
        }

        if (process.getExitCode() != 0)
        {
            outMessage = "RVC profile build failed.\n\n"
                       + tailText(logs, 2200);
            return false;
        }

        const auto pthPath = modelsDir.getChildFile(modelName + ".pth");
        const auto indexPath = modelsDir.getChildFile(modelName + ".index");
        const auto metadataPath = modelsDir.getChildFile(modelName + ".rvc_profile.json");

        if (! pthPath.existsAsFile() || ! indexPath.existsAsFile())
        {
            outMessage = "Profile build finished but output files are missing.\nExpected:\n"
                       + pthPath.getFullPathName() + "\n"
                       + indexPath.getFullPathName() + "\n\n"
                       + tailText(logs, 2200);
            return false;
        }

        outMessage = "RVC profile created:\n"
                   + pthPath.getFullPathName()
                   + "\n"
                   + indexPath.getFullPathName()
                   + "\n"
                   + metadataPath.getFullPathName()
                   + "\n\nLoad the .pth in Voicer RVC plugin."
                   + "\n\nThis path uses short training and should be much faster than full training."
                   + "\n\nLog tail:\n"
                   + tailText(logs, 1400);
        return true;
    }

    void buttonClicked(juce::Button* button) override
    {
        if (button == &sourceButton)
        {
            sourceChooser = std::make_unique<juce::FileChooser>("Select source audio folder", sourceFolder, "*");
            const auto flags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories;
            sourceChooser->launchAsync(flags,
                                       [this] (const juce::FileChooser& chooser)
                                       {
                                           auto result = chooser.getResult();
                                           if (result.isDirectory())
                                           {
                                               sourceFolder = result;
                                               sourceLabel.setText("Source Folder: " + sourceFolder.getFullPathName(), juce::dontSendNotification);
                                           }
                                       });
            return;
        }

        if (button == &buildRvcProfileButton)
        {
            if (! sourceFolder.isDirectory())
            {
                status.setText("Choose a valid source folder first.", false);
                return;
            }

            const auto rawName = modelNameEditor.getText().trim();
            const auto modelName = sanitizeModelName(rawName);
            if (modelName.isEmpty())
            {
                status.setText("Enter a valid model name.", false);
                return;
            }

            status.setText("Training model... progress and ETA will appear below.", false);
            beginProfileTraining(sourceFolder, modelName);
            return;
        }

        if (button == &cancelTrainingButton)
        {
            requestCancelTraining();
            status.setText("Cancelling training...", false);
            return;
        }
    }

    VoicerLookAndFeel laf;

    juce::Label title;
    juce::Label subtitle;
    juce::Label sourceFolderHeading;
    juce::Label sourceLabel;
    juce::TextButton sourceButton { "Select Folder" };
    juce::Label modelNameLabel;
    juce::TextEditor modelNameEditor;
    juce::TextButton buildRvcProfileButton { "Train Model" };
    juce::TextButton cancelTrainingButton { "Cancel" };
    juce::Label trainingProgressLabel;
    double trainingProgressValue = 0.0;
    juce::ProgressBar trainingProgressBar;
    juce::TextEditor status;
    std::unique_ptr<juce::FileChooser> sourceChooser;
    std::thread trainingThread;
    std::atomic<bool> trainingRunning { false };
    std::atomic<bool> trainingFinished { false };
    std::atomic<bool> trainingSucceeded { false };
    std::atomic<bool> trainingCancelled { false };
    std::atomic<bool> cancelRequested { false };
    std::mutex trainingResultMutex;
    juce::String trainingResultMessage;
    std::mutex trainingProcessMutex;
    juce::ChildProcess* activeTrainingProcess = nullptr;
    juce::File activeLogFile;
    int expectedEpochs = 12;
    double trainingStartMs = 0.0;
    bool hasSeenTrainingStage = false;
    juce::String lastProgressPhase;

    juce::File sourceFolder;

    juce::dsp::FFT fft;
    juce::dsp::WindowingFunction<float> window;
};

class ModelMakerWindow final : public juce::DocumentWindow
{
public:
    ModelMakerWindow()
        : juce::DocumentWindow("Voicer Model Maker",
                               juce::Colours::black,
                               juce::DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar(true);
        setResizable(true, true);
        setContentOwned(new ModelMakerComponent(), true);
        centreWithSize(getWidth(), getHeight());
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }
};

class ModelMakerApplication final : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return "Voicer Model Maker"; }
    const juce::String getApplicationVersion() override { return "1.0.0"; }

    void initialise(const juce::String&) override
    {
        mainWindow = std::make_unique<ModelMakerWindow>();
    }

    void shutdown() override
    {
        mainWindow.reset();
    }

private:
    std::unique_ptr<ModelMakerWindow> mainWindow;
};
}

START_JUCE_APPLICATION(ModelMakerApplication)
