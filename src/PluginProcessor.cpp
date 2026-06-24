#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace
{
juce::File getDefaultModelsDirectory()
{
    auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                    .getChildFile("VOICER")
                    .getChildFile("models");
    dir.createDirectory();
    return dir;
} 

juce::File getRenderCacheDirectory()
{
    auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                    .getChildFile("VOICER")
                    .getChildFile(".render-cache");
    dir.createDirectory();
    return dir;
}

juce::File getRenderCacheFileForId(const juce::String& cacheId)
{
    const auto safeId = cacheId.retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
    if (safeId.isEmpty())
        return {};

    return getRenderCacheDirectory().getChildFile(safeId + ".pcm16");
}

bool isLocalProfileModelFile(const juce::File& file)
{
    return file.getFileName().endsWithIgnoreCase(".voicer.json");
}

bool isOnnxModelFile(const juce::File& file)
{
    return file.hasFileExtension("onnx");
}

bool isPthModelFile(const juce::File& file)
{
    return file.hasFileExtension("pth");
}

bool isIndexFile(const juce::File& file)
{
    return file.hasFileExtension("index");
}

bool isSupportedModelFile(const juce::File& file, juce::String& outReason)
{
    if (! file.existsAsFile())
    {
        outReason = "Model file not found.";
        return false;
    }

    if (isLocalProfileModelFile(file) || isOnnxModelFile(file) || isPthModelFile(file))
        return true;

    outReason = "Unsupported model type. Use .voicer.json, .onnx, or .pth.";
    return false;
}

bool isCompatibleLocalModelFile(const juce::File& file, juce::String& outReason)
{
    if (! file.existsAsFile())
    {
        outReason = "Model file not found.";
        return false;
    }

    if (! isLocalProfileModelFile(file))
    {
        outReason = "Only .voicer.json local profile models are accepted in this mode.";
        return false;
    }

    const auto text = file.loadFileAsString();
    const auto parsed = juce::JSON::parse(text);
    if (! parsed.isObject())
    {
        outReason = "Invalid model JSON.";
        return false;
    }

    const auto* obj = parsed.getDynamicObject();
    if (obj == nullptr)
    {
        outReason = "Invalid model object.";
        return false;
    }

    const auto format = obj->getProperty("format").toString();
    const int schemaVersion = obj->hasProperty("schemaVersion")
                                ? static_cast<int>(obj->getProperty("schemaVersion"))
                                : 0;
    const double datasetSeconds = obj->hasProperty("datasetSeconds")
                                    ? static_cast<double>(obj->getProperty("datasetSeconds"))
                                    : 0.0;
    const bool hasPostnet = obj->hasProperty("postnet") && obj->getProperty("postnet").isObject();

    if (format != "voicer_profile_v4" || schemaVersion < 4 || datasetSeconds <= 0.0 || ! hasPostnet)
    {
        outReason = "Legacy/invalid model. Recreate in latest Model Maker (v4).";
        return false;
    }

    return true;
}

bool isLikelyFeatureEncoderFile(const juce::File& file)
{
    if (! isOnnxModelFile(file))
        return false;

    const auto name = file.getFileNameWithoutExtension().toLowerCase();
    const bool hasPositiveCue = name.contains("hubert")
                             || name.contains("contentvec")
                             || name.contains("content")
                             || name.contains("encoder")
                             || name.contains("feature")
                             || name.contains("unit")
                             || name.contains("vec");
    const bool hasNegativeCue = name.contains("rvc")
                             || name.contains("vits")
                             || name.contains("decoder")
                             || name.contains("synth")
                             || name.contains("generator")
                             || name.contains("voice");
    return hasPositiveCue && ! hasNegativeCue;
}

juce::File findBestFeatureEncoderModel(const juce::File& modelsRoot, const juce::File& modelFile)
{
    auto onnxFiles = modelsRoot.findChildFiles(juce::File::findFiles, false, "*.onnx");
    juce::File bestFile;
    int bestScore = std::numeric_limits<int>::min();

    for (const auto& candidate : onnxFiles)
    {
        if (! candidate.existsAsFile() || candidate == modelFile)
            continue;

        const auto name = candidate.getFileNameWithoutExtension().toLowerCase();
        int score = 0;

        if (isLikelyFeatureEncoderFile(candidate))
            score += 180;

        if (name.contains("hubert"))
            score += 220;
        if (name.contains("contentvec"))
            score += 200;
        if (name.contains("content"))
            score += 120;
        if (name.contains("encoder"))
            score += 80;
        if (name.contains("feature") || name.contains("unit"))
            score += 80;
        if (name.contains("rvc"))
            score -= 260;
        if (name.contains("vits") || name.contains("decoder") || name.contains("synth") || name.contains("generator"))
            score -= 180;

        if (candidate.getParentDirectory() == modelFile.getParentDirectory())
            score += 20;

        if (score > bestScore)
        {
            bestScore = score;
            bestFile = candidate;
        }
    }

    return bestScore >= 120 ? bestFile : juce::File {};
}

juce::File findBestIndexFile(const juce::File& modelsRoot, const juce::File& modelFile)
{
    juce::ignoreUnused(modelsRoot);
    if (! isPthModelFile(modelFile))
        return {};

    const auto sameName = modelFile.withFileExtension("index");
    if (sameName.existsAsFile())
        return sameName;

    auto indexFiles = modelFile.getParentDirectory().findChildFiles(juce::File::findFiles, false, "*.index");
    juce::File bestFile;
    int bestScore = std::numeric_limits<int>::min();
    juce::int64 bestSize = -1;
    const auto modelBase = modelFile.getFileNameWithoutExtension().toLowerCase();

    for (const auto& candidate : indexFiles)
    {
        if (! isIndexFile(candidate))
            continue;

        const auto candidateBase = candidate.getFileNameWithoutExtension().toLowerCase();
        int score = 0;
        if (candidateBase == modelBase)
            score += 1000;
        else if (candidateBase.contains(modelBase) || modelBase.contains(candidateBase))
            score += 250;

        const auto size = candidate.getSize();
        if (score > bestScore || (score == bestScore && size > bestSize))
        {
            bestScore = score;
            bestSize = size;
            bestFile = candidate;
        }
    }

    if (bestScore > 0)
        return bestFile;

    if (indexFiles.size() == 1)
        return indexFiles[0];

    return {};
}

std::vector<float> resampleLinearMono(const std::vector<float>& input, double inputRate, double targetRate)
{
    if (input.empty() || inputRate <= 1000.0 || targetRate <= 1000.0)
        return {};

    if (std::abs(inputRate - targetRate) < 1.0)
        return input;

    const double ratio = inputRate / targetRate;
    const int outCount = juce::jmax(1, static_cast<int>(std::floor(static_cast<double>(input.size()) / ratio)));
    std::vector<float> output(static_cast<size_t>(outCount), 0.0f);

    for (int i = 0; i < outCount; ++i)
    {
        const double srcPos = static_cast<double>(i) * ratio;
        const int srcIndex = juce::jlimit(0, static_cast<int>(input.size()) - 1, static_cast<int>(srcPos));
        const int srcNext = juce::jmin(static_cast<int>(input.size()) - 1, srcIndex + 1);
        const float frac = static_cast<float>(srcPos - static_cast<double>(srcIndex));
        output[static_cast<size_t>(i)] = juce::jmap(frac, input[static_cast<size_t>(srcIndex)], input[static_cast<size_t>(srcNext)]);
    }

    return output;
}

juce::String encodePcm16MonoToBase64(const std::vector<float>& mono)
{
    if (mono.empty())
        return {};

    juce::MemoryOutputStream stream;
    stream.writeInt(static_cast<int>(mono.size()));

    for (const auto sample : mono)
    {
        const auto clipped = juce::jlimit(-1.0f, 1.0f, sample);
        const auto pcm16 = static_cast<short>(juce::jlimit(-32768, 32767,
                                                           static_cast<int>(std::round(clipped * 32767.0f))));
        stream.writeShort(pcm16);
    }

    return juce::Base64::toBase64(stream.getData(), stream.getDataSize());
}

bool writePcm16MonoToFile(const juce::File& file, const std::vector<float>& mono)
{
    if (file == juce::File{} || mono.empty())
        return false;

    juce::MemoryOutputStream stream;
    stream.writeInt(static_cast<int>(mono.size()));

    for (const auto sample : mono)
    {
        const auto clipped = juce::jlimit(-1.0f, 1.0f, sample);
        const auto pcm16 = static_cast<short>(juce::jlimit(-32768, 32767,
                                                           static_cast<int>(std::round(clipped * 32767.0f))));
        stream.writeShort(pcm16);
    }

    return file.replaceWithData(stream.getData(), stream.getDataSize());
}

bool decodePcm16MonoFromBase64(const juce::String& base64, std::vector<float>& outMono)
{
    outMono.clear();
    if (base64.isEmpty())
        return false;

    juce::MemoryBlock raw;
    if (! raw.fromBase64Encoding(base64))
        return false;

    juce::MemoryInputStream stream(raw, false);
    const int sampleCount = stream.readInt();
    if (sampleCount <= 0 || sampleCount > 40'000'000)
        return false;

    outMono.resize(static_cast<size_t>(sampleCount), 0.0f);
    for (int i = 0; i < sampleCount; ++i)
    {
        if (stream.getNumBytesRemaining() < static_cast<juce::int64>(sizeof(short)))
        {
            outMono.clear();
            return false;
        }

        const auto pcm16 = stream.readShort();
        outMono[static_cast<size_t>(i)] = juce::jlimit(-1.0f, 1.0f, static_cast<float>(pcm16) / 32767.0f);
    }

    return true;
}

bool readPcm16MonoFromFile(const juce::File& file, std::vector<float>& outMono)
{
    outMono.clear();
    if (! file.existsAsFile())
        return false;

    juce::MemoryBlock raw;
    if (! file.loadFileAsData(raw))
        return false;

    juce::MemoryInputStream stream(raw, false);
    const int sampleCount = stream.readInt();
    if (sampleCount <= 0 || sampleCount > 40'000'000)
        return false;

    outMono.resize(static_cast<size_t>(sampleCount), 0.0f);
    for (int i = 0; i < sampleCount; ++i)
    {
        if (stream.getNumBytesRemaining() < static_cast<juce::int64>(sizeof(short)))
        {
            outMono.clear();
            return false;
        }

        const auto pcm16 = stream.readShort();
        outMono[static_cast<size_t>(i)] = juce::jlimit(-1.0f, 1.0f, static_cast<float>(pcm16) / 32767.0f);
    }

    return true;
}
}

