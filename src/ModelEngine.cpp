#include "ModelEngine.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#if VOICER_USE_ONNX_RUNTIME
#include <onnxruntime/onnxruntime_cxx_api.h>
#endif

namespace voicer
{
class PassThroughEngine final : public ModelEngine
{
public:
    bool loadModel(const juce::File&, double) override
    {
        lastError.clear();
        return true;
    }

    void reset(double, int) override {}
    void setRuntimeOptions(const RuntimeOptions&) override {}

    bool processFrame(const juce::AudioBuffer<float>& in,
                      juce::AudioBuffer<float>& out) override
    {
        out.makeCopyOf(in, true);
        return true;
    }

    int getAlgorithmicLatencySamples() const override { return 0; }
    juce::String getName() const override { return "PassThrough"; }
    juce::String getLastError() const override { return lastError; }
    juce::String getModelInfo() const override { return "Pass-through engine"; }

private:
    juce::String lastError;
};

class LocalProfileEngine final : public ModelEngine
{
public:
    LocalProfileEngine()
        : fft(fftOrder),
          window(fftSize, juce::dsp::WindowingFunction<float>::hann, false)
    {
        gains.fill(1.0f);
        sourceMag.fill(0.0f);
        sourcePhase.fill(0.0f);
        sourceEnv.fill(1.0e-4f);
        prevOutMag.fill(0.0f);
        fftData.resize(static_cast<size_t>(2 * fftSize), 0.0f);
        lastError.clear();
    }

    bool loadModel(const juce::File& file, double sr) override
    {
        sampleRate = sr;
        modelFile = file;
        clearPostNet();
        modelFormat = "unknown";
        schemaVersion = 0;
        isLegacyModel = false;

        if (! file.existsAsFile())
        {
            lastError = "Model file not found.";
            return false;
        }

        const auto text = file.loadFileAsString();
        const auto parsed = juce::JSON::parse(text);
        if (! parsed.isObject())
        {
            lastError = "Invalid model JSON.";
            return false;
        }

        const auto* obj = parsed.getDynamicObject();
        if (obj == nullptr)
        {
            lastError = "Invalid model object.";
            return false;
        }

        const auto format = obj->getProperty("format").toString();
        modelFormat = format;
        if (format != "voicer_profile_v1"
            && format != "voicer_profile_v2"
            && format != "voicer_profile_v3"
            && format != "voicer_profile_v4")
        {
            lastError = "Unsupported model format: " + format;
            return false;
        }
        if (obj->hasProperty("schemaVersion"))
        {
            schemaVersion = static_cast<int>(obj->getProperty("schemaVersion"));
        }
        else if (format == "voicer_profile_v4")
        {
            schemaVersion = 4;
        }
        else if (format == "voicer_profile_v3")
        {
            schemaVersion = 3;
        }
        else if (format == "voicer_profile_v2")
        {
            schemaVersion = 2;
        }
        else
        {
            schemaVersion = 1;
        }
        isLegacyModel = schemaVersion < 4;

        const auto gainsVar = obj->getProperty("gains");
        if (! gainsVar.isArray())
        {
            lastError = "Model is missing gains array.";
            return false;
        }

        const auto* arr = gainsVar.getArray();
        if (arr == nullptr || arr->isEmpty())
        {
            lastError = "Model gains array is empty.";
            return false;
        }

        gains.fill(1.0f);
        const int usable = juce::jmin<int>(numBins, static_cast<int>(arr->size()));
        for (int i = 0; i < usable; ++i)
            gains[static_cast<size_t>(i)] = juce::jlimit(0.20f, 4.00f, static_cast<float>((*arr)[static_cast<size_t>(i)]));

        modelName = obj->getProperty("name").toString();
        if (modelName.isEmpty())
            modelName = file.getFileNameWithoutExtension();

        const auto rmsInVar = obj->hasProperty("datasetRmsIn") ? obj->getProperty("datasetRmsIn") : juce::var(0.1);
        const auto rmsOutVar = obj->hasProperty("datasetRmsOut") ? obj->getProperty("datasetRmsOut") : juce::var(0.1);
        const auto rmsIn = static_cast<float>(static_cast<double>(rmsInVar));
        const auto rmsOut = static_cast<float>(static_cast<double>(rmsOutVar));
        outputGain = (rmsIn > 1.0e-4f && rmsOut > 1.0e-4f) ? juce::jlimit(0.25f, 4.0f, rmsOut / rmsIn) : 1.0f;

        const auto centroidVar = obj->hasProperty("targetCentroidBin")
                                    ? obj->getProperty("targetCentroidBin")
                                    : juce::var(0.22 * static_cast<double>(numBins));
        targetCentroidBin = static_cast<float>(static_cast<double>(centroidVar));
        targetCentroidBin = juce::jlimit(2.0f, static_cast<float>(numBins - 2), targetCentroidBin);

        datasetSeconds = obj->hasProperty("datasetSeconds")
                           ? static_cast<double>(obj->getProperty("datasetSeconds"))
                           : 0.0;
        if (datasetSeconds <= 0.0)
            isLegacyModel = true;

        if (obj->hasProperty("postnet"))
        {
            const auto postVar = obj->getProperty("postnet");
            if (postVar.isObject())
            {
                const auto* postObj = postVar.getDynamicObject();
                if (postObj != nullptr)
                {
                    auto getPostProp = [postObj] (const juce::Identifier& id, const juce::var& fallback) -> juce::var
                    {
                        return postObj->hasProperty(id) ? postObj->getProperty(id) : fallback;
                    };

                    const int inputSize = static_cast<int>(getPostProp("inputSize", 0));
                    const int hiddenSize = static_cast<int>(getPostProp("hiddenSize", 0));
                    const bool postEnabled = static_cast<int>(getPostProp("enabled", 0)) != 0;

                    if (postEnabled && inputSize == postNetInputSize && hiddenSize > 0 && hiddenSize <= postNetMaxHiddenSize)
                    {
                        const auto w1Var = postObj->getProperty("w1");
                        const auto b1Var = postObj->getProperty("b1");
                        const auto w2Var = postObj->getProperty("w2");
                        const auto* w1Rows = w1Var.getArray();
                        const auto* b1Arr = b1Var.getArray();
                        const auto* w2Arr = w2Var.getArray();

                        std::vector<std::array<float, postNetInputSize>> parsedW1(static_cast<size_t>(hiddenSize));
                        std::vector<float> parsedB1(static_cast<size_t>(hiddenSize), 0.0f);
                        std::vector<float> parsedW2(static_cast<size_t>(hiddenSize), 0.0f);

                        bool valid = w1Rows != nullptr
                                    && b1Arr != nullptr
                                    && w2Arr != nullptr
                                    && static_cast<int>(w1Rows->size()) == hiddenSize
                                    && static_cast<int>(b1Arr->size()) == hiddenSize
                                    && static_cast<int>(w2Arr->size()) == hiddenSize;

                        if (valid)
                        {
                            for (int h = 0; h < hiddenSize; ++h)
                            {
                                const auto rowVar = (*w1Rows)[static_cast<size_t>(h)];
                                const auto* row = rowVar.getArray();
                                if (row == nullptr || static_cast<int>(row->size()) != postNetInputSize)
                                {
                                    valid = false;
                                    break;
                                }

                                for (int i = 0; i < postNetInputSize; ++i)
                                    parsedW1[static_cast<size_t>(h)][static_cast<size_t>(i)] = static_cast<float>(static_cast<double>((*row)[static_cast<size_t>(i)]));

                                parsedB1[static_cast<size_t>(h)] = static_cast<float>(static_cast<double>((*b1Arr)[static_cast<size_t>(h)]));
                                parsedW2[static_cast<size_t>(h)] = static_cast<float>(static_cast<double>((*w2Arr)[static_cast<size_t>(h)]));
                            }
                        }

                        if (valid)
                        {
                            postNetHiddenSize = hiddenSize;
                            postNetW1 = std::move(parsedW1);
                            postNetB1 = std::move(parsedB1);
                            postNetW2 = std::move(parsedW2);
                            postNetB2 = static_cast<float>(static_cast<double>(getPostProp("b2", 0.0)));
                            postNetTrainLoss = static_cast<float>(static_cast<double>(getPostProp("trainLoss", 0.0)));
                            postNetTrainSamples = static_cast<int>(getPostProp("trainSamples", 0));
                            postNetEnabled = true;
                        }
                    }
                }
            }
        }
        if (! postNetEnabled)
            isLegacyModel = true;

        warpRatioSmoothed = 1.0f;
        lastWarpRatio = 1.0f;
        prevOutMag.fill(0.0f);
        postPrevIn = 0.0f;

        lastError.clear();
        return true;
    }

    void reset(double sr, int) override
    {
        sampleRate = sr;
        warpRatioSmoothed = 1.0f;
        lastWarpRatio = 1.0f;
        prevOutMag.fill(0.0f);
        postPrevIn = 0.0f;
    }

    void setRuntimeOptions(const RuntimeOptions& options) override
    {
        runtimeOptions = options;
    }

