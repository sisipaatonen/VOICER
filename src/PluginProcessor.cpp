#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "VoicerPaths.h"
#include <algorithm>
#include <cmath>

namespace
{
using Overview = VoicerRVCAudioProcessor::Overview;

constexpr double kMinTakeSeconds = 0.5;
constexpr float kSilencePeak = 0.0005f;
constexpr double kLevelsPerSecond = 16.0;
constexpr juce::uint32 kHostStalledMs = 800;
constexpr int kMaxCachedSamples = 400'000'000;

float peakOf(const float* data, int count)
{
    const auto range = juce::FloatVectorOperations::findMinAndMax(data, count);
    return juce::jmax(std::abs(range.getStart()), std::abs(range.getEnd()));
}

float rmsOf(const std::vector<float>& data)
{
    double sum = 0.0;
    for (const auto value : data)
        sum += static_cast<double>(value) * static_cast<double>(value);
    return data.empty() ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(data.size())));
}

Overview makeOverview(const std::vector<float>& audio)
{
    Overview overview {};
    const auto size = static_cast<juce::int64>(audio.size());
    for (juce::int64 i = 0; i < VoicerRVCAudioProcessor::kOverviewSize; ++i)
    {
        const auto begin = i * size / VoicerRVCAudioProcessor::kOverviewSize;
        const auto end = (i + 1) * size / VoicerRVCAudioProcessor::kOverviewSize;
        if (end > begin)
            overview[static_cast<size_t>(i)] = peakOf(audio.data() + begin, static_cast<int>(end - begin));
    }
    return overview;
}

std::vector<float> resample(const std::vector<float>& input, double fromRate, double toRate)
{
    const auto length = static_cast<size_t>(std::llround(static_cast<double>(input.size()) * toRate / fromRate));

    // The interpolator reads a little past the end, so give it some silence.
    auto padded = input;
    padded.resize(input.size() + 512, 0.0f);

    std::vector<float> output(length);
    juce::WindowedSincInterpolator interpolator;
    interpolator.process(fromRate / toRate, padded.data(), output.data(), static_cast<int>(length));

    // Undo the interpolator's delay so the take stays in time.
    const auto delay = static_cast<size_t>(std::llround(juce::WindowedSincInterpolator::getBaseLatency() * toRate / fromRate));
    if (delay < output.size())
    {
        std::move(output.begin() + static_cast<std::ptrdiff_t>(delay), output.end(), output.begin());
        std::fill(output.end() - static_cast<std::ptrdiff_t>(delay), output.end(), 0.0f);
    }
    return output;
}

juce::String cleanCacheId(const juce::String& id)
{
    return id.retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
}

// Render files: a sample count followed by 16-bit samples, little endian.
juce::MemoryBlock encodeRender(const std::vector<float>& audio)
{
    juce::MemoryOutputStream stream;
    stream.writeInt(static_cast<int>(audio.size()));
    for (const auto sample : audio)
        stream.writeShort(static_cast<short>(juce::roundToInt(juce::jlimit(-1.0f, 1.0f, sample) * 32767.0f)));
    return stream.getMemoryBlock();
}

std::vector<float> decodeRender(const juce::MemoryBlock& data)
{
    juce::MemoryInputStream stream(data, false);
    const auto count = stream.readInt();
    if (count <= 0 || count > kMaxCachedSamples || stream.getNumBytesRemaining() < static_cast<juce::int64>(count) * 2)
        return {};

    std::vector<float> audio(static_cast<size_t>(count));
    for (auto& sample : audio)
        sample = static_cast<float>(stream.readShort()) / 32767.0f;
    return audio;
}

juce::File renderFile(const juce::String& cacheId)
{
    return voicer::paths::rendersDir().getChildFile(cacheId + ".pcm16");
}

std::vector<float> loadRender(const juce::String& cacheId, const juce::String& base64)
{
    juce::MemoryBlock data;

    if (cacheId.isNotEmpty())
    {
        for (const auto& file : { renderFile(cacheId),
                                  voicer::paths::legacyDir().getChildFile(".render-cache/" + cacheId + ".pcm16") })
        {
            if (file.existsAsFile() && file.loadFileAsData(data))
                if (auto audio = decodeRender(data); ! audio.empty())
                    return audio;
        }
    }

    juce::MemoryOutputStream decoded(data, false);
    if (base64.isNotEmpty() && juce::Base64::convertFromBase64(decoded, base64))
    {
        decoded.flush();
        return decodeRender(data);
    }
    return {};
}

