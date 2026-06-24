#include "PluginEditor.h"
#include <algorithm>

VoicerRVCAudioProcessorEditor::VoicerRVCAudioProcessorEditor(VoicerRVCAudioProcessor& p)
    : AudioProcessorEditor (&p), pluginProcessor (p)
{
    setLookAndFeel (&laf);
    setSize (760, 368);

    if (! pluginProcessor.hasLoadedModel())
    {
        const auto models = pluginProcessor.getAvailableModelNames();
        if (models.size() == 1)
            pluginProcessor.loadModelByName (models[0]);
    }

    // Title
    titleLabel.setText ("VOICER", juce::dontSendNotification);
    titleLabel.setJustificationType (juce::Justification::centredLeft);
    titleLabel.setFont (juce::FontOptions (19.0f, juce::Font::bold));
    titleLabel.setColour (juce::Label::textColourId, juce::Colour (VoicerLookAndFeel::colTextPrimary));
    addAndMakeVisible (titleLabel);

    // Subtitle
    subtitleLabel.setText ("Voice Transfer", juce::dontSendNotification);
    subtitleLabel.setJustificationType (juce::Justification::centredLeft);
    subtitleLabel.setFont (juce::FontOptions (11.0f));
    subtitleLabel.setColour (juce::Label::textColourId, juce::Colour (VoicerLookAndFeel::colTextMuted));
    addAndMakeVisible (subtitleLabel);

    // Status label (coloured per state)
    statusLabel.setText (pluginProcessor.getStatusText(), juce::dontSendNotification);
    statusLabel.setJustificationType (juce::Justification::centredLeft);
    statusLabel.setFont (juce::FontOptions (12.0f));
    statusLabel.setColour (juce::Label::textColourId, juce::Colour (VoicerLookAndFeel::colStatusGreen));
    addAndMakeVisible (statusLabel);

    // Transfer info label
    transferLabel.setText ("Captured: 0.00 s  |  Rendered: 0.00 s", juce::dontSendNotification);
    transferLabel.setJustificationType (juce::Justification::centredLeft);
    transferLabel.setFont (juce::FontOptions (12.0f));
    transferLabel.setColour (juce::Label::textColourId, juce::Colour (VoicerLookAndFeel::colTextMuted));
    addAndMakeVisible (transferLabel);

    // State chip (e.g. "● Live")
    transferStateChip.setText ("● Live", juce::dontSendNotification);
    transferStateChip.setJustificationType (juce::Justification::centred);
    transferStateChip.setFont (juce::FontOptions (11.5f, juce::Font::bold));
    transferStateChip.setColour (juce::Label::textColourId,       juce::Colour (VoicerLookAndFeel::colAccentTeal));
    transferStateChip.setColour (juce::Label::backgroundColourId, juce::Colour (VoicerLookAndFeel::colAccentTeal).withAlpha (0.12f));
    addAndMakeVisible (transferStateChip);

    // Model info box
    modelInfoBox.setMultiLine (true);
    modelInfoBox.setReadOnly (true);
    modelInfoBox.setScrollbarsShown (true);
    modelInfoBox.setText (pluginProcessor.getModelInfoText(), false);
    modelInfoBox.setFont (juce::FontOptions (11.5f));
    addAndMakeVisible (modelInfoBox);

    // Buttons — load & recent models
    loadButton.addListener (this);
    addAndMakeVisible (loadButton);

    recentModelsBox.setTextWhenNothingSelected ("Recent Models");
    addAndMakeVisible (recentModelsBox);

    // Model Maker — secondary style
    modelMakerButton.addListener (this);
    addAndMakeVisible (modelMakerButton);

    // Start Transfer — primary accent button
    transferButton.addListener (this);
    transferButton.setColour (juce::TextButton::buttonColourId,  juce::Colour (VoicerLookAndFeel::colAccentPurple));
    transferButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (VoicerLookAndFeel::colAccentPurple).darker (0.2f));
    transferButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    transferButton.setColour (juce::TextButton::textColourOnId,  juce::Colours::white);
    addAndMakeVisible (transferButton);

    // Copy Status — subtle
    copyStatusButton.addListener (this);
    copyStatusButton.setColour (juce::TextButton::buttonColourId, juce::Colour (VoicerLookAndFeel::colCardInner));
    copyStatusButton.setColour (juce::TextButton::textColourOffId, juce::Colour (VoicerLookAndFeel::colTextMuted));
    addAndMakeVisible (copyStatusButton);

    recentModelsBox.onChange = [this]
    {
        if (refreshingRecentModels)
            return;

        const int selected = recentModelsBox.getSelectedItemIndex();
        if (selected < 0 || selected >= static_cast<int> (recentModelsInBox.size()))
            return;

        const auto modelName = recentModelsInBox[static_cast<size_t> (selected)];
        if (! pluginProcessor.loadModelByName (modelName))
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                    "Load Model Failed",
                                                    pluginProcessor.getStatusText());
        }

        statusLabel.setText (pluginProcessor.getStatusText(), juce::dontSendNotification);
        modelInfoBox.setText (pluginProcessor.getModelInfoText(), false);
    };

    refreshRecentModels (true);
    startTimerHz (8);
}