    bool processFrame(const juce::AudioBuffer<float>& in,
                      juce::AudioBuffer<float>& out) override
    {
        const int frameSamples = in.getNumSamples();
        if (in.getNumChannels() < 1 || frameSamples <= 0)
        {
            out.clear();
            return false;
        }

        out.setSize(1, frameSamples, false, false, true);
        out.clear();

        std::fill(fftData.begin(), fftData.end(), 0.0f);
        const auto* src = in.getReadPointer(0);
        const int copyCount = juce::jmin(frameSamples, fftSize);
        std::copy(src, src + copyCount, fftData.begin());
        window.multiplyWithWindowingTable(fftData.data(), static_cast<size_t>(fftSize));

        fft.performRealOnlyForwardTransform(fftData.data());

        double centroidNum = 0.0;
        double centroidDen = 0.0;
        for (int bin = 0; bin < numBins; ++bin)
        {
            const int reIdx = 2 * bin;
            const int imIdx = reIdx + 1;
            const float re = fftData[static_cast<size_t>(reIdx)];
            const float im = fftData[static_cast<size_t>(imIdx)];

            const float mag = std::sqrt((re * re) + (im * im)) + 1.0e-8f;
            sourceMag[static_cast<size_t>(bin)] = mag;
            sourcePhase[static_cast<size_t>(bin)] = std::atan2(im, re);
            centroidNum += static_cast<double>(bin) * static_cast<double>(mag);
            centroidDen += static_cast<double>(mag);
        }

        constexpr int envRadius = 12;
        for (int bin = 0; bin < numBins; ++bin)
        {
            const int start = juce::jmax(0, bin - envRadius);
            const int end = juce::jmin(numBins - 1, bin + envRadius);
            double sum = 0.0;
            for (int i = start; i <= end; ++i)
                sum += sourceMag[static_cast<size_t>(i)];

            const double avg = sum / static_cast<double>(end - start + 1);
            sourceEnv[static_cast<size_t>(bin)] = juce::jmax(1.0e-5f, static_cast<float>(avg));
        }

        const float formantShift = juce::jlimit(-4.0f, 4.0f, runtimeOptions.formantShiftSemitones);
        const float formantFactor = std::pow(2.0f, formantShift / 12.0f);
        const float effectiveTargetCentroid = juce::jlimit(2.0f,
                                                           static_cast<float>(numBins - 2),
                                                           targetCentroidBin * formantFactor);

        const float sourceCentroid = centroidDen > 1.0e-8
                                       ? static_cast<float>(centroidNum / centroidDen)
                                       : effectiveTargetCentroid;
        const float centroidRatio = effectiveTargetCentroid / juce::jmax(2.0f, sourceCentroid);
        const float desiredWarp = juce::jlimit(0.70f, 1.42f, std::pow(centroidRatio, 1.12f));
        warpRatioSmoothed = (0.88f * warpRatioSmoothed) + (0.12f * desiredWarp);
        lastWarpRatio = warpRatioSmoothed;

        const float targetNorm = effectiveTargetCentroid / static_cast<float>(numBins);
        const float tilt = juce::jlimit(0.75f, 1.35f, 0.9f + 1.2f * (targetNorm - 0.25f));
        const float sourceMagMean = static_cast<float>(centroidDen / static_cast<double>(numBins));
        constexpr float timbreStrength = 0.55f;

        std::fill(fftData.begin(), fftData.end(), 0.0f);
        for (int bin = 0; bin < numBins; ++bin)
        {
            const float srcBinFloat = juce::jlimit(0.0f,
                                                   static_cast<float>(numBins - 1),
                                                   static_cast<float>(bin) / warpRatioSmoothed);
            const int lo = juce::jlimit(0, numBins - 1, static_cast<int>(std::floor(srcBinFloat)));
            const int hi = juce::jmin(numBins - 1, lo + 1);
            const float frac = srcBinFloat - static_cast<float>(lo);

            const float warpedEnv = juce::jmap(frac,
                                               sourceEnv[static_cast<size_t>(lo)],
                                               sourceEnv[static_cast<size_t>(hi)]);
            const float sourceEnvAtBin = sourceEnv[static_cast<size_t>(bin)];
            const float residual = std::pow(sourceMag[static_cast<size_t>(bin)] / juce::jmax(1.0e-5f, sourceEnvAtBin), 0.72f);

            const float binNorm = static_cast<float>(bin) / static_cast<float>(numBins - 1);
            const float tiltGain = juce::jlimit(0.5f, 1.6f, 1.0f + ((tilt - 1.0f) * binNorm));
            const float g = gains[static_cast<size_t>(bin)];
            const float gStrong = std::pow(juce::jlimit(0.2f, 4.0f, g), 1.10f);

            const float detailedMag = warpedEnv * residual * gStrong * tiltGain;
            const float templateMag = juce::jmax(1.0e-6f, sourceMagMean * gStrong * (0.65f + (0.9f * binNorm)));
            const float convertedMag = juce::jmap(0.35f, detailedMag, templateMag);
            const float targetMag = juce::jmap(timbreStrength, sourceMag[static_cast<size_t>(bin)], convertedMag);
            const float smoothedMag = (0.65f * prevOutMag[static_cast<size_t>(bin)]) + (0.35f * targetMag);
            prevOutMag[static_cast<size_t>(bin)] = smoothedMag;

            const float phase = sourcePhase[static_cast<size_t>(bin)];
            const float re = smoothedMag * std::cos(phase);
            const float im = smoothedMag * std::sin(phase);

            const int reIdx = 2 * bin;
            const int imIdx = reIdx + 1;
            fftData[static_cast<size_t>(reIdx)] = re;
            if (imIdx < static_cast<int>(fftData.size()))
                fftData[static_cast<size_t>(imIdx)] = im;
        }

        fft.performRealOnlyInverseTransform(fftData.data());

        auto* dst = out.getWritePointer(0);
        float preEnergy = 0.0f;
        float postEnergy = 0.0f;
        for (int i = 0; i < copyCount; ++i)
        {
            const float sample = (fftData[static_cast<size_t>(i)] / static_cast<float>(fftSize)) * outputGain;
            const float base = std::tanh(sample * 1.02f);

            if (postNetEnabled)
            {
                const std::array<float, postNetInputSize> x
                {
                    base,
                    base - postPrevIn,
                    std::abs(base),
                    postPrevIn
                };

                float sum = postNetB2;
                for (int h = 0; h < postNetHiddenSize; ++h)
                {
                    float hiddenAcc = postNetB1[static_cast<size_t>(h)];
                    for (int j = 0; j < postNetInputSize; ++j)
                        hiddenAcc += postNetW1[static_cast<size_t>(h)][static_cast<size_t>(j)] * x[static_cast<size_t>(j)];

                    const float hidden = std::tanh(hiddenAcc);
                    sum += postNetW2[static_cast<size_t>(h)] * hidden;
                }

                const float predictedResidual = std::tanh(sum);
                const float delta = juce::jlimit(-0.22f, 0.22f, predictedResidual * 0.55f);
                const float corrected = juce::jlimit(-1.0f, 1.0f, base + delta);
                postPrevIn = base;
                dst[i] = corrected;
            }
            else
            {
                dst[i] = std::tanh(sample * 1.05f);
            }

            preEnergy += base * base;
            postEnergy += dst[i] * dst[i];
        }

        if (postNetEnabled && postEnergy > 1.0e-7f && preEnergy > 1.0e-7f)
        {
            const float matchGain = juce::jlimit(0.85f, 6.0f, std::sqrt((preEnergy * 0.95f) / postEnergy));
            if (std::abs(matchGain - 1.0f) > 0.04f)
            {
                for (int i = 0; i < copyCount; ++i)
                    dst[i] = juce::jlimit(-1.0f, 1.0f, dst[i] * matchGain);
            }
        }

        return true;
    }

    int getAlgorithmicLatencySamples() const override
    {
        return 0;
    }

    juce::String getName() const override
    {
        return "LocalProfile";
    }

    juce::String getLastError() const override
    {
        return lastError;
    }

    juce::String getModelInfo() const override
    {
        return "Local model: " + modelName
               + " (" + modelFile.getFileName() + ")"
               + " | fmt=" + modelFormat + "/s" + juce::String(schemaVersion)
               + " | centroidBin=" + juce::String(targetCentroidBin, 1)
               + " | warp=" + juce::String(lastWarpRatio, 2)
               + " | data=" + juce::String(datasetSeconds, 1) + "s"
               + " | postnet=" + juce::String(postNetEnabled ? "on" : "off")
               + (postNetEnabled
                    ? "[" + juce::String(postNetHiddenSize) + "h,"
                      + juce::String(postNetTrainSamples) + "s,"
                      + juce::String(postNetTrainLoss, 5) + "]"
                    : "")
               + (isLegacyModel ? " | legacy=yes" : " | legacy=no");
    }

private:
    static constexpr int fftOrder = 12;
    static constexpr int fftSize = 1 << fftOrder;
    static constexpr int numBins = fftSize / 2 + 1;
    static constexpr int postNetInputSize = 4;
    static constexpr int postNetMaxHiddenSize = 64;

    void clearPostNet()
    {
        postNetEnabled = false;
        postNetTrainLoss = 0.0f;
        postNetTrainSamples = 0;
        postNetHiddenSize = 0;
        postNetB2 = 0.0f;
        postPrevIn = 0.0f;
        postNetW1.clear();
        postNetB1.clear();
        postNetW2.clear();
    }

    juce::File modelFile;
    juce::String modelName;
    juce::String lastError;
    juce::String modelFormat = "unknown";
    int schemaVersion = 0;
    bool isLegacyModel = false;
    double sampleRate = 44100.0;
    RuntimeOptions runtimeOptions {};
    float outputGain = 1.0f;
    float targetCentroidBin = static_cast<float>(numBins) * 0.22f;
    float warpRatioSmoothed = 1.0f;
    float lastWarpRatio = 1.0f;
    double datasetSeconds = 0.0;
    bool postNetEnabled = false;
    float postNetTrainLoss = 0.0f;
    int postNetTrainSamples = 0;
    int postNetHiddenSize = 0;
    std::vector<std::array<float, postNetInputSize>> postNetW1;
    std::vector<float> postNetB1;
    std::vector<float> postNetW2;
    float postNetB2 = 0.0f;
    float postPrevIn = 0.0f;

    juce::dsp::FFT fft;
    juce::dsp::WindowingFunction<float> window;
    std::array<float, numBins> gains {};
    std::array<float, numBins> sourceMag {};
    std::array<float, numBins> sourcePhase {};
    std::array<float, numBins> sourceEnv {};
    std::array<float, numBins> prevOutMag {};
    std::vector<float> fftData;
};

class RvcOnnxEngine final : public ModelEngine
{
public:
    void setAuxModels(const juce::File& featureEncoderModel) override
    {
        featureModelFile = featureEncoderModel;
    }

    bool loadModel(const juce::File& file, double sr) override
    {
        modelFile = file;
        sampleRate = sr;

#if VOICER_USE_ONNX_RUNTIME
        if (! modelFile.existsAsFile())
        {
            lastError = "Model file does not exist.";
            isReady = false;
            modelInfo = lastError;
            return false;
        }

        try
        {
            if (! env)
                env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "voicer_rvc");

            sessionOptions = Ort::SessionOptions();
            sessionOptions.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_EXTENDED);
            sessionOptions.SetIntraOpNumThreads(1);
            sessionOptions.SetInterOpNumThreads(1);

           #if JUCE_WINDOWS
            session = std::make_unique<Ort::Session>(*env, modelFile.getFullPathName().toWideCharPointer(), sessionOptions);
           #else
            const auto path = modelFile.getFullPathName().toStdString();
            session = std::make_unique<Ort::Session>(*env, path.c_str(), sessionOptions);
           #endif

            Ort::AllocatorWithDefaultOptions allocator;
            const size_t inputCount = session->GetInputCount();
            const size_t outputCount = session->GetOutputCount();

            if (inputCount == 0 || outputCount == 0)
            {
                lastError = "Invalid ONNX graph: missing input or output nodes.";
                isReady = false;
                modelInfo = lastError;
                return false;
            }

            inputMetas.clear();
            outputNamesStorage.clear();
            outputNames.clear();