juce::String withoutHomePath(const juce::String& text)
{
    return text.replace(juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName(), "~");
}
} // namespace

VoicerRVCAudioProcessor::VoicerRVCAudioProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                      .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      Thread("VOICER conversion")
{
    addParameter(pitch = new juce::AudioParameterInt(
        { "pitch", 1 }, "Pitch", -24, 24, 0,
        juce::AudioParameterIntAttributes().withLabel("st").withAutomatable(false)));
    addParameter(formant = new juce::AudioParameterFloat(
        { "formant", 1 }, "Formant", { -4.0f, 4.0f, 0.1f }, 0.0f,
        juce::AudioParameterFloatAttributes().withLabel("st").withAutomatable(false)));

    // A fresh instance starts with the first voice, so it is ready to record.
    if (const auto voices = voicer::VoiceLibrary::list(); ! voices.empty())
        voice = voices.front();

    startThread();
}

VoicerRVCAudioProcessor::~VoicerRVCAudioProcessor()
{
    cancelRequested = true;
    stopThread(-1);
}

//==============================================================================
// Host

bool VoicerRVCAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();
    return input == layouts.getMainOutputChannelSet()
        && (input == juce::AudioChannelSet::mono() || input == juce::AudioChannelSet::stereo());
}

void VoicerRVCAudioProcessor::prepareToPlay(double sampleRate, int)
{
    currentSampleRate = sampleRate;
    setLatencySamples(0);
    setTakes(*getTakes());
}

void VoicerRVCAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    const juce::ScopedNoDenormals noDenormals;

    bool playing = false;
    bool hasPosition = false;
    juce::int64 position = 0;

    if (auto* transport = getPlayHead())
    {
        if (const auto info = transport->getPosition())
        {
            playing = info->getIsPlaying();
            if (const auto samples = info->getTimeInSamples())
            {
                hasPosition = true;
                position = *samples;
            }
        }
    }

    if (playing && ! hostPlaying.load())
        samplesSincePlay = 0;

    hostPlaying = playing;
    playPosition = position;
    lastBlockTime = juce::Time::getMillisecondCounter();

    processRecording(buffer, playing, hasPosition, position);

    if (playing)
    {
        playTakes(buffer, hasPosition, position);
        samplesSincePlay += buffer.getNumSamples();
    }
}

void VoicerRVCAudioProcessor::processRecording(const juce::AudioBuffer<float>& buffer,
                                               bool playing, bool hasPosition, juce::int64 position)
{
    const auto numSamples = buffer.getNumSamples();

    if (playing && stage.load() == Stage::armed)
    {
        const juce::SpinLock::ScopedTryLockType lock(recordingLock);
        auto expected = Stage::armed;
        if (lock.isLocked() && stage.compare_exchange_strong(expected, Stage::recording))
        {
            recordedSamples = 0;
            recordingSampleRate = currentSampleRate.load();
            recordingOnTimeline = hasPosition;
            recordingStart = position;
            expectedPosition = position;
            levelPeak = 0.0f;
            levelSamples = 0;
        }
    }

    if (stage.load() != Stage::recording)
        return;

    const juce::SpinLock::ScopedTryLockType lock(recordingLock);
    if (! lock.isLocked() || stage.load() != Stage::recording)
        return;

    // A take has to be continuous. It ends when the playhead jumps, for example
    // at the end of a cycle region, or it would land in the wrong place.
    const auto jumped = recordingOnTimeline && hasPosition
                     && std::abs(position - expectedPosition) > juce::jmax(2048, numSamples);
    const auto recorded = recordedSamples.load();
    const auto full = recorded + numSamples > recordingCapacity;

    if (! playing || jumped || full || stopRequested.load())
    {
        stage = Stage::converting;
        return;
    }

    auto* target = recordingBuffer.get() + recorded;
    const auto channels = buffer.getNumChannels();
    juce::FloatVectorOperations::clear(target, numSamples);
    for (int channel = 0; channel < channels; ++channel)
        juce::FloatVectorOperations::addWithMultiply(target, buffer.getReadPointer(channel),
                                                     1.0f / static_cast<float>(channels), numSamples);

    recordedSamples = recorded + numSamples;
    expectedPosition = position + numSamples;

    levelPeak = juce::jmax(levelPeak, peakOf(target, numSamples));
    levelSamples += numSamples;
    if (levelSamples >= recordingSampleRate / kLevelsPerSecond)
    {
        const auto index = liveLevelIndex.load();
        liveLevels[static_cast<size_t>(index)] = levelPeak;
        liveLevelIndex = (index + 1) % kOverviewSize;
        levelPeak = 0.0f;
        levelSamples = 0;
    }
}

