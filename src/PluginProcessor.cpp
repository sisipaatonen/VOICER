#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "VoicerPaths.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr double kMinTakeSeconds = 0.5;
constexpr float kSilencePeak = 0.0005f;

// Quieter than this next to the loudest moment counts as silence at the ends.
constexpr float kQuietShare = 0.005f;
constexpr double kLeadInSeconds = 0.25;
constexpr double kTailSeconds = 0.4;

constexpr double kFadeSeconds = 0.01;
constexpr double kGapSeconds = 0.5;         // between takes that are converted together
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

// Peaks per slot of the timeline, so the display lines up with the DAW.
void measure(VoicerRVCAudioProcessor::Clip& clip)
{
    const auto slotLength = clip.sampleRate / VoicerRVCAudioProcessor::kSlotsPerSecond;
    const auto size = static_cast<juce::int64>(clip.audio.size());
    const auto slotOf = [slotLength] (juce::int64 sample)
    {
        return static_cast<juce::int64>(std::floor(static_cast<double>(sample) / slotLength));
    };

    clip.firstSlot = slotOf(clip.start);
    clip.levels.clear();
    for (auto slot = clip.firstSlot; slot <= slotOf(clip.start + size - 1); ++slot)
    {
        const auto begin = std::llround(static_cast<double>(slot) * slotLength) - clip.start;
        const auto end = std::llround(static_cast<double>(slot + 1) * slotLength) - clip.start;
        const auto from = juce::jlimit(juce::int64 { 0 }, size, static_cast<juce::int64>(begin));
        const auto to = juce::jlimit(from, size, static_cast<juce::int64>(end));
        clip.levels.push_back(to > from ? peakOf(clip.audio.data() + from, static_cast<int>(to - from)) : 0.0f);
    }
}