            for (size_t i = 0; i < inputCount; ++i)
            {
                auto name = session->GetInputNameAllocated(i, allocator);
                auto typeInfo = session->GetInputTypeInfo(i);

                InputMeta meta;
                meta.name = name.get();
                meta.role = classifyInput(meta.name);
                meta.onnxType = typeInfo.GetONNXType();

                if (meta.onnxType == ONNX_TYPE_TENSOR)
                {
                    auto tensorInfo = typeInfo.GetTensorTypeAndShapeInfo();
                    meta.type = tensorInfo.GetElementType();
                    meta.shape = tensorInfo.GetShape();
                }

                // Some exported VC graphs expose raw 16k input with undefined metadata.
                if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED
                    && juce::String(meta.name).toLowerCase().contains("16k"))
                {
                    meta.type = ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16;
                }

                if (meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8
                    && meta.type != ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32)
                {
                    lastError = "Unsupported ONNX input type for input: " + juce::String(meta.name)
                                + " (onnxType=" + juce::String(static_cast<int>(meta.onnxType))
                                + ", tensorType=" + juce::String(static_cast<int>(meta.type)) + ")";
                    isReady = false;
                    modelInfo = lastError;
                    return false;
                }

                inputMetas.push_back(std::move(meta));
            }

            selectedOutputSlot = 0;
            bool foundSupportedOutput = false;
            juce::StringArray outputDiagnostics;

            for (size_t i = 0; i < outputCount; ++i)
            {
                auto name = session->GetOutputNameAllocated(i, allocator);
                outputNamesStorage.emplace_back(name.get());

                const auto typeInfo = session->GetOutputTypeInfo(i);
                const auto onnxType = typeInfo.GetONNXType();

                juce::String diag = juce::String(name.get()) + ": onnxType="
                                  + juce::String(static_cast<int>(onnxType));

                if (onnxType == ONNX_TYPE_TENSOR)
                {
                    const auto tensorInfo = typeInfo.GetTensorTypeAndShapeInfo();
                    const auto outputType = tensorInfo.GetElementType();
                    diag += ", tensorType=" + juce::String(static_cast<int>(outputType));

                    if (! foundSupportedOutput && isSupportedTensorType(outputType))
                    {
                        selectedOutputSlot = i;
                        foundSupportedOutput = true;
                    }
                }

                outputDiagnostics.add(diag);
            }

            for (auto& s : outputNamesStorage)
                outputNames.push_back(s.c_str());

            hasAudioInput = false;
            hasUnitsInput = false;
            hasF0Input = false;
            hasSpeakerInput = false;

            for (const auto& meta : inputMetas)
            {
                hasAudioInput = hasAudioInput || (meta.role == InputRole::audio);
                hasUnitsInput = hasUnitsInput || (meta.role == InputRole::units);
                hasF0Input = hasF0Input || (meta.role == InputRole::f0);
                hasSpeakerInput = hasSpeakerInput || (meta.role == InputRole::speaker);
            }

            useFeaturePipeline = hasUnitsInput || hasF0Input;
            if (useFeaturePipeline)
            {
                if (! initialiseFeatureExtractor())
                {
                    isReady = false;
                    modelInfo = lastError;
                    return false;
                }
            }
            else
            {
                featureSession.reset();
                currentUnits.clear();
                currentF0Hz.clear();
                currentF0Coarse.clear();
            }

            if (! foundSupportedOutput)
            {
                lastError = "Unsupported ONNX output type. Outputs: " + outputDiagnostics.joinIntoString(" | ");
                isReady = false;
                modelInfo = lastError;
                return false;
            }

            isReady = true;
            lastError.clear();
            modelInfo = buildModelInfoText();
            return true;
        }
        catch (const std::exception& e)
        {
            lastError = "ONNX load failed: " + juce::String(e.what());
            isReady = false;
            modelInfo.clear();
            return false;
        }
#else
        juce::ignoreUnused(file, sr);
        isReady = false;
        lastError = "Built without ONNX Runtime (set VOICER_USE_ONNX_RUNTIME=ON).";
        modelInfo = lastError;
        return false;