void VoicerRVCAudioProcessor::playTakes(juce::AudioBuffer<float>& buffer, bool hasPosition, juce::int64 position)
{
    std::shared_ptr<const TakeList> list;
    {
        // The lock is only ever held for a pointer swap, so waiting is safe.
        const juce::SpinLock::ScopedLockType lock(takesLock);
        list = takes;
    }

    const auto numSamples = static_cast<juce::int64>(buffer.getNumSamples());
    juce::int64 untimedStart = 0;

    for (const auto& take : *list)
    {
        const auto length = static_cast<juce::int64>(take->audio.size());
        juce::int64 offset = 0;     // position of this block inside the take

        if (take->onTimeline)
        {
            if (! hasPosition)
                continue;
            offset = position - take->start;
        }
        else
        {
            // Without timeline positions, takes play one after another.
            offset = samplesSincePlay - untimedStart;
            untimedStart += length;
        }

        const auto from = juce::jmax(juce::int64 { 0 }, -offset);
        const auto to = juce::jmin(numSamples, length - offset);
        if (from >= to)
            continue;

        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            buffer.copyFrom(channel, static_cast<int>(from), take->audio.data() + offset + from, static_cast<int>(to - from));
    }
}

//==============================================================================
// Controls

bool VoicerRVCAudioProcessor::selectVoice(const voicer::Voice& newVoice)
{
    if (! newVoice.file.existsAsFile())
    {
        setError("The voice file is gone: " + newVoice.file.getFileName());
        return false;
    }

    const std::scoped_lock lock(infoMutex);
    voice = newVoice;
    error.clear();
    return true;
}

bool VoicerRVCAudioProcessor::importVoice(const juce::File& file)
{
    juce::String reason;
    if (const auto imported = voicer::VoiceLibrary::import(file, reason))
        return selectVoice(*imported);

    setError(reason);
    return false;
}

juce::String VoicerRVCAudioProcessor::getVoiceName() const
{
    const std::scoped_lock lock(infoMutex);
    return voice.name;
}

void VoicerRVCAudioProcessor::toggleRecording()
{
    switch (stage.load())
    {
        case Stage::armed:
        {
            auto expected = Stage::armed;
            stage.compare_exchange_strong(expected, getNumTakes() > 0 ? Stage::ready : Stage::idle);
            return;
        }

        case Stage::recording:
            stopRequested = true;
            return;

        case Stage::converting:
            cancelRequested = true;
            return;

        case Stage::idle:
        case Stage::ready:
            break;
    }

    voicer::Voice current;
    {
        const std::scoped_lock lock(infoMutex);
        current = voice;
    }

    // Find problems before the performance, not after it.
    if (current.name.isEmpty())
        return setError("Choose a voice first.");
    if (! current.file.existsAsFile())
        return setError("The voice file is gone: " + current.file.getFileName());
    if (current.kind == voicer::Voice::Kind::rvc && ! voicer::paths::isEngineInstalled())
        return setError(voicer::paths::engineMissingMessage());

    {
        const juce::SpinLock::ScopedLockType lock(recordingLock);
        const auto capacity = static_cast<int>(kMaxTakeSeconds * currentSampleRate.load());
        if (capacity > recordingCapacity)
        {
            // Reserved, not touched: the system only commits what is recorded.
            recordingBuffer.malloc(capacity);
            recordingCapacity = capacity;
        }
        recordedSamples = 0;
    }

    for (auto& level : liveLevels)
        level = 0.0f;
    liveLevelIndex = 0;
    stopRequested = false;
    cancelRequested = false;
    setError({});
    stage = Stage::armed;
}