VoicerRVCAudioProcessor::VoicerRVCAudioProcessor()
    : AudioProcessor(BusesProperties().withInput("Input", juce::AudioChannelSet::stereo(), true)
                                      .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    fallbackEngine = voicer::createPassThroughEngine();
    activeEngine = voicer::createPassThroughEngine();

    frameIn.setSize(1, frameSize);
    frameOut.setSize(1, frameSize);

    updateReportedLatency();
}

VoicerRVCAudioProcessor::~VoicerRVCAudioProcessor()
{
    cancelRenderThread();
}

void VoicerRVCAudioProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate;

    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        for (auto& segment : renderedSegments)
        {
            if (! segment.mono.empty() && segment.sampleRate > 1000.0
                && std::abs(segment.sampleRate - currentSampleRate) > 1.0)
            {
                segment.mono = resampleLinearMono(segment.mono, segment.sampleRate, currentSampleRate);
                segment.sampleRate = currentSampleRate;
                segment.playbackReadPos = 0;
            }
            else if (segment.sampleRate <= 1000.0)
            {
                segment.sampleRate = currentSampleRate;
            }

            segment.playbackReadPos = juce::jlimit(0, static_cast<int>(segment.mono.size()), segment.playbackReadPos);
        }
    }

    frameIn.clear();
    frameOut.clear();
    inputFifo.clear();
    outputFifo.clear();

    if (activeEngine)
        activeEngine->reset(sampleRate, samplesPerBlock);

    if (fallbackEngine)
        fallbackEngine->reset(sampleRate, samplesPerBlock);

    updateReportedLatency();
}

void VoicerRVCAudioProcessor::releaseResources()
{
    inputFifo.clear();
    outputFifo.clear();
}

bool VoicerRVCAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    if (layouts.getMainInputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainInputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    if (layouts.getMainInputChannelSet() != layouts.getMainOutputChannelSet())
        return false;

    return true;
}

bool VoicerRVCAudioProcessor::isHostTransportPlaying() const
{
    juce::int64 ignoredSamplePos = 0;
    bool isPlaying = false;
    if (getHostTransportSamplePosition(ignoredSamplePos, &isPlaying))
        return isPlaying;

    return false;
}