#endif
    }

    void reset(double sr, int) override
    {
        sampleRate = sr;
    }

    void setRuntimeOptions(const RuntimeOptions& options) override
    {
        runtimeOptions = options;
    }

    bool processFrame(const juce::AudioBuffer<float>& in,
                      juce::AudioBuffer<float>& out) override
    {
#if VOICER_USE_ONNX_RUNTIME
        if (! isReady || session == nullptr)
        {
            out.clear();
            return false;
        }

        const int frameSamples = in.getNumSamples();
        if (in.getNumChannels() < 1 || frameSamples <= 0)
        {
            out.clear();
            return false;
        }

        const auto* src = in.getReadPointer(0);
        const double effectiveSampleRate = sampleRate > 1000.0 ? sampleRate
                                         : (runtimeOptions.sampleRate > 1000.0 ? runtimeOptions.sampleRate : 44100.0);
        const int resampled16kSamples = juce::jmax(1, juce::roundToInt((static_cast<double>(frameSamples) * 16000.0)
                                                                        / effectiveSampleRate));
        const int unitFrames = juce::jmax(1, juce::roundToInt(static_cast<double>(resampled16kSamples) / 320.0));
        const int f0Frames = juce::jmax(1, juce::roundToInt(static_cast<double>(resampled16kSamples) / 160.0));

        if (useFeaturePipeline)
        {
            if (! prepareFrameFeatures(src, frameSamples, unitFrames, f0Frames))
            {
                out.clear();
                return false;
            }
        }

        std::vector<std::vector<float>> floatInputs;
        std::vector<std::vector<double>> doubleInputs;
        std::vector<std::vector<Ort::Float16_t>> float16Inputs;
        std::vector<std::vector<Ort::BFloat16_t>> bfloat16Inputs;
        std::vector<std::vector<int64_t>> int64Inputs;
        std::vector<std::vector<int32_t>> int32Inputs;
        std::vector<std::vector<int16_t>> int16Inputs;
        std::vector<std::vector<int8_t>> int8Inputs;
        std::vector<std::vector<uint64_t>> uint64Inputs;
        std::vector<std::vector<uint16_t>> uint16Inputs;
        std::vector<std::vector<uint8_t>> uint8Inputs;
        std::vector<std::vector<uint32_t>> uint32Inputs;
        std::vector<Ort::Value> inputTensors;
        std::vector<const char*> inputNames;

        floatInputs.resize(inputMetas.size());
        doubleInputs.resize(inputMetas.size());
        float16Inputs.resize(inputMetas.size());
        bfloat16Inputs.resize(inputMetas.size());
        int64Inputs.resize(inputMetas.size());
        int32Inputs.resize(inputMetas.size());
        int16Inputs.resize(inputMetas.size());
        int8Inputs.resize(inputMetas.size());
        uint64Inputs.resize(inputMetas.size());
        uint16Inputs.resize(inputMetas.size());
        uint8Inputs.resize(inputMetas.size());
        uint32Inputs.resize(inputMetas.size());
        inputTensors.reserve(inputMetas.size());
        inputNames.reserve(inputMetas.size());

        auto memInfo = Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeDefault);

        for (size_t i = 0; i < inputMetas.size(); ++i)
        {
            const auto& meta = inputMetas[i];
            auto runtimeShape = buildRuntimeShape(meta, frameSamples, unitFrames, f0Frames);
            const size_t elementCount = getElementCount(runtimeShape);

            inputNames.push_back(meta.name.c_str());

            if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
            {
                auto& buffer = floatInputs[i];
                buffer.assign(elementCount, 0.0f);
                fillFloatInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<float>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE)
            {
                auto& buffer = doubleInputs[i];
                buffer.assign(elementCount, 0.0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<double>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16)
            {
                auto& buffer = float16Inputs[i];
                buffer.assign(elementCount, Ort::Float16_t {});
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<Ort::Float16_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16)
            {
                auto& buffer = bfloat16Inputs[i];
                buffer.assign(elementCount, Ort::BFloat16_t {});
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<Ort::BFloat16_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64)
            {
                auto& buffer = int64Inputs[i];
                buffer.assign(elementCount, 0);
                fillInt64Input(meta, buffer, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<int64_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32)
            {
                auto& buffer = int32Inputs[i];
                buffer.assign(elementCount, 0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<int32_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16)
            {
                auto& buffer = int16Inputs[i];
                buffer.assign(elementCount, 0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<int16_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8)
            {
                auto& buffer = int8Inputs[i];
                buffer.assign(elementCount, 0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<int8_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64)
            {
                auto& buffer = uint64Inputs[i];
                buffer.assign(elementCount, 0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<uint64_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16)
            {
                auto& buffer = uint16Inputs[i];
                buffer.assign(elementCount, 0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<uint16_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8)
            {
                auto& buffer = uint8Inputs[i];
                buffer.assign(elementCount, 0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<uint8_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else if (meta.type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32)
            {
                auto& buffer = uint32Inputs[i];
                buffer.assign(elementCount, 0);
                fillNumericInput(meta, buffer, src, frameSamples, unitFrames, f0Frames);

                inputTensors.push_back(Ort::Value::CreateTensor<uint32_t>(
                    memInfo,
                    buffer.data(),
                    buffer.size(),
                    runtimeShape.data(),
                    runtimeShape.size()));
            }
            else
            {
                out.clear();
                lastError = "Unsupported ONNX input type at runtime for input: " + juce::String(meta.name);
                return false;
            }
        }

        try
        {
            auto outputValues = session->Run(
                Ort::RunOptions { nullptr },
                inputNames.data(),
                inputTensors.data(),
                inputTensors.size(),
                &outputNames[selectedOutputSlot],
                1);

            if (outputValues.empty() || ! outputValues[0].IsTensor())
            {
                out.clear();
                return false;
            }

            const auto outInfo = outputValues[0].GetTensorTypeAndShapeInfo();
            const auto runtimeOutType = outInfo.GetElementType();

            const size_t outTensorSize = outInfo.GetElementCount();

            out.setSize(1, frameSamples, false, false, true);
            out.clear();
            auto* outWrite = out.getWritePointer(0);
            const size_t outCopyCount = juce::jmin(static_cast<size_t>(frameSamples), outTensorSize);

            if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
            {
                const float* outData = outputValues[0].GetTensorData<float>();
                std::copy(outData, outData + outCopyCount, outWrite);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<double>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<Ort::Float16_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<Ort::BFloat16_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<int64_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<int32_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<int16_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<int8_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<uint64_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<uint32_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<uint16_t>(), outWrite, outCopyCount);
            }
            else if (runtimeOutType == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8)
            {
                copyOutputTensorToFloat(outputValues[0].GetTensorData<uint8_t>(), outWrite, outCopyCount);
            }
            else
            {
                out.clear();
                lastError = "Unsupported runtime ONNX output type: "
                            + juce::String(static_cast<int>(runtimeOutType));
                return false;
            }

            for (size_t i = 0; i < outCopyCount; ++i)
                outWrite[i] = juce::jlimit(-1.0f, 1.0f, outWrite[i]);

            return true;
        }
        catch (const std::exception& e)
        {
            lastError = "ONNX run failed: " + juce::String(e.what());
            out.clear();
            return false;
        }
#else
        juce::ignoreUnused(in);
        out.clear();
        return false;
#endif
    }

    int getAlgorithmicLatencySamples() const override
    {
        return juce::roundToInt(sampleRate * 0.01);
    }

    juce::String getName() const override { return "RVC-ONNX"; }
    juce::String getLastError() const override { return lastError; }
    juce::String getModelInfo() const override { return modelInfo; }

private:
#if VOICER_USE_ONNX_RUNTIME
    enum class InputRole
    {
        audio,
        units,
        f0,
        speaker,
        length,
        sampleRate,
        unknown
    };

    struct InputMeta
    {
        std::string name;
        InputRole role = InputRole::unknown;
        ONNXType onnxType = ONNX_TYPE_UNKNOWN;
        ONNXTensorElementDataType type = ONNX_TENSOR_ELEMENT_DATA_TYPE_UNDEFINED;
        std::vector<int64_t> shape;
    };

    struct FeatureIoMeta
    {
        std::string inputName;
        std::string outputName;
        ONNXTensorElementDataType inputType = ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
        std::vector<int64_t> inputShape;
        std::vector<int64_t> outputShape;
    };

    static juce::String roleToString(InputRole role)
    {
        switch (role)
        {
            case InputRole::audio: return "audio";
            case InputRole::units: return "units";
            case InputRole::f0: return "f0";
            case InputRole::speaker: return "speaker";
            case InputRole::length: return "length";
            case InputRole::sampleRate: return "sample_rate";
            case InputRole::unknown: return "unknown";
        }

        return "unknown";
    }

    static juce::String typeToString(ONNXTensorElementDataType type)
    {
        switch (type)
        {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: return "float32";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: return "float64";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: return "float16";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16: return "bfloat16";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: return "int32";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16: return "int16";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8: return "int8";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: return "uint64";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: return "uint32";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: return "uint16";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: return "uint8";
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: return "int64";
            default: return "other";
        }
    }

    static bool isSupportedTensorType(ONNXTensorElementDataType type)
    {
        return type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16
            || type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8;
    }

    juce::String shapeToString(const std::vector<int64_t>& shape) const
    {
        if (shape.empty())
            return "[]";

        juce::StringArray dims;
        for (const auto d : shape)
            dims.add(d < 0 ? "?" : juce::String(d));

        return "[" + dims.joinIntoString(",") + "]";
    }

    juce::String buildModelInfoText() const
    {
        juce::StringArray lines;
        lines.add("Model: " + modelFile.getFileName());
        if (useFeaturePipeline)
        {
            lines.add("Feature Encoder: " + (featureModelFile.existsAsFile() ? featureModelFile.getFileName() : juce::String("(missing)")));
            lines.add("Feature IO: in=" + juce::String(featureIo.inputName)
                      + " " + shapeToString(featureIo.inputShape)
                      + ", out=" + juce::String(featureIo.outputName)
                      + " " + shapeToString(featureIo.outputShape));
        }
        lines.add("Inputs: " + juce::String(static_cast<int>(inputMetas.size()))
                  + ", Outputs: " + juce::String(static_cast<int>(outputNamesStorage.size())));

        for (const auto& meta : inputMetas)
        {
            lines.add(" - " + juce::String(meta.name)
                      + " | role=" + roleToString(meta.role)
                      + " | onnxType=" + juce::String(static_cast<int>(meta.onnxType))
                      + " | type=" + typeToString(meta.type)
                      + " | shape=" + shapeToString(meta.shape));
        }

        return lines.joinIntoString("\n");
    }

    bool initialiseFeatureExtractor()
    {
        if (! featureModelFile.existsAsFile())
        {
            lastError = "Feature-based RVC model detected. Load a feature encoder ONNX (HuBERT/contentvec).";
            return false;
        }

        try
        {
            featureSession.reset();
            featureIo = FeatureIoMeta {};

           #if JUCE_WINDOWS
            featureSession = std::make_unique<Ort::Session>(*env, featureModelFile.getFullPathName().toWideCharPointer(), sessionOptions);
           #else
            const auto path = featureModelFile.getFullPathName().toStdString();
            featureSession = std::make_unique<Ort::Session>(*env, path.c_str(), sessionOptions);
           #endif

            Ort::AllocatorWithDefaultOptions allocator;
            const size_t inputCount = featureSession->GetInputCount();
            const size_t outputCount = featureSession->GetOutputCount();

            if (inputCount == 0 || outputCount == 0)
            {
                lastError = "Invalid feature encoder ONNX: missing input or output.";
                return false;
            }

            auto scoreInputName = [] (const std::string& n)
            {
                const auto s = juce::String(n).toLowerCase();
                int score = 0;
                if (s.contains("wav") || s.contains("wave") || s.contains("audio") || s.contains("speech") || s == "input")
                    score += 100;
                if (s.contains("source") || s.contains("pcm"))
                    score += 70;
                if (s.contains("mask") || s.contains("len") || s.contains("length"))
                    score -= 80;
                return score;
            };

            int bestInputScore = std::numeric_limits<int>::min();
            for (size_t i = 0; i < inputCount; ++i)
            {
                auto name = featureSession->GetInputNameAllocated(i, allocator);
                const auto typeInfo = featureSession->GetInputTypeInfo(i);
                if (typeInfo.GetONNXType() != ONNX_TYPE_TENSOR)
                    continue;

                const auto tensorInfo = typeInfo.GetTensorTypeAndShapeInfo();
                const auto t = tensorInfo.GetElementType();
                if (! isSupportedTensorType(t) && t != ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16)
                    continue;

                const auto shape = tensorInfo.GetShape();
                int score = scoreInputName(name.get());
                if (shape.size() >= 2)
                    score += 25;
                if (shape.size() >= 3)
                    score += 10;
                if (shape.size() == 1)
                    score -= 15;

                if (score > bestInputScore)
                {
                    bestInputScore = score;
                    featureIo.inputName = name.get();
                    featureIo.inputType = t;
                    featureIo.inputShape = shape;
                }
            }

            if (featureIo.inputName.empty())
            {
                lastError = "Feature encoder has no supported tensor input.";
                return false;
            }

            auto scoreOutputName = [] (const std::string& n)
            {
                const auto s = juce::String(n).toLowerCase();
                int score = 0;
                if (s.contains("last_hidden") || s.contains("hidden") || s.contains("embedding") || s.contains("feat"))
                    score += 80;
                if (s.contains("logit") || s.contains("prob"))
                    score -= 40;
                return score;
            };

            int bestOutputScore = std::numeric_limits<int>::min();
            int targetFeatureDim = 0;
            for (const auto& meta : inputMetas)
            {
                if (meta.role == InputRole::units && ! meta.shape.empty())
                {
                    const auto d = meta.shape.back();
                    if (d > 0)
                    {
                        targetFeatureDim = static_cast<int>(d);
                        break;
                    }
                }
            }
            for (size_t i = 0; i < outputCount; ++i)
            {
                auto name = featureSession->GetOutputNameAllocated(i, allocator);
                const auto typeInfo = featureSession->GetOutputTypeInfo(i);
                if (typeInfo.GetONNXType() != ONNX_TYPE_TENSOR)
                    continue;
                const auto tensorInfo = typeInfo.GetTensorTypeAndShapeInfo();
                if (! isSupportedTensorType(tensorInfo.GetElementType()))
                    continue;

                const auto shape = tensorInfo.GetShape();
                int score = scoreOutputName(name.get());
                if (shape.size() >= 3)
                    score += 20;
                if (shape.size() <= 1)
                    score -= 20;
                if (targetFeatureDim > 0 && ! shape.empty() && shape.back() > 0)
                {
                    const int outDim = static_cast<int>(shape.back());
                    const int diff = std::abs(outDim - targetFeatureDim);
                    score += juce::jmax(0, 80 - diff);
                    if (outDim == targetFeatureDim)
                        score += 80;
                }

                if (score > bestOutputScore)
                {
                    bestOutputScore = score;
                    featureIo.outputName = name.get();
                    featureIo.outputShape = shape;
                }
            }

            if (featureIo.outputName.empty())
            {
                lastError = "Feature encoder has no supported numeric tensor output.";
                return false;
            }

            return true;
        }
        catch (const std::exception& e)
        {
            lastError = "Feature encoder load failed: " + juce::String(e.what());
            return false;
        }
    }

    static std::vector<float> resampleTo16k(const float* mono, int frameSamples, double srcSampleRate)
    {
        const double sr = srcSampleRate > 1000.0 ? srcSampleRate : 44100.0;
        const int outSamples = juce::jmax(1, juce::roundToInt(static_cast<double>(frameSamples) * 16000.0 / sr));
        std::vector<float> out(static_cast<size_t>(outSamples), 0.0f);
        if (frameSamples <= 1)
            return out;

        for (int i = 0; i < outSamples; ++i)
        {
            const double srcPos = (static_cast<double>(i) * (frameSamples - 1)) / juce::jmax(1, outSamples - 1);
            const int i0 = juce::jlimit(0, frameSamples - 1, static_cast<int>(std::floor(srcPos)));
            const int i1 = juce::jlimit(0, frameSamples - 1, i0 + 1);
            const float frac = static_cast<float>(srcPos - i0);
            out[static_cast<size_t>(i)] = mono[i0] + (mono[i1] - mono[i0]) * frac;
        }
        return out;
    }

    void estimateF0Tracks(const std::vector<float>& mono16k, int f0Frames)
    {
        currentF0Hz.assign(static_cast<size_t>(juce::jmax(1, f0Frames)), 0.0f);
        currentF0Coarse.assign(static_cast<size_t>(juce::jmax(1, f0Frames)), 1);

        const int hop = juce::jmax(1, static_cast<int>(mono16k.size()) / juce::jmax(1, f0Frames));
        const int halfWindow = 320;
        const int minLag = 16;   // 1000 Hz
        const int maxLag = 320;  // 50 Hz

        for (int i = 0; i < f0Frames; ++i)
        {
            const int center = juce::jlimit(0, juce::jmax(0, static_cast<int>(mono16k.size()) - 1), i * hop);
            float windowEnergy = 0.0f;
            for (int n = -halfWindow; n < halfWindow; ++n)
            {
                const int idx = center + n;
                if (idx < 0 || idx >= static_cast<int>(mono16k.size()))
                    continue;

                const float v = mono16k[static_cast<size_t>(idx)];
                windowEnergy += v * v;
            }

            if (windowEnergy < 1.0e-4f)
                continue;

            float bestCorr = -1.0f;
            int bestLag = minLag;

            for (int lag = minLag; lag <= maxLag; ++lag)
            {
                float corr = 0.0f;
                float energyA = 0.0f;
                float energyB = 0.0f;
                for (int n = -halfWindow; n < halfWindow; ++n)
                {
                    const int a = center + n;
                    const int b = a + lag;
                    if (a < 0 || b < 0 || a >= static_cast<int>(mono16k.size()) || b >= static_cast<int>(mono16k.size()))
                        continue;

                    const float va = mono16k[static_cast<size_t>(a)];
                    const float vb = mono16k[static_cast<size_t>(b)];
                    corr += va * vb;
                    energyA += va * va;
                    energyB += vb * vb;
                }

                if (energyA > 1.0e-7f && energyB > 1.0e-7f)
                    corr /= std::sqrt(energyA * energyB);
                else
                    corr = -1.0f;

                if (corr > bestCorr)
                {
                    bestCorr = corr;
                    bestLag = lag;
                }
            }

            float hz = 0.0f;
            if (bestCorr > 0.24f)
                hz = 16000.0f / static_cast<float>(bestLag);

            currentF0Hz[static_cast<size_t>(i)] = hz;
            if (hz > 1.0f)
            {
                const float x = (std::log(hz) - std::log(50.0f)) / (std::log(1100.0f) - std::log(50.0f));
                const int coarse = juce::jlimit(1, 255, juce::roundToInt(1.0f + x * 254.0f));
                currentF0Coarse[static_cast<size_t>(i)] = coarse;
            }
        }

        // Median smoothing on voiced bins to reduce jitter.
        if (currentF0Hz.size() >= 5)
        {
            auto smoothed = currentF0Hz;
            for (size_t i = 0; i < currentF0Hz.size(); ++i)
            {
                if (currentF0Hz[i] <= 1.0f)
                    continue;

                std::array<float, 5> neighbourhood {};
                int count = 0;
                const int iInt = static_cast<int>(i);
                for (int k = -2; k <= 2; ++k)
                {
                    const int idx = juce::jlimit(0, static_cast<int>(currentF0Hz.size()) - 1, iInt + k);
                    const float v = currentF0Hz[static_cast<size_t>(idx)];
                    if (v > 1.0f)
                        neighbourhood[static_cast<size_t>(count++)] = v;
                }

                if (count >= 3)
                {
                    auto begin = neighbourhood.begin();
                    auto middle = begin + (count / 2);
                    std::nth_element(begin, middle, begin + count);
                    smoothed[i] = *middle;
                }
            }

            currentF0Hz.swap(smoothed);
            for (size_t i = 0; i < currentF0Hz.size(); ++i)
            {
                const float hz = currentF0Hz[i];
                if (hz <= 1.0f)
                {
                    currentF0Coarse[i] = 1;
                    continue;
                }

                const float x = (std::log(hz) - std::log(50.0f)) / (std::log(1100.0f) - std::log(50.0f));
                currentF0Coarse[i] = juce::jlimit(1, 255, juce::roundToInt(1.0f + x * 254.0f));
            }
        }
    }

    template <typename T>
    static void copyTensorToFloatVector(const T* src, std::vector<float>& dst, size_t count)
    {
        dst.resize(count);
        for (size_t i = 0; i < count; ++i)
            dst[i] = static_cast<float>(src[i]);
    }

    static void copyTensorToFloatVector(const Ort::Float16_t* src, std::vector<float>& dst, size_t count)
    {
        dst.resize(count);
        for (size_t i = 0; i < count; ++i)
            dst[i] = src[i].ToFloat();
    }

    static void copyTensorToFloatVector(const Ort::BFloat16_t* src, std::vector<float>& dst, size_t count)
    {
        dst.resize(count);
        for (size_t i = 0; i < count; ++i)
            dst[i] = src[i].ToFloat();
    }

    bool prepareFrameFeatures(const float* mono, int frameSamples, int unitFrames, int f0Frames)
    {
        if (! useFeaturePipeline || ! featureSession)
            return true;

        auto mono16k = resampleTo16k(mono, frameSamples, sampleRate);
        constexpr size_t kMinFeatureSamples = 1600; // Keep HuBERT conv stack valid.
        if (mono16k.size() < kMinFeatureSamples)
        {
            std::vector<float> padded(kMinFeatureSamples, 0.0f);
            if (! mono16k.empty())
            {
                for (size_t i = 0; i < padded.size(); ++i)
                    padded[i] = mono16k[i % mono16k.size()];
            }
            mono16k = std::move(padded);
        }
        estimateF0Tracks(mono16k, f0Frames);

        std::vector<int64_t> featureShape = featureIo.inputShape;
        if (featureShape.empty())
            featureShape = { 1, static_cast<int64_t>(mono16k.size()) };
        if (featureShape.size() == 1)
            featureShape = { 1, static_cast<int64_t>(mono16k.size()) };
        else if (featureShape.size() == 2)
            featureShape = { 1, static_cast<int64_t>(mono16k.size()) };
        else
        {
            for (size_t i = 0; i < featureShape.size(); ++i)
            {
                if (featureShape[i] > 0)
                    continue;
                if (i == 0)
                    featureShape[i] = 1;
                else if (i == featureShape.size() - 1)
                    featureShape[i] = static_cast<int64_t>(mono16k.size());
                else
                    featureShape[i] = 1;
            }
            featureShape[0] = 1;
        }

        const size_t elementCount = getElementCount(featureShape);
        std::vector<float> inputFloat(elementCount, 0.0f);
        for (size_t i = 0; i < elementCount; ++i)
            inputFloat[i] = mono16k[i % mono16k.size()];

        auto memInfo = Ort::MemoryInfo::CreateCpu(OrtDeviceAllocator, OrtMemTypeDefault);
        std::vector<int16_t> inputInt16;
        std::vector<double> inputDouble;
        std::vector<Ort::Float16_t> inputFloat16;
        std::vector<Ort::BFloat16_t> inputBFloat16;
        Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
            memInfo, inputFloat.data(), inputFloat.size(), featureShape.data(), featureShape.size());
        if (featureIo.inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16)
        {
            inputInt16.resize(inputFloat.size());
            for (size_t i = 0; i < inputFloat.size(); ++i)
                inputInt16[i] = static_cast<int16_t>(juce::jlimit(-32768, 32767, juce::roundToInt(inputFloat[i] * 32767.0f)));

            inputTensor = Ort::Value::CreateTensor<int16_t>(
                memInfo, inputInt16.data(), inputInt16.size(), featureShape.data(), featureShape.size());
        }
        else if (featureIo.inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16)
        {
            inputFloat16.resize(inputFloat.size());
            for (size_t i = 0; i < inputFloat.size(); ++i)
                inputFloat16[i] = Ort::Float16_t(inputFloat[i]);

            inputTensor = Ort::Value::CreateTensor<Ort::Float16_t>(
                memInfo, inputFloat16.data(), inputFloat16.size(), featureShape.data(), featureShape.size());
        }
        else if (featureIo.inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16)
        {
            inputBFloat16.resize(inputFloat.size());
            for (size_t i = 0; i < inputFloat.size(); ++i)
                inputBFloat16[i] = Ort::BFloat16_t(inputFloat[i]);

            inputTensor = Ort::Value::CreateTensor<Ort::BFloat16_t>(
                memInfo, inputBFloat16.data(), inputBFloat16.size(), featureShape.data(), featureShape.size());
        }
        else if (featureIo.inputType == ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE)
        {
            inputDouble.resize(inputFloat.size());
            for (size_t i = 0; i < inputFloat.size(); ++i)
                inputDouble[i] = static_cast<double>(inputFloat[i]);

            inputTensor = Ort::Value::CreateTensor<double>(
                memInfo, inputDouble.data(), inputDouble.size(), featureShape.data(), featureShape.size());
        }

        const char* inName = featureIo.inputName.c_str();
        const char* outName = featureIo.outputName.c_str();

        try
        {
            auto outVals = featureSession->Run(
                Ort::RunOptions { nullptr },
                &inName,
                &inputTensor,
                1,
                &outName,
                1);

            if (outVals.empty() || ! outVals[0].IsTensor())
            {
                lastError = "Feature encoder output is not tensor.";
                return false;
            }

            const auto outInfo = outVals[0].GetTensorTypeAndShapeInfo();
            const auto outType = outInfo.GetElementType();
            const auto outShape = outInfo.GetShape();
            const size_t outCount = outInfo.GetElementCount();

            std::vector<float> featureRaw;
            if (outType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
                copyTensorToFloatVector(outVals[0].GetTensorData<float>(), featureRaw, outCount);
            else if (outType == ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE)
                copyTensorToFloatVector(outVals[0].GetTensorData<double>(), featureRaw, outCount);
            else if (outType == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16)
                copyTensorToFloatVector(outVals[0].GetTensorData<Ort::Float16_t>(), featureRaw, outCount);
            else if (outType == ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16)
                copyTensorToFloatVector(outVals[0].GetTensorData<Ort::BFloat16_t>(), featureRaw, outCount);
            else
            {
                lastError = "Unsupported feature encoder output type: " + juce::String(static_cast<int>(outType));
                return false;
            }

            int srcFrames = 1;
            int srcDims = 1;
            if (outShape.size() >= 2)
            {
                srcFrames = static_cast<int>(juce::jmax<int64_t>(1, outShape[outShape.size() - 2]));
                srcDims = static_cast<int>(juce::jmax<int64_t>(1, outShape[outShape.size() - 1]));
            }
            else
            {
                srcFrames = static_cast<int>(featureRaw.size());
                srcDims = 1;
            }

            currentUnits.assign(static_cast<size_t>(juce::jmax(1, unitFrames * srcDims)), 0.0f);
            currentUnitsFrames = juce::jmax(1, unitFrames);
            currentUnitsDims = srcDims;

            for (int f = 0; f < currentUnitsFrames; ++f)
            {
                const int srcF = juce::jlimit(0, srcFrames - 1, juce::roundToInt((static_cast<double>(f) / currentUnitsFrames) * (srcFrames - 1)));
                for (int d = 0; d < srcDims; ++d)
                {
                    const size_t srcIdx = static_cast<size_t>(srcF * srcDims + d);
                    const size_t dstIdx = static_cast<size_t>(f * srcDims + d);
                    if (srcIdx < featureRaw.size() && dstIdx < currentUnits.size())
                        currentUnits[dstIdx] = featureRaw[srcIdx];
                }
            }

            return true;
        }
        catch (const std::exception& e)
        {
            lastError = "Feature encoder run failed: " + juce::String(e.what());
            return false;
        }
    }

    float getUnitFeature(int frameIdx,
                         int dimIdx,
                         int targetFrames,
                         int targetDims,
                         const float* mono,
                         int frameSamples) const
    {
        if (! currentUnits.empty() && currentUnitsFrames > 0 && currentUnitsDims > 0)
        {
            const int srcFrame = juce::jlimit(0, currentUnitsFrames - 1,
                                              juce::roundToInt((static_cast<double>(frameIdx) / juce::jmax(1, targetFrames)) * (currentUnitsFrames - 1)));
            const int srcDim = juce::jlimit(0, currentUnitsDims - 1,
                                            juce::roundToInt((static_cast<double>(dimIdx) / juce::jmax(1, targetDims)) * (currentUnitsDims - 1)));
            const size_t idx = static_cast<size_t>(srcFrame * currentUnitsDims + srcDim);
            if (idx < currentUnits.size())
                return currentUnits[idx];
        }

        const size_t sampleIdx = juce::jmin(static_cast<size_t>(juce::jmax(0, frameSamples - 1)),
                                            static_cast<size_t>(frameIdx) * 320U);
        return mono[sampleIdx];
    }

    static InputRole classifyInput(const std::string& name)
    {
        const auto n = juce::String(name).toLowerCase();

        if (n.contains("sid") || n.contains("spk") || n.contains("speaker"))
            return InputRole::speaker;

        if (n.contains("pitch") || n.contains("f0"))
            return InputRole::f0;

        if (n.contains("hubert") || n.contains("unit") || n.contains("content") || n.contains("phone") || n.contains("feat"))
            return InputRole::units;

        if (n.contains("length") || n == "len" || n.contains("_len") || n.endsWith("len"))
            return InputRole::length;

        if (n == "sr" || n.contains("sample_rate"))
            return InputRole::sampleRate;

        if (n.contains("audio") || n.contains("wave") || n.contains("wav") || n.contains("input"))
            return InputRole::audio;

        return InputRole::unknown;
    }

    std::vector<int64_t> buildRuntimeShape(const InputMeta& meta,
                                           int frameSamples,
                                           int unitFrames,
                                           int f0Frames) const
    {
        std::vector<int64_t> shape = meta.shape;

        if (shape.empty())
        {
            switch (meta.role)
            {
                case InputRole::f0: shape = { 1, static_cast<int64_t>(f0Frames) }; break;
                case InputRole::units:
                {
                    const auto dims = static_cast<int64_t>(juce::jmax(1, currentUnitsDims));
                    shape = { 1, static_cast<int64_t>(unitFrames), dims };
                    break;
                }
                case InputRole::speaker:
                case InputRole::length:
                case InputRole::sampleRate: shape = { 1 }; break;
                default: shape = { 1, static_cast<int64_t>(frameSamples) }; break;
            }
        }

        for (size_t i = 0; i < shape.size(); ++i)
        {
            if (shape[i] > 0)
                continue;

            switch (meta.role)
            {
                case InputRole::audio:
                    shape[i] = (i == shape.size() - 1) ? static_cast<int64_t>(frameSamples) : 1;
                    break;
                case InputRole::f0:
                    shape[i] = (i == shape.size() - 1) ? static_cast<int64_t>(f0Frames) : 1;
                    break;
                case InputRole::units:
                    if (i == shape.size() - 1)
                        shape[i] = static_cast<int64_t>(juce::jmax(1, currentUnitsDims));
                    else if (i + 2 == shape.size())
                        shape[i] = static_cast<int64_t>(unitFrames);
                    else
                        shape[i] = 1;
                    break;
                case InputRole::speaker:
                case InputRole::length:
                case InputRole::sampleRate:
                    shape[i] = 1;
                    break;
                case InputRole::unknown:
                    shape[i] = (i == shape.size() - 1) ? static_cast<int64_t>(frameSamples) : 1;
                    break;
            }
        }

        return shape;
    }

    static size_t getElementCount(const std::vector<int64_t>& shape)
    {
        size_t count = 1;
        for (const auto dim : shape)
            count *= static_cast<size_t>(juce::jmax<int64_t>(1, dim));
        return count;
    }

    void fillFloatInput(const InputMeta& meta,
                        std::vector<float>& dst,
                        const float* mono,
                        int frameSamples,
                        int unitFrames,
                        int f0Frames) const
    {
        switch (meta.role)
        {
            case InputRole::audio:
            case InputRole::unknown:
            {
                const size_t copyCount = juce::jmin(dst.size(), static_cast<size_t>(frameSamples));
                std::copy(mono, mono + copyCount, dst.begin());
                break;
            }
            case InputRole::speaker:
            {
                std::fill(dst.begin(), dst.end(), static_cast<float>(runtimeOptions.speakerId));
                break;
            }
            case InputRole::length:
            {
                const auto name = juce::String(meta.name).toLowerCase();
                const int inferredLen = (name.contains("f0") || name.contains("pitch"))
                                            ? juce::jmax(1, f0Frames)
                                            : juce::jmax(1, unitFrames);
                const float len = static_cast<float>(inferredLen);
                std::fill(dst.begin(), dst.end(), len);
                break;
            }
            case InputRole::sampleRate:
            {
                const float sr = static_cast<float>(runtimeOptions.sampleRate > 1000.0
                    ? runtimeOptions.sampleRate
                    : sampleRate);
                std::fill(dst.begin(), dst.end(), sr);
                break;
            }
            case InputRole::f0:
            {
                const auto name = juce::String(meta.name).toLowerCase();
                const bool wantsCoarse = name.contains("pitch") && ! name.contains("pitchf");
                const bool hasTracks = ! currentF0Hz.empty() && ! currentF0Coarse.empty();
                for (size_t i = 0; i < dst.size(); ++i)
                {
                    const size_t idx = i % static_cast<size_t>(juce::jmax(1, f0Frames));
                    if (! hasTracks)
                    {
                        dst[i] = wantsCoarse ? 1.0f : 120.0f;
                    }
                    else if (wantsCoarse)
                        dst[i] = static_cast<float>(currentF0Coarse[idx]);
                    else
                        dst[i] = currentF0Hz[idx];
                }
                break;
            }
            case InputRole::units:
            {
                const int frames = juce::jmax(1, unitFrames);
                const int dims = juce::jmax(1, static_cast<int>(dst.size() / static_cast<size_t>(frames)));

                for (size_t i = 0; i < dst.size(); ++i)
                {
                    const int frameIdx = static_cast<int>(i / static_cast<size_t>(dims));
                    const int dimIdx = static_cast<int>(i % static_cast<size_t>(dims));
                    dst[i] = getUnitFeature(frameIdx, dimIdx, frames, dims, mono, frameSamples);
                }
                break;
            }
        }
    }

    void fillInt64Input(const InputMeta& meta,
                        std::vector<int64_t>& dst,
                        int frameSamples,
                        int unitFrames,
                        int f0Frames) const
    {
        juce::ignoreUnused(unitFrames);

        switch (meta.role)
        {
            case InputRole::speaker:
                std::fill(dst.begin(), dst.end(), static_cast<int64_t>(runtimeOptions.speakerId));
                break;
            case InputRole::sampleRate:
                std::fill(dst.begin(), dst.end(), static_cast<int64_t>(runtimeOptions.sampleRate > 1000.0
                    ? runtimeOptions.sampleRate
                    : sampleRate));
                break;
            case InputRole::length:
            {
                const auto name = juce::String(meta.name).toLowerCase();
                const int inferredLen = (name.contains("f0") || name.contains("pitch"))
                                            ? juce::jmax(1, f0Frames)
                                            : juce::jmax(1, unitFrames);
                std::fill(dst.begin(), dst.end(), static_cast<int64_t>(inferredLen));
                break;
            }
            case InputRole::f0:
            {
                const auto name = juce::String(meta.name).toLowerCase();
                const bool wantsCoarse = name.contains("pitch");
                const bool hasTracks = ! currentF0Hz.empty() && ! currentF0Coarse.empty();
                if (! hasTracks)
                {
                    std::fill(dst.begin(), dst.end(), wantsCoarse ? 1 : 120);
                }
                else if (wantsCoarse)
                {
                    for (size_t i = 0; i < dst.size(); ++i)
                    {
                        const size_t idx = i % static_cast<size_t>(juce::jmax(1, f0Frames));
                        dst[i] = static_cast<int64_t>(currentF0Coarse[idx]);
                    }
                }
                else
                {
                    for (size_t i = 0; i < dst.size(); ++i)
                    {
                        const size_t idx = i % static_cast<size_t>(juce::jmax(1, f0Frames));
                        dst[i] = static_cast<int64_t>(juce::roundToInt(currentF0Hz[idx]));
                    }
                }
                break;
            }
            default:
                std::fill(dst.begin(), dst.end(), 0);
                break;
        }
    }

    template <typename T>
    void fillNumericInput(const InputMeta& meta,
                          std::vector<T>& dst,
                          const float* mono,
                          int frameSamples,
                          int unitFrames,
                          int f0Frames) const
    {
        std::vector<float> tmp(dst.size(), 0.0f);
        fillFloatInput(meta, tmp, mono, frameSamples, unitFrames, f0Frames);
        for (size_t i = 0; i < dst.size(); ++i)
            dst[i] = static_cast<T>(tmp[i]);
    }

    template <typename T>
    static void copyOutputTensorToFloat(const T* src, float* dst, size_t count)
    {
        for (size_t i = 0; i < count; ++i)
            dst[i] = static_cast<float>(src[i]);
    }

    static void copyOutputTensorToFloat(const Ort::Float16_t* src, float* dst, size_t count)
    {
        for (size_t i = 0; i < count; ++i)
            dst[i] = src[i].ToFloat();
    }

    static void copyOutputTensorToFloat(const Ort::BFloat16_t* src, float* dst, size_t count)
    {
        for (size_t i = 0; i < count; ++i)
            dst[i] = src[i].ToFloat();
    }
#endif

    juce::File modelFile;
    juce::File featureModelFile;
    double sampleRate = 44100.0;
    bool isReady = false;
    juce::String lastError;
    juce::String modelInfo;
    RuntimeOptions runtimeOptions {};

#if VOICER_USE_ONNX_RUNTIME
    std::unique_ptr<Ort::Env> env;
    Ort::SessionOptions sessionOptions;
    std::unique_ptr<Ort::Session> session;

    std::vector<InputMeta> inputMetas;
    std::vector<std::string> outputNamesStorage;
    std::vector<const char*> outputNames;
    size_t selectedOutputSlot = 0;

    bool useFeaturePipeline = false;
    bool hasAudioInput = false;
    bool hasUnitsInput = false;
    bool hasF0Input = false;
    bool hasSpeakerInput = false;

    FeatureIoMeta featureIo;
    std::unique_ptr<Ort::Session> featureSession;
    std::vector<float> currentUnits;
    int currentUnitsFrames = 0;
    int currentUnitsDims = 0;
    std::vector<float> currentF0Hz;
    std::vector<int> currentF0Coarse;
#endif
};

class RvcPthEngine final : public ModelEngine
{
public:
    void setAuxModels(const juce::File& auxModel) override
    {
        indexHintFile = auxModel;
    }

    bool loadModel(const juce::File& file, double sr) override
    {
        modelFile = file;
        sampleRate = sr;
        isReady = false;
        isIndexOnlyProfile = false;
        isQuickTrainProfile = false;
        lastError.clear();
        modelInfo.clear();

        if (! modelFile.existsAsFile())
        {
            lastError = "PTH model file not found.";
            return false;
        }

        indexFile = resolveIndexFile(modelFile, indexHintFile);
        if (! indexFile.existsAsFile())
        {
            lastError = "Matching .index file not found for model: " + modelFile.getFileName();
            return false;
        }

        rvcRoot = resolveRvcRoot(modelFile);
        if (! rvcRoot.isDirectory())
        {
            lastError = "RVC root not found. Expected " + modelFile.getParentDirectory().getParentDirectory().getChildFile(".tmp/rvc-cli").getFullPathName();
            return false;
        }

        bridgeScript = resolveBridgeScript(modelFile, rvcRoot);
        if (! bridgeScript.existsAsFile())
        {
            lastError = "RVC bridge script not found: " + bridgeScript.getFullPathName();
            return false;
        }

        pythonExecutable = resolvePythonExecutable(modelFile, rvcRoot);
        if (pythonExecutable.isEmpty())
        {
            lastError = "Python runtime not available. Set VOICER_PYTHON or run tools/ensure_python_runtime.sh.";
            return false;
        }

        isReady = true;
        modelInfo = "Model: " + modelFile.getFileName()
                    + "\nIndex: " + indexFile.getFileName()
                    + "\nRVC Root: " + rvcRoot.getFullPathName()
                    + "\nBridge: " + bridgeScript.getFileName()
                    + "\nPython: " + pythonExecutable;

        const auto profileMeta = modelFile.withFileExtension("rvc_profile.json");
        if (profileMeta.existsAsFile())
        {
            const auto parsed = juce::JSON::parse(profileMeta.loadFileAsString());
            if (parsed.isObject())
            {
                if (const auto* obj = parsed.getDynamicObject())
                {
                    const auto format = obj->getProperty("format").toString();
                    const auto mode = obj->getProperty("mode").toString();
                    const auto datasetPath = obj->getProperty("dataset_path").toString();
                    const auto f0Method = obj->getProperty("f0_method").toString();
                    const auto sampleRateMeta = static_cast<int>(obj->getProperty("sample_rate"));
                    isIndexOnlyProfile = mode == "index_only_profile";
                    isQuickTrainProfile = mode == "quick_train_profile";
                    modelInfo << "\nProfile: " + (format.isNotEmpty() ? format : juce::String("yes"));
                    if (mode.isNotEmpty())
                        modelInfo << " (" << mode << ")";
                    if (f0Method.isNotEmpty())
                        modelInfo << "\nProfile F0: " << f0Method;
                    if (sampleRateMeta > 0)
                        modelInfo << "\nProfile SR: " << juce::String(sampleRateMeta);
                    if (datasetPath.isNotEmpty())
                        modelInfo << "\nProfile Data: " << datasetPath;
                }
            }
        }
        return true;
    }

    void reset(double sr, int) override
    {
        sampleRate = sr;
    }

    void setRuntimeOptions(const RuntimeOptions& options) override
    {
        runtimeOptions = options;
    }

    bool processFrame(const juce::AudioBuffer<float>& in, juce::AudioBuffer<float>& out) override
    {
        if (! isReady)
        {
            out.clear();
            if (lastError.isEmpty())
                lastError = "RVC PTH engine is not ready.";
            return false;
        }

        if (in.getNumChannels() < 1 || in.getNumSamples() <= 0)
        {
            out.clear();
            lastError = "Invalid input buffer for conversion.";
            return false;
        }

        const auto tempRoot = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("voicer_rvc_pth_"
                                              + juce::String::toHexString(juce::Time::getHighResolutionTicks())
                                              + "_"
                                              + juce::String::toHexString(juce::Random::getSystemRandom().nextInt()));
        tempRoot.createDirectory();
        const auto inputWav = tempRoot.getChildFile("input.wav");
        const auto outputWav = tempRoot.getChildFile("output.wav");

        auto cleanupTemp = [&tempRoot]()
        {
            if (tempRoot.exists())
                tempRoot.deleteRecursively();
        };

        juce::String ioError;
        if (! writeMonoWav(inputWav, in, sampleRate, ioError))
        {
            lastError = "Failed to write temp input wav: " + ioError;
            cleanupTemp();
            out.clear();
            return false;
        }

        juce::StringArray command;
        command.add(pythonExecutable);
        command.add(bridgeScript.getFullPathName());
        command.add("--rvc_root");
        command.add(rvcRoot.getFullPathName());
        command.add("--input_wav");
        command.add(inputWav.getFullPathName());
        command.add("--output_wav");
        command.add(outputWav.getFullPathName());
        command.add("--pth_path");
        command.add(modelFile.getFullPathName());
        command.add("--index_path");
        command.add(indexFile.getFullPathName());
        command.add("--f0_method");
        command.add("rmvpe");
        command.add("--pitch");
        command.add("0");
        const float formantShift = juce::jlimit(-4.0f, 4.0f, runtimeOptions.formantShiftSemitones);
        const bool enableFormantShift = std::abs(formantShift) >= 0.03f;
        const float semitoneFactor = std::pow(2.0f, formantShift / 12.0f);
        const float formantQuefrency = juce::jlimit(0.82f, 1.20f, semitoneFactor);
        const float formantTimbre = juce::jlimit(0.85f, 1.18f, 1.0f + (formantShift * 0.05f));
        command.add("--formant_shifting");
        command.add(enableFormantShift ? "true" : "false");
        command.add("--formant_qfrency");
        command.add(juce::String(formantQuefrency, 3));
        command.add("--formant_timbre");
        command.add(juce::String(formantTimbre, 3));
        juce::String indexRateValue = "0.75";
        juce::String protectValue = "0.33";
        if (isIndexOnlyProfile)
        {
            indexRateValue = "0.95";
            protectValue = "0.20";
        }
        else if (isQuickTrainProfile)
        {
            indexRateValue = "0.85";
            protectValue = "0.25";
        }
        command.add("--index_rate");
        command.add(indexRateValue);
        command.add("--protect");
        command.add(protectValue);
        command.add("--sid");
        command.add(juce::String(juce::jmax(0, runtimeOptions.speakerId)));
        command.add("--sample_rate");
        command.add(juce::String(juce::roundToInt(sampleRate > 1000.0 ? sampleRate : 44100.0)));

        juce::ChildProcess process;
        if (! process.start(command))
        {
            lastError = "Failed to start python RVC process.";
            cleanupTemp();
            out.clear();
            return false;
        }

        constexpr int kMaxWaitMs = 30 * 60 * 1000;
        const bool finished = process.waitForProcessToFinish(kMaxWaitMs);
        const auto processOutput = process.readAllProcessOutput();
        if (! finished)
        {
            process.kill();
            lastError = "RVC process timed out after 30 minutes.";
            cleanupTemp();
            out.clear();
            return false;
        }

        if (process.getExitCode() != 0)
        {
            lastError = "RVC process failed: " + tailText(processOutput, 1200);
            cleanupTemp();
            out.clear();
            return false;
        }

        AudioClip clip;
        if (! readMonoWav(outputWav, clip, ioError))
        {
            lastError = "Failed to read converted wav: " + ioError;
            cleanupTemp();
            out.clear();
            return false;
        }

        auto mono = clip.mono;
        if (clip.sampleRate > 1000.0 && sampleRate > 1000.0 && std::abs(clip.sampleRate - sampleRate) > 1.0)
            mono = resampleLinear(clip.mono, clip.sampleRate, sampleRate);

        const int expectedSamples = in.getNumSamples();
        if (expectedSamples > 0 && ! mono.empty())
        {
            const double lengthRatio = static_cast<double>(mono.size()) / static_cast<double>(expectedSamples);
            if (lengthRatio < 0.97 || lengthRatio > 1.03)
                mono = resampleLinearToSize(mono, static_cast<size_t>(expectedSamples));
        }

        out.setSize(1, static_cast<int>(mono.size()), false, false, true);
        if (! mono.empty())
            std::copy(mono.begin(), mono.end(), out.getWritePointer(0));

        cleanupTemp();
        lastError.clear();
        return true;
    }

    int getAlgorithmicLatencySamples() const override
    {
        return 0;
    }

    juce::String getName() const override
    {
        return "RVC-PTH";
    }

    juce::String getLastError() const override
    {
        return lastError;
    }

    juce::String getModelInfo() const override
    {
        return modelInfo;
    }

private:
    struct AudioClip
    {
        std::vector<float> mono;
        double sampleRate = 0.0;
    };

    static juce::String tailText(const juce::String& text, int maxChars)
    {
        if (text.length() <= maxChars)
            return text;
        return text.substring(text.length() - maxChars);
    }

    static juce::File resolveIndexFile(const juce::File& pthFile, const juce::File& hintFile)
    {
        if (hintFile.existsAsFile() && hintFile.hasFileExtension("index"))
            return hintFile;

        const auto sameName = pthFile.withFileExtension("index");
        if (sameName.existsAsFile())
            return sameName;

        auto candidates = pthFile.getParentDirectory().findChildFiles(juce::File::findFiles, false, "*.index");
        juce::File best;
        juce::int64 bestSize = -1;
        for (const auto& candidate : candidates)
        {
            const auto size = candidate.getSize();
            if (size > bestSize)
            {
                best = candidate;
                bestSize = size;
            }
        }
        return best;
    }

    static juce::File resolveRvcRoot(const juce::File& pthFile)
    {
        if (const auto* envRoot = std::getenv("VOICER_RVC_ROOT"))
        {
            juce::File fromEnv(envRoot);
            if (fromEnv.isDirectory())
                return fromEnv;
        }

        const auto modelsRoot = pthFile.getParentDirectory().getParentDirectory();
        const auto inTmp = modelsRoot.getChildFile(".tmp").getChildFile("rvc-cli");
        if (inTmp.isDirectory())
            return inTmp;

        const auto sibling = modelsRoot.getChildFile("rvc-cli");
        if (sibling.isDirectory())
            return sibling;

        const auto cwd = juce::File::getCurrentWorkingDirectory();
        const auto cwdTmp = cwd.getChildFile(".tmp").getChildFile("rvc-cli");
        if (cwdTmp.isDirectory())
            return cwdTmp;

        return {};
    }

    static juce::File resolveBridgeScript(const juce::File& pthFile, const juce::File& rvcRoot)
    {
        if (const auto* envBridge = std::getenv("VOICER_RVC_INFER_BRIDGE"))
        {
            juce::File fromEnv(envBridge);
            if (fromEnv.existsAsFile())
                return fromEnv;
        }

        const auto rootA = pthFile.getParentDirectory().getParentDirectory();
        const auto candidateA = rootA.getChildFile("tools").getChildFile("rvc_infer_bridge.py");
        if (candidateA.existsAsFile())
            return candidateA;

        const auto rootB = rvcRoot.getParentDirectory().getParentDirectory();
        const auto candidateB = rootB.getChildFile("tools").getChildFile("rvc_infer_bridge.py");
        if (candidateB.existsAsFile())
            return candidateB;

        const auto cwd = juce::File::getCurrentWorkingDirectory();
        const auto candidateC = cwd.getChildFile("tools").getChildFile("rvc_infer_bridge.py");
        if (candidateC.existsAsFile())
            return candidateC;

        return candidateA;
    }

    static juce::File resolveProjectRoot(const juce::File& pthFile, const juce::File& rvcRoot)
    {
        if (const auto* envRoot = std::getenv("VOICER_PROJECT_ROOT"))
        {
            const juce::File fromEnv(envRoot);
            if (fromEnv.isDirectory())
                return fromEnv;
        }

        juce::Array<juce::File> candidates;
        candidates.add(pthFile.getParentDirectory().getParentDirectory());
        candidates.add(rvcRoot.getParentDirectory().getParentDirectory());
        candidates.add(juce::File::getCurrentWorkingDirectory());

        for (const auto& candidate : candidates)
        {
            if (! candidate.isDirectory())
                continue;

            const auto script = candidate.getChildFile("tools").getChildFile("ensure_python_runtime.sh");
            if (script.existsAsFile())
                return candidate;
        }

        return candidates.isEmpty() ? juce::File {} : candidates[0];
    }

    static juce::String bootstrapBundledPython(const juce::File& projectRoot)
    {
        if (! projectRoot.isDirectory())
            return {};

        const auto script = projectRoot.getChildFile("tools").getChildFile("ensure_python_runtime.sh");
        if (! script.existsAsFile())
            return {};

        juce::ChildProcess bootstrap;
        juce::StringArray args;
        args.add("/bin/bash");
        args.add(script.getFullPathName());
        args.add("--project_root");
        args.add(projectRoot.getFullPathName());
        if (! bootstrap.start(args))
            return {};

        constexpr int kBootstrapTimeoutMs = 45 * 60 * 1000;
        if (! bootstrap.waitForProcessToFinish(kBootstrapTimeoutMs) || bootstrap.getExitCode() != 0)
            return {};

        const auto output = bootstrap.readAllProcessOutput();
        const auto lines = juce::StringArray::fromLines(output);
        for (int i = lines.size() - 1; i >= 0; --i)
        {
            const auto line = lines[i].trim();
            if (line.isNotEmpty())
                return line;
        }

        return {};
    }

    static juce::String resolvePythonExecutable(const juce::File& pthFile, const juce::File& rvcRoot)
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

        // Legacy path used in older builds.
        const auto legacyRuntimeRoot = juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                                         .getChildFile("Library")
                                         .getChildFile("Application Support")
                                         .getChildFile("VOICER")
                                         .getChildFile("runtime");
        addCandidate(legacyRuntimeRoot.getChildFile("miniforge3").getChildFile("bin").getChildFile("python3").getFullPathName());

        const auto projectRoot = resolveProjectRoot(pthFile, rvcRoot);
        addCandidate(projectRoot.getChildFile(".runtime").getChildFile("miniforge3").getChildFile("bin").getChildFile("python3").getFullPathName());
        addCandidate(projectRoot.getChildFile("runtime").getChildFile("miniforge3").getChildFile("bin").getChildFile("python3").getFullPathName());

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

        const auto bootstrapped = bootstrapBundledPython(projectRoot);
        if (canExecute(bootstrapped) && hasModule(bootstrapped, "torch"))
            return bootstrapped;

        for (const auto& candidate : candidates)
        {
            if (canExecute(candidate))
                return candidate;
        }

        return {};
    }

    static bool writeMonoWav(const juce::File& destination,
                             const juce::AudioBuffer<float>& input,
                             double sr,
                             juce::String& outError)
    {
        destination.deleteFile();
        std::unique_ptr<juce::FileOutputStream> stream(destination.createOutputStream());
        if (stream == nullptr)
        {
            outError = "createOutputStream() failed";
            return false;
        }

        juce::AudioBuffer<float> mono(1, input.getNumSamples());
        mono.clear();
        if (input.getNumChannels() == 1)
        {
            mono.copyFrom(0, 0, input, 0, 0, input.getNumSamples());
        }
        else
        {
            const auto gain = 1.0f / static_cast<float>(juce::jmax(1, input.getNumChannels()));
            for (int ch = 0; ch < input.getNumChannels(); ++ch)
                mono.addFrom(0, 0, input, ch, 0, input.getNumSamples(), gain);
        }

        juce::WavAudioFormat wav;
        auto* rawWriter = wav.createWriterFor(stream.get(),
                                              sr > 1000.0 ? sr : 44100.0,
                                              1,
                                              24,
                                              {},
                                              0);
        if (rawWriter == nullptr)
        {
            outError = "createWriterFor() failed";
            return false;
        }

        std::unique_ptr<juce::AudioFormatWriter> writer(rawWriter);
        stream.release();

        if (! writer->writeFromAudioSampleBuffer(mono, 0, mono.getNumSamples()))
        {
            outError = "writeFromAudioSampleBuffer() failed";
            return false;
        }

        return true;
    }

    static bool readMonoWav(const juce::File& source, AudioClip& outClip, juce::String& outError)
    {
        if (! source.existsAsFile())
        {
            outError = "output file missing";
            return false;
        }

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(source));
        if (reader == nullptr || reader->lengthInSamples <= 0)
        {
            outError = "unable to open wav output";
            return false;
        }

        const auto numSamples = static_cast<int>(reader->lengthInSamples);
        juce::AudioBuffer<float> tmp(static_cast<int>(juce::jmax<unsigned int>(1, reader->numChannels)), numSamples);
        reader->read(&tmp, 0, numSamples, 0, true, true);

        outClip.mono.assign(static_cast<size_t>(numSamples), 0.0f);
        const auto gain = 1.0f / static_cast<float>(juce::jmax(1, tmp.getNumChannels()));
        for (int ch = 0; ch < tmp.getNumChannels(); ++ch)
        {
            const auto* src = tmp.getReadPointer(ch);
            for (int i = 0; i < numSamples; ++i)
                outClip.mono[static_cast<size_t>(i)] += src[i] * gain;
        }

        outClip.sampleRate = reader->sampleRate;
        return true;
    }

    static std::vector<float> resampleLinear(const std::vector<float>& in, double srcRate, double dstRate)
    {
        if (in.empty() || srcRate <= 1000.0 || dstRate <= 1000.0)
            return in;

        if (std::abs(srcRate - dstRate) <= 1.0)
            return in;

        const auto outSamples = static_cast<size_t>(juce::jmax(1, juce::roundToInt((static_cast<double>(in.size()) * dstRate) / srcRate)));
        std::vector<float> out(outSamples, 0.0f);
        if (in.size() == 1 || outSamples == 1)
        {
            std::fill(out.begin(), out.end(), in[0]);
            return out;
        }

        const double scale = static_cast<double>(in.size() - 1) / static_cast<double>(outSamples - 1);
        for (size_t i = 0; i < outSamples; ++i)
        {
            const double srcPos = static_cast<double>(i) * scale;
            const auto i0 = static_cast<size_t>(std::floor(srcPos));
            const auto i1 = juce::jmin(in.size() - 1, i0 + 1);
            const auto frac = static_cast<float>(srcPos - static_cast<double>(i0));
            out[i] = in[i0] + (in[i1] - in[i0]) * frac;
        }

        return out;
    }

    static std::vector<float> resampleLinearToSize(const std::vector<float>& in, size_t outSamples)
    {
        if (in.empty() || outSamples == 0)
            return {};

        if (in.size() == outSamples)
            return in;

        std::vector<float> out(outSamples, 0.0f);
        if (in.size() == 1 || outSamples == 1)
        {
            std::fill(out.begin(), out.end(), in.front());
            return out;
        }

        const double scale = static_cast<double>(in.size() - 1) / static_cast<double>(outSamples - 1);
        for (size_t i = 0; i < outSamples; ++i)
        {
            const double srcPos = static_cast<double>(i) * scale;
            const auto i0 = static_cast<size_t>(std::floor(srcPos));
            const auto i1 = juce::jmin(in.size() - 1, i0 + 1);
            const auto frac = static_cast<float>(srcPos - static_cast<double>(i0));
            out[i] = in[i0] + (in[i1] - in[i0]) * frac;
        }

        return out;
    }

    juce::File modelFile;
    juce::File indexHintFile;
    juce::File indexFile;
    juce::File rvcRoot;
    juce::File bridgeScript;
    juce::String pythonExecutable;
    double sampleRate = 44100.0;
    bool isReady = false;
    bool isIndexOnlyProfile = false;
    bool isQuickTrainProfile = false;
    juce::String lastError;
    juce::String modelInfo;
    RuntimeOptions runtimeOptions {};
};

std::unique_ptr<ModelEngine> createPassThroughEngine()
{
    return std::make_unique<PassThroughEngine>();
}

std::unique_ptr<ModelEngine> createRvcOnnxEngine()
{
    return std::make_unique<RvcOnnxEngine>();
}

std::unique_ptr<ModelEngine> createRvcPthEngine()
{
    return std::make_unique<RvcPthEngine>();
}

std::unique_ptr<ModelEngine> createLocalProfileEngine()
{
    return std::make_unique<LocalProfileEngine>();
}
} // namespace voicer
