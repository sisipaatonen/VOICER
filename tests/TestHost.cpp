// A tiny DAW for testing: it feeds the plugin audio with a moving playhead.
//
//   voicer-test-host quick                      against tests/make_fake_engine.sh
//   voicer-test-host session <speech.wav> <out> against the real engine and voice
//   voicer-test-host snapshots <dir>            pictures of the interface
#include <JuceHeader.h>
#include <iostream>
#include "../include/PluginEditor.h"
#include "../include/PluginProcessor.h"
#include "../include/VoicerPaths.h"

namespace
{
using Processor = VoicerRVCAudioProcessor;
using Stage = Processor::Stage;

int failures = 0;

void check(bool ok, const juce::String& what)
{
    std::cout << (ok ? "  ok    " : "  FAIL  ") << what << std::endl;
    failures += ok ? 0 : 1;
}

class Daw final : private juce::AudioPlayHead
{
public:
    explicit Daw(double sampleRate = 44100.0) : rate(sampleRate)
    {
        plugin = std::make_unique<Processor>();
        plugin->setPlayHead(this);
        plugin->setPlayConfigDetails(2, 2, rate, block);
        plugin->prepareToPlay(rate, block);
    }

    ~Daw() override { plugin->setPlayHead(nullptr); }

    void setRate(double newRate)
    {
        rate = newRate;
        plugin->setPlayConfigDetails(2, 2, rate, block);
        plugin->prepareToPlay(rate, block);
    }

    // Plays stereo audio from a timeline position and returns what comes out.
    juce::AudioBuffer<float> play(const juce::AudioBuffer<float>& audio, juce::int64 from)
    {
        auto result = audio;
        for (int done = 0; done < audio.getNumSamples(); done += block)
        {
            const auto count = juce::jmin(block, audio.getNumSamples() - done);
            float* channels[] = { result.getWritePointer(0, done), result.getWritePointer(1, done) };
            juce::AudioBuffer<float> part(channels, 2, count);
            playing = true;
            position = from + done;
            plugin->processBlock(part, midi);
        }
        return result;
    }

    void stop(int blocks = 4)
    {
        juce::AudioBuffer<float> silence(2, block);
        playing = false;
        for (int i = 0; i < blocks; ++i)
        {
            silence.clear();
            plugin->processBlock(silence, midi);
        }
    }

    bool waitWhile(Stage stage, int seconds)
    {
        for (int i = 0; i < seconds * 50 && plugin->getStage() == stage; ++i)
            juce::Thread::sleep(20);
        return plugin->getStage() != stage;
    }

    // Records one take and waits for its conversion.
    void record(const juce::AudioBuffer<float>& audio, juce::int64 from)
    {
        plugin->toggleRecording();
        play(audio, from);
        stop();
        waitWhile(Stage::converting, 20);
    }

    const Processor::TakeList takes() const { return *plugin->getTakes(); }

    std::unique_ptr<Processor> plugin;
    static constexpr int block = 512;

private:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setTimeInSamples(position);

        // 120 beats per minute in 4/4
        const auto beat = static_cast<double>(position) / rate * 2.0;
        info.setBpm(120.0);
        info.setTimeSignature(TimeSignature { 4, 4 });
        info.setPpqPosition(beat);
        info.setPpqPositionOfLastBarStart(std::floor(beat / 4.0) * 4.0);
        return info;
    }

    double rate;
    bool playing = false;
    juce::int64 position = 0;
    juce::MidiBuffer midi;
};

juce::AudioBuffer<float> tone(double seconds, float level = 0.3f, double rate = 44100.0)
{
    juce::AudioBuffer<float> audio(2, static_cast<int>(seconds * rate));
    for (int i = 0; i < audio.getNumSamples(); ++i)
    {
        const auto fade = 0.6f + 0.4f * static_cast<float>(std::sin(i / rate * 9.0));
        const auto value = level * fade * static_cast<float>(std::sin(i * juce::MathConstants<double>::twoPi * 220.0 / rate));
        audio.setSample(0, i, value);
        audio.setSample(1, i, value);
    }
    return audio;
}