bool VoicerRVCAudioProcessor::getHostTransportSamplePosition(juce::int64& outSamplePos, bool* outIsPlaying) const
{
    outSamplePos = 0;
    if (outIsPlaying != nullptr)
        *outIsPlaying = false;

    if (auto* playHead = getPlayHead())
    {
        if (auto position = playHead->getPosition())
        {
            if (auto timeInSamples = position->getTimeInSamples())
            {
                outSamplePos = *timeInSamples;
                if (outIsPlaying != nullptr)
                    *outIsPlaying = position->getIsPlaying();
                return true;
            }
        }

        juce::AudioPlayHead::CurrentPositionInfo legacyPosition;
        if (playHead->getCurrentPosition(legacyPosition))
        {
            outSamplePos = legacyPosition.timeInSamples;
            if (outIsPlaying != nullptr)
                *outIsPlaying = legacyPosition.isPlaying;
            return true;
        }
    }

    return false;
}

void VoicerRVCAudioProcessor::updateAutoTransferState(bool hostPlaying, bool hasHostSamplePos, juce::int64 hostSamplePos)
{
    if (! transferArmed.load())
    {
        wasHostPlaying = hostPlaying;
        return;
    }

    const auto state = transferState.load();

    if (hostPlaying && ! wasHostPlaying)
    {
        if (state == TransferState::ready)
        {
            std::scoped_lock<std::mutex> lock(transferMutex);
            if (! renderedSegments.empty())
            {
                for (auto& segment : renderedSegments)
                {
                    if (segment.timelineValid && hasHostSamplePos)
                    {
                        const auto rel = hostSamplePos - segment.startSamplePos;
                        segment.playbackReadPos = juce::jlimit(0,
                                                               static_cast<int>(segment.mono.size()),
                                                               static_cast<int>(rel));
                    }
                    else
                    {
                        segment.playbackReadPos = 0;
                    }
                }

                transferState.store(TransferState::playing);
                setStatusText("Auto-playback started | clips=" + juce::String(static_cast<int>(renderedSegments.size())));
            }
            else
            {
                transferState.store(TransferState::live);
                transferArmed.store(false);
                setStatusText("No restored render found. Press Start Transfer.");
            }
        }
        else if (state == TransferState::live)
        {
            std::scoped_lock<std::mutex> lock(transferMutex);
            capturedMono.clear();
            captureStartSamplePos = hasHostSamplePos ? hostSamplePos : 0;
            captureTimelineValid = hasHostSamplePos;
            transferState.store(TransferState::capturing);
            setStatusText("Auto-capture started.");
        }
    }

    if (! hostPlaying && wasHostPlaying)
    {
        if (state == TransferState::capturing)
        {
            transferState.store(TransferState::live);
            setStatusText("Capture finished. Rendering...");
            renderCapturedAudioAsync();
        }
        else if (state == TransferState::playing)
        {
            transferState.store(TransferState::ready);
            setStatusText("Playback finished.");
        }
    }

    wasHostPlaying = hostPlaying;
}

void VoicerRVCAudioProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ignoreUnused(midiMessages);
    juce::ScopedNoDenormals noDenormals;

    juce::int64 hostSamplePos = 0;
    bool hostPlaying = false;
    const bool hasHostPosition = getHostTransportSamplePosition(hostSamplePos, &hostPlaying);
    updateAutoTransferState(hostPlaying, hasHostPosition, hostSamplePos);

    const int numSamples = buffer.getNumSamples();
    const int numChannels = buffer.getNumChannels();

    juce::AudioBuffer<float> mono(1, numSamples);
    mono.clear();

    if (numChannels == 1)
    {
        mono.copyFrom(0, 0, buffer, 0, 0, numSamples);
    }
    else
    {
        mono.addFrom(0, 0, buffer, 0, 0, numSamples, 0.5f);
        mono.addFrom(0, 0, buffer, 1, 0, numSamples, 0.5f);
    }

    const auto state = transferState.load();

    if (state == TransferState::capturing)
    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        capturedMono.insert(capturedMono.end(), mono.getReadPointer(0), mono.getReadPointer(0) + numSamples);
    }

    juce::AudioBuffer<float> outputMono(1, numSamples);
    outputMono.clear();

    const bool shouldRenderTimelineSegments = hasHostPosition && hostPlaying;
    const bool shouldRenderSequentialSegments = (state == TransferState::playing);

    if (shouldRenderTimelineSegments || shouldRenderSequentialSegments)
    {
        // Keep dry monitoring outside the rendered region.
        outputMono.copyFrom(0, 0, mono, 0, 0, numSamples);

        std::scoped_lock<std::mutex> lock(transferMutex);
        const bool hasTimelineSegments = std::any_of(renderedSegments.begin(),
                                                     renderedSegments.end(),
                                                     [] (const RenderSegment& segment) { return segment.timelineValid; });

        if (shouldRenderTimelineSegments && hasTimelineSegments)
        {
            for (auto& segment : renderedSegments)
            {
                if (! segment.timelineValid || segment.mono.empty())
                    continue;

                const auto* source = segment.mono.data();
                const int renderedCount = static_cast<int>(segment.mono.size());
                const auto relStart = hostSamplePos - segment.startSamplePos;
                int writeOffset = 0;
                int readStart = static_cast<int>(relStart);

                if (readStart < 0)
                {
                    writeOffset = juce::jmin(numSamples, -readStart);
                    readStart = 0;
                }

                const int remainingSamples = juce::jmax(0, numSamples - writeOffset);
                const int available = juce::jmax(0, renderedCount - readStart);
                const int toCopy = juce::jmin(remainingSamples, available);

                if (toCopy > 0)
                {
                    std::copy(source + readStart,
                              source + readStart + toCopy,
                              outputMono.getWritePointer(0) + writeOffset);
                }

                segment.playbackReadPos = juce::jlimit(0, renderedCount, readStart + toCopy);
            }

            if (shouldRenderSequentialSegments)
            {
                // Also render non-timeline segments sequentially so they are never silently dropped.
                int writePos = 0;
                for (auto& segment : renderedSegments)
                {
                    if (segment.timelineValid || segment.mono.empty())
                        continue;

                    if (writePos >= numSamples)
                        break;

                    const int available = static_cast<int>(segment.mono.size()) - segment.playbackReadPos;
                    const int toCopy = juce::jmax(0, juce::jmin(numSamples - writePos, available));
                    if (toCopy <= 0)
                        continue;

                    std::copy(segment.mono.begin() + segment.playbackReadPos,
                              segment.mono.begin() + segment.playbackReadPos + toCopy,
                              outputMono.getWritePointer(0) + writePos);
                    segment.playbackReadPos += toCopy;
                    writePos += toCopy;
                }
            }
        }
        else if (shouldRenderSequentialSegments)
        {
            int writePos = 0;
            for (auto& segment : renderedSegments)
            {
                if (writePos >= numSamples)
                    break;

                if (segment.mono.empty())
                    continue;

                const int available = static_cast<int>(segment.mono.size()) - segment.playbackReadPos;
                const int toCopy = juce::jmax(0, juce::jmin(numSamples - writePos, available));
                if (toCopy <= 0)
                    continue;

                std::copy(segment.mono.begin() + segment.playbackReadPos,
                          segment.mono.begin() + segment.playbackReadPos + toCopy,
                          outputMono.getWritePointer(0) + writePos);
                segment.playbackReadPos += toCopy;
                writePos += toCopy;
            }

            bool allConsumed = true;
            for (const auto& segment : renderedSegments)
            {
                if (segment.playbackReadPos < static_cast<int>(segment.mono.size()))
                {
                    allConsumed = false;
                    break;
                }
            }

            if (allConsumed)
                transferState.store(TransferState::ready);
        }
    }
    else
    {
        // Keep monitoring simple and stable while V2 model pipeline iterates.
        outputMono.copyFrom(0, 0, mono, 0, 0, numSamples);
    }

    for (int ch = 0; ch < numChannels; ++ch)
        buffer.copyFrom(ch, 0, outputMono, 0, 0, numSamples);
}

void VoicerRVCAudioProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    juce::ValueTree state("VOICERSTATE");
    state.setProperty("stateVersion", 4, nullptr);
    state.setProperty("modelPath", loadedModelPath.getFullPathName(), nullptr);
    state.setProperty("modelName", loadedModelName, nullptr);
    state.setProperty("transferArmed", transferArmed.load() ? 1 : 0, nullptr);

    std::vector<RenderSegment> renderedCopy;

    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        for (auto& segment : renderedSegments)
        {
            if (segment.mono.empty())
                continue;

            auto cacheId = segment.cacheId.retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
            if (cacheId.isEmpty())
                cacheId = juce::Uuid().toString().retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");

            segment.cacheId = cacheId;
        }
        renderedCopy = renderedSegments;
    }

    int renderSegmentCount = 0;
    for (const auto& segment : renderedCopy)
    {
        if (segment.mono.empty())
            continue;

        bool wroteCache = false;
        if (segment.cacheId.isNotEmpty())
        {
            const auto cacheFile = getRenderCacheFileForId(segment.cacheId);
            wroteCache = writePcm16MonoToFile(cacheFile, segment.mono);
        }

        juce::ValueTree segmentState("RenderedSegment");
        segmentState.setProperty("cacheId", segment.cacheId, nullptr);
        segmentState.setProperty("renderedStartSamplePos", segment.startSamplePos, nullptr);
        segmentState.setProperty("renderedTimelineValid", segment.timelineValid ? 1 : 0, nullptr);
        segmentState.setProperty("renderedSampleRate",
                                 segment.sampleRate > 1000.0 ? segment.sampleRate : currentSampleRate,
                                 nullptr);
        // Fallback path if cache write fails.
        segmentState.setProperty("renderedAudioB64",
                                 wroteCache ? juce::String{} : encodePcm16MonoToBase64(segment.mono),
                                 nullptr);
        state.appendChild(segmentState, nullptr);
        ++renderSegmentCount;
    }

    state.setProperty("renderSegmentCount", renderSegmentCount, nullptr);
    // Keep legacy keys empty so newer state does not accidentally restore stale single-clip data.
    state.setProperty("renderCacheId", juce::String{}, nullptr);
    state.setProperty("renderedStartSamplePos", 0, nullptr);
    state.setProperty("renderedTimelineValid", 0, nullptr);
    state.setProperty("renderedSampleRate", currentSampleRate, nullptr);
    state.setProperty("renderedAudioB64", juce::String{}, nullptr);

    std::unique_ptr<juce::XmlElement> xml(state.createXml());
    copyXmlToBinary(*xml, destData);
}

void VoicerRVCAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
    if (xmlState == nullptr)
        return;

    auto state = juce::ValueTree::fromXml(*xmlState);
    if (! state.isValid())
        return;

    loadedModelName = state.getProperty("modelName").toString();
    transferArmed.store(static_cast<int>(state.getProperty("transferArmed", 0)) != 0);

    const juce::String modelPath = state.getProperty("modelPath").toString();
    if (modelPath.isNotEmpty())
        loadModel(juce::File(modelPath));

    std::vector<RenderSegment> restoredSegments;

    for (int i = 0; i < state.getNumChildren(); ++i)
    {
        const auto segmentState = state.getChild(i);
        if (! segmentState.hasType("RenderedSegment"))
            continue;

        RenderSegment restored;
        restored.cacheId = segmentState.getProperty("cacheId").toString()
                                .retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");

        bool hasRenderedAudio = false;
        if (restored.cacheId.isNotEmpty())
        {
            const auto cacheFile = getRenderCacheFileForId(restored.cacheId);
            hasRenderedAudio = readPcm16MonoFromFile(cacheFile, restored.mono);
        }

        if (! hasRenderedAudio)
        {
            const auto renderedAudioB64 = segmentState.getProperty("renderedAudioB64").toString();
            hasRenderedAudio = decodePcm16MonoFromBase64(renderedAudioB64, restored.mono);
        }

        if (! hasRenderedAudio || restored.mono.empty())
            continue;

        restored.sampleRate = static_cast<double>(segmentState.getProperty("renderedSampleRate", currentSampleRate));
        if (restored.sampleRate <= 1000.0)
            restored.sampleRate = currentSampleRate;
        restored.startSamplePos = static_cast<juce::int64>(segmentState.getProperty("renderedStartSamplePos", 0));
        restored.timelineValid = static_cast<int>(segmentState.getProperty("renderedTimelineValid", 0)) != 0;
        restored.playbackReadPos = 0;
        restoredSegments.push_back(std::move(restored));
    }

    // Backward compatibility: load legacy single rendered clip if no segment list exists.
    if (restoredSegments.empty())
    {
        std::vector<float> restoredLegacyMono;
        auto legacyCacheId = state.getProperty("renderCacheId").toString()
                                .retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");

        bool hasLegacyAudio = false;
        if (legacyCacheId.isNotEmpty())
        {
            const auto cacheFile = getRenderCacheFileForId(legacyCacheId);
            hasLegacyAudio = readPcm16MonoFromFile(cacheFile, restoredLegacyMono);
        }

        if (! hasLegacyAudio)
        {
            const auto renderedAudioB64 = state.getProperty("renderedAudioB64").toString();
            hasLegacyAudio = decodePcm16MonoFromBase64(renderedAudioB64, restoredLegacyMono);
        }

        if (hasLegacyAudio && ! restoredLegacyMono.empty())
        {
            RenderSegment legacySegment;
            legacySegment.mono = std::move(restoredLegacyMono);
            legacySegment.sampleRate = static_cast<double>(state.getProperty("renderedSampleRate", currentSampleRate));
            if (legacySegment.sampleRate <= 1000.0)
                legacySegment.sampleRate = currentSampleRate;
            legacySegment.startSamplePos = static_cast<juce::int64>(state.getProperty("renderedStartSamplePos", 0));
            legacySegment.timelineValid = static_cast<int>(state.getProperty("renderedTimelineValid", 0)) != 0;
            legacySegment.playbackReadPos = 0;
            legacySegment.cacheId = legacyCacheId;
            restoredSegments.push_back(std::move(legacySegment));
        }
    }

    if (restoredSegments.empty())
    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        renderedSegments.clear();
        transferArmed.store(false);
        transferState.store(TransferState::live);
        setStatusText("Project restored. No cached render found.");
        return;
    }

    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        renderedSegments = std::move(restoredSegments);
        for (auto& segment : renderedSegments)
            segment.playbackReadPos = 0;
    }

    transferArmed.store(true);
    transferState.store(TransferState::ready);
    setStatusText("Project restored. Render(s) ready.");
}

