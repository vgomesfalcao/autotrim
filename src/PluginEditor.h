#pragma once

#include "LookAndFeel.h"
#include "PluginProcessor.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <functional>

namespace autotrim
{
// Horizontal peak meter with a target-anchored nonlinear scale: the target
// mark sits at ~70% of the width, the 12 dB below it get the most pixels
// (that's where the action is), everything far below is compressed into the
// first quarter, and whatever exceeds the target runs to the right edge.
class MeterBar : public juce::Component
{
public:
    // sourceLive is false when the audio thread has stopped updating the
    // shared value (transport stopped / plugin not being called); the meter
    // then drains on the UI clock so a frozen peak doesn't stick.
    void setLevelLin(float newLevelLin, bool sourceLive = true);
    // The scale's fixed reference point — 0 dBFS for peak meters, the LUFS
    // target for the loudness meter — never varies per channel/instance, so
    // every meter shares the same geometry and marks are genuinely
    // comparable and move with their real value.
    void setHotDb(float newHotDb);
    // Where to draw the mark (e.g. the per-channel Target, or target − trim
    // for the input meter); moves freely within the fixed scale.
    void setTickDb(float newTickDb);
    void setTickVisible(bool shouldShow) { tickVisible = shouldShow; }
    // The input meter shows only the live level — no peak-hold flag (and thus
    // no red "over target" marker; the input isn't something to keep under a
    // target, it's just what's arriving).
    void setPeakHoldEnabled(bool shouldHold) { peakHoldEnabled = shouldHold; }
    void setUnit(const juce::String& newUnit) { unit = newUnit; }
    // Off: no numeric gutter, the bar takes the whole width and every mark
    // stays inside it (compact rows, where pixels are scarce).
    void setReadoutVisible(bool shouldShow) { readoutVisible = shouldShow; }
    // Yellow fill while an AGC correction is acting on this channel.
    void setAgcTint(bool shouldTint);
    void paint(juce::Graphics& g) override;

private:
    float mapDbToFrac(float db) const;

    float levelDb = -200.0f; // displayed level (ballistics applied)
    double displayStepMs = 0.0;
    float hotDb = 0.0f;
    float tickDb = -10.0f;
    bool tickVisible = true;
    bool peakHoldEnabled = true;
    bool readoutVisible = true;
    juce::String unit { " dB" };
    // Console-style readability: peak-hold marker (compare against the target
    // calmly) and a slow-refresh numeric readout.
    bool agcTint = false;
    float holdDb = -200.0f;
    double holdSetMs = 0.0;
    double holdLastStepMs = 0.0; // dt anchor for the fall, independent of holdSetMs
    float textDb = -200.0f;
    double textSetMs = 0.0;
};

// Designed status strip: TRIM chip with the total applied gain, plus a
// bipolar center-zero bar showing the rider's live correction within its
// ride range. Replaces the old hard-to-read text line.
class StatusStrip : public juce::Component
{
public:
    enum State { normal = 0, armed, measuring, noSignal };

    void update(float riderOffsetDb, float rideRangeDb, bool riderEnabled, State newState,
                float protectDb, float agcDb);
    void paint(juce::Graphics& g) override;

private:
    float offset = 0.0f, range = 6.0f, protect = 0.0f, agc = 0.0f;
    bool riderOn = false;
    State state = normal;
};

// Per-channel view: name, meter, target, trim readout and toggles.
class ChannelView : public juce::Component
{
public:
    explicit ChannelView(AutoTrimProcessor& processor);
    void resized() override;
    void paint(juce::Graphics& g) override;
    void refresh();
    int desiredHeight() const;

private:
    AutoTrimProcessor& proc;
    juce::String lastPlaceholder;
    juce::Rectangle<int> configCard;
    bool advancedOpen = false; // "Avançado" disclosure, closed by default
    juce::TextButton advancedButton;