VoicerRVCAudioProcessorEditor::~VoicerRVCAudioProcessorEditor()
{
    stopTimer();
    setLookAndFeel (nullptr);
    loadButton.removeListener (this);
    modelMakerButton.removeListener (this);
    transferButton.removeListener (this);
    copyStatusButton.removeListener (this);
}

void VoicerRVCAudioProcessorEditor::paint (juce::Graphics& g)
{
    VoicerLookAndFeel::paintBackground (g, getLocalBounds(), true);

    // Logo marks
    VoicerLookAndFeel::paintLogoMarks (g, 22.f, 26.f);

    // Horizontal divider below header
    VoicerLookAndFeel::paintDivider (g, 66.f, 20.f, (float) getWidth() - 20.f);

    // Divider above model info box
    VoicerLookAndFeel::paintDivider (g, (float) modelInfoBox.getY() - 8.f, 20.f, (float) getWidth() - 20.f);
}

void VoicerRVCAudioProcessorEditor::resized()
{
    const int padX = 22;
    const int padY = 18;
    auto area = getLocalBounds().reduced (padX, padY);

    // ---- Header (logo + title/subtitle) ----
    auto header = area.removeFromTop (44);
    header.removeFromLeft (26);  // room for logo marks

    auto titleCol = header.removeFromLeft (200);
    titleLabel.setBounds (titleCol.removeFromTop (24));
    subtitleLabel.setBounds (titleCol.removeFromTop (16));

    area.removeFromTop (10);  // gap + painted divider

    // ---- Row 1: Load Model + Recent Models ----
    auto row1 = area.removeFromTop (34);
    loadButton.setBounds (row1.removeFromLeft (128));
    row1.removeFromLeft (8);
    recentModelsBox.setBounds (row1);

    area.removeFromTop (8);

    // ---- Row 2: Model Maker | Start Transfer | Copy ----
    auto row2 = area.removeFromTop (34);
    modelMakerButton.setBounds (row2.removeFromLeft (128));
    row2.removeFromLeft (8);
    transferButton.setBounds (row2.removeFromLeft (144));
    row2.removeFromLeft (8);
    copyStatusButton.setBounds (row2.removeFromLeft (70));

    area.removeFromTop (12);

    // ---- Transfer status row ----
    auto statusRow = area.removeFromTop (26);
    transferStateChip.setBounds (statusRow.removeFromLeft (90));
    statusRow.removeFromLeft (10);
    transferLabel.setBounds (statusRow.removeFromLeft (320));

    area.removeFromTop (4);
    statusLabel.setBounds (area.removeFromTop (20));

    area.removeFromTop (14);  // gap + painted divider

    // ---- Model Info ----
    modelInfoBox.setBounds (area);
}

void VoicerRVCAudioProcessorEditor::buttonClicked (juce::Button* button)
{
    if (button == &loadButton)
    {
        if (pluginProcessor.getAvailableModelNames().isEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync (
                juce::MessageBoxIconType::InfoIcon,
                "No Models Found",
                "Create a model with Voicer Model Maker or add an RVC .onnx/.pth model.\n\n"
                "Model folder:\n"
                + pluginProcessor.getModelsRootDirectory().getFullPathName());
        }

        modelChooser = std::make_unique<juce::FileChooser> ("Load model",
                                                             pluginProcessor.getModelsRootDirectory(),
                                                             "*.voicer.json;*.onnx;*.pth");

        auto safeThis = juce::Component::SafePointer<VoicerRVCAudioProcessorEditor> (this);
        const auto flags = juce::FileBrowserComponent::openMode
                         | juce::FileBrowserComponent::canSelectFiles;

        modelChooser->launchAsync (flags, [safeThis] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;

            const auto selected = chooser.getResult();
            if (! selected.existsAsFile())
                return;

            if (! safeThis->pluginProcessor.loadModel (selected))
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                        "Load Model Failed",
                                                        safeThis->pluginProcessor.getStatusText());
            }

            safeThis->statusLabel.setText (safeThis->pluginProcessor.getStatusText(), juce::dontSendNotification);
            safeThis->modelInfoBox.setText (safeThis->pluginProcessor.getModelInfoText(), false);
        });
    }
    else if (button == &modelMakerButton)
    {
        if (! pluginProcessor.launchModelMaker())
        {
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                    "Launch Model Maker Failed",
                                                    pluginProcessor.getStatusText());
        }
        else
        {
            knownModelTimes.clear();
            for (const auto& name : pluginProcessor.getRecentModelNames (256))
                knownModelTimes[name] = getModelLastModifiedMs (name);

            waitingForModelMakerAutoload = true;
            pendingAutoloadModel.clear();
            pendingAutoloadSize = -1;
            pendingAutoloadStableTicks = 0;
            statusLabel.setText ("Model Maker launched. Waiting for trained model...", juce::dontSendNotification);
        }
    }
    else if (button == &transferButton)
    {
        pluginProcessor.startTransfer();
    }
    else if (button == &copyStatusButton)
    {
        const auto copyText = "Status: " + pluginProcessor.getStatusText()
                            + "\nTransfer: " + pluginProcessor.getTransferStateText()
                            + "\nModel info: " + pluginProcessor.getModelInfoText();
        juce::SystemClipboard::copyTextToClipboard (copyText);
        statusLabel.setText ("Status copied to clipboard.", juce::dontSendNotification);
        return;
    }

    statusLabel.setText (pluginProcessor.getStatusText(), juce::dontSendNotification);
    modelInfoBox.setText (pluginProcessor.getModelInfoText(), false);
}

