#include "TimelineDisplay.h"
#include <algorithm>
#include <cmath>

namespace voicer::ui
{
namespace
{
constexpr float kSlotWidth = 4.5f;
constexpr double kPixelsPerSecond = kSlotWidth * VoicerRVCAudioProcessor::kSlotsPerSecond;
constexpr double kPlayheadShare = 1.0 / 3.0;    // where the playhead stays while the track scrolls
constexpr double kShortestTrack = 30.0;

// Quiet singing should still be visible.
float heightOf(float level, float available)
{
    return juce::jmax(2.0f, std::sqrt(juce::jlimit(0.0f, 1.0f, level)) * available);
}

void drawLevel(juce::Graphics& g, float centreX, juce::Rectangle<float> area, float level)
{
    g.fillRect(juce::Rectangle<float>(2.5f, heightOf(level, area.getHeight())).withCentre({ centreX, area.getCentreY() }));
}
} // namespace

//==============================================================================
TimelineDisplay::Action::Action(const juce::String& iconName, const juce::String& label)
    : Button(label), icon(iconName)
{
}

void TimelineDisplay::Action::setFace(const juce::String& iconName, const juce::String& label)
{
    icon = iconName;
    setButtonText(label);
    setTitle(label);
}

int TimelineDisplay::Action::getIdealWidth() const
{
    return juce::roundToInt(juce::GlyphArrangement::getStringWidth(sans(13.0f), getButtonText())) + 52;
}

void TimelineDisplay::Action::paintButton(juce::Graphics& g, bool isOver, bool isDown)
{
    auto area = getLocalBounds().toFloat();
    g.setColour(colour::screenLow.brighter(isDown ? 0.0f : (isOver ? 0.25f : 0.1f)));
    g.fillRoundedRectangle(area, corner);
    if (hasKeyboardFocus(true))
    {
        g.setColour(colour::glow);
        g.drawRoundedRectangle(area.reduced(1.0f), corner - 1.0f, 1.5f);
    }

    area.reduce(11.0f, 0.0f);
    drawIcon(g, icon, area.removeFromLeft(15.0f).withSizeKeepingCentre(15.0f, 15.0f), colour::glow);
    g.setColour(colour::glow);
    g.setFont(sans(13.0f));
    g.drawText(getButtonText(), area.withTrimmedLeft(7.0f), juce::Justification::centredLeft, false);
}

//==============================================================================
TimelineDisplay::TimelineDisplay(VoicerRVCAudioProcessor& owner) : audio(owner)
{
    setTitle("Timeline");
    for (auto* action : { &convertAction, &removeAction, &undoAction })
        addChildComponent(action);

    convertAction.onClick = [this] { audio.convertPending(); };
    removeAction.onClick = [this] { audio.removeTake(selectedId); };
    undoAction.onClick = [this] { audio.undo(); };

    lastStage = audio.getStage();
    lastPlayhead = audio.getPlayheadSeconds();
}

void TimelineDisplay::resized()
{
    auto area = getLocalBounds().toFloat().reduced(18.0f, 13.0f);
    ruler = area.removeFromTop(17.0f);
    text = area.removeFromBottom(40.0f);
    area.removeFromBottom(12.0f);
    strip = area.removeFromBottom(10.0f);
    area.removeFromBottom(12.0f);
    wave = area;
    layOutActions();
}

void TimelineDisplay::setMessage(const Message& newMessage)
{
    message = newMessage;
}

std::shared_ptr<const VoicerRVCAudioProcessor::Take> TimelineDisplay::getSelectedTake() const
{
    for (const auto& take : *audio.getTakes())
        if (take->cacheId == selectedId)
            return take;
    return nullptr;
}

bool TimelineDisplay::isPlayheadInTake() const
{
    const auto list = audio.getTakes();
    const auto playhead = audio.getPlayheadSeconds();
    return std::any_of(list->begin(), list->end(), [playhead] (const auto& take)
                       { return playhead >= take->startSeconds() && playhead < take->endSeconds(); });
}

void TimelineDisplay::refresh()
{
    const auto stage = audio.getStage();
    const auto playing = audio.isPlaying();
    const auto playhead = audio.getPlayheadSeconds();

    if (playing || std::abs(playhead - lastPlayhead) > 0.001)
        followsPlayhead = true;
    lastPlayhead = playhead;
    furthestPlayhead = juce::jmax(furthestPlayhead, playhead);

    // A finished recording is the next thing to look at.
    if (stage != lastStage)
    {
        if (stage == Stage::converting && ! audio.isChangingVoice())
            selectedId.clear();
        if (lastStage == Stage::converting && stage == Stage::ready && ! wasChangingVoice && audio.getPendingRecording() == nullptr)
            select(audio.getTakes()->back());
    }
    lastStage = stage;
    wasChangingVoice = audio.isChangingVoice();
    if (const auto pending = audio.getPendingRecording(); pending != nullptr && stage == Stage::converting && ! playing)
        lookAt(*pending);

    if (followsPlayhead)
        viewTarget = juce::jmax(juce::jmin(0.0, playhead), playhead - secondsInView() * kPlayheadShare);

    // Jumps glide, playback does not lag behind.
    const auto distance = viewTarget - viewStart;
    viewStart = std::abs(distance) < 0.15 ? viewTarget : viewStart + distance * 0.35;

    convertAction.setVisible(audio.isIdle() && audio.getPendingRecording() != nullptr);
    // Only offer to remove what the user can see.
    const auto selected = getSelectedTake();
    removeAction.setVisible(audio.isIdle() && selected != nullptr && selected->endSeconds() > viewStart
                            && selected->startSeconds() < viewStart + secondsInView());
    undoAction.setVisible(audio.canUndo());
    undoAction.setFace(audio.isUndoRedo() ? "arrow-clockwise" : "arrow-counter-clockwise", audio.isUndoRedo() ? "Redo" : "Undo");
    layOutActions();
    repaint();
}

void TimelineDisplay::layOutActions()
{
    auto area = text.toNearestInt();
    for (auto* action : { &undoAction, &removeAction, &convertAction })
    {
        if (! action->isVisible())
            continue;
        action->setBounds(area.removeFromRight(action->getIdealWidth()).withSizeKeepingCentre(action->getIdealWidth(), 32));
        area.removeFromRight(8);
    }
}

//==============================================================================
// Moving around

float TimelineDisplay::xOf(double seconds) const        { return wave.getX() + static_cast<float>((seconds - viewStart) * kPixelsPerSecond); }
double TimelineDisplay::secondsAt(float x) const        { return viewStart + (x - wave.getX()) / kPixelsPerSecond; }
double TimelineDisplay::secondsInView() const           { return wave.getWidth() / kPixelsPerSecond; }

double TimelineDisplay::trackSeconds() const
{
    auto end = juce::jmax(kShortestTrack, furthestPlayhead);
    for (const auto& take : *audio.getTakes())
        end = juce::jmax(end, take->endSeconds());
    if (const auto pending = audio.getPendingRecording())
        end = juce::jmax(end, pending->endSeconds());
    return end;
}

void TimelineDisplay::lookAt(const Processor::Clip& clip)
{
    // Short clips go in the middle. Long ones start near the left edge.
    followsPlayhead = false;
    const auto margin = juce::jmax(secondsInView() * 0.06, (secondsInView() - clip.seconds()) * 0.5);
    viewTarget = juce::jmax(0.0, clip.startSeconds() - margin);
}

void TimelineDisplay::select(const std::shared_ptr<const Processor::Take>& take)
{
    selectedId = take != nullptr ? take->cacheId : juce::String();
    if (take != nullptr && ! audio.isPlaying())
        lookAt(*take);
}

void TimelineDisplay::mouseDown(const juce::MouseEvent& event)
{
    if (audio.getStage() == Stage::recording)
        return;

    const auto takes = audio.getTakes();
    if (wave.contains(event.position))
    {
        const auto seconds = secondsAt(event.position.x);
        const auto hit = std::find_if(takes->rbegin(), takes->rend(), [seconds] (const auto& take)
                                      { return seconds >= take->startSeconds() && seconds < take->endSeconds(); });
        selectedId = hit != takes->rend() ? (*hit)->cacheId : juce::String();
    }
    else if (strip.expanded(0.0f, 9.0f).contains(event.position))
    {
        const auto secondsPerPixel = trackSeconds() / strip.getWidth();
        const auto seconds = (event.position.x - strip.getX()) * secondsPerPixel;

        // A short take is only a few pixels wide here, so allow a near miss.
        std::shared_ptr<const Processor::Take> nearest;
        auto nearestDistance = 8.0 * secondsPerPixel;
        for (const auto& take : *takes)
        {
            const auto distance = juce::jmax(0.0, take->startSeconds() - seconds, seconds - take->endSeconds());
            if (distance <= nearestDistance)
            {
                nearest = take;
                nearestDistance = distance;
            }
        }

        select(nearest);
        if (nearest == nullptr && ! audio.isPlaying())
        {
            followsPlayhead = false;
            viewTarget = juce::jmax(0.0, seconds - secondsInView() * 0.5);
        }
    }
    refresh();
}

void TimelineDisplay::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    if (audio.isPlaying())
        return;