juce::File VoicerRVCAudioProcessor::getModelsRootDirectory() const
{
    return getDefaultModelsDirectory();
}

juce::StringArray VoicerRVCAudioProcessor::getAvailableModelNames() const
{
    juce::StringArray names;
    auto modelFiles = getModelsRootDirectory().findChildFiles(juce::File::findFiles, false, "*");

    for (const auto& f : modelFiles)
    {
        juce::String reason;
        if (! isSupportedModelFile(f, reason))
            continue;

        if (isLocalProfileModelFile(f))
        {
            if (isCompatibleLocalModelFile(f, reason))
                names.add(f.getFileNameWithoutExtension().upToLastOccurrenceOf(".voicer", false, false));
            continue;
        }

        if (isOnnxModelFile(f) && ! isLikelyFeatureEncoderFile(f))
            names.add(f.getFileNameWithoutExtension());
        else if (isPthModelFile(f))
            names.add(f.getFileNameWithoutExtension());
    }

    names.removeDuplicates(false);
    names.sort(true);
    return names;
}

juce::StringArray VoicerRVCAudioProcessor::getRecentModelNames(int maxCount) const
{
    struct NameAndTime
    {
        juce::String name;
        juce::int64 modifiedMs = 0;
    };

    std::map<juce::String, juce::int64> newestByName;
    auto modelFiles = getModelsRootDirectory().findChildFiles(juce::File::findFiles, false, "*");

    for (const auto& f : modelFiles)
    {
        juce::String reason;
        if (! isSupportedModelFile(f, reason))
            continue;

        juce::String modelName;
        if (isLocalProfileModelFile(f))
        {
            if (! isCompatibleLocalModelFile(f, reason))
                continue;
            modelName = f.getFileNameWithoutExtension().upToLastOccurrenceOf(".voicer", false, false);
        }
        else if (isOnnxModelFile(f))
        {
            if (isLikelyFeatureEncoderFile(f))
                continue;
            modelName = f.getFileNameWithoutExtension();
        }
        else if (isPthModelFile(f))
        {
            modelName = f.getFileNameWithoutExtension();
        }

        if (modelName.isEmpty())
            continue;

        const auto modifiedMs = f.getLastModificationTime().toMilliseconds();
        const auto it = newestByName.find(modelName);
        if (it == newestByName.end())
            newestByName[modelName] = modifiedMs;
        else
            it->second = juce::jmax(it->second, modifiedMs);
    }

    std::vector<NameAndTime> entries;
    entries.reserve(newestByName.size());
    for (const auto& pair : newestByName)
        entries.push_back({ pair.first, pair.second });

    std::sort(entries.begin(), entries.end(), [] (const NameAndTime& a, const NameAndTime& b)
    {
        if (a.modifiedMs == b.modifiedMs)
            return a.name.compareIgnoreCase(b.name) < 0;
        return a.modifiedMs > b.modifiedMs;
    });

    juce::StringArray names;
    const int limit = juce::jmax(1, maxCount);
    for (int i = 0; i < static_cast<int>(entries.size()) && i < limit; ++i)
        names.add(entries[static_cast<size_t>(i)].name);

    return names;
}

bool VoicerRVCAudioProcessor::loadModelByName(const juce::String& modelName)
{
    const auto modelsRoot = getModelsRootDirectory();
    const auto profileFile = modelsRoot.getChildFile(modelName + ".voicer.json");
    if (profileFile.existsAsFile())
        return loadModel(profileFile);

    const auto onnxFile = modelsRoot.getChildFile(modelName + ".onnx");
    if (onnxFile.existsAsFile())
        return loadModel(onnxFile);

    const auto pthFile = modelsRoot.getChildFile(modelName + ".pth");
    if (pthFile.existsAsFile())
        return loadModel(pthFile);

    setStatusText("Model load failed: model not found in " + modelsRoot.getFullPathName());
    setModelInfoText("Missing model: " + modelName);
    return false;
}