float largestDifference(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b,
                        int from, int count, float sign = 1.0f)
{
    float largest = 0.0f;
    for (int channel = 0; channel < 2; ++channel)
        for (int i = from; i < from + count; ++i)
            largest = juce::jmax(largest, std::abs(a.getSample(channel, i) - sign * b.getSample(channel, i)));
    return largest;
}

bool isIdentical(const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int from, int count)
{
    return ! (largestDifference(a, b, from, count) > 0.0f);
}

// Silence, a tone, and silence again, like someone who sings one word.
juce::AudioBuffer<float> word(double before, double length, double after)
{
    const auto sound = tone(length);
    juce::AudioBuffer<float> audio(2, static_cast<int>((before + length + after) * 44100.0));
    audio.clear();
    for (int channel = 0; channel < 2; ++channel)
        audio.copyFrom(channel, static_cast<int>(before * 44100.0), sound, channel, 0, sound.getNumSamples());
    return audio;
}

void useVoice(Daw& daw, const juce::String& name)
{
    const auto voice = voicer::VoiceLibrary::find(name);
    check(voice.has_value() && daw.plugin->selectVoice(*voice), "selects voice " + name);
}

//==============================================================================
void quickTests()
{
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("voicer-test-" + juce::Uuid().toString());
    const juce::ScopeGuard cleanUp { [&root] { root.deleteRecursively(); } };
    const auto user = voicer::paths::userDir();
    const auto voices = voicer::paths::userVoicesDir();
    check(user.getFullPathName().contains("voicer-test"), "tests run in their own user folder");
    if (failures > 0)
        return;

    for (const auto* name : { "Anna", "Bella", "slow", "broken" })
        voices.getChildFile(juce::String(name) + ".pth").create();

    const auto audio = tone(3.0);
    constexpr juce::int64 start = 88200;
    constexpr int fade = 441;

    std::cout << "record, convert, play" << std::endl;
    juce::MemoryBlock project;
    {
        Daw daw;
        useVoice(daw, "Anna");
        check(isIdentical(daw.play(audio, 0), audio, 0, audio.getNumSamples()), "dry audio passes untouched");
        daw.stop();

        daw.plugin->toggleRecording();
        check(daw.plugin->getStage() == Stage::armed, "arms");
        daw.play(audio, start);
        check(daw.plugin->getStage() == Stage::recording, "records while the DAW plays");
        check(! daw.plugin->selectVoice(*voicer::VoiceLibrary::find("Bella")) && daw.plugin->getVoiceName() == "Anna",
              "the voice stays the same during a recording");
        daw.stop();
        check(daw.waitWhile(Stage::converting, 20), "finishes although the engine prints 1 MB");
        check(daw.plugin->getStage() == Stage::ready && daw.plugin->getError().isEmpty(), "ready: " + daw.plugin->getError());

        const auto lead = 11025;
        const auto longer = tone(4.0);
        const auto played = daw.play(longer, start - lead);
        check(isIdentical(played, longer, 0, lead), "original audio before the take");
        float worst = 0.0f;
        for (int i = fade; i < audio.getNumSamples() - fade; ++i)
            worst = juce::jmax(worst, std::abs(played.getSample(0, lead + i) + audio.getSample(0, i)));
        check(worst < 0.001f, "converted audio, sample accurate (" + juce::String(worst, 6) + ")");
        const auto end = lead + audio.getNumSamples();
        check(isIdentical(played, longer, end, longer.getNumSamples() - end), "original audio after the take");

        // A 220 Hz tone at this level moves less than 0.01 from one sample to the next.
        float step = 0.0f;
        for (int i = 1; i < played.getNumSamples(); ++i)
            step = juce::jmax(step, std::abs(played.getSample(0, i) - played.getSample(0, i - 1)));
        check(step < 0.02f, "no clicks where the take starts and ends (" + juce::String(step, 4) + ")");
        daw.stop();
        daw.plugin->getStateInformation(project);
    }

    std::cout << "reopen the project" << std::endl;
    {
        Daw daw;
        daw.plugin->setStateInformation(project.getData(), static_cast<int>(project.getSize()));
        check(daw.plugin->getVoiceName() == "Anna", "voice comes back");
        check(daw.plugin->getStage() == Stage::ready && ! daw.plugin->canUndo(), "take comes back");
        const auto middle = audio.getNumSamples() - 2 * fade;
        check(largestDifference(daw.play(audio, start), audio, fade, middle, -1.0f) < 0.001f, "and plays in place");

        daw.setRate(48000.0);
        const auto at48 = tone(3.0, 0.3f, 48000.0);
        check(largestDifference(daw.play(at48, 96000), at48, 4800, 4800 * 20, -1.0f) < 0.02f, "still in place at 48 kHz");
        daw.stop();

        useVoice(daw, "Bella");
        check(daw.plugin->isChangingVoice() && daw.waitWhile(Stage::converting, 20)
                  && daw.takes().front()->voiceStamp.startsWith("Bella"), "voice can change after reopening");
        check(largestDifference(daw.play(at48, 96000), at48, 4800, 4800 * 20, -1.0f) < 0.02f, "and the take stays in place");
        daw.stop();

        daw.plugin->removeTake(daw.takes().front()->cacheId);
        check(isIdentical(daw.play(at48, 96000), at48, 0, 48000) && daw.plugin->getStage() == Stage::idle, "remove brings back the original");
        daw.stop();
    }

    std::cout << "fix words in a vocal" << std::endl;
    {
        Daw daw;
        useVoice(daw, "Anna");
        const auto second = 44100;

        // Two words. Playback starts early for the second one and passes the first.
        daw.record(word(2.0, 0.6, 1.0), 10 * second);
        check(daw.takes().size() == 1 && std::abs(daw.takes()[0]->startSeconds() - 11.75) < 0.02
                  && std::abs(daw.takes()[0]->endSeconds() - 13.0) < 0.02, "silence around the word is cut");
        daw.record(word(6.0, 0.6, 1.0), 10 * second);
        check(daw.takes().size() == 2 && std::abs(daw.takes()[1]->startSeconds() - 15.75) < 0.02, "a fix leaves the earlier fix alone");

        // Sing the first word again, a little later than before.
        const auto first = daw.takes()[0]->cacheId;
        daw.record(word(2.1, 0.6, 1.0), 10 * second);
        const auto gone = [&daw, &first] { for (const auto& take : daw.takes()) if (take->cacheId == first) return false; return true; };
        check(daw.takes().size() == 2 && gone(), "a new attempt replaces the old one");
        daw.plugin->undo();
        check(daw.takes().size() == 2 && ! gone() && daw.plugin->isUndoRedo(), "undo brings the old attempt back");
        daw.plugin->undo();
        check(gone() && ! daw.plugin->isUndoRedo(), "redo brings the new attempt back");

        daw.record(tone(20.0), 8 * second);
        check(daw.takes().size() == 1, "one long take replaces both words");
        daw.record(word(2.0, 0.6, 1.0), 10 * second);
        check(daw.takes().size() == 2 && daw.takes()[0]->seconds() > 19.0, "a fix goes on top of a long take");

        const auto before = daw.takes();
        useVoice(daw, "slow");
        juce::Thread::sleep(300);
        check(daw.plugin->isChangingVoice() && daw.plugin->getVoiceName() == "slow", "a new voice converts every take");
        daw.plugin->toggleRecording();
        check(daw.waitWhile(Stage::converting, 3) && daw.plugin->getVoiceName() == "Anna" && daw.takes() == before, "cancel keeps the old voice and takes");
        useVoice(daw, "broken");
        daw.waitWhile(Stage::converting, 20);
        check(daw.plugin->getError().isNotEmpty() && daw.plugin->getVoiceName() == "Anna" && daw.takes() == before, "so does a voice that does not work");
        useVoice(daw, "Bella");
        daw.waitWhile(Stage::converting, 20);
        const auto after = daw.takes();
        check(after.size() == 2 && after[0]->voiceStamp.startsWith("Bella") && after[1]->voiceStamp.startsWith("Bella")
                  && after[0]->start == before[0]->start && after[1]->start == before[1]->start
                  && after[1]->audio.size() == before[1]->audio.size(), "both takes change voice and stay in place");
        float worst = 0.0f;
        for (size_t i = 0; i < after[1]->audio.size(); ++i)
            worst = juce::jmax(worst, std::abs(after[1]->audio[i] + after[1]->original->audio[i]));
        check(worst < 0.001f, "each take gets its own audio");
        daw.plugin->undo();
        check(daw.plugin->getVoiceName() == "Anna" && daw.takes() == before, "undo goes back to the old voice");

        check(Daw().plugin->getVoiceName() == "Bella", "a new instance starts with the voice used last");
    }

    std::cout << "project from another Mac" << std::endl;
    {
        voices.getChildFile("Anna.pth").moveFileTo(voices.getChildFile("Anna.gone"));
        Daw daw;
        daw.plugin->setStateInformation(project.getData(), static_cast<int>(project.getSize()));
        check(daw.plugin->getError().contains("Anna"), "names the missing voice");
        voices.getChildFile("Anna.gone").moveFileTo(voices.getChildFile("Anna.pth"));
    }

    std::cout << "hosts that behave differently" << std::endl;
    {
        Daw daw;
        useVoice(daw, "Anna");
        daw.plugin->toggleRecording();
        daw.play(audio, start);
        // No more calls at all: some hosts suspend plugins when playback stops.
        check(daw.waitWhile(Stage::recording, 5) && daw.waitWhile(Stage::converting, 20)
                  && daw.plugin->getStage() == Stage::ready, "host goes quiet after stop");

        daw.plugin->removeTake(daw.takes().front()->cacheId);
        daw.plugin->toggleRecording();
        daw.play(audio, start);
        daw.play(audio, start);     // a cycle region starts over
        daw.stop();
        daw.waitWhile(Stage::converting, 20);
        check(daw.takes().size() == 1 && std::abs(daw.takes().front()->seconds() - 3.0) < 0.05, "cycle ends the take");
    }

    std::cout << "problems" << std::endl;
    {
        Daw daw;
        useVoice(daw, "broken");
        daw.plugin->toggleRecording();
        daw.play(audio, start);
        daw.stop();
        daw.waitWhile(Stage::converting, 20);
        check(daw.plugin->getError() == "This .pth is not a finished RVC voice", "shows the engine's reason");
        check(daw.takes().empty() && daw.plugin->getPendingRecording() != nullptr, "keeps the recording for another try");
        check(daw.plugin->getDiagnostics().contains("not a finished RVC voice"), "log is in the report");

        useVoice(daw, "Anna");
        daw.plugin->convertPending();
        check(daw.waitWhile(Stage::converting, 20) && daw.takes().size() == 1 && daw.plugin->getPendingRecording() == nullptr,
              "and converts it with a voice that works");
        daw.plugin->removeTake(daw.takes().front()->cacheId);
        daw.plugin->toggleRecording();
        daw.play(tone(2.0, 0.0f), start);
        daw.stop();
        daw.waitWhile(Stage::converting, 20);
        check(daw.plugin->getError().contains("silent"), "explains a silent take");

        useVoice(daw, "slow");
        daw.plugin->toggleRecording();
        daw.play(audio, start);
        daw.stop();
        juce::Thread::sleep(500);
        daw.plugin->toggleRecording();
        check(daw.waitWhile(Stage::converting, 3), "cancel is quick");
    }
    {
        const auto before = juce::Time::getMillisecondCounter();
        {
            Daw daw;
            useVoice(daw, "slow");
            daw.plugin->toggleRecording();
            daw.play(audio, start);
            daw.stop();
            juce::Thread::sleep(500);
        }
        check(juce::Time::getMillisecondCounter() - before < 5000, "removing the plugin does not wait for a conversion");
    }
    {
        const auto file = root.getChildFile("Anna.pth");
        file.getParentDirectory().createDirectory();
        file.replaceWithText("a different voice");
        Daw daw;
        check(daw.plugin->importVoice(file) && daw.plugin->getVoiceName() == "Anna 2", "import never replaces another voice");
        const auto text = root.getChildFile("notes.txt");
        text.replaceWithText("hello");
        check(! daw.plugin->importVoice(text) && daw.plugin->getError().contains("notes.txt"), "import explains a wrong file");
        voices.getChildFile("Anna 2.pth").deleteFile();
    }
    {
        const auto engine = voicer::paths::engineDir();
        const auto hidden = engine.getSiblingFile("engine-hidden");
        engine.moveFileTo(hidden);
        Daw daw;
        useVoice(daw, "Anna");
        daw.plugin->toggleRecording();
        check(daw.plugin->getStage() == Stage::idle && daw.plugin->getError().contains("installer"), "missing engine is caught before recording");
        hidden.moveFileTo(engine);
    }
}