    const auto movement = std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
    followsPlayhead = false;
    viewTarget = juce::jlimit(0.0, juce::jmax(0.0, trackSeconds() - secondsInView() * 0.5), viewTarget - movement * 6.0);
}

//==============================================================================
// Drawing

void TimelineDisplay::paint(juce::Graphics& g)
{
    drawScreen(g, getLocalBounds().toFloat());

    if (audio.getStage() == Stage::recording)
    {
        drawRecording(g);
    }
    else
    {
        drawWaveform(g);
        drawRuler(g);
        drawStrip(g);
    }

    auto area = text;
    for (const auto* action : { &undoAction, &removeAction, &convertAction })
        if (action->isVisible())
            area = area.withRight(juce::jmin(area.getRight(), static_cast<float>(action->getX()) - 14.0f));

    g.setColour(message.important ? colour::accent : colour::glow);
    g.setFont(mono(16.0f, true));
    g.drawText(message.headline, area.removeFromTop(20.0f), juce::Justification::centredLeft, true);
    g.setColour(colour::glowSoft.brighter(0.2f));
    g.setFont(sans(13.0f));
    g.drawText(message.detail, area, juce::Justification::centredLeft, true);
}

void TimelineDisplay::drawRecording(juce::Graphics& g) const
{
    const auto levels = audio.getRecordingLevels();
    const auto area = ruler.getUnion(strip);
    const auto step = area.getWidth() / static_cast<float>(levels.size());
    for (size_t i = 0; i < levels.size(); ++i)
    {
        g.setColour(levels[i] > 0.0f ? colour::accent : colour::screenLow.brighter(0.25f));
        drawLevel(g, area.getX() + (static_cast<float>(i) + 0.5f) * step, area.reduced(0.0f, 12.0f), levels[i]);
    }
}