void VoicerRVCAudioProcessorEditor::timerCallback()
{
    ++recentRefreshTick;
    if ((recentRefreshTick % 8) == 0)
        refreshRecentModels (false);

    checkForModelMakerAutoload();

    // Update state chip colour + text
    const auto stateText = pluginProcessor.getTransferStateText();
    const bool isLive      = stateText.containsIgnoreCase ("live");
    const bool isCapturing = stateText.containsIgnoreCase ("captur");
    const bool isRendering = stateText.containsIgnoreCase ("render");
    const bool isPlaying   = stateText.containsIgnoreCase ("play");
    const bool isReady     = stateText.containsIgnoreCase ("ready");

    juce::Colour chipColour = juce::Colour (VoicerLookAndFeel::colAccentTeal);
    juce::String chipText   = "\u25cf " + stateText;

    if (isCapturing)        chipColour = juce::Colour (VoicerLookAndFeel::colStatusOrange);
    else if (isRendering)   chipColour = juce::Colour (VoicerLookAndFeel::colAccentPurple);
    else if (isPlaying)     chipColour = juce::Colour (VoicerLookAndFeel::colAccentPurple);
    else if (isReady)       chipColour = juce::Colour (VoicerLookAndFeel::colStatusGreen);
    else if (! isLive)      chipColour = juce::Colour (VoicerLookAndFeel::colTextMuted);

    transferStateChip.setColour (juce::Label::textColourId,       chipColour);
    transferStateChip.setColour (juce::Label::backgroundColourId, chipColour.withAlpha (0.13f));
    transferStateChip.setText (chipText, juce::dontSendNotification);

    const auto captured  = pluginProcessor.getCapturedSeconds();
    const auto rendered  = pluginProcessor.getRenderedSeconds();
    transferLabel.setText (
        "Captured: " + juce::String (captured, 2) + " s"
        + "  \u2502  Rendered: " + juce::String (rendered, 2) + " s",
        juce::dontSendNotification);

    statusLabel.setText (pluginProcessor.getStatusText(), juce::dontSendNotification);
    modelInfoBox.setText (pluginProcessor.getModelInfoText(), false);
}

void VoicerRVCAudioProcessorEditor::refreshRecentModels (bool resetSelectionIfMissing)
{
    const auto selectedName = recentModelsBox.getText();
    const auto names = pluginProcessor.getRecentModelNames (20);

    std::vector<juce::String> newNames;
    newNames.reserve (static_cast<size_t> (names.size()));
    for (const auto& name : names)
        newNames.push_back (name);

    if (newNames == recentModelsInBox && ! resetSelectionIfMissing)
        return;

    refreshingRecentModels = true;
    recentModelsBox.clear (juce::dontSendNotification);
    recentModelsInBox = std::move (newNames);

    int selectedIndex = -1;
    for (int i = 0; i < static_cast<int> (recentModelsInBox.size()); ++i)
    {
        const auto& name = recentModelsInBox[static_cast<size_t> (i)];
        recentModelsBox.addItem (name, i + 1);
        if (name == selectedName)
            selectedIndex = i;
    }

    if (selectedIndex >= 0)
    {
        recentModelsBox.setSelectedItemIndex (selectedIndex, juce::dontSendNotification);
    }
    else if (resetSelectionIfMissing)
    {
        recentModelsBox.setSelectedId (0, juce::dontSendNotification);
    }

    refreshingRecentModels = false;
}