//==============================================================================
// Loudness over time, used to see whether the converted voice is in sync.
std::vector<double> envelope(const float* audio, int count, int hop)
{
    std::vector<double> result;
    for (int i = 0; i + hop <= count; i += hop)
    {
        double sum = 0.0;
        for (int k = 0; k < hop; ++k)
            sum += audio[i + k] * audio[i + k];
        result.push_back(std::sqrt(sum / hop));
    }
    return result;
}

double correlation(const std::vector<double>& a, const std::vector<double>& b, int lag)
{
    double ab = 0, aa = 0, bb = 0, ma = 0, mb = 0;
    const auto n = static_cast<int>(a.size());
    for (int i = 0; i < n; ++i) { ma += a[(size_t) i] / n; mb += b[(size_t) i] / n; }
    for (int i = 0; i < n; ++i)
    {
        const auto k = i + lag;
        if (k < 0 || k >= n)
            continue;
        const auto x = a[(size_t) i] - ma, y = b[(size_t) k] - mb;
        ab += x * y; aa += x * x; bb += y * y;
    }
    return ab / std::sqrt(aa * bb + 1.0e-12);
}

void realSession(const juce::File& speechFile, const juce::File& outFile)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(speechFile));
    if (reader == nullptr)
        return check(false, "reads " + speechFile.getFullPathName());

    juce::AudioBuffer<float> speech(2, static_cast<int>(reader->lengthInSamples));
    reader->read(&speech, 0, speech.getNumSamples(), 0, true, true);

    Daw daw(reader->sampleRate);
    std::cout << daw.plugin->getDiagnostics() << std::endl;
    check(daw.plugin->getVoiceName().isNotEmpty(), "a new instance already has a voice: " + daw.plugin->getVoiceName());

    daw.plugin->toggleRecording();
    daw.play(speech, 50000);
    daw.stop();
    const auto started = juce::Time::getMillisecondCounter();
    check(daw.waitWhile(Stage::converting, 600), "converts");
    std::cout << "  " << speech.getNumSamples() / reader->sampleRate << " s of audio took "
              << (juce::Time::getMillisecondCounter() - started) / 1000.0 << " s" << std::endl;
    check(daw.plugin->getStage() == Stage::ready && daw.plugin->getError().isEmpty(), "ready " + daw.plugin->getError());

    const auto played = daw.play(speech, 50000);
    check(largestDifference(played, speech, 0, speech.getNumSamples()) > 0.01f, "the voice changed");

    const auto hop = juce::roundToInt(reader->sampleRate / 100.0);
    const auto a = envelope(speech.getReadPointer(0), speech.getNumSamples(), hop);
    const auto b = envelope(played.getReadPointer(0), played.getNumSamples(), hop);
    int bestLag = 0;
    double best = -1.0;
    for (int lag = -30; lag <= 30; ++lag)
        if (const auto c = correlation(a, b, lag); c > best)
        {
            best = c;
            bestLag = lag;
        }
    std::cout << "  best match " << best << " at " << bestLag * 10 << " ms" << std::endl;
    check(best > 0.6 && std::abs(bestLag) <= 3, "the converted voice is in sync with the original");

    outFile.deleteFile();
    std::unique_ptr<juce::OutputStream> stream = outFile.createOutputStream();
    const auto writer = juce::WavAudioFormat().createWriterFor(
        stream, juce::AudioFormatWriterOptions {}.withSampleRate(reader->sampleRate).withNumChannels(2).withBitsPerSample(24));
    writer->writeFromAudioSampleBuffer(played, 0, played.getNumSamples());
}