void TimelineDisplay::drawRuler(juce::Graphics& g) const
{
    const juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(ruler.getUnion(wave).toNearestInt());
    g.setFont(mono(11.0f));

    const auto mark = [this, &g] (double seconds, const juce::String& label)
    {
        const auto x = xOf(seconds);
        g.setColour(colour::screenLow.brighter(0.3f));
        g.fillRect(x, ruler.getY() + 1.0f, 1.0f, label.isEmpty() ? 4.0f : 12.0f);
        if (label.isNotEmpty())
        {
            g.setColour(colour::glowSoft);
            g.drawText(label, juce::Rectangle<float>(x + 5.0f, ruler.getY(), 60.0f, 13.0f), juce::Justification::centredLeft, false);
        }
    };

    const auto end = viewStart + secondsInView();
    const auto musical = audio.getMusical();
    const auto secondsPerBar = musical.secondsPerBeat * musical.beatsPerBar;

    if (secondsPerBar > 0.05)
    {
        const auto beats = juce::roundToInt(musical.beatsPerBar);
        for (auto bar = static_cast<int>(std::floor((viewStart - musical.barStart) / secondsPerBar)) - 1;; ++bar)
        {
            const auto start = musical.barStart + bar * secondsPerBar;
            if (start > end)
                break;
            const auto number = musical.bar + bar;
            if (number < 1)
                continue;
            mark(start, juce::String(number));
            for (int beat = 1; beat < beats; ++beat)
                mark(start + beat * musical.secondsPerBeat, {});
        }
    }
    else
    {
        for (auto second = juce::jmax(0, static_cast<int>(viewStart) - 1); second <= end; ++second)
            mark(second, juce::String(second / 60) + ":" + juce::String(second % 60).paddedLeft('0', 2));
    }

    g.setColour(colour::accent);
    g.fillRect(xOf(audio.getPlayheadSeconds()) - 1.0f, ruler.getY(), 2.0f, wave.getBottom() - ruler.getY());
}

