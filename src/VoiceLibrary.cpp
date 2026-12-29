#include "VoiceLibrary.h"
#include "VoicerPaths.h"
#include <algorithm>
#include <map>

namespace voicer
{
namespace
{
constexpr auto kProfileSuffix = ".voicer.json";

bool isCurrentProfile(const juce::File& file)
{
    const auto parsed = juce::JSON::parse(file.loadFileAsString());
    return parsed["format"].toString() == "voicer_profile_v4"
        && static_cast<int>(parsed["schemaVersion"]) >= 4
        && static_cast<double>(parsed["datasetSeconds"]) > 0.0
        && parsed["postnet"].isObject();
}

bool looksLikeFeatureEncoder(const juce::File& file)
{
    const auto name = file.getFileNameWithoutExtension().toLowerCase();
    return name.contains("hubert") || name.contains("contentvec") || name.contains("encoder");
}

void addVoicesFrom(const juce::File& folder, bool isFactory, std::map<juce::String, Voice>& voices)
{
    if (! folder.isDirectory())
        return;

    for (const auto& file : folder.findChildFiles(juce::File::findFiles | juce::File::ignoreHiddenFiles, false))
    {
        juce::String ignored;
        if (auto voice = VoiceLibrary::inspect(file, ignored))
        {
            voice->isFactory = isFactory;
            voices.emplace(voice->name, *voice);
        }
    }
}
} // namespace

std::vector<Voice> VoiceLibrary::list()
{
    std::map<juce::String, Voice> byName;
    addVoicesFrom(paths::userVoicesDir(), false, byName);
    addVoicesFrom(paths::legacyDir().getChildFile("models"), false, byName);
    addVoicesFrom(paths::factoryVoicesDir(), true, byName);

    std::vector<Voice> voices;
    for (const auto& [name, voice] : byName)
        voices.push_back(voice);

    std::sort(voices.begin(), voices.end(), [] (const Voice& a, const Voice& b)
    {
        if (a.isFactory != b.isFactory)
            return a.isFactory;
        return a.name.compareNatural(b.name) < 0;
    });
    return voices;
}

std::optional<Voice> VoiceLibrary::find(const juce::String& name)
{
    for (const auto& voice : list())
        if (voice.name == name)
            return voice;

    return {};
}

std::optional<Voice> VoiceLibrary::inspect(const juce::File& file, juce::String& outError)
{
    const auto fileName = file.getFileName();

    if (! file.existsAsFile())
    {
        outError = "File not found: " + fileName;
        return {};
    }

    Voice voice;
    voice.file = file;
    voice.name = file.getFileNameWithoutExtension();

    if (file.hasFileExtension("pth"))
    {
        voice.kind = Voice::Kind::rvc;
        return voice;
    }

    if (fileName.endsWithIgnoreCase(kProfileSuffix))
    {
        if (! isCurrentProfile(file))
        {
            outError = "This profile comes from an old version. Train the voice again in Model Maker.";
            return {};
        }

        voice.kind = Voice::Kind::localProfile;
        voice.name = fileName.dropLastCharacters(juce::String(kProfileSuffix).length());
        return voice;
    }

   #if VOICER_USE_ONNX_RUNTIME
    if (file.hasFileExtension("onnx") && ! looksLikeFeatureEncoder(file))
    {
        voice.kind = Voice::Kind::onnx;
        return voice;
    }
   #endif

    outError = "VOICER reads RVC voices (.pth files). This is not one: " + fileName;
    return {};
}

std::optional<Voice> VoiceLibrary::import(const juce::File& file, juce::String& outError)
{
    const auto source = inspect(file, outError);
    if (! source)
        return {};

    const auto folder = paths::userVoicesDir();
    if (file.isAChildOf(folder) || file.isAChildOf(paths::factoryVoicesDir()))
        return source;

    const auto extension = file.getFileName().substring(source->name.length());
    auto target = folder.getChildFile(file.getFileName());
    for (int copy = 2; target.exists() && ! target.hasIdenticalContentTo(file); ++copy)
        target = folder.getChildFile(source->name + " " + juce::String(copy) + extension);

    if (! target.exists())
    {
        if (! folder.createDirectory() || ! file.copyFileTo(target))
        {
            target.deleteFile();
            outError = "Could not copy the voice to " + folder.getFullPathName();
            return {};
        }

        const auto companion = findCompanionFile(*source);
        if (source->kind == Voice::Kind::rvc && companion.existsAsFile())
            companion.copyFileTo(target.withFileExtension("index"));
    }

    return inspect(target, outError);
}

juce::File VoiceLibrary::findCompanionFile(const Voice& voice)
{
    const auto folder = voice.file.getParentDirectory();

    if (voice.kind == Voice::Kind::rvc)
    {
        const auto sameName = voice.file.withFileExtension("index");
        if (sameName.existsAsFile())
            return sameName;

        // rvc-cli and Applio name them e.g. "added_IVF256_Flat_nprobe_1_NAME_v2.index".
        for (const auto& file : folder.findChildFiles(juce::File::findFiles, false, "*.index"))
            if (file.getFileName().containsIgnoreCase(voice.name))
                return file;
    }
    else if (voice.kind == Voice::Kind::onnx)
    {
        for (const auto& file : folder.findChildFiles(juce::File::findFiles, false, "*.onnx"))
            if (looksLikeFeatureEncoder(file))
                return file;
    }

    return {};
}
} // namespace voicer