    juce::Label title, nameCaption, presetCaption, profileCaption, sensCaption, speedCaption,
        agcTimeCaption, agcRangeCaption, sectionLabel;
    juce::TextEditor nameEditor;
    juce::ComboBox presetBox, profileBox;
    MeterBar meter, outMeter;
    StatusStrip statusStrip;
    juce::Label meterCaption, outMeterCaption, targetCaption, trimCaption;
    juce::Slider targetSlider, trimSlider, sensSlider, speedSlider, agcTimeSlider,
        agcRangeSlider;
    juce::TextButton measureButton { "Regular ganho" };
    // Dual-purpose, state-driven: idle shows "Regular rápido" (a short fixed
    // duration/window instead of the configured default, for sources like
    // kick/snare that repeat often enough not to need the full wait);
    // measuring a drum channel shows "Concluir agora" (ends the listening
    // window now with whatever was captured). Hidden while measuring a
    // non-drum channel — no early-finish for those, only the fast start.
    juce::TextButton quickButton;
    juce::ToggleButton automationToggle { utf8("Automação") },
        riderToggle { utf8("Rider (modo contínuo)") },
        clipGuardToggle { utf8("Clip Guard (corte anti-clip)") },
        agcToggle { utf8("AGC (reajuste do ganho)") },
        peakModeToggle { utf8("Medir pelo pico mais alto (em vez da média)") },
        phaseToggle { utf8("Inverter fase (polaridade)") },
        panelToggle { utf8("Usar esta instância como painel de controle") };

    juce::AudioProcessorValueTreeState::SliderAttachment targetAttachment, trimAttachment,
        sensAttachment, speedAttachment, agcTimeAttachment, agcRangeAttachment;
    juce::AudioProcessorValueTreeState::ButtonAttachment automationAttachment, riderAttachment,
        clipGuardAttachment, agcAttachment, peakModeAttachment, phaseAttachment;
    // Created after the box is populated (attachment applies the stored value).
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> profileAttachment;
};

// Vector-drawn icon button for the panel views: never depends on a font
// having the glyph, and each control has its own recognisable shape.
class MiniIconButton : public juce::Button
{
public:
    enum class Icon { power, phase, expand, cancel, bolt, check };

    explicit MiniIconButton(Icon iconToDraw) : juce::Button({}), icon(iconToDraw) {}
    void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
    void setIcon(Icon newIcon)
    {
        if (icon != newIcon)
        {
            icon = newIcon;
            repaint();
        }
    }

private:
    Icon icon;
};

// Quiet outlined button for secondary actions: the per-row one repeats on
// every channel, so it only lights up under the mouse.
class MiniOutlineButton : public juce::TextButton
{
public:
    void paintButton(juce::Graphics& g, bool highlighted, bool down) override;
    juce::Colour hoverColour { colours::accent };
};

// One row of the panel's channel list: include/polarity icons, identity with
// the channel's state under it, in/out meters, Ganho knob, preset, measure.
class PanelRow : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit PanelRow(std::shared_ptr<ChannelShared> channel);
    void resized() override;
    void paint(juce::Graphics& g) override;
    void refresh();

    std::shared_ptr<ChannelShared> shared;
    // Set by PanelView after construction; absent (empty) at a list boundary.
    std::function<void()> onMoveUp, onMoveDown;

private:
    juce::String name, subline;
    juce::Colour nameColour, sublineColour;
    juce::Rectangle<int> nameArea, meterLabelArea;
    MeterBar meter, outMeter;
    MiniOutlineButton regButton; // "Regular" / "Cancelar" while measuring
    // Dual-purpose, state-driven: idle shows a bolt (fast fixed
    // duration/window); measuring a drum channel shows a check (ends it now
    // with whatever was captured — real cancel stays on regButton).
    MiniIconButton quickButton { MiniIconButton::Icon::bolt };
    // ArrowButton paints a triangle Path — no font, so it never truncates to
    // "…" the way a tiny text button does. Direction: 0.75 = up, 0.25 = down.
    juce::ArrowButton moveUpButton { "up", 0.75f, colours::subtext };
    juce::ArrowButton moveDownButton { "down", 0.25f, colours::subtext };
    juce::Slider trimKnob;
    juce::ComboBox presetBox;
    MiniIconButton automationToggle { MiniIconButton::Icon::power };
    MiniIconButton phaseToggle { MiniIconButton::Icon::phase };
};

// Compact-panel row: include/polarity icons, name, post-trim meter, the
// calibrated Ganho (read-only, no knob — this view is for glancing during the
// show, not adjusting) with the channel's state under it, measure buttons.
class MiniPanelRow : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit MiniPanelRow(std::shared_ptr<ChannelShared> channel);
    void resized() override;
    void paint(juce::Graphics& g) override;
    void refresh();

    std::shared_ptr<ChannelShared> shared;