juce::int64 VoicerRVCAudioProcessorEditor::getModelLastModifiedMs (const juce::String& modelName) const
{
    const auto modelsDir = pluginProcessor.getModelsRootDirectory();
    juce::int64 latestMs = 0;

    auto consider = [&latestMs] (const juce::File& file)
    {
        if (! file.existsAsFile())
            return;

        latestMs = juce::jmax (latestMs, file.getLastModificationTime().toMilliseconds());
    };

    consider (modelsDir.getChildFile (modelName + ".voicer.json"));
    consider (modelsDir.getChildFile (modelName + ".onnx"));
    consider (modelsDir.getChildFile (modelName + ".pth"));
    consider (modelsDir.getChildFile (modelName + ".index"));
    consider (modelsDir.getChildFile (modelName + ".rvc_profile.json"));

    return latestMs;
}

bool VoicerRVCAudioProcessorEditor::isModelReadyForAutoload (const juce::String& modelName) const
{
    const auto modelsDir = pluginProcessor.getModelsRootDirectory();
    const auto profile = modelsDir.getChildFile (modelName + ".voicer.json");
    if (profile.existsAsFile())
        return profile.getSize() > 0;

    const auto onnx = modelsDir.getChildFile (modelName + ".onnx");
    if (onnx.existsAsFile())
        return onnx.getSize() > 0;

    const auto pth = modelsDir.getChildFile (modelName + ".pth");
    if (pth.existsAsFile())
    {
        if (pth.getSize() <= 0)
            return false;

        const auto index = modelsDir.getChildFile (modelName + ".index");
        return index.existsAsFile() && index.getSize() > 0;
    }

    return false;
}

void VoicerRVCAudioProcessorEditor::checkForModelMakerAutoload()
{
    if (! waitingForModelMakerAutoload)
        return;

    const auto recentNames = pluginProcessor.getRecentModelNames (30);
    juce::String candidateName;
    juce::int64 candidateLastModified = 0;

    for (const auto& name : recentNames)
    {
        const auto nowMs = getModelLastModifiedMs (name);
        const auto it = knownModelTimes.find (name);
        const auto previousMs = (it != knownModelTimes.end()) ? it->second : 0;

        if (nowMs > previousMs && nowMs > 0)
        {
            candidateName = name;
            candidateLastModified = nowMs;
            break;
        }
    }

    if (candidateName.isEmpty())
        return;

    if (candidateName != pendingAutoloadModel)
    {
        pendingAutoloadModel = candidateName;
        pendingAutoloadSize = -1;
        pendingAutoloadStableTicks = 0;
    }

    if (! isModelReadyForAutoload (pendingAutoloadModel))
    {
        pendingAutoloadSize = -1;
        pendingAutoloadStableTicks = 0;
        return;
    }

    const auto modelsDir = pluginProcessor.getModelsRootDirectory();
    auto primaryFile = modelsDir.getChildFile (pendingAutoloadModel + ".voicer.json");
    if (! primaryFile.existsAsFile())
        primaryFile = modelsDir.getChildFile (pendingAutoloadModel + ".onnx");
    if (! primaryFile.existsAsFile())
        primaryFile = modelsDir.getChildFile (pendingAutoloadModel + ".pth");

    if (! primaryFile.existsAsFile())
        return;

    const auto currentSize = primaryFile.getSize();
    if (currentSize <= 0)
        return;

    if (currentSize == pendingAutoloadSize)
        ++pendingAutoloadStableTicks;
    else
    {
        pendingAutoloadSize = currentSize;
        pendingAutoloadStableTicks = 0;
        return;
    }

    constexpr int kStableTicksBeforeAutoload = 8;
    if (pendingAutoloadStableTicks < kStableTicksBeforeAutoload)
        return;

    if (! pluginProcessor.loadModelByName (pendingAutoloadModel))
    {
        pendingAutoloadStableTicks = 0;
        pendingAutoloadSize = -1;
        return;
    }

    knownModelTimes[pendingAutoloadModel] = candidateLastModified;
    waitingForModelMakerAutoload = false;
    refreshRecentModels (false);

    auto it = std::find (recentModelsInBox.begin(), recentModelsInBox.end(), pendingAutoloadModel);
    if (it != recentModelsInBox.end())
    {
        const auto idx = static_cast<int> (std::distance (recentModelsInBox.begin(), it));
        refreshingRecentModels = true;
        recentModelsBox.setSelectedItemIndex (idx, juce::dontSendNotification);
        refreshingRecentModels = false;
    }

    pendingAutoloadModel.clear();
    pendingAutoloadSize = -1;
    pendingAutoloadStableTicks = 0;

    statusLabel.setText (pluginProcessor.getStatusText(), juce::dontSendNotification);
    modelInfoBox.setText (pluginProcessor.getModelInfoText(), false);
}