bool VoicerRVCAudioProcessor::canConvertAgain() const
{
    const auto current = stage.load();
    const std::scoped_lock lock(infoMutex);
    return lastRecording != nullptr && (current == Stage::idle || current == Stage::ready);
}

void VoicerRVCAudioProcessor::convertAgain()
{
    if (! canConvertAgain())
        return;

    cancelRequested = false;
    setError({});
    convertingSince = juce::Time::getMillisecondCounter();
    convertAgainRequested = true;
    stage = Stage::converting;
}

void VoicerRVCAudioProcessor::clearTakes()
{
    const auto current = stage.load();
    if (current != Stage::idle && current != Stage::ready)
        return;

    setTakes({});
    {
        const std::scoped_lock lock(infoMutex);
        lastRecording.reset();
        error.clear();
    }
    stage = Stage::idle;
}

//==============================================================================
// Background work

void VoicerRVCAudioProcessor::run()
{
    while (! threadShouldExit())
    {
        // Some hosts stop calling the plugin the moment playback stops.
        if (stage.load() == Stage::recording
            && juce::Time::getMillisecondCounter() - lastBlockTime.load() > kHostStalledMs)
        {
            const juce::SpinLock::ScopedLockType lock(recordingLock);
            auto expected = Stage::recording;
            stage.compare_exchange_strong(expected, Stage::converting);
        }

        if (stage.load() == Stage::converting)
        {
            convertingSince = juce::Time::getMillisecondCounter();

            if (convertAgainRequested.exchange(false))
            {
                std::shared_ptr<const Clip> dry;
                {
                    const std::scoped_lock lock(infoMutex);
                    dry = lastRecording;
                }
                convert(dry, true);
            }
            else
            {
                finishRecording();
            }

            stage = getNumTakes() > 0 ? Stage::ready : Stage::idle;
        }

        {
            const std::scoped_lock lock(retiredMutex);
            std::erase_if(retiredTakes, [] (const auto& list) { return list.use_count() == 1; });
        }

        wait(40);
    }
}

void VoicerRVCAudioProcessor::finishRecording()
{
    auto clip = std::make_shared<Clip>();
    {
        const juce::SpinLock::ScopedLockType lock(recordingLock);
        clip->audio.assign(recordingBuffer.get(), recordingBuffer.get() + recordedSamples.load());
        clip->sampleRate = recordingSampleRate;
        clip->start = recordingStart;
        clip->onTimeline = recordingOnTimeline;
    }

    if (static_cast<double>(clip->audio.size()) < kMinTakeSeconds * clip->sampleRate)
        return setError("That take was too short. Record at least half a second.");
    if (peakOf(clip->audio.data(), static_cast<int>(clip->audio.size())) < kSilencePeak)
        return setError("That take was silent. Check that this track has audio.");

    clip->overview = makeOverview(clip->audio);
    {
        const std::scoped_lock lock(infoMutex);
        lastRecording = clip;
    }
    convert(clip, false);
}