void TimelineDisplay::drawWaveform(juce::Graphics& g) const
{
    const juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(wave.expanded(1.0f).toNearestInt());

    const auto takes = audio.getTakes();
    const auto pending = audio.getPendingRecording();
    const auto converting = audio.getStage() == Stage::converting;
    const auto changingVoice = audio.isChangingVoice();

    const auto panelOf = [this] (const Processor::Clip& clip)
    {
        return wave.withX(xOf(clip.startSeconds())).withRight(xOf(clip.endSeconds()));
    };

    for (const auto& take : *takes)
    {
        const auto panel = panelOf(*take);
        g.setColour(take->cacheId == selectedId ? colour::screenLow.brighter(0.12f) : colour::screenLow.withAlpha(0.75f));
        g.fillRoundedRectangle(panel, 5.0f);
        if (take->cacheId == selectedId)
        {
            g.setColour(colour::glowSoft);
            g.drawRoundedRectangle(panel.reduced(0.5f), 5.0f, 1.0f);
        }
    }
    if (pending != nullptr)
    {
        g.setColour(colour::screen);
        g.fillRect(panelOf(*pending));
        g.setColour(colour::screenLow.brighter(0.3f));
        g.drawRoundedRectangle(panelOf(*pending).reduced(0.5f), 5.0f, 1.0f);
    }

    // While converting, a band of light moves across what is being converted.
    const auto sweep = wave.getX() + wave.getWidth() * static_cast<float>(std::fmod(audio.getConvertingSeconds() * 0.45, 1.0));

    const auto first = static_cast<juce::int64>(std::floor(viewStart * Processor::kSlotsPerSecond));
    const auto last = first + static_cast<juce::int64>(wave.getWidth() / kSlotWidth) + 1;
    for (auto slot = first; slot <= last; ++slot)
    {
        const auto seconds = (static_cast<double>(slot) + 0.5) / Processor::kSlotsPerSecond;
        const auto x = xOf(seconds);
        const auto covers = [seconds] (const Processor::Clip& clip)
        {
            return seconds >= clip.startSeconds() && seconds < clip.endSeconds();
        };
        const auto working = colour::glowSoft.withAlpha(0.55f)
                                 .interpolatedWith(colour::accent, juce::jmax(0.0f, 1.0f - std::abs(x - sweep) / 90.0f));

        const auto area = wave.reduced(0.0f, 8.0f);
        if (pending != nullptr && covers(*pending))
        {
            g.setColour(converting ? working : colour::glowSoft.withAlpha(0.55f));
            drawLevel(g, x, area, pending->levelAt(slot));
        }
        else if (const auto take = std::find_if(takes->rbegin(), takes->rend(), [&covers] (const auto& t) { return covers(*t); });
                 take != takes->rend())
        {
            g.setColour(changingVoice && (*take)->original != nullptr ? working : colour::glow);
            drawLevel(g, x, area, (*take)->levelAt(slot));
        }
        else if (slot >= 0)
        {
            const auto level = audio.getTrackLevel(slot);
            g.setColour(level > 0.0f ? colour::glowSoft.withAlpha(0.5f) : colour::screenLow.brighter(0.15f));
            drawLevel(g, x, area, level);
        }
    }
}

void TimelineDisplay::drawStrip(juce::Graphics& g) const
{
    const auto total = trackSeconds();
    const auto part = [this, total] (double from, double to, float narrowest)
    {
        const auto x = strip.getX() + strip.getWidth() * static_cast<float>(juce::jlimit(0.0, 1.0, from / total));
        const auto right = strip.getX() + strip.getWidth() * static_cast<float>(juce::jlimit(0.0, 1.0, to / total));
        return strip.withX(x).withRight(juce::jmax(x + narrowest, right));
    };

    g.setColour(colour::screenLow.withAlpha(0.7f));
    g.fillRoundedRectangle(strip, 3.0f);
    g.setColour(colour::screenLow.brighter(0.22f));
    g.fillRoundedRectangle(part(viewStart, viewStart + secondsInView(), 4.0f), 3.0f);

    for (const auto& take : *audio.getTakes())
    {
        g.setColour(take->cacheId == selectedId ? colour::glow : colour::glowSoft);
        g.fillRoundedRectangle(part(take->startSeconds(), take->endSeconds(), 3.0f).reduced(0.0f, 2.0f), 1.5f);
    }

    const auto playhead = audio.getPlayheadSeconds();
    g.setColour(colour::accent);
    g.fillRect(part(playhead, playhead, 2.0f).withWidth(2.0f).expanded(0.0f, 2.0f));
}
} // namespace voicer::ui