bool VoicerRVCAudioProcessor::loadModel(const juce::File& file)
{
    juce::String reason;
    if (! isSupportedModelFile(file, reason))
    {
        setStatusText("Model load failed: " + reason);
        setModelInfoText(reason);
        return false;
    }

    const bool wantsOnnx = isOnnxModelFile(file);
    const bool wantsPth = isPthModelFile(file);
    const bool wantsLocalProfile = isLocalProfileModelFile(file);
    if (wantsLocalProfile && ! isCompatibleLocalModelFile(file, reason))
    {
        setStatusText("Model load failed: " + reason);
        setModelInfoText(reason);
        return false;
    }

    auto localFile = file;
    const auto modelsRoot = getModelsRootDirectory();
    if (! localFile.isAChildOf(modelsRoot))
    {
        localFile = modelsRoot.getChildFile(file.getFileName());
        if (localFile.existsAsFile())
            localFile.deleteFile();

        if (! file.copyFileTo(localFile))
        {
            setStatusText("Model load failed: could not import model into local models folder.");
            setModelInfoText("Import failed: " + localFile.getFullPathName());
            return false;
        }
    }

    if (wantsPth)
    {
        const auto sourceIndex = file.withFileExtension("index");
        const auto localIndex = localFile.withFileExtension("index");
        if (sourceIndex.existsAsFile() && sourceIndex != localIndex)
        {
            if (localIndex.existsAsFile())
                localIndex.deleteFile();
            sourceIndex.copyFileTo(localIndex);
        }
    }

    cancelRenderThread();

    auto resetToFallback = [this]()
    {
        activeEngine = voicer::createPassThroughEngine();
        activeEngine->reset(currentSampleRate, getBlockSize());
        loadedModelPath = juce::File {};
        loadedAuxModelPath = juce::File {};
        loadedModelKind = LoadedModelKind::none;
        loadedModelName.clear();
        updateReportedLatency();
    };

    std::unique_ptr<voicer::ModelEngine> candidate;
    if (wantsOnnx)
        candidate = voicer::createRvcOnnxEngine();
    else if (wantsPth)
        candidate = voicer::createRvcPthEngine();
    else
        candidate = voicer::createLocalProfileEngine();

    juce::File selectedAuxModel;
    if (wantsOnnx)
    {
        selectedAuxModel = findBestFeatureEncoderModel(modelsRoot, localFile);
        if (selectedAuxModel.existsAsFile())
            candidate->setAuxModels(selectedAuxModel);
    }
    else if (wantsPth)
    {
        selectedAuxModel = findBestIndexFile(modelsRoot, localFile);
        if (selectedAuxModel.existsAsFile())
            candidate->setAuxModels(selectedAuxModel);
    }

    if (! candidate->loadModel(localFile, currentSampleRate))
    {
        auto error = candidate->getLastError();
        if (wantsOnnx && ! selectedAuxModel.existsAsFile()
            && error.containsIgnoreCase("feature encoder"))
        {
            error += "\nTip: place HuBERT/contentvec ONNX in " + modelsRoot.getFullPathName();
        }
        else if (wantsPth && ! selectedAuxModel.existsAsFile()
                 && error.containsIgnoreCase("index"))
        {
            error += "\nTip: place a matching .index file next to the .pth model.";
        }

        setStatusText("Model load failed: " + error);
        setModelInfoText(error);
        resetToFallback();
        return false;
    }

    candidate->reset(currentSampleRate, getBlockSize());
    const auto modelInfo = candidate->getModelInfo() + " | file=" + localFile.getFullPathName();
    const bool legacyModel = wantsLocalProfile && modelInfo.containsIgnoreCase("legacy=yes");

    if (legacyModel)
    {
        const auto makerScript = modelsRoot.getParentDirectory().getChildFile("tools/run_model_maker.sh");
        setStatusText("Model load failed: legacy model detected. Recreate model with latest Model Maker: "
                      + makerScript.getFullPathName());
        setModelInfoText(modelInfo);
        resetToFallback();
        return false;
    }

    activeEngine = std::move(candidate);
    loadedModelKind = wantsOnnx ? LoadedModelKind::onnxRvc
                      : (wantsPth ? LoadedModelKind::rvcPth : LoadedModelKind::localProfile);
    loadedModelPath = localFile;
    loadedAuxModelPath = selectedAuxModel;
    loadedModelName = wantsOnnx
                        ? localFile.getFileNameWithoutExtension()
                        : (wantsPth
                             ? localFile.getFileNameWithoutExtension()
                             : localFile.getFileNameWithoutExtension().upToLastOccurrenceOf(".voicer", false, false));

    const auto loadPrefix = (file == localFile ? "Loaded " : "Imported and loaded ")
                          + juce::String(wantsOnnx ? "ONNX model: " : (wantsPth ? "RVC PTH model: " : "model: "));
    setStatusText(loadPrefix + loadedModelName);
    juce::String finalModelInfo = modelInfo
                     + (selectedAuxModel.existsAsFile()
                          ? " | aux=" + selectedAuxModel.getFileName()
                          : (wantsOnnx ? " | feature=(none)"
                             : (wantsPth ? " | index=(none)" : "")));
    setModelInfoText(finalModelInfo);
    inputFifo.clear();
    outputFifo.clear();
    updateReportedLatency();
    return true;
}

juce::String VoicerRVCAudioProcessor::getStatusText() const
{
    std::scoped_lock<std::mutex> lock(statusMutex);
    return statusText;
}

juce::String VoicerRVCAudioProcessor::getModelInfoText() const
{
    std::scoped_lock<std::mutex> lock(statusMutex);
    return modelInfoText;
}

juce::String VoicerRVCAudioProcessor::transferStateToString(TransferState state) const
{
    switch (state)
    {
        case TransferState::live: return "Live";
        case TransferState::capturing: return "Capturing";
        case TransferState::rendering: return "Rendering";
        case TransferState::ready: return "Ready";
        case TransferState::playing: return "Playing";
    }

    return "Unknown";
}

juce::String VoicerRVCAudioProcessor::getTransferStateText() const
{
    return transferStateToString(transferState.load())
           + (transferArmed.load() ? " (Armed)" : " (Disarmed)");
}

double VoicerRVCAudioProcessor::getCapturedSeconds() const
{
    std::scoped_lock<std::mutex> lock(transferMutex);
    return static_cast<double>(capturedMono.size()) / currentSampleRate;
}

double VoicerRVCAudioProcessor::getRenderedSeconds() const
{
    std::scoped_lock<std::mutex> lock(transferMutex);
    double totalSeconds = 0.0;
    for (const auto& segment : renderedSegments)
    {
        if (segment.mono.empty())
            continue;

        const auto sr = segment.sampleRate > 1000.0 ? segment.sampleRate : currentSampleRate;
        totalSeconds += static_cast<double>(segment.mono.size()) / sr;
    }

    return totalSeconds;
}

bool VoicerRVCAudioProcessor::launchModelMaker()
{
    const auto toolsDir = getModelsRootDirectory().getParentDirectory().getChildFile("tools");
    const auto launcherScript = toolsDir.getChildFile("run_model_maker.sh");

    if (! launcherScript.existsAsFile())
    {
        setStatusText("Model Maker launch failed: missing launcher script at "
                      + launcherScript.getFullPathName());
        return false;
    }

    const auto scriptPathQuoted = "\"" + launcherScript.getFullPathName() + "\"";
    if (! juce::File("/bin/bash").startAsProcess(scriptPathQuoted))
    {
        setStatusText("Model Maker launch failed: could not start launcher script.");
        return false;
    }

    setStatusText("Launching Model Maker...");
    return true;
}