private:
    // Everything paint() draws; compared on refresh to repaint only on change.
    struct Display
    {
        juce::String name, gain, tag, progress;
        juce::Colour nameColour, gainColour, tagColour;
        bool operator==(const Display& o) const
        {
            return name == o.name && gain == o.gain && tag == o.tag && progress == o.progress
                   && nameColour == o.nameColour && gainColour == o.gainColour
                   && tagColour == o.tagColour;
        }
    };

    void layoutMeter();

    Display display;
    juce::Rectangle<int> nameArea, meterArea, gainArea;
    MeterBar outMeter;
    MiniOutlineButton regButton; // "Regular" / "Cancelar" while measuring
    // Dual-purpose, state-driven like the full panel row's: idle shows
    // a bolt (fast fixed duration/window); measuring a drum channel shows a
    // check (ends it now — real cancel, discarding the capture, stays on
    // regButton).
    MiniIconButton quickButton { MiniIconButton::Icon::bolt };
    // Quick include/exclude from "Regular ganhos de todos os canais", and
    // polarity invert, without leaving the compact view — mirror the full
    // panel row's automationToggle/phaseToggle.
    MiniIconButton automationToggle { MiniIconButton::Icon::power };
    MiniIconButton phaseToggle { MiniIconButton::Icon::phase };
};

// Minimal panel for piloting the live show: measure button + one meter per
// channel in a small always-glanceable window.
class MiniPanelView : public juce::Component
{
public:
    explicit MiniPanelView(AutoTrimProcessor& processor);
    void resized() override;
    void refresh();
    int desiredHeight() const;

private:
    void rebuildRowsIfNeeded();
    void layoutRows();

    AutoTrimProcessor& proc;
    juce::TextButton measureButton { "Regular todos" };
    MiniIconButton cancelButton { MiniIconButton::Icon::cancel };
    MiniIconButton expandButton { MiniIconButton::Icon::expand };
    juce::Label lufsCaption;
    MeterBar lufsMeter;
    double progressValue = 0.0;
    juce::ProgressBar progressBar { progressValue };
    juce::Viewport viewport;
    juce::Component rowContainer;
    std::vector<std::unique_ptr<MiniPanelRow>> rows;
    juce::TooltipWindow tooltips { this };
};

// Panel view: global settings, mass measurement, live channel list.
class PanelView : public juce::Component
{
public:
    explicit PanelView(AutoTrimProcessor& processor);
    void resized() override;
    void paint(juce::Graphics& g) override;
    void refresh();

private:
    AutoTrimProcessor& proc;

    juce::Label durationCaption, drumWindowCaption, peakPctCaption, maxTrimCaption, emptyLabel,
        lufsCaption;
    juce::Rectangle<int> settingsArea, headerArea;
    MeterBar lufsMeter;
    juce::Slider durationSlider, drumWindowSlider, peakPctSlider, maxTrimSlider;
    juce::TextButton measureButton { "Regular todos" };
    MiniOutlineButton cancelButton;
    MiniOutlineButton resetButton;
    MiniOutlineButton compactButton;
    double progressValue = 0.0;
    juce::ProgressBar progressBar { progressValue };
    juce::Viewport viewport;
    juce::Component rowContainer;
    std::vector<std::unique_ptr<PanelRow>> rows;
    MiniOutlineButton channelModeButton;
    juce::TooltipWindow tooltips { this };

    void rebuildRowsIfNeeded();
    void layoutRows();
    // Swaps the manual panel order between the channels currently at
    // positions a and b in the sorted list (re-fetched fresh each time, so
    // it never acts on a stale snapshot).
    void swapOrder(size_t a, size_t b);
};

class AutoTrimEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AutoTrimEditor(AutoTrimProcessor& processor);
    ~AutoTrimEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    enum class ViewMode { channel, panel, mini };

    void timerCallback() override;
    void rebuildView();
    ViewMode currentMode() const;

    AutoTrimProcessor& proc;
    AutoTrimLookAndFeel lookAndFeel;
    std::unique_ptr<juce::Component> view;
    ViewMode viewMode = ViewMode::channel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AutoTrimEditor)
};
} // namespace autotrim
