#include "ModelEngine.h"
#include "VoicerPaths.h"
#include <cmath>

namespace voicer
{
namespace
{
// Converts a whole take by running the bundled engine as a separate process.
class RvcPthEngine final : public ModelEngine
{
public:
    void setAuxModels(const juce::File& auxModel) override
    {
        indexFile = auxModel;
    }

    void setCancelFlag(const std::atomic<bool>* flag) override
    {
        cancelFlag = flag;
    }

    bool loadModel(const juce::File& file, double sr) override
    {
        modelFile = file;
        sampleRate = sr;
        lastError.clear();

        if (! modelFile.existsAsFile())
            lastError = "The voice file is gone: " + modelFile.getFileName();
        else if (! paths::isEngineInstalled())
            lastError = paths::engineMissingMessage();

        return lastError.isEmpty();
    }

    void reset(double sr, int) override
    {
        sampleRate = sr;
    }

    void setRuntimeOptions(const RuntimeOptions& newOptions) override
    {
        options = newOptions;
    }

    bool processFrame(const juce::AudioBuffer<float>& in, juce::AudioBuffer<float>& out) override
    {
        const juce::TemporaryFile inputWav(".wav");
        const juce::TemporaryFile outputWav(".wav");

        if (! writeWav(inputWav.getFile(), in))
            return fail("Could not write a temporary file. Is the disk full?");

        // Each run has its own log, because several tracks can convert at once.
        const auto logFile = paths::logsDir().getChildFile(
            "convert-" + juce::String::toHexString(juce::Random::getSystemRandom().nextInt64()) + ".log");
        const juce::ScopeGuard keepAsLatestLog { [&logFile]
        {
            logFile.moveFileTo(paths::logsDir().getChildFile("convert.log"));
        } };

        auto command = paths::engineCommand(logFile, "rvc_infer_bridge.py");
        command.addArray({ "--input_wav",  inputWav.getFile().getFullPathName(),
                           "--output_wav", outputWav.getFile().getFullPathName(),
                           "--pth_path",   modelFile.getFullPathName(),
                           "--pitch",      juce::String(options.pitchSemitones),
                           "--sid",        juce::String(juce::jmax(0, options.speakerId)) });

        if (indexFile.existsAsFile())
            command.addArray({ "--index_path", indexFile.getFullPathName() });

        const auto formant = juce::jlimit(-4.0f, 4.0f, options.formantShiftSemitones);
        if (std::abs(formant) >= 0.03f)
        {
            const auto quefrency = juce::jlimit(0.82f, 1.20f, std::pow(2.0f, formant / 12.0f));
            const auto timbre = juce::jlimit(0.85f, 1.18f, 1.0f + formant * 0.05f);
            command.addArray({ "--formant_shifting", "true",
                               "--formant_qfrency",  juce::String(quefrency, 3),
                               "--formant_timbre",   juce::String(timbre, 3) });
        }

        // run_engine.sh writes everything to the log, so no pipe can fill up.
        juce::ChildProcess process;
        if (! process.start(command, 0))
            return fail("Could not start the voice engine.");

        // Roughly ten times slower than the slowest supported Mac needs.
        const auto takeSeconds = in.getNumSamples() / juce::jmax(1.0, sampleRate);
        const auto deadline = juce::Time::getCurrentTime()
                            + juce::RelativeTime(600.0 + takeSeconds * 60.0);

        while (! process.waitForProcessToFinish(100))
        {
            if (cancelFlag != nullptr && cancelFlag->load())
            {
                process.kill();
                return fail("Cancelled.");
            }

            if (juce::Time::getCurrentTime() > deadline)
            {
                process.kill();
                return fail("The conversion took too long and was stopped.");
            }
        }

        if (process.getExitCode() != 0)
            return fail(reasonFromLog(logFile));

        if (! readWav(outputWav.getFile(), out))
            return fail("The voice engine returned no audio.");

        lastError.clear();
        return true;
    }

    int getAlgorithmicLatencySamples() const override { return 0; }
    juce::String getName() const override             { return "RVC"; }
    juce::String getLastError() const override        { return lastError; }
    juce::String getModelInfo() const override        { return modelFile.getFullPathName(); }

private:
    bool fail(const juce::String& reason)
    {
        lastError = reason;
        return false;
    }

    static juce::String reasonFromLog(const juce::File& logFile)
    {
        const juce::String marker("[voicer] error: ");
        const auto log = logFile.loadFileAsString();
        const auto position = log.lastIndexOf(marker);

        if (position >= 0)
            return log.substring(position + marker.length()).upToFirstOccurrenceOf("\n", false, false).trim();

        return "The voice engine stopped unexpectedly.";
    }

    bool writeWav(const juce::File& file, const juce::AudioBuffer<float>& audio) const
    {
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        if (stream == nullptr)
            return false;

        const auto writer = juce::WavAudioFormat().createWriterFor(
            stream,
            juce::AudioFormatWriterOptions {}.withSampleRate(sampleRate).withNumChannels(1).withBitsPerSample(24));
        if (writer == nullptr)
            return false;

        return writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    }

    static bool readWav(const juce::File& file, juce::AudioBuffer<float>& audio)
    {
        auto stream = file.createInputStream();
        if (stream == nullptr)
            return false;

        std::unique_ptr<juce::AudioFormatReader> reader(
            juce::WavAudioFormat().createReaderFor(stream.release(), true));
        if (reader == nullptr || reader->lengthInSamples <= 0)
            return false;

        const auto length = static_cast<int>(reader->lengthInSamples);
        audio.setSize(1, length);
        return reader->read(&audio, 0, length, 0, true, false);
    }

    juce::File modelFile;
    juce::File indexFile;
    double sampleRate = 44100.0;
    RuntimeOptions options;
    const std::atomic<bool>* cancelFlag = nullptr;
    juce::String lastError;
};
} // namespace

std::unique_ptr<ModelEngine> createRvcPthEngine()
{
    return std::make_unique<RvcPthEngine>();
}
} // namespace voicer