//==============================================================================
void snapshots(const juce::File& folder)
{
    folder.createDirectory();
    const auto save = [&folder] (Daw& daw, VoicerRVCAudioProcessorEditor& editor, const juce::String& name)
    {
        for (int i = 0; i < 30; ++i)
            editor.refresh();
        const auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 2.0f);
        const auto file = folder.getChildFile(name + ".png");
        file.deleteFile();
        juce::FileOutputStream stream(file);
        juce::PNGImageFormat().writeImageToStream(image, stream);
        std::cout << "  " << file.getFullPathName() << std::endl;
        juce::ignoreUnused(daw);
    };

    // Something with the ups and downs of a sung line.
    const auto sing = [] (double seconds, double phase)
    {
        auto audio = tone(seconds);
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const auto t = i / 44100.0 + phase;
            audio.applyGain(i, 1, static_cast<float>(std::pow(std::abs(std::sin(t * 3.1) * std::sin(t * 1.3 + 0.4)), 1.4) * 2.2));
        }
        return audio;
    };
    const auto part = [] (const juce::AudioBuffer<float>& audio, double from, double seconds)
    {
        juce::AudioBuffer<float> result(2, static_cast<int>(seconds * 44100.0));
        for (int channel = 0; channel < 2; ++channel)
            result.copyFrom(channel, 0, audio, channel, static_cast<int>(from * 44100.0), result.getNumSamples());
        return result;
    };
    const auto choose = [] (Daw& daw, const juce::String& name)
    {
        if (const auto voice = voicer::VoiceLibrary::find(name))
            daw.plugin->selectVoice(*voice);
    };
    const auto at = [] (double seconds) { return static_cast<juce::int64>(seconds * 44100.0); };
    const auto song = sing(64.0, 0.0);

    // A fixed word here and there
    {
        Daw daw;
        choose(daw, "STIG");
        VoicerRVCAudioProcessorEditor editor(*daw.plugin);
        save(daw, editor, "1-ready");
        daw.play(song, 0);
        daw.stop();
        for (const auto place : { 9.0, 30.0, 47.5 })
            daw.record(part(song, place, 1.2), at(place));
        editor.refresh();
        daw.plugin->toggleRecording();
        daw.play(part(song, 26.0, 2.3), at(26.0));
        save(daw, editor, "2-recording");
        daw.stop();
        juce::Thread::sleep(200);
        save(daw, editor, "3-converting");
        daw.waitWhile(Stage::converting, 60);
        save(daw, editor, "4-converted");
        daw.play(part(song, 45.0, 3.2), at(45.0));
        save(daw, editor, "5-playing");
    }

    // A whole demo
    {
        Daw daw;
        choose(daw, "STIG");
        VoicerRVCAudioProcessorEditor editor(*daw.plugin);
        daw.record(part(song, 4.0, 50.0), at(4.0));
        daw.play(part(song, 4.0, 20.0), at(4.0));
        save(daw, editor, "6-demo");
        daw.stop();
    }
    {
        Daw daw;
        choose(daw, "broken");
        VoicerRVCAudioProcessorEditor editor(*daw.plugin);
        daw.record(sing(4.0, 0.0), 0);
        save(daw, editor, "7-problem");
    }
}
} // namespace

int main(int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI juceIsRunning;
    const juce::StringArray args(argv + 1, argc - 1);
    const auto file = [&args] (int i) { return juce::File::getCurrentWorkingDirectory().getChildFile(args[i]); };

    if (args[0] == "quick")
        quickTests();
    else if (args[0] == "session" && args.size() == 3)
        realSession(file(1), file(2));
    else if (args[0] == "snapshots" && args.size() == 2)
        snapshots(file(1));
    else
    {
        std::cerr << "usage: voicer-test-host quick | session <speech.wav> <out.wav> | snapshots <dir>" << std::endl;
        return 2;
    }

    std::cout << (failures == 0 ? "all passed" : juce::String(failures) + " failed") << std::endl;
    return failures == 0 ? 0 : 1;
}
