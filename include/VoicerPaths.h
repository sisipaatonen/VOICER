#pragma once

#include <JuceHeader.h>
#include <cstdlib>

// Where VOICER keeps its files. The plugin and Model Maker both use this.
//
//   /Library/Application Support/VOICER/engine   Python, rvc-cli, base models
//   /Library/Application Support/VOICER/voices   voices that ship with VOICER
//   ~/Library/Application Support/VOICER         the user's voices, logs, renders
//
// Nothing new is stored in ~/Documents. macOS guards that folder, so the DAW had
// to ask for access, and VOICER broke for anyone who declined.
namespace voicer::paths
{
inline juce::File fromEnvironment(const char* name, const juce::File& fallback)
{
    if (const auto* value = std::getenv(name))
        if (juce::File::isAbsolutePath(value))
            return juce::File(value);

    return fallback;
}

inline juce::File systemDir()
{
    return juce::File("/Library/Application Support/VOICER");
}

inline juce::File userDir()
{
   #if JUCE_MAC
    const auto base = juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                          .getChildFile("Library/Application Support");
   #else
    const auto base = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
   #endif
    return fromEnvironment("VOICER_USER_DIR", base.getChildFile("VOICER"));
}

inline juce::File engineDir()
{
    return fromEnvironment("VOICER_ENGINE_DIR", systemDir().getChildFile("engine"));
}

inline juce::File factoryVoicesDir()
{
    return fromEnvironment("VOICER_FACTORY_VOICES_DIR", systemDir().getChildFile("voices"));
}

inline juce::File userVoicesDir()  { return userDir().getChildFile("voices"); }
inline juce::File logsDir()        { return userDir().getChildFile("logs"); }
inline juce::File rendersDir()     { return userDir().getChildFile("renders"); }
inline juce::File trainingDir()    { return userDir().getChildFile("training"); }

// Used up to 1.0.5. Only read, and only when it exists.
inline juce::File legacyDir()
{
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("VOICER");
}

inline bool isEngineInstalled()
{
    const auto engine = engineDir();
    return engine.getChildFile("python/bin/python3").existsAsFile()
        && engine.getChildFile("bridge/run_engine.sh").existsAsFile()
        && engine.getChildFile("rvc/rvc").isDirectory();
}

// Command line that runs a bridge script and sends its output to logFile.
inline juce::StringArray engineCommand(const juce::File& logFile, const juce::String& script)
{
    return { "/bin/sh",
             engineDir().getChildFile("bridge/run_engine.sh").getFullPathName(),
             logFile.getFullPathName(),
             script };
}

inline const char* engineMissingMessage()
{
    return "The voice engine is missing. Run the VOICER installer again.";
}
} // namespace voicer::paths