// Cuts the silence before and after the performance. Someone who starts playback
// early to fix one word must not silence the words before it.
void trimSilence(VoicerRVCAudioProcessor::Clip& clip)
{
    const auto size = static_cast<juce::int64>(clip.audio.size());
    const auto window = juce::jmax(juce::int64 { 1 }, static_cast<juce::int64>(clip.sampleRate / 100.0));
    const auto threshold = juce::jmax(kSilencePeak, peakOf(clip.audio.data(), static_cast<int>(size)) * kQuietShare);

    auto first = size;
    auto last = juce::int64 { 0 };
    for (juce::int64 i = 0; i < size; i += window)
    {
        const auto count = juce::jmin(window, size - i);
        if (peakOf(clip.audio.data() + i, static_cast<int>(count)) >= threshold)
        {
            first = juce::jmin(first, i);
            last = i + count;
        }
    }

    const auto samples = [&clip] (double seconds) { return static_cast<juce::int64>(seconds * clip.sampleRate); };
    auto to = juce::jmin(size, last + samples(kTailSeconds));
    const auto from = juce::jmax(juce::int64 { 0 }, juce::jmin(first - samples(kLeadInSeconds), to - samples(kMinTakeSeconds)));
    to = juce::jmin(size, juce::jmax(to, from + samples(kMinTakeSeconds)));
    if (from >= to)
        return;

    clip.audio.erase(clip.audio.begin() + static_cast<std::ptrdiff_t>(to), clip.audio.end());
    clip.audio.erase(clip.audio.begin(), clip.audio.begin() + static_cast<std::ptrdiff_t>(from));
    clip.start += from;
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

juce::String newCacheId()
{
    return cleanCacheId(juce::Uuid().toString());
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

bool saveRender(const juce::String& cacheId, const std::vector<float>& audio)
{
    const auto file = renderFile(cacheId);
    if (file.existsAsFile())
        return true;

    file.getParentDirectory().createDirectory();
    const auto data = encodeRender(audio);
    return file.replaceWithData(data.getData(), data.getSize());
}

// Tells apart two voice files with the same name, such as before and after more training.
juce::String stampOf(const voicer::Voice& voice)
{
    return voice.name + "|" + juce::String(voice.file.getLastModificationTime().toMilliseconds());
}

// A new instance starts with the voice used last, because the tracks of a project
// usually share a singer.
juce::File lastVoiceFile()
{
    return voicer::paths::userDir().getChildFile("last-voice.txt");
}

void rememberLastVoice(const voicer::Voice& voice)
{
    lastVoiceFile().getParentDirectory().createDirectory();
    lastVoiceFile().replaceWithText(voice.name);
}

template <typename ClipType>
std::shared_ptr<ClipType> atRate(const ClipType& clip, double rate)
{
    auto adapted = std::make_shared<ClipType>(clip);
    adapted->audio = resample(clip.audio, clip.sampleRate, rate);
    adapted->start = std::llround(static_cast<double>(clip.start) * rate / clip.sampleRate);
    adapted->sampleRate = rate;
    adapted->cacheId = newCacheId();
    measure(*adapted);
    return adapted;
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
    // A fresh instance has a voice from the start, so it is ready to record.
    if (const auto lastUsed = voicer::VoiceLibrary::find(lastVoiceFile().loadFileAsString().trim()))
        voice = *lastUsed;
    else if (const auto voices = voicer::VoiceLibrary::list(); ! voices.empty())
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

            const auto beat = info->getPpqPosition();
            const auto tempo = info->getBpm();
            const auto barBeat = info->getPpqPositionOfLastBarStart();
            const auto signature = info->getTimeSignature();
            const auto known = hasPosition && beat && barBeat && signature && signature->denominator > 0
                            && signature->numerator > 0 && tempo && *tempo > 1.0;
            if (known)
            {
                // The host counts in quarter notes.
                const auto secondsPerQuarter = 60.0 / *tempo;
                const auto quartersPerBeat = 4.0 / signature->denominator;
                barStart = static_cast<double>(position) / currentSampleRate.load() + (*barBeat - *beat) * secondsPerQuarter;
                beatsPerBar = signature->numerator;
                barNumber = juce::roundToInt(*barBeat / (quartersPerBeat * signature->numerator)) + 1;
                beatLength = secondsPerQuarter * quartersPerBeat;
            }
            else
            {
                beatLength = 0.0;
            }
        }
    }

    if (playing && ! hostPlaying.load())
        samplesSincePlay = 0;

    hostPlaying = playing;
    playPosition = hasPosition ? position : samplesSincePlay;
    lastBlockTime = juce::Time::getMillisecondCounter();

    processRecording(buffer, playing, hasPosition, position);

    if (playing)
    {
        measureTrack(buffer, playPosition.load());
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

// Remembers how loud the track is along the timeline, for the display.
void VoicerRVCAudioProcessor::measureTrack(const juce::AudioBuffer<float>& buffer, juce::int64 position)
{
    const auto slotLength = currentSampleRate.load() / kSlotsPerSecond;
    for (int done = 0; done < buffer.getNumSamples();)
    {
        const auto slot = static_cast<juce::int64>(std::floor(static_cast<double>(position + done) / slotLength));
        const auto slotEnd = static_cast<juce::int64>(std::ceil(static_cast<double>(slot + 1) * slotLength));
        const auto count = static_cast<int>(juce::jlimit(juce::int64 { 1 }, static_cast<juce::int64>(buffer.getNumSamples() - done),
                                                         slotEnd - position - done));
        if (slot >= 0 && slot < kTrackSlots)
        {
            auto& level = trackLevels[static_cast<size_t>(slot)];
            const auto peak = buffer.getMagnitude(done, count);
            level = slot == measuredSlot ? juce::jmax(level.load(), peak) : peak;
        }
        measuredSlot = slot;
        done += count;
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
    const auto fade = juce::jmax(juce::int64 { 1 }, static_cast<juce::int64>(kFadeSeconds * currentSampleRate.load()));

    for (const auto& take : *list)
    {
        if (take->onTimeline && ! hasPosition)
            continue;

        // Position of this block inside the take.
        const auto length = static_cast<juce::int64>(take->audio.size());
        const auto offset = (take->onTimeline ? position : samplesSincePlay) - take->start;
        const auto from = juce::jmax(juce::int64 { 0 }, -offset);
        const auto to = juce::jmin(numSamples, length - offset);
        if (from >= to)
            continue;

        const auto* source = take->audio.data() + offset;
        const auto touchesAnEnd = offset + from < fade || offset + to > length - fade;

        for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        {
            if (! touchesAnEnd)
            {
                buffer.copyFrom(channel, static_cast<int>(from), source + from, static_cast<int>(to - from));
                continue;
            }

            // Fade between the original and the take, so a fix never clicks.
            auto* target = buffer.getWritePointer(channel);
            for (auto i = from; i < to; ++i)
            {
                const auto distance = juce::jmin(offset + i, length - 1 - (offset + i));
                const auto gain = juce::jmin(1.0f, static_cast<float>(distance) / static_cast<float>(fade));
                target[i] += (source[i] - target[i]) * gain;
            }
        }
    }
}

//==============================================================================
// Controls

bool VoicerRVCAudioProcessor::useVoice(const voicer::Voice& newVoice)
{
    if (! newVoice.file.existsAsFile())
    {
        setError("The voice file is gone: " + newVoice.file.getFileName());
        return false;
    }

    const std::scoped_lock lock(infoMutex);
    voiceBefore = voice;
    voice = newVoice;
    error.clear();
    return true;
}

bool VoicerRVCAudioProcessor::selectVoice(const voicer::Voice& newVoice)
{
    // The recording in progress already belongs to a voice.
    if (! isIdle() || ! useVoice(newVoice))
        return false;

    const auto list = getTakes();
    const auto stamp = stampOf(newVoice);
    if (std::any_of(list->begin(), list->end(), [&stamp] (const auto& take)
                                { return take->original != nullptr && take->voiceStamp != stamp; }))
        startJob(Job::changeVoice);
    else
        rememberLastVoice(newVoice);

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

voicer::Voice VoicerRVCAudioProcessor::getVoice() const
{
    const std::scoped_lock lock(infoMutex);
    return voice;
}

void VoicerRVCAudioProcessor::toggleRecording()
{
    switch (stage.load())
    {
        case Stage::armed:
        {
            auto expected = Stage::armed;
            stage.compare_exchange_strong(expected, getTakes()->empty() ? Stage::idle : Stage::ready);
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
    job = Job::recording;
    setError({});
    stage = Stage::armed;
}

void VoicerRVCAudioProcessor::startJob(Job newJob)
{
    cancelRequested = false;
    convertingSince = juce::Time::getMillisecondCounter();
    job = newJob;
    stage = Stage::converting;
}

std::shared_ptr<const VoicerRVCAudioProcessor::Clip> VoicerRVCAudioProcessor::getPendingRecording() const
{
    const std::scoped_lock lock(infoMutex);
    return pending;
}

void VoicerRVCAudioProcessor::convertPending()
{
    if (! isIdle() || getPendingRecording() == nullptr)
        return;

    setError({});
    startJob(Job::pending);
}

void VoicerRVCAudioProcessor::removeTake(const juce::String& cacheId)
{
    auto list = *getTakes();
    const auto found = std::find_if(list.begin(), list.end(), [&cacheId] (const auto& take) { return take->cacheId == cacheId; });
    if (! isIdle() || found == list.end())
        return;

    rememberForUndo(getVoice());
    list.erase(found);
    stage = list.empty() ? Stage::idle : Stage::ready;
    setTakes(std::move(list));
    setError({});
}

void VoicerRVCAudioProcessor::rememberForUndo(const voicer::Voice& voiceThen)
{
    const auto list = getTakes();
    const std::scoped_lock lock(infoMutex);
    undoStep = Snapshot { *list, voiceThen };
    undoIsRedo = false;
}

bool VoicerRVCAudioProcessor::canUndo() const
{
    const std::scoped_lock lock(infoMutex);
    return isIdle() && undoStep.has_value();
}

bool VoicerRVCAudioProcessor::isUndoRedo() const
{
    const std::scoped_lock lock(infoMutex);
    return undoIsRedo;
}

void VoicerRVCAudioProcessor::undo()
{
    if (! canUndo())
        return;

    const auto list = getTakes();
    Snapshot step;
    {
        const std::scoped_lock lock(infoMutex);
        step = std::move(*undoStep);
        undoStep = Snapshot { *list, voice };
        undoIsRedo = ! undoIsRedo;
        voice = step.voice;
        error.clear();
    }
    stage = step.takes.empty() ? Stage::idle : Stage::ready;
    setTakes(std::move(step.takes));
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

            switch (job.load())
            {
                case Job::recording:    finishRecording(); break;
                case Job::pending:      convertRecording(getPendingRecording()); break;
                case Job::changeVoice:  changeVoice(); break;
            }

            cancelRequested = false;
            stage = getTakes()->empty() ? Stage::idle : Stage::ready;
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

    trimSilence(*clip);
    clip->cacheId = newCacheId();
    measure(*clip);
    {
        const std::scoped_lock lock(infoMutex);
        pending = clip;
    }
    convertRecording(clip);
}

void VoicerRVCAudioProcessor::convertRecording(std::shared_ptr<const Clip> recording)
{
    TakeList results;
    if (recording == nullptr || ! convert({ recording }, results))
        return;     // the recording stays pending

    // A new attempt replaces the one before it. A fix inside a longer take goes on top.
    auto list = *getTakes();
    std::erase_if(list, [&recording] (const auto& take)
    {
        const auto overlap = juce::jmin(take->endSeconds(), recording->endSeconds())
                           - juce::jmax(take->startSeconds(), recording->startSeconds());
        return take->onTimeline && recording->onTimeline && overlap > take->seconds() * 0.5;
    });
    list.push_back(results.front());

    rememberForUndo(getVoice());
    setTakes(std::move(list));

    const std::scoped_lock lock(infoMutex);
    pending.reset();
}

void VoicerRVCAudioProcessor::changeVoice()
{
    auto list = *getTakes();
    std::vector<std::shared_ptr<const Clip>> originals;
    for (const auto& take : list)
        if (take->original != nullptr)
            originals.push_back(take->original);

    TakeList results;
    const auto worked = convert(originals, results);

    voicer::Voice before;
    {
        const std::scoped_lock lock(infoMutex);
        before = voiceBefore;
        if (! worked)
            voice = voiceBefore;
    }
    if (! worked)
        return;

    rememberLastVoice(getVoice());
    size_t next = 0;
    for (auto& take : list)
        if (take->original != nullptr)
            take = results[next++];

    rememberForUndo(before);
    setTakes(std::move(list));
}

// Runs the voice once over all the recordings, because starting it takes longer
// than converting a word or two.
bool VoicerRVCAudioProcessor::convert(const std::vector<std::shared_ptr<const Clip>>& originals, TakeList& results)
{
    const auto rate = originals.front()->sampleRate;
    const auto gap = static_cast<size_t>(kGapSeconds * rate);
    std::vector<float> input;
    for (const auto& original : originals)
    {
        if (! input.empty())
            input.resize(input.size() + gap, 0.0f);
        input.insert(input.end(), original->audio.begin(), original->audio.end());
    }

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
    options.sampleRate = rate;

    std::vector<float> output;
    auto converted = engine->loadModel(usedVoice.file, rate);
    if (converted)
    {
        engine->reset(rate, 4096);
        engine->setRuntimeOptions(options);

        if (usedVoice.kind == voicer::Voice::Kind::localProfile)
        {
            converted = renderWithProfile(*engine, input, output);
        }
        else
        {
            juce::AudioBuffer<float> in(1, static_cast<int>(input.size()));
            in.copyFrom(0, 0, input.data(), in.getNumSamples());
            juce::AudioBuffer<float> out;
            converted = engine->processFrame(in, out);
            if (converted)
                output.assign(out.getReadPointer(0), out.getReadPointer(0) + out.getNumSamples());
        }
    }

    if (cancelRequested.load())
        return false;
    if (! converted)
    {
        setError(engine->getLastError());
        return false;
    }

    output.resize(input.size(), 0.0f);
    size_t position = 0;
    for (const auto& original : originals)
    {
        auto take = std::make_shared<Take>();
        const auto begin = output.begin() + static_cast<std::ptrdiff_t>(position);
        take->audio.assign(begin, begin + static_cast<std::ptrdiff_t>(original->audio.size()));
        position += original->audio.size() + gap;

        // Bring the result back to the loudness of the performance.
        const auto level = rmsOf(take->audio);
        if (level < 1.0e-5f)
        {
            setError("The voice returned silence for this take.");
            return false;
        }
        const auto gain = juce::jlimit(0.5f, 48.0f, rmsOf(original->audio) / level);
        for (auto& sample : take->audio)
            sample = juce::jlimit(-1.0f, 1.0f, sample * gain);

        take->cacheId = newCacheId();
        take->sampleRate = original->sampleRate;
        take->start = original->start;
        take->onTimeline = original->onTimeline;
        take->original = original;
        take->voiceStamp = stampOf(usedVoice);
        measure(*take);
        results.push_back(std::move(take));
    }
    return true;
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
    juce::int64 untimedEnd = 0;

    for (auto& take : newTakes)
    {
        if (std::abs(take->sampleRate - rate) >= 1.0)
        {
            auto adapted = atRate(*take, rate);
            if (take->original != nullptr)
                adapted->original = atRate(*take->original, rate);
            take = std::move(adapted);
        }

        // Without timeline positions, takes play one after another.
        if (! take->onTimeline)
        {
            if (take->start != untimedEnd)
            {
                auto moved = std::make_shared<Take>(*take);
                moved->start = untimedEnd;
                measure(*moved);
                take = std::move(moved);
            }
            untimedEnd += static_cast<juce::int64>(take->audio.size());
        }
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

double VoicerRVCAudioProcessor::getRecordingSeconds() const
{
    return recordedSamples.load() / currentSampleRate.load();
}

double VoicerRVCAudioProcessor::getConvertingSeconds() const
{
    return (juce::Time::getMillisecondCounter() - convertingSince.load()) / 1000.0;
}

VoicerRVCAudioProcessor::Overview VoicerRVCAudioProcessor::getRecordingLevels() const
{
    Overview levels {};
    const auto oldest = static_cast<size_t>(liveLevelIndex.load());
    for (size_t i = 0; i < levels.size(); ++i)
        levels[i] = liveLevels[(oldest + i) % levels.size()].load();
    return levels;
}

double VoicerRVCAudioProcessor::getPlayheadSeconds() const
{
    // Audio arrives in blocks. Filling in the time between them lets the display glide.
    const auto sinceBlock = isPlaying() ? juce::jmin(100u, juce::Time::getMillisecondCounter() - lastBlockTime.load()) : 0u;
    return static_cast<double>(playPosition.load()) / currentSampleRate.load() + sinceBlock / 1000.0;
}

VoicerRVCAudioProcessor::Musical VoicerRVCAudioProcessor::getMusical() const
{
    return { beatLength.load(), barStart.load(), beatsPerBar.load(), barNumber.load() };
}

float VoicerRVCAudioProcessor::getTrackLevel(juce::int64 slot) const
{
    return slot >= 0 && slot < kTrackSlots ? trackLevels[static_cast<size_t>(slot)].load() : 0.0f;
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
         << "Stage: " << stageNames[static_cast<int>(stage.load())] << ", takes: " << static_cast<int>(getTakes()->size()) << "\n"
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
    state.setProperty("stateVersion", 6, nullptr);
    {
        const std::scoped_lock lock(infoMutex);
        state.setProperty("modelName", voice.name, nullptr);
        state.setProperty("modelPath", voice.file.getFullPathName(), nullptr);
    }

    const auto list = getTakes();
    for (const auto& take : *list)
    {
        juce::ValueTree segment("RenderedSegment");
        segment.setProperty("cacheId", take->cacheId, nullptr);
        segment.setProperty("renderedStartSamplePos", take->start, nullptr);
        segment.setProperty("renderedTimelineValid", take->onTimeline ? 1 : 0, nullptr);
        segment.setProperty("renderedSampleRate", take->sampleRate, nullptr);
        segment.setProperty("voiceStamp", take->voiceStamp, nullptr);
        if (take->original != nullptr && saveRender(take->original->cacheId, take->original->audio))
            segment.setProperty("originalCacheId", take->original->cacheId, nullptr);
        if (! saveRender(take->cacheId, take->audio))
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
            useVoice(*found);
        }
        else
        {
            problem = "This project uses the voice " + name + ", which is not on this Mac.";
            const std::scoped_lock lock(infoMutex);
            voice = {};
        }

        // A voice change that is still running must not bring the old voice back.
        const std::scoped_lock lock(infoMutex);
        voiceBefore = voice;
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
            take->cacheId = newCacheId();
        take->sampleRate = static_cast<double>(segment.getProperty("renderedSampleRate", 0.0));
        if (take->sampleRate < 1000.0)
            take->sampleRate = currentSampleRate.load();
        take->start = static_cast<juce::int64>(segment.getProperty("renderedStartSamplePos", 0));
        take->onTimeline = static_cast<int>(segment.getProperty("renderedTimelineValid", 0)) != 0;
        take->voiceStamp = segment.getProperty("voiceStamp").toString();
        measure(*take);

        auto original = std::make_shared<Clip>();
        original->cacheId = cleanCacheId(segment.getProperty("originalCacheId").toString());
        original->audio = loadRender(original->cacheId, {});
        if (original->audio.size() == take->audio.size())
        {
            original->sampleRate = take->sampleRate;
            original->start = take->start;
            original->onTimeline = take->onTimeline;
            measure(*original);
            take->original = std::move(original);
        }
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

    {
        const std::scoped_lock lock(infoMutex);
        undoStep.reset();
        pending.reset();
    }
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