void VoicerRVCAudioProcessor::convert(std::shared_ptr<const Clip> dry, bool replaceLast)
{
    if (dry == nullptr)
        return;

    voicer::Voice usedVoice;
    {
        const std::scoped_lock lock(infoMutex);
        usedVoice = voice;
    }

    std::unique_ptr<voicer::ModelEngine> engine;
    switch (usedVoice.kind)
    {
        case voicer::Voice::Kind::rvc:          engine = voicer::createRvcPthEngine(); break;
        case voicer::Voice::Kind::onnx:         engine = voicer::createRvcOnnxEngine(); break;
        case voicer::Voice::Kind::localProfile: engine = voicer::createLocalProfileEngine(); break;
    }

    engine->setAuxModels(voicer::VoiceLibrary::findCompanionFile(usedVoice));
    engine->setCancelFlag(&cancelRequested);

    voicer::ModelEngine::RuntimeOptions options;
    options.sampleRate = dry->sampleRate;
    options.pitchSemitones = pitch->get();
    options.formantShiftSemitones = formant->get();

    std::vector<float> output;
    auto converted = engine->loadModel(usedVoice.file, dry->sampleRate);
    if (converted)
    {
        engine->reset(dry->sampleRate, 4096);
        engine->setRuntimeOptions(options);

        if (usedVoice.kind == voicer::Voice::Kind::localProfile)
        {
            converted = renderWithProfile(*engine, dry->audio, output);
        }
        else
        {
            juce::AudioBuffer<float> in(1, static_cast<int>(dry->audio.size()));
            in.copyFrom(0, 0, dry->audio.data(), in.getNumSamples());
            juce::AudioBuffer<float> out;
            converted = engine->processFrame(in, out);
            if (converted)
                output.assign(out.getReadPointer(0), out.getReadPointer(0) + out.getNumSamples());
        }
    }

    if (cancelRequested.exchange(false))
        return;
    if (! converted)
        return setError(engine->getLastError());

    // Bring the result back to the loudness of the performance.
    output.resize(dry->audio.size(), 0.0f);
    const auto outputLevel = rmsOf(output);
    if (outputLevel < 1.0e-5f)
        return setError("The voice returned silence for this take.");

    const auto gain = juce::jlimit(0.5f, 48.0f, rmsOf(dry->audio) / outputLevel);
    for (auto& sample : output)
        sample = juce::jlimit(-1.0f, 1.0f, sample * gain);

    auto take = std::make_shared<Take>();
    take->overview = makeOverview(output);
    take->audio = std::move(output);
    take->sampleRate = dry->sampleRate;
    take->start = dry->start;
    take->onTimeline = dry->onTimeline;
    take->cacheId = cleanCacheId(juce::Uuid().toString());

    auto list = *getTakes();
    if (replaceLast && ! list.empty())
        list.back() = std::move(take);
    else
        list.push_back(std::move(take));
    setTakes(std::move(list));
}

bool VoicerRVCAudioProcessor::renderWithProfile(voicer::ModelEngine& engine,
                                                const std::vector<float>& in, std::vector<float>& out)
{
    constexpr int frameSize = 4096;
    constexpr int hopSize = 128;
    constexpr size_t hop = hopSize;

    std::vector<float> window(frameSize);
    juce::dsp::WindowingFunction<float>::fillWindowingTables(
        window.data(), frameSize, juce::dsp::WindowingFunction<float>::hann, false);

    std::vector<float> sum(in.size() + frameSize, 0.0f);
    std::vector<float> weight(in.size() + frameSize, 0.0f);
    juce::AudioBuffer<float> frameIn(1, frameSize);
    juce::AudioBuffer<float> frameOut(1, frameSize);
    bool anyFrameWorked = false;

    for (size_t start = 0; start < in.size(); start += hop)
    {
        if (cancelRequested.load())
            return false;

        frameIn.clear();
        const auto count = juce::jmin(static_cast<size_t>(frameSize), in.size() - start);
        frameIn.copyFrom(0, 0, in.data() + start, static_cast<int>(count));

        if (! engine.processFrame(frameIn, frameOut))
            continue;

        anyFrameWorked = true;
        const auto* frame = frameOut.getReadPointer(0);
        for (size_t i = 0; i < static_cast<size_t>(frameSize); ++i)
        {
            sum[start + i] += frame[i] * window[i];
            weight[start + i] += window[i] * window[i];
        }
    }

    out.resize(in.size());
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = sum[i] / juce::jmax(1.0e-6f, weight[i]);
    return anyFrameWorked;
}

//==============================================================================
// Shared state

std::shared_ptr<const VoicerRVCAudioProcessor::TakeList> VoicerRVCAudioProcessor::getTakes() const
{
    const juce::SpinLock::ScopedLockType lock(takesLock);
    return takes;
}

// Takes are stored at the session's sample rate, so playback is a plain copy.
void VoicerRVCAudioProcessor::setTakes(TakeList newTakes)
{
    const auto rate = currentSampleRate.load();
    for (auto& take : newTakes)
    {
        if (std::abs(take->sampleRate - rate) < 1.0)
            continue;

        auto adapted = std::make_shared<Take>(*take);
        adapted->audio = resample(take->audio, take->sampleRate, rate);
        adapted->start = std::llround(static_cast<double>(take->start) * rate / take->sampleRate);
        adapted->sampleRate = rate;
        adapted->cacheId = cleanCacheId(juce::Uuid().toString());
        take = std::move(adapted);
    }

    auto list = std::make_shared<const TakeList>(std::move(newTakes));
    {
        const juce::SpinLock::ScopedLockType lock(takesLock);
        takes.swap(list);
    }

    const std::scoped_lock lock(retiredMutex);
    retiredTakes.push_back(std::move(list));
}