void VoicerRVCAudioProcessor::startTransfer()
{
    if (! loadedModelPath.existsAsFile())
    {
        setStatusText("Load a model before starting transfer.");
        return;
    }

    if (transferState.load() == TransferState::rendering)
    {
        setStatusText("Render in progress. Wait for completion before starting the next transfer.");
        return;
    }

    if (renderThread.joinable())
        renderThread.join();

    transferArmed.store(true);

    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        capturedMono.clear();
        captureStartSamplePos = 0;
        captureTimelineValid = false;
    }

    juce::int64 hostSamplePos = 0;
    bool hostPlaying = false;
    const bool hasHostPosition = getHostTransportSamplePosition(hostSamplePos, &hostPlaying);
    wasHostPlaying = hostPlaying;

    if (hostPlaying)
    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        captureStartSamplePos = hasHostPosition ? hostSamplePos : 0;
        captureTimelineValid = hasHostPosition;
        transferState.store(TransferState::capturing);
        setStatusText("Transfer armed. Capturing...");
    }
    else
    {
        transferState.store(TransferState::live);
        setStatusText("Transfer armed. Press play in DAW to capture.");
    }
}

void VoicerRVCAudioProcessor::renderCapturedAudioAsync()
{
    if (renderThread.joinable())
        renderThread.join();

    std::vector<float> localCapture;
    juce::File modelPathSnapshot;
    juce::File auxModelPathSnapshot;
    LoadedModelKind modelKindSnapshot = LoadedModelKind::none;
    double sampleRateSnapshot = currentSampleRate;
    juce::int64 captureStartSamplePosSnapshot = 0;
    bool captureTimelineValidSnapshot = false;

    {
        std::scoped_lock<std::mutex> lock(transferMutex);
        localCapture = capturedMono;
        modelPathSnapshot = loadedModelPath;
        auxModelPathSnapshot = loadedAuxModelPath;
        modelKindSnapshot = loadedModelKind;
        captureStartSamplePosSnapshot = captureStartSamplePos;
        captureTimelineValidSnapshot = captureTimelineValid;
    }

    if (localCapture.empty())
    {
        setStatusText("No captured audio to render.");
        return;
    }

    transferState.store(TransferState::rendering);
    setStatusText("Rendering transfer...");
    cancelRender.store(false);

    renderThread = std::thread([this,
                                capture = std::move(localCapture),
                                modelPathSnapshot,
                                auxModelPathSnapshot,
                                modelKindSnapshot,
                                sampleRateSnapshot,
                                captureStartSamplePosSnapshot,
                                captureTimelineValidSnapshot]() mutable
    {
        auto makeRenderEngine = [&]() -> std::unique_ptr<voicer::ModelEngine>
        {
            if (! modelPathSnapshot.existsAsFile())
                return voicer::createPassThroughEngine();

            if (modelKindSnapshot == LoadedModelKind::onnxRvc)
            {
                auto onnxEngine = voicer::createRvcOnnxEngine();
                if (auxModelPathSnapshot.existsAsFile())
                    onnxEngine->setAuxModels(auxModelPathSnapshot);
                return onnxEngine;
            }

            if (modelKindSnapshot == LoadedModelKind::rvcPth)
            {
                auto pthEngine = voicer::createRvcPthEngine();
                if (auxModelPathSnapshot.existsAsFile())
                    pthEngine->setAuxModels(auxModelPathSnapshot);
                return pthEngine;
            }

            if (modelKindSnapshot == LoadedModelKind::localProfile)
                return voicer::createLocalProfileEngine();

            return voicer::createPassThroughEngine();
        };

        auto engine = makeRenderEngine();

        if (! engine->loadModel(modelPathSnapshot, sampleRateSnapshot))
        {
            engine = voicer::createPassThroughEngine();
            engine->loadModel({}, sampleRateSnapshot);
        }

        engine->reset(sampleRateSnapshot, frameSize);
        voicer::ModelEngine::RuntimeOptions runtimeOptions {};
        runtimeOptions.sampleRate = sampleRateSnapshot;
        runtimeOptions.formantShiftSemitones = 0.0f;
        engine->setRuntimeOptions(runtimeOptions);

        std::vector<float> outData;
        outData.reserve(capture.size() + static_cast<size_t>(juce::jmax(0, frameSize)));

        int processedFrames = 0;
        int failedFrames = 0;
        juce::String firstRenderError;

        const bool renderSinglePass = modelKindSnapshot == LoadedModelKind::onnxRvc
                                   || modelKindSnapshot == LoadedModelKind::rvcPth;
        if (renderSinglePass)
        {
            juce::AudioBuffer<float> localIn(1, static_cast<int>(capture.size()));
            juce::AudioBuffer<float> localOut;
            std::copy(capture.begin(), capture.end(), localIn.getWritePointer(0));

            ++processedFrames;
            if (! engine->processFrame(localIn, localOut))
            {
                ++failedFrames;
                firstRenderError = engine->getLastError();
            }
            else if (localOut.getNumChannels() < 1 || localOut.getNumSamples() <= 0)
            {
                ++failedFrames;
                firstRenderError = "Single-pass model returned empty output";
            }
            else
            {
                const int copyCount = juce::jmin(static_cast<int>(capture.size()), localOut.getNumSamples());
                outData.resize(static_cast<size_t>(juce::jmax(0, copyCount)));
                std::copy(localOut.getReadPointer(0),
                          localOut.getReadPointer(0) + copyCount,
                          outData.begin());

                if (copyCount < static_cast<int>(capture.size()))
                    outData.resize(capture.size(), 0.0f);
            }
        }
        else
        {
            std::vector<float> inFifo;
            std::vector<float> overlapAdd(static_cast<size_t>(juce::jmax(1, frameSize)), 0.0f);
            std::vector<float> overlapNorm(static_cast<size_t>(juce::jmax(1, frameSize)), 0.0f);
            std::vector<float> synthWindow(static_cast<size_t>(juce::jmax(1, frameSize)), 1.0f);
            if (frameSize > 1)
            {
                for (int i = 0; i < frameSize; ++i)
                {
                    const auto phase = juce::MathConstants<float>::twoPi * static_cast<float>(i)
                                     / static_cast<float>(frameSize - 1);
                    synthWindow[static_cast<size_t>(i)] = 0.5f - (0.5f * std::cos(phase));
                }
            }

            inFifo.reserve(capture.size() + static_cast<size_t>(juce::jmax(0, frameSize)));
            juce::AudioBuffer<float> localIn(1, frameSize);
            juce::AudioBuffer<float> localOut(1, frameSize);

            inFifo.insert(inFifo.end(), capture.begin(), capture.end());
            inFifo.insert(inFifo.end(), static_cast<size_t>(juce::jmax(0, frameSize)), 0.0f);

            while (static_cast<int>(inFifo.size()) >= frameSize)
            {
                if (cancelRender.load())
                    return;

                std::copy(inFifo.begin(), inFifo.begin() + frameSize, localIn.getWritePointer(0));
                ++processedFrames;

                bool ok = engine->processFrame(localIn, localOut);
                if (! ok)
                {
                    ++failedFrames;
                    if (firstRenderError.isEmpty())
                        firstRenderError = engine->getLastError();
                    localOut.clear();
                }

                const auto* renderedFrame = localOut.getReadPointer(0);
                for (int i = 0; i < frameSize; ++i)
                {
                    const auto idx = static_cast<size_t>(i);
                    const float w = synthWindow[idx];
                    overlapAdd[idx] += renderedFrame[i] * w;
                    overlapNorm[idx] += w * w;
                }

                const auto hop = static_cast<std::ptrdiff_t>(hopSize);
                for (std::ptrdiff_t i = 0; i < hop; ++i)
                {
                    const auto idx = static_cast<size_t>(i);
                    const float norm = juce::jmax(1.0e-6f, overlapNorm[idx]);
                    outData.push_back(overlapAdd[idx] / norm);
                }

                std::move(overlapAdd.begin() + hop,
                          overlapAdd.end(),
                          overlapAdd.begin());
                std::fill(overlapAdd.end() - hop,
                          overlapAdd.end(),
                          0.0f);
                std::move(overlapNorm.begin() + hop,
                          overlapNorm.end(),
                          overlapNorm.begin());
                std::fill(overlapNorm.end() - hop,
                          overlapNorm.end(),
                          0.0f);
                inFifo.erase(inFifo.begin(), inFifo.begin() + hopSize);
            }
        }

        if (outData.size() > capture.size())
            outData.resize(capture.size());

        auto calcRms = [] (const std::vector<float>& data) -> float
        {
            if (data.empty())
                return 0.0f;

            double sum = 0.0;
            for (const auto v : data)
                sum += static_cast<double>(v) * static_cast<double>(v);

            return static_cast<float>(std::sqrt(sum / static_cast<double>(data.size())));
        };

        bool usedFallbackAudio = false;
        bool usedSafetyGain = false;
        const auto inRms = calcRms(capture);
        auto outRms = calcRms(outData);
        if (processedFrames > 0 && failedFrames == processedFrames)
        {
            outData = capture;
            usedFallbackAudio = true;
            outRms = inRms;
            if (firstRenderError.isEmpty())
                firstRenderError = "all processed frames failed";
        }
        else
        {
            if (outRms < 1.0e-5f)
            {
                outData = capture;
                usedFallbackAudio = true;
                outRms = inRms;
                if (firstRenderError.isEmpty())
                    firstRenderError = "rendered output energy too low";
            }
            else
            {
                if (inRms > 1.0e-5f)
                {
                    const auto makeup = juce::jlimit(0.5f, 48.0f, inRms / outRms);
                    for (auto& s : outData)
                        s = juce::jlimit(-1.0f, 1.0f, s * makeup);
                    outRms = calcRms(outData);

                    if (outRms < (inRms * 0.05f))
                    {
                        const auto extraGain = juce::jlimit(1.0f, 12.0f, (inRms * 0.22f) / juce::jmax(1.0e-6f, outRms));
                        for (auto& s : outData)
                            s = juce::jlimit(-1.0f, 1.0f, s * extraGain);

                        usedSafetyGain = true;
                        outRms = calcRms(outData);
                    }
                }
            }
        }

        int totalRenderedClips = 0;
        {
            std::scoped_lock<std::mutex> lock(transferMutex);
            RenderSegment segment;
            segment.mono = std::move(outData);
            segment.sampleRate = sampleRateSnapshot;
            segment.playbackReadPos = 0;
            segment.startSamplePos = captureStartSamplePosSnapshot;
            segment.timelineValid = captureTimelineValidSnapshot;
            segment.cacheId = juce::Uuid().toString().retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_");
            renderedSegments.push_back(std::move(segment));
            totalRenderedClips = static_cast<int>(renderedSegments.size());
        }

        transferState.store(TransferState::ready);

        if (usedFallbackAudio)
        {
            const auto reason = firstRenderError.isNotEmpty() ? firstRenderError : juce::String("model processing failed");
            setStatusText("Render fallback to dry | reason=" + reason
                          + " | frames=" + juce::String(processedFrames)
                          + " fail=" + juce::String(failedFrames)
                          + " | inRms=" + juce::String(inRms, 4)
                          + " outRms=" + juce::String(outRms, 4)
                          + " | clips=" + juce::String(totalRenderedClips));
        }
        else if (failedFrames > 0)
        {
            setStatusText("Render complete (partial failures) | frames=" + juce::String(processedFrames)
                          + " fail=" + juce::String(failedFrames)
                          + " | inRms=" + juce::String(inRms, 4)
                          + " outRms=" + juce::String(outRms, 4)
                          + (usedSafetyGain ? " | safetyGain=on" : "")
                          + " | clips=" + juce::String(totalRenderedClips)
                          + " | auto-play on next DAW play");
        }
        else
        {
            setStatusText("Render complete | frames=" + juce::String(processedFrames)
                          + " | inRms=" + juce::String(inRms, 4)
                          + " outRms=" + juce::String(outRms, 4)
                          + (usedSafetyGain ? " | safetyGain=on" : "")
                          + " | clips=" + juce::String(totalRenderedClips)
                          + " | auto-play on next DAW play");
        }
    });
}

void VoicerRVCAudioProcessor::cancelRenderThread()
{
    cancelRender.store(true);

    if (renderThread.joinable())
        renderThread.join();

    cancelRender.store(false);

    if (transferState.load() == TransferState::rendering)
        transferState.store(TransferState::live);
}

void VoicerRVCAudioProcessor::setStatusText(const juce::String& text)
{
    std::scoped_lock<std::mutex> lock(statusMutex);
    statusText = text;
}

void VoicerRVCAudioProcessor::setModelInfoText(const juce::String& text)
{
    std::scoped_lock<std::mutex> lock(statusMutex);
    modelInfoText = text;
}

void VoicerRVCAudioProcessor::updateReportedLatency()
{
    setLatencySamples(0);
}

juce::AudioProcessorEditor* VoicerRVCAudioProcessor::createEditor()
{
    return new VoicerRVCAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new VoicerRVCAudioProcessor();
}