void VoicerRVCAudioProcessor::setError(const juce::String& text)
{
    const std::scoped_lock lock(infoMutex);
    error = text;
}

juce::String VoicerRVCAudioProcessor::getError() const
{
    const std::scoped_lock lock(infoMutex);
    return error;
}

int VoicerRVCAudioProcessor::getNumTakes() const
{
    return static_cast<int>(getTakes()->size());
}

double VoicerRVCAudioProcessor::getTakeSeconds() const
{
    if (stage.load() == Stage::recording)
        return recordedSamples.load() / currentSampleRate.load();

    if (stage.load() == Stage::converting)
    {
        const std::scoped_lock lock(infoMutex);
        if (lastRecording != nullptr)
            return static_cast<double>(lastRecording->audio.size()) / lastRecording->sampleRate;
    }

    const auto list = getTakes();
    return list->empty() ? 0.0 : static_cast<double>(list->back()->audio.size()) / list->back()->sampleRate;
}

double VoicerRVCAudioProcessor::getConvertingSeconds() const
{
    return (juce::Time::getMillisecondCounter() - convertingSince.load()) / 1000.0;
}

VoicerRVCAudioProcessor::Overview VoicerRVCAudioProcessor::getOverview() const
{
    if (stage.load() == Stage::recording)
    {
        Overview levels {};
        const auto oldest = static_cast<size_t>(liveLevelIndex.load());
        for (size_t i = 0; i < levels.size(); ++i)
            levels[i] = liveLevels[(oldest + i) % levels.size()].load();
        return levels;
    }

    if (stage.load() == Stage::converting)
    {
        const std::scoped_lock lock(infoMutex);
        return lastRecording != nullptr ? lastRecording->overview : Overview {};
    }

    const auto list = getTakes();
    return list->empty() ? Overview {} : list->back()->overview;
}

float VoicerRVCAudioProcessor::getPlayPosition() const
{
    const auto list = getTakes();
    if (! isPlaying() || list->empty() || ! list->back()->onTimeline)
        return -1.0f;

    const auto& take = *list->back();
    const auto position = static_cast<float>(playPosition.load() - take.start) / static_cast<float>(take.audio.size());
    return position >= 0.0f && position <= 1.0f ? position : -1.0f;
}

bool VoicerRVCAudioProcessor::isPlaying() const
{
    return hostPlaying.load() && juce::Time::getMillisecondCounter() - lastBlockTime.load() < kHostStalledMs;
}

juce::String VoicerRVCAudioProcessor::getDiagnostics() const
{
    voicer::Voice current;
    {
        const std::scoped_lock lock(infoMutex);
        current = voice;
    }

    static constexpr const char* stageNames[] = { "idle", "armed", "recording", "converting", "ready" };
    const auto versionFile = voicer::paths::engineDir().getChildFile("VERSION");
    const auto engineVersion = versionFile.loadFileAsString().trim().replace("\n", " ");

    juce::String text;
    text << "VOICER " << VOICER_VERSION << "\n"
         << "System: " << juce::SystemStats::getOperatingSystemName() << ", " << juce::SystemStats::getCpuModel()
         << ", " << juce::SystemStats::getMemorySizeInMegabytes() << " MB\n"
         << "Host: " << juce::PluginHostType().getHostDescription() << ", " << currentSampleRate.load() << " Hz\n"
         << "Engine: " << (voicer::paths::isEngineInstalled() ? engineVersion : juce::String("missing")) << "\n"
         << "Voice: " << (current.name.isEmpty() ? juce::String("none") : current.file.getFullPathName()) << "\n"
         << "Pitch " << pitch->get() << ", formant " << formant->get() << "\n"
         << "Stage: " << stageNames[static_cast<int>(stage.load())] << ", takes: " << getNumTakes() << "\n"
         << "Error: " << (getError().isEmpty() ? juce::String("none") : getError()) << "\n";

    const auto log = voicer::paths::logsDir().getChildFile("convert.log").loadFileAsString();
    if (log.isNotEmpty())
        text << "\nLast conversion log:\n" << log.getLastCharacters(6000);

    return withoutHomePath(text);
}

//==============================================================================
// Project state

void VoicerRVCAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::ValueTree state("VOICERSTATE");
    state.setProperty("stateVersion", 5, nullptr);
    state.setProperty("pitch", pitch->get(), nullptr);
    state.setProperty("formant", formant->get(), nullptr);
    {
        const std::scoped_lock lock(infoMutex);
        state.setProperty("modelName", voice.name, nullptr);
        state.setProperty("modelPath", voice.file.getFullPathName(), nullptr);
    }

    const auto list = getTakes();
    for (const auto& take : *list)
    {
        const auto file = renderFile(take->cacheId);
        auto saved = file.existsAsFile();
        if (! saved)
        {
            file.getParentDirectory().createDirectory();
            const auto data = encodeRender(take->audio);
            saved = file.replaceWithData(data.getData(), data.getSize());
        }

        juce::ValueTree segment("RenderedSegment");
        segment.setProperty("cacheId", take->cacheId, nullptr);
        segment.setProperty("renderedStartSamplePos", take->start, nullptr);
        segment.setProperty("renderedTimelineValid", take->onTimeline ? 1 : 0, nullptr);
        segment.setProperty("renderedSampleRate", take->sampleRate, nullptr);
        if (! saved)
        {
            const auto data = encodeRender(take->audio);
            segment.setProperty("renderedAudioB64", juce::Base64::toBase64(data.getData(), data.getSize()), nullptr);
        }
        state.appendChild(segment, nullptr);
    }

    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void VoicerRVCAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr)
        return;

    const auto state = juce::ValueTree::fromXml(*xml);
    if (! state.hasType("VOICERSTATE"))
        return;

    *pitch = static_cast<int>(state.getProperty("pitch", 0));
    *formant = static_cast<float>(state.getProperty("formant", 0.0f));

    // The project may come from another Mac, so the name matters more than the path.
    juce::String problem;
    const auto name = state.getProperty("modelName").toString();
    if (name.isNotEmpty())
    {
        const auto path = state.getProperty("modelPath").toString();
        auto found = voicer::VoiceLibrary::find(name);
        if (! found && juce::File::isAbsolutePath(path))
            found = voicer::VoiceLibrary::inspect(juce::File(path), problem);

        if (found)
        {
            problem.clear();
            selectVoice(*found);
        }
        else
        {
            problem = "This project uses the voice " + name + ", which is not on this Mac.";
            const std::scoped_lock lock(infoMutex);
            voice = {};
        }
    }

    TakeList restored;
    int missingRenders = 0;

    const auto restore = [&] (const juce::ValueTree& segment, const juce::Identifier& idProperty)
    {
        auto take = std::make_shared<Take>();
        take->cacheId = cleanCacheId(segment.getProperty(idProperty).toString());
        const auto base64 = segment.getProperty("renderedAudioB64").toString();
        if (take->cacheId.isEmpty() && base64.isEmpty())
            return;

        take->audio = loadRender(take->cacheId, base64);
        if (take->audio.empty())
        {
            ++missingRenders;
            return;
        }

        if (take->cacheId.isEmpty())
            take->cacheId = cleanCacheId(juce::Uuid().toString());
        take->sampleRate = static_cast<double>(segment.getProperty("renderedSampleRate", 0.0));
        if (take->sampleRate < 1000.0)
            take->sampleRate = currentSampleRate.load();
        take->start = static_cast<juce::int64>(segment.getProperty("renderedStartSamplePos", 0));
        take->onTimeline = static_cast<int>(segment.getProperty("renderedTimelineValid", 0)) != 0;
        take->overview = makeOverview(take->audio);
        restored.push_back(std::move(take));
    };

    for (const auto& child : state)
        if (child.hasType("RenderedSegment"))
            restore(child, "cacheId");

    // Projects from before 1.0 kept a single take on the root element.
    if (restored.empty())
        restore(state, "renderCacheId");

    if (missingRenders > 0)
        problem = juce::String(missingRenders) + (missingRenders == 1 ? " take is" : " takes are")
                + " not on this Mac. Record again to replace " + (missingRenders == 1 ? "it." : "them.");

    cancelRequested = stage.load() == Stage::converting;
    stage = restored.empty() ? Stage::idle : Stage::ready;
    setTakes(std::move(restored));
    setError(problem);
}

juce::AudioProcessorEditor* VoicerRVCAudioProcessor::createEditor()
{
    return new VoicerRVCAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VoicerRVCAudioProcessor();
}
