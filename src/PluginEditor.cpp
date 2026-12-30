#include "PluginEditor.h"

#include "Dsp.h"
#include "Measurement.h"
#include "Presets.h"

namespace autotrim
{
namespace
{
    constexpr int kChannelWidth = 460;
    constexpr int kPanelWidth = 860;
    constexpr int kPanelHeight = 616;
    // Tall enough for a usable per-row gain knob and a two-line identity.
    constexpr int kRowHeight = 48;
    // Row columns, shared with the header captions: left edges from the row's
    // left, and distances from its right edge.
    constexpr int kPanelNameX = 56;
    constexpr int kPanelMeterX = 204;
    constexpr int kPanelPresetRight = 228;
    constexpr int kPanelGainRight = 344;

    juce::String formatDb(float db)
    {
        return (db >= 0.0f ? "+" : "") + juce::String(db, 1) + " dB";
    }

    void styleCaption(juce::Label& label, const juce::String& text)
    {
        label.setText(text, juce::dontSendNotification);
        label.setFont(juce::Font(juce::FontOptions(14.0f)));
        label.setColour(juce::Label::textColourId, colours::subtext);
    }

    void styleTitle(juce::Label& label, const juce::String& text)
    {
        label.setText(text, juce::dontSendNotification);
        label.setFont(juce::Font(juce::FontOptions(24.0f, juce::Font::bold)));
        label.setColour(juce::Label::textColourId, colours::text);
    }

    // Rotary knob following the conventions users already know from FabFilter
    // and friends: calm drag (400 px for the full range), Cmd/Ctrl-drag for
    // fine adjustment (JUCE velocity mode), double-click resets to default,
    // big value readout underneath.
    void styleKnob(juce::Slider& slider, const juce::String& suffix, double defaultValue)
    {
        slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 104, 26);
        slider.setMouseDragSensitivity(400);
        slider.setDoubleClickReturnValue(true, defaultValue);
        slider.setTextValueSuffix(suffix);
    }

    // Compact draggable value bar for set-once parameters: quiet by design,
    // still draggable/typeable when needed.
    void styleCompactBar(juce::Slider& slider, const juce::String& suffix, double defaultValue)
    {
        slider.setSliderStyle(juce::Slider::LinearBar);
        slider.setMouseDragSensitivity(300);
        slider.setDoubleClickReturnValue(true, defaultValue);
        slider.setTextValueSuffix(suffix);
        slider.setColour(juce::Slider::trackColourId, colours::accent.withAlpha(0.25f));
        slider.setColour(juce::Slider::textBoxTextColourId, colours::text);
    }

    // Small uppercase section header with letter spacing. Pass the text
    // already uppercased: juce::String::toUpperCase() leaves accented
    // characters (ç, ã) lowercase.
    void styleSection(juce::Label& label, const juce::String& text)
    {
        label.setText(text, juce::dontSendNotification);
        label.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold))
                          .withExtraKerningFactor(0.12f));
        label.setColour(juce::Label::textColourId, colours::subtext);
    }

    // Small per-row "regulate this channel" button (panel + compact rows).
    // Always available: this channel's own measurement never depends on
    // whether a mass batch or another channel is currently measuring. Real
    // start/cancel everywhere now — the fast-start/finish-now pair lives in
    // the separate, dual-purpose quickButton next to it in every view.
    void styleRegButton(juce::TextButton& button, const std::shared_ptr<ChannelShared>& shared)
    {
        button.setButtonText("Reg");
        button.setColour(juce::TextButton::buttonColourId, colours::cardOutline);
        button.setColour(juce::TextButton::textColourOffId, colours::text);
        button.onClick = [shared]
        {
            if (shared->measuring.load())
                measurement::cancelChannel(shared);
            else
                measurement::startChannel(shared, registry::measDurationS.load());
        };
    }

    // Shared by the panel and compact rows: "Regular"/"Cancelar" plus the
    // dual-purpose icon. Idle: bolt (fast fixed duration), any profile.
    // Measuring a drum channel: check (ends it now). Measuring anything
    // else: hidden.
    void refreshMeasureButtons(juce::TextButton& reg, MiniIconButton& quick,
                               const ChannelShared& shared)
    {
        const bool measuring = shared.measuring.load();
        const bool drums = dsp::profileFor((int) shared.profile->load()).hitBased;
        reg.setButtonText(measuring ? "Cancelar" : "Regular");
        reg.setTooltip(measuring ? utf8("Cancelar a medição deste canal")
                                 : juce::String("Regular este canal"));
        quick.setVisible(! measuring || drums);
        quick.setIcon(measuring ? MiniIconButton::Icon::check : MiniIconButton::Icon::bolt);
        quick.setTooltip(measuring ? utf8("Concluir a medição agora")
                                   : utf8("Regular rápido (janela curta)"));
    }

    void writeBoolParam(juce::RangedAudioParameter* param, bool value)
    {
        if (param == nullptr)
            return;
        param->beginChangeGesture();
        param->setValueNotifyingHost(value ? 1.0f : 0.0f);
        param->endChangeGesture();
    }

    // The audio thread stamped a block within the last 250 ms => the source is
    // live; otherwise the meter should drain instead of holding a frozen peak.
    bool sourceLive(const ChannelShared& s)
    {
        return juce::Time::getMillisecondCounterHiRes() - s.lastProcessMs.load() < 250.0;
    }
} // namespace

//==============================================================================
namespace
{
    // Nonlinear meter scale, fixed and identical for every instance: the
    // "hot" reference point (0 dBFS for peak meters, the LUFS target for the
    // loudness meter) always sits at kMeterHotFrac, with the kMeterZoomSpanDb
    // below it getting most of the width — that's the region operators
    // actually watch (near clipping, or near the calibrated target).
    // Marks (the per-channel Target) move freely within this fixed scale.
    constexpr float kMeterFloorDb = -60.0f;
    constexpr float kMeterZoomSpanDb = 24.0f;
    constexpr float kMeterZoomStartFrac = 0.22f;
    constexpr float kMeterHotFrac = 0.88f;
    constexpr float kMeterOverheadDb = 6.0f; // headroom shown past the hot point

    // Peak-hold marker: freezes at the recent peak, then falls slowly enough
    // to read as a calm reference instead of a blur that vanishes into the
    // live level.
    constexpr float kPeakHoldTimeS = 2.0f;
    constexpr float kPeakHoldFallDbPerS = 6.0f;
} // namespace

void MeterBar::setLevelLin(float newLevelLin, bool sourceLive)
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    const float inputDb = dsp::gainToDb(newLevelLin);

    // Display ballistics: instant attack up to the input, then fall at the
    // meter decay rate. While the source is live the floor is the input (the
    // audio thread already applies its own decay); when the audio has stopped
    // the floor drops to silence so a frozen peak drains away on the UI clock
    // instead of locking the meter on a spike.
    const double dtS = juce::jlimit(0.0, 0.25, (now - displayStepMs) / 1000.0);
    displayStepMs = now;
    const float newDb = inputDb >= levelDb
                            ? inputDb
                            : juce::jmax(sourceLive ? inputDb : -200.0f,
                                         levelDb - (float) (dsp::kMeterDecayDbPerS * dtS));
    bool dirty = std::abs(newDb - levelDb) > 0.05f;
    levelDb = newDb;

    // Peak hold: grabs new maxima instantly, holds kPeakHoldTimeS, then falls
    // at kPeakHoldFallDbPerS — slow and visually distinct enough to read as a
    // calm reference instead of a blur that chases the live level.
    if (newDb >= holdDb)
    {
        if (std::abs(newDb - holdDb) > 0.05f)
            dirty = true;
        holdDb = newDb;
        holdSetMs = now;
        holdLastStepMs = now;
    }
    else if (now - holdSetMs > kPeakHoldTimeS * 1000.0)
    {
        const double dtS = juce::jmax(0.0, now - holdLastStepMs) / 1000.0;
        holdLastStepMs = now;
        const float fallen = juce::jmax(newDb, holdDb - (float) (kPeakHoldFallDbPerS * dtS));
        if (std::abs(fallen - holdDb) > 0.005f)
            dirty = true;
        holdDb = fallen;
    }

    // Numeric readout refreshes twice a second so it can actually be read.
    if (now - textSetMs > 500.0)
    {
        if (std::abs(textDb - levelDb) > 0.05f)
            dirty = true;
        textDb = levelDb;
        textSetMs = now;
    }

    if (dirty)
        repaint();
}

void MeterBar::setAgcTint(bool shouldTint)
{
    if (shouldTint != agcTint)
    {
        agcTint = shouldTint;
        repaint();
    }
}

void MeterBar::setHotDb(float newHotDb)
{
    if (std::abs(newHotDb - hotDb) > 0.05f)
    {
        hotDb = newHotDb;
        repaint();
    }
}

void MeterBar::setTickDb(float newTickDb)
{
    if (std::abs(newTickDb - tickDb) > 0.05f)
    {
        tickDb = newTickDb;
        repaint();
    }
}

float MeterBar::mapDbToFrac(float db) const
{
    const float zoomStart = hotDb - kMeterZoomSpanDb;
    if (db <= kMeterFloorDb)
        return 0.0f;
    if (db <= zoomStart)
        return kMeterZoomStartFrac * (db - kMeterFloorDb) / (zoomStart - kMeterFloorDb);
    if (db <= hotDb)
        return kMeterZoomStartFrac
               + (kMeterHotFrac - kMeterZoomStartFrac) * (db - zoomStart) / kMeterZoomSpanDb;
    // Past the hot point: a fixed headroom span stays visible instead of
    // pinning instantly to the edge, so an over is legible while it happens.
    const float over = juce::jmin(db - hotDb, kMeterOverheadDb);
    return kMeterHotFrac + (1.0f - kMeterHotFrac) * over / kMeterOverheadDb;
}

void MeterBar::paint(juce::Graphics& g)
{
    auto full = getLocalBounds().toFloat();

    // Fixed dark readout gutter to the RIGHT of the coloured bar — the
    // FabFilter / iZotope Insight convention. Keeping the number off the fill
    // gives it a constant dark background, so contrast never depends on the
    // gradient colour underneath (a translucent chip over the fill read as
    // amateur). The bar's scale uses only the remaining width; a bare-number
    // gutter (no " dB" suffix, compact rows) is narrower so the bar breathes.
    const float kGutterW = ! readoutVisible ? 0.0f : unit.isEmpty() ? 46.0f : 58.0f;
    auto gutter = full.removeFromRight(kGutterW);
    auto r = full;
    if (readoutVisible)
        r.removeFromRight(6.0f); // gap between bar and gutter

    g.setColour(colours::cardOutline);
    g.fillRoundedRectangle(r, 4.0f);

    const float frac = juce::jlimit(0.0f, 1.0f, mapDbToFrac(levelDb));
    if (frac > 0.001f)
    {
        if (agcTint)
        {
            // Yellow: the level shown includes an active AGC correction.
            g.setColour(colours::warning);
            g.fillRoundedRectangle(r.withWidth(r.getWidth() * frac), 4.0f);
        }
        else
        {
            // Teal up to the hot point (0 dBFS / the LUFS target), then amber
            // into red past it — headroom at a glance, independent of where
            // this channel's own Target mark happens to sit.
            juce::ColourGradient gradient(colours::meterLow, r.getX(), 0.0f,
                                          colours::meterHigh, r.getRight(), 0.0f, false);
            gradient.addColour(kMeterHotFrac, colours::meterLow);
            gradient.addColour(juce::jmin(kMeterHotFrac + 0.10, 0.99), colours::warning);
            g.setGradientFill(gradient);
            g.fillRoundedRectangle(r.withWidth(r.getWidth() * frac), 4.0f);
        }
    }

    // Peak-hold marker: protrudes past the bar and uses a colour that never
    // blends with the fill (bright neutral, or red above target) — it needs
    // to read as a distinct flag even when it lands right at the fill edge.
    if (peakHoldEnabled && holdDb > -90.0f)
    {
        const float holdFrac = juce::jlimit(0.0f, 1.0f, mapDbToFrac(holdDb));
        if (holdFrac > 0.01f)
        {
            const float holdX = r.getX() + r.getWidth() * holdFrac;
            g.setColour(holdDb > tickDb + 0.5f ? colours::meterHigh : colours::text);
            if (readoutVisible)
            {
                g.fillRect(holdX - 1.5f, r.getY() - 3.0f, 3.0f, r.getHeight() + 6.0f);
                g.fillRect(holdX - 3.5f, r.getY() - 3.0f, 7.0f, 2.5f); // flag head
            }
            else
            {
                g.fillRect(juce::jmin(holdX, r.getRight() - 2.0f), r.getY(), 2.0f, r.getHeight());
            }
        }
    }

    // Target mark
    if (tickVisible)
    {
        const float tickFrac = juce::jlimit(0.01f, 0.99f, mapDbToFrac(tickDb));
        const float tickX = r.getX() + r.getWidth() * tickFrac;
        g.setColour(colours::text.withAlpha(0.85f));
        g.fillRect(tickX - 1.0f, r.getY(), 2.0f, r.getHeight());
    }

    if (! readoutVisible)
        return;

    // Numeric readout in its own gutter: constant dark background, so the
    // value is legible at silence, at target and clipping alike. Turns amber
    // once the level is past the hot point (approaching clip) as a quiet cue.
    const auto text = textDb <= -90.0f
                          ? "-inf" + unit
                          : (textDb >= 0.0f ? "+" : "") + juce::String(textDb, 1) + unit;
    g.setColour(colours::background);
    g.fillRoundedRectangle(gutter, 4.0f);
    g.setFont(juce::Font(juce::FontOptions(12.0f)));
    g.setColour(textDb >= hotDb - 0.05f ? colours::warning : colours::text);
    g.drawText(text, gutter.reduced(6.0f, 0.0f), juce::Justification::centredRight);
}

//==============================================================================
void StatusStrip::update(float riderOffsetDb, float rideRangeDb, bool riderEnabled,
                         State newState, float protectDb, float agcDb)
{
    const bool changed = std::abs(riderOffsetDb - offset) > 0.05f
                         || std::abs(rideRangeDb - range) > 0.05f || riderEnabled != riderOn
                         || newState != state || std::abs(protectDb - protect) > 0.05f
                         || std::abs(agcDb - agc) > 0.05f;
    if (! changed)
        return;
    offset = riderOffsetDb;
    range = juce::jmax(0.1f, rideRangeDb);
    riderOn = riderEnabled;
    state = newState;
    protect = protectDb;
    agc = agcDb;
    repaint();
}

void StatusStrip::paint(juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();

    // Clip Guard engaged: red badge, impossible to miss.
    if (protect < -0.05f)
    {
        auto badge = r.removeFromRight(118.0f);
        g.setColour(colours::meterHigh.withAlpha(0.18f));
        g.fillRoundedRectangle(badge, 8.0f);
        g.setColour(colours::meterHigh);
        g.drawRoundedRectangle(badge.reduced(0.5f), 8.0f, 1.0f);
        g.setFont(juce::Font(juce::FontOptions(13.5f, juce::Font::bold)));
        g.drawText(utf8("CLIP ") + formatDb(protect), badge.reduced(8.0f, 0.0f),
                   juce::Justification::centred);
        r.removeFromRight(10.0f);
    }

    // Active AGC correction: yellow badge with the temporary offset.
    if (std::abs(agc) > 0.05f)
    {
        auto badge = r.removeFromRight(112.0f);
        g.setColour(colours::warning.withAlpha(0.16f));
        g.fillRoundedRectangle(badge, 8.0f);
        g.setColour(colours::warning);
        g.drawRoundedRectangle(badge.reduced(0.5f), 8.0f, 1.0f);
        g.setFont(juce::Font(juce::FontOptions(13.5f, juce::Font::bold)));
        g.drawText("AGC " + formatDb(agc), badge.reduced(8.0f, 0.0f),
                   juce::Justification::centred);
        r.removeFromRight(10.0f);
    }

    if (state == armed || state == measuring)
    {
        g.setColour(colours::info);
        g.setFont(juce::Font(juce::FontOptions(13.0f)));
        g.drawText(state == armed ? utf8("aguardando sinal…") : utf8("medindo…"), r,
                   juce::Justification::centredLeft);
        return;
    }
    if (state == noSignal)
    {
        g.setColour(colours::warning);
        g.setFont(juce::Font(juce::FontOptions(13.0f)));
        g.drawText(utf8("sem sinal na última medição"), r, juce::Justification::centredLeft);
        return;
    }

    // Rider: bipolar center-zero bar within the profile's ride range.
    const float alpha = riderOn ? 1.0f : 0.35f;
    g.setColour(colours::subtext.withMultipliedAlpha(riderOn ? 1.0f : 0.6f));
    g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold))
                  .withExtraKerningFactor(0.12f));
    g.drawText("RIDER", r.removeFromLeft(52.0f), juce::Justification::centredLeft);

    auto valueArea = r.removeFromRight(56.0f);
    auto barArea = r.withSizeKeepingCentre(r.getWidth() - 8.0f, 10.0f);
    g.setColour(colours::cardOutline.withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(barArea, 5.0f);

    const float cx = barArea.getCentreX();
    if (riderOn)
    {
        const float frac = juce::jlimit(-1.0f, 1.0f, offset / range);
        const float w = std::abs(frac) * (barArea.getWidth() / 2.0f - 2.0f);
        if (w > 0.5f)
        {
            const auto fill = frac >= 0.0f
                                  ? juce::Rectangle<float>(cx, barArea.getY() + 2.0f, w, 6.0f)
                                  : juce::Rectangle<float>(cx - w, barArea.getY() + 2.0f, w, 6.0f);
            g.setColour(colours::accent);
            g.fillRoundedRectangle(fill, 3.0f);
        }
    }
    // Center (zero) notch
    g.setColour(colours::text.withAlpha(0.5f * alpha));
    g.fillRect(cx - 0.75f, barArea.getY() - 2.0f, 1.5f, barArea.getHeight() + 4.0f);

    g.setColour(riderOn ? colours::text : colours::subtext);
    g.setFont(juce::Font(juce::FontOptions(13.0f)));
    g.drawText(riderOn ? formatDb(offset) : juce::String("off"), valueArea,
               juce::Justification::centredRight);
}

//==============================================================================
ChannelView::ChannelView(AutoTrimProcessor& processor)
    : proc(processor),
      targetAttachment(proc.apvts, "target", targetSlider),
      trimAttachment(proc.apvts, "trim", trimSlider),
      sensAttachment(proc.apvts, "sens", sensSlider),
      speedAttachment(proc.apvts, "speed", speedSlider),
      agcTimeAttachment(proc.apvts, "agctime", agcTimeSlider),
      agcRangeAttachment(proc.apvts, "agcrange", agcRangeSlider),
      automationAttachment(proc.apvts, "automation", automationToggle),
      riderAttachment(proc.apvts, "rider", riderToggle),
      clipGuardAttachment(proc.apvts, "clipguard", clipGuardToggle),
      agcAttachment(proc.apvts, "agc", agcToggle),
      peakModeAttachment(proc.apvts, "peakmode", peakModeToggle),
      phaseAttachment(proc.apvts, "phase", phaseToggle)
{
    styleTitle(title, "AutoTrim");
    styleCaption(nameCaption, "Nome do canal");
    styleCaption(presetCaption, "Preset");
    styleCaption(profileCaption, "Perfil do rider");
    styleCaption(sensCaption, "Sensibilidade");
    styleCaption(speedCaption, "Velocidade do rider");
    styleCaption(agcTimeCaption, "Tempo do AGC");
    styleCaption(agcRangeCaption, utf8("Máx. do AGC"));
    styleCaption(meterCaption, "Entrada");
    styleCaption(outMeterCaption, utf8("Saída"));
    styleCaption(targetCaption, "Target");
    styleCaption(trimCaption, "Ganho");
    styleCaption(sensCaption, "Sensibilidade");
    styleSection(sectionLabel, utf8("CONFIGURAÇÃO INICIAL"));
    // Ganho is the day-to-day control: bigger, brighter caption on the knob.
    trimCaption.setFont(juce::Font(juce::FontOptions(18.0f, juce::Font::bold)));
    trimCaption.setColour(juce::Label::textColourId, colours::text);
    trimCaption.setJustificationType(juce::Justification::centred);

    meter.setTickVisible(false);      // input level needs no moving mark
    meter.setPeakHoldEnabled(false);  // nor a peak-hold / red over-target flag

    nameEditor.setFont(juce::Font(juce::FontOptions(17.0f)));
    nameEditor.setJustification(juce::Justification::centredLeft);
    {
        const juce::ScopedLock lock(proc.shared->nameLock);
        nameEditor.setText(proc.shared->name, juce::dontSendNotification);
        nameEditor.applyFontToAllText(juce::Font(juce::FontOptions(17.0f)));
    }
    nameEditor.onTextChange = [this]
    {
        const juce::ScopedLock lock(proc.shared->nameLock);
        proc.shared->name = nameEditor.getText();
    };

    presets::fillComboBox(presetBox);
    presetBox.onChange = [this]
    {
        const int index = presetBox.getSelectedId() - 1;
        if (index < 0)
            return;
        presets::apply(*proc.shared, presets::all()[(size_t) index]);
        presetBox.setSelectedId(0, juce::dontSendNotification);
    };

    profileBox.addItem("Voz", 1);
    profileBox.addItem("Instrumento", 2);
    profileBox.addItem("Bateria", 3);
    profileAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        proc.apvts, "profile", profileBox);
    // Manually switching the profile also resets the sensitivity to that
    // profile's default (still adjustable afterwards).
    profileBox.onChange = [this]
    {
        const int index = profileBox.getSelectedItemIndex();
        if (index >= 0)
        {
            presets::writeParam(proc.shared->sensParam,
                                dsp::profileFor(index).sensitivityDb);
            presets::writeParam(proc.shared->speedParam, dsp::profileFor(index).upDbPerS);
        }
    };

    trimSlider.setName("hero");
    styleKnob(trimSlider, " dB", 0.0);
    trimSlider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 170, 48);
    styleCompactBar(targetSlider, " dBFS", (double) dsp::kDefaultTargetDb);
    styleCompactBar(sensSlider, " dBFS", (double) dsp::kProfiles[1].sensitivityDb);
    styleCompactBar(speedSlider, " dB/s", (double) dsp::kProfiles[1].upDbPerS);
    styleCompactBar(agcTimeSlider, " s", (double) dsp::kAgcHoldS);
    styleCompactBar(agcRangeSlider, " dB", (double) dsp::kAgcRangeDb);

    measureButton.onClick = [this]
    {
        if (proc.shared->measuring.load())
            measurement::cancelChannel(proc.shared);
        else
            measurement::startChannel(proc.shared, registry::measDurationS.load());
    };

    quickButton.setColour(juce::TextButton::buttonColourId, colours::cardOutline);
    quickButton.setColour(juce::TextButton::textColourOffId, colours::accent);
    quickButton.onClick = [this]
    {
        if (proc.shared->measuring.load())
            measurement::finishChannelNow(proc.shared); // only shown for a drum channel
        else
            measurement::startChannelFast(proc.shared);
    };

    advancedButton.setButtonText(utf8("▸  Avançado"));
    advancedButton.setColour(juce::TextButton::buttonColourId, juce::Colours::transparentBlack);
    advancedButton.setColour(juce::TextButton::textColourOffId, colours::subtext);
    advancedButton.onClick = [this]
    {
        advancedOpen = ! advancedOpen;
        advancedButton.setButtonText(advancedOpen ? utf8("▾  Avançado") : utf8("▸  Avançado"));
        for (auto* c : { (juce::Component*) &targetCaption, (juce::Component*) &targetSlider,
                         (juce::Component*) &sensCaption, (juce::Component*) &sensSlider,
                         (juce::Component*) &speedCaption, (juce::Component*) &speedSlider,
                         (juce::Component*) &agcTimeCaption, (juce::Component*) &agcTimeSlider,
                         (juce::Component*) &agcRangeCaption, (juce::Component*) &agcRangeSlider,
                         (juce::Component*) &clipGuardToggle, (juce::Component*) &agcToggle,
                         (juce::Component*) &peakModeToggle, (juce::Component*) &phaseToggle })
            c->setVisible(advancedOpen);
        resized();
        repaint();
        // The editor's timer follows desiredHeight() and resizes the window.
    };

    panelToggle.onClick = [this]
    {
        if (panelToggle.getToggleState())
            proc.shared->panelMode.store(true);
    };

    for (auto* c : std::initializer_list<juce::Component*> {
             &title, &nameCaption, &nameEditor, &presetCaption, &presetBox, &profileCaption,
             &profileBox, &sensCaption, &sensSlider, &speedCaption, &speedSlider,
             &agcTimeCaption, &agcTimeSlider, &agcRangeCaption, &agcRangeSlider, &meter,
             &outMeter, &meterCaption,
             &outMeterCaption, &targetCaption, &trimCaption, &statusStrip, &sectionLabel,
             &targetSlider, &trimSlider, &automationToggle, &riderToggle, &clipGuardToggle,
             &agcToggle, &peakModeToggle, &phaseToggle, &panelToggle, &advancedButton,
             &measureButton, &quickButton })
        addAndMakeVisible(c);
    quickButton.setButtonText(utf8("Regular rápido"));

    // "Avançado" starts collapsed.
    for (auto* c : { (juce::Component*) &targetCaption, (juce::Component*) &targetSlider,
                     (juce::Component*) &sensCaption, (juce::Component*) &sensSlider,
                     (juce::Component*) &speedCaption, (juce::Component*) &speedSlider,
                     (juce::Component*) &agcTimeCaption, (juce::Component*) &agcTimeSlider,
                     (juce::Component*) &agcRangeCaption, (juce::Component*) &agcRangeSlider,
                     (juce::Component*) &clipGuardToggle, (juce::Component*) &agcToggle,
                     (juce::Component*) &peakModeToggle, (juce::Component*) &phaseToggle })
        c->setVisible(false);
}

void ChannelView::resized()
{
    auto r = getLocalBounds().reduced(20);
    title.setBounds(r.removeFromTop(30));
    r.removeFromTop(12);

    // Identity
    auto nameRow = r.removeFromTop(56);
    auto presetCol = nameRow.removeFromRight(160);
    nameRow.removeFromRight(12);
    nameCaption.setBounds(nameRow.removeFromTop(20));
    nameEditor.setBounds(nameRow.removeFromTop(34));
    presetCaption.setBounds(presetCol.removeFromTop(20));
    presetBox.setBounds(presetCol.removeFromTop(34));
    r.removeFromTop(16);

    // Input meter first: what is arriving on the channel
    auto inRow = r.removeFromTop(30);
    meterCaption.setBounds(inRow.removeFromLeft(72));
    meter.setBounds(inRow.reduced(0, 3));
    r.removeFromTop(12);

    auto measRow = r.removeFromTop(34);
    // "Concluir agora" (drum measurement only): reserved on the right, blank
    // when hidden so the row doesn't reflow every time it appears/disappears.
    quickButton.setBounds(measRow.removeFromRight(126));
    measRow.removeFromRight(8);
    measureButton.setBounds(measRow);
    r.removeFromTop(14);

    // Set-once configuration card ("Avançado" adds the collapsed rows)
    configCard = r.removeFromTop(advancedOpen ? 490 : 282);
    auto card = configCard.reduced(16, 14);
    sectionLabel.setBounds(card.removeFromTop(18));
    card.removeFromTop(12);

    auto knobRow = card.removeFromTop(190);
    auto gainCol = knobRow.removeFromLeft(knobRow.getWidth() * 11 / 20);
    trimCaption.setBounds(gainCol.removeFromTop(24));
    trimSlider.setBounds(gainCol);
    auto rightCol = knobRow.withTrimmedLeft(10);
    profileCaption.setBounds(rightCol.removeFromTop(18));
    profileBox.setBounds(rightCol.removeFromTop(32));
    rightCol.removeFromTop(8);
    automationToggle.setBounds(rightCol.removeFromTop(28));
    riderToggle.setBounds(rightCol.removeFromTop(28));
    card.removeFromTop(12);

    advancedButton.setBounds(card.removeFromTop(22).removeFromLeft(130));
    if (advancedOpen)
    {
        card.removeFromTop(10);
        auto compactRow = card.removeFromTop(26);
        targetCaption.setBounds(compactRow.removeFromLeft(56));
        targetSlider.setBounds(compactRow.removeFromLeft(100));
        compactRow.removeFromLeft(20);
        sensCaption.setBounds(compactRow.removeFromLeft(96));
        sensSlider.setBounds(compactRow.removeFromLeft(100));
        card.removeFromTop(8);
        auto speedRow = card.removeFromTop(26);
        speedCaption.setBounds(speedRow.removeFromLeft(132));
        speedSlider.setBounds(speedRow.removeFromLeft(100));
        card.removeFromTop(8);
        auto agcTimeRow = card.removeFromTop(26);
        agcTimeCaption.setBounds(agcTimeRow.removeFromLeft(96));
        agcTimeSlider.setBounds(agcTimeRow.removeFromLeft(92));
        agcTimeRow.removeFromLeft(14);
        agcRangeCaption.setBounds(agcTimeRow.removeFromLeft(88));
        agcRangeSlider.setBounds(agcTimeRow.removeFromLeft(92));
        card.removeFromTop(8);
        auto toggleRow = card.removeFromTop(28);
        clipGuardToggle.setBounds(toggleRow.removeFromLeft(toggleRow.getWidth() / 2));
        agcToggle.setBounds(toggleRow);
        card.removeFromTop(6);
        peakModeToggle.setBounds(card.removeFromTop(28));
        card.removeFromTop(6);
        phaseToggle.setBounds(card.removeFromTop(28));
    }
    r.removeFromTop(14);

    // Output meter last: the corrected result, next to its status strip
    auto outRow = r.removeFromTop(30);
    outMeterCaption.setBounds(outRow.removeFromLeft(72));
    outMeter.setBounds(outRow.reduced(0, 3));
    r.removeFromTop(10);
    statusStrip.setBounds(r.removeFromTop(40));

    panelToggle.setBounds(r.removeFromBottom(30));
}

int ChannelView::desiredHeight() const
{
    // Fixed sections (title, name row, meters, status strip, gaps, panel
    // toggle, margins) plus the config card, which follows the disclosure.
    return 382 + (advancedOpen ? 490 : 282);
}

void ChannelView::paint(juce::Graphics& g)
{
    // Card behind the set-once configuration section.
    g.setColour(colours::card);
    g.fillRoundedRectangle(configCard.toFloat(), 10.0f);
    g.setColour(colours::cardOutline);
    g.drawRoundedRectangle(configCard.toFloat().reduced(0.5f), 10.0f, 1.0f);
}

void ChannelView::refresh()
{
    // Per-channel measurements are polled here too, so they finish even when
    // no panel window is open.
    measurement::poll();
    const bool measuringNow = proc.shared->measuring.load();
    const bool drumProfile = dsp::profileFor((int) proc.shared->profile->load()).hitBased;
    // Drum measurement no longer arms off the Sensibilidade threshold (it
    // uses the channel's own floor instead) — the knob still governs the
    // rider, so the label says so rather than implying it still gates
    // measurement, which would send the operator hunting for the wrong knob.
    sensCaption.setText(drumProfile ? utf8("Sensibilidade (rider)") : utf8("Sensibilidade"),
                        juce::dontSendNotification);
    juce::String measureText = "Regular ganho";
    if (measuringNow)
    {
        measureText = "Cancelar";
        if (proc.shared->measStarted.load() && drumProfile)
            measureText +=
                " (" + juce::String((int) proc.shared->measHitCount.load()) + utf8(" batidas)");
    }
    measureButton.setButtonText(measureText);
    measureButton.setEnabled(true); // always available, independent of any other measurement
    // Idle: "Regular rápido" (fast fixed duration), any profile. Measuring a
    // drum channel: "Concluir agora" (ends it now). Measuring anything else:
    // hidden — no early-finish outside drums.
    quickButton.setVisible(! measuringNow || drumProfile);
    quickButton.setButtonText(measuringNow ? utf8("Concluir agora") : utf8("Regular rápido"));

    // The big readout mirrors the fader; the rider's live correction is shown
    // separately so the two never disagree.
    const float trim = proc.shared->trimDb->load();
    const float riderOffset = proc.shared->riderOffsetDb.load();
    const float target = proc.shared->targetDb->load();

    // When the host provides a track name (VST3), surface it as the
    // placeholder so an unnamed channel still shows something meaningful.
    juce::String host;
    {
        const juce::ScopedLock lock(proc.shared->nameLock);
        host = proc.shared->hostName;
    }
    const auto placeholder =
        host.trim().isEmpty() ? utf8("ex.: Vozes") : host + utf8(" (nome da track)");
    if (placeholder != lastPlaceholder)
    {
        lastPlaceholder = placeholder;
        nameEditor.setTextToShowWhenEmpty(placeholder, colours::subtext);
        nameEditor.repaint();
    }

    // Both meters share the same fixed 0 dBFS-anchored scale; the Target
    // mark moves freely within it (on the input meter it sits at
    // target − trim, where the input should land).
    const bool live = sourceLive(*proc.shared);
    meter.setLevelLin(proc.shared->peakPreTrim.load(), live);
    meter.setHotDb(0.0f);
    meter.setTickDb(target - (trim + riderOffset));
    outMeter.setLevelLin(proc.shared->peakPostTrim.load(), live);
    outMeter.setHotDb(0.0f);
    outMeter.setTickDb(target);

    // Yellow = an AGC correction is acting: output meter, knob and chip.
    const float agc = proc.shared->agcOffsetDb.load();
    const bool agcActive = std::abs(agc) > 0.05f;
    outMeter.setAgcTint(agcActive);
    const auto knobFill = agcActive ? colours::warning : colours::accent;
    if (trimSlider.findColour(juce::Slider::rotarySliderFillColourId) != knobFill)
    {
        trimSlider.setColour(juce::Slider::rotarySliderFillColourId, knobFill);
        trimSlider.repaint();
    }

    const auto state = proc.shared->measuring.load()
                           ? (proc.shared->measStarted.load() ? StatusStrip::measuring
                                                              : StatusStrip::armed)
                       : proc.shared->noSignal.load() ? StatusStrip::noSignal
                                                      : StatusStrip::normal;
    const bool riderEnabled =
        proc.shared->isAutomationOn() && proc.shared->riderOn->load() > 0.5f;
    const auto& profile = dsp::profileFor((int) proc.shared->profile->load());
    const float protect = proc.shared->protectOffsetDb.load();
    statusStrip.update(riderOffset, profile.rideRangeDb, riderEnabled, state, protect, agc);
}

//==============================================================================
PanelRow::PanelRow(std::shared_ptr<ChannelShared> channel) : shared(std::move(channel))
{
    meter.setTickVisible(false);      // input level needs no moving mark
    meter.setPeakHoldEnabled(false);  // nor a peak-hold / red over-target flag
    // Bare number in the gutter (context already says dB).
    meter.setUnit("");
    outMeter.setUnit("");
    meter.setHotDb(0.0f);
    outMeter.setHotDb(0.0f);
    // The row's own tooltip (full name) must work over the meters too.
    meter.setInterceptsMouseClicks(false, false);
    outMeter.setInterceptsMouseClicks(false, false);

    moveUpButton.setTooltip("Mover para cima");
    moveDownButton.setTooltip("Mover para baixo");
    moveUpButton.onClick = [this] { if (onMoveUp) onMoveUp(); };
    moveDownButton.onClick = [this] { if (onMoveDown) onMoveDown(); };

    // Manual gain knob for this channel, writing straight to its parameter.
    trimKnob.setName("row");
    trimKnob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    trimKnob.setTextBoxStyle(juce::Slider::TextBoxRight, false, 66, 18);
    trimKnob.setRange(-dsp::kTrimParamRangeDb, dsp::kTrimParamRangeDb, 0.1);
    trimKnob.textFromValueFunction = [](double v)
    { return (v >= 0.0 ? "+" : "") + juce::String(v, 1); };
    trimKnob.setTextValueSuffix(" dB");
    trimKnob.updateText();
    trimKnob.setMouseDragSensitivity(400);
    trimKnob.setDoubleClickReturnValue(true, 0.0);
    trimKnob.onValueChange = [this]
    { presets::writeParam(shared->trimParam, (float) trimKnob.getValue()); };

    automationToggle.setClickingTogglesState(true);
    automationToggle.setTooltip("Canal ativo");
    automationToggle.onClick = [this]
    { writeBoolParam(shared->automationParam, automationToggle.getToggleState()); };
    phaseToggle.setClickingTogglesState(true);
    phaseToggle.setTooltip("Inverter fase");
    phaseToggle.onClick = [this]
    { writeBoolParam(shared->phaseParam, phaseToggle.getToggleState()); };

    presetBox.setName("row");
    presetBox.setTooltip("Aplicar preset de target e perfil");
    presets::fillComboBox(presetBox);
    presetBox.onChange = [this]
    {
        const int index = presetBox.getSelectedId() - 1;
        if (index < 0)
            return;
        presets::apply(*shared, presets::all()[(size_t) index]);
        presetBox.setSelectedId(0, juce::dontSendNotification);
    };

    styleRegButton(regButton, shared);
    quickButton.onClick = [this]
    {
        if (shared->measuring.load())
            measurement::finishChannelNow(shared); // only shown for a drum channel
        else
            measurement::startChannelFast(shared);
    };

    for (auto* c : std::initializer_list<juce::Component*> {
             &automationToggle, &phaseToggle, &meter, &outMeter, &trimKnob, &presetBox,
             &quickButton, &regButton, &moveUpButton, &moveDownButton })
        addAndMakeVisible(c);
}

void PanelRow::resized()
{
    // Column widths are mirrored by PanelView's header captions, which read
    // them from kPanelNameX / kPanelMeterX / kPanelGainRight / kPanelPresetRight.
    auto r = getLocalBounds();
    automationToggle.setBounds(r.removeFromLeft(24).withSizeKeepingCentre(24, 24));
    phaseToggle.setBounds(r.removeFromLeft(24).withSizeKeepingCentre(24, 24));

    // Reorder handle: a compact centred pair at the far edge, quiet.
    auto pair = r.removeFromRight(12).withSizeKeepingCentre(10, 26);
    moveUpButton.setBounds(pair.removeFromTop(10));
    moveDownButton.setBounds(pair.removeFromBottom(10));

    const int right = getWidth();
    regButton.setBounds(right - 88, 0, 68, getHeight());
    regButton.setBounds(regButton.getBounds().withSizeKeepingCentre(68, 26));
    quickButton.setBounds(juce::Rectangle<int>(right - 118, 0, 26, getHeight())
                              .withSizeKeepingCentre(26, 26));
    presetBox.setBounds(juce::Rectangle<int>(right - kPanelPresetRight, 0, 96, getHeight())
                            .withSizeKeepingCentre(96, 26));
    trimKnob.setBounds(juce::Rectangle<int>(right - kPanelGainRight, 0, 104, getHeight())
                           .withSizeKeepingCentre(104, 34));

    nameArea = juce::Rectangle<int>(kPanelNameX, 0, kPanelMeterX - kPanelNameX - 8, getHeight());
    auto meters = juce::Rectangle<int>::leftTopRightBottom(kPanelMeterX, 0,
                                                           right - kPanelGainRight - 14, getHeight())
                      .withSizeKeepingCentre(right - kPanelGainRight - 14 - kPanelMeterX, 32);
    meterLabelArea = meters.removeFromLeft(14);
    meter.setBounds(meters.removeFromTop(13));
    outMeter.setBounds(meters.removeFromBottom(13));
}

void PanelRow::paint(juce::Graphics& g)
{
    g.setColour(colours::cardOutline.withAlpha(0.5f));
    g.fillRect(0, 0, getWidth(), 1);

    auto identity = nameArea.withSizeKeepingCentre(nameArea.getWidth(), 34);
    g.setColour(nameColour);
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText(name, identity.removeFromTop(19), juce::Justification::centredLeft, true);
    g.setColour(sublineColour);
    g.setFont(juce::Font(juce::FontOptions(11.5f)));
    g.drawText(subline, identity, juce::Justification::centredLeft, true);

    // Which bar is which: E = entrada, S = saída (spelled out in the header).
    g.setColour(colours::subtext);
    g.setFont(juce::Font(juce::FontOptions(10.0f)));
    g.drawText("E", meterLabelArea.withHeight(13), juce::Justification::centredLeft, false);
    g.drawText("S", meterLabelArea.withTop(meterLabelArea.getBottom() - 13),
               juce::Justification::centredLeft, false);
}

void PanelRow::refresh()
{
    const bool on = shared->isAutomationOn();
    const int profileIndex = shared->profile != nullptr ? (int) shared->profile->load() : 1;
    const bool drumProfile = dsp::profileFor(profileIndex).hitBased;
    const juce::String profileName =
        dsp::kProfileNames[juce::jlimit(0, dsp::kNumProfiles - 1, profileIndex)];

    for (auto* arrow : { &moveUpButton, &moveDownButton })
    {
        const bool usable = arrow == &moveUpButton ? onMoveUp != nullptr : onMoveDown != nullptr;
        arrow->setEnabled(usable);
        arrow->setAlpha(usable ? 0.8f : 0.2f);
    }

    const float trim = shared->trimDb != nullptr ? shared->trimDb->load() : 0.0f;
    const float target =
        shared->targetDb != nullptr ? shared->targetDb->load() : dsp::kDefaultTargetDb;
    const bool live = sourceLive(*shared);
    meter.setLevelLin(shared->peakPreTrim.load(), live);
    outMeter.setLevelLin(shared->peakPostTrim.load(), live);
    outMeter.setTickDb(target);
    meter.setAlpha(on ? 1.0f : 0.4f);
    outMeter.setAlpha(on ? 1.0f : 0.4f);
    trimKnob.setAlpha(on ? 1.0f : 0.5f);
    // Don't fight the user's drag; otherwise mirror the parameter.
    if (! trimKnob.isMouseButtonDown())
        trimKnob.setValue(trim, juce::dontSendNotification);

    // Yellow = AGC correction acting on this channel.
    const float agcDb = shared->agcOffsetDb.load();
    const bool agcActive = std::abs(agcDb) > 0.05f;
    outMeter.setAgcTint(agcActive);
    const auto knobFill = agcActive ? colours::warning : colours::accent;
    if (trimKnob.findColour(juce::Slider::rotarySliderFillColourId) != knobFill)
    {
        trimKnob.setColour(juce::Slider::rotarySliderFillColourId, knobFill);
        trimKnob.repaint();
    }

    automationToggle.setToggleState(on, juce::dontSendNotification);
    phaseToggle.setToggleState(shared->phaseOn != nullptr && shared->phaseOn->load() > 0.5f,
                               juce::dontSendNotification);
    refreshMeasureButtons(regButton, quickButton, *shared);

    // Second line: the profile while everything is normal, otherwise what is
    // going on with the channel (most urgent first).
    juce::String newSubline = profileName;
    auto newNameColour = on ? colours::text : colours::subtext.withAlpha(0.7f);
    auto newSublineColour = colours::subtext;
    if (shared->measuring.load())
    {
        newSubline = utf8("aguardando sinal…");
        if (shared->measStarted.load())
        {
            newSubline = utf8("medindo…");
            if (drumProfile)
                newSubline += " " + juce::String((int) shared->measHitCount.load()) + " batidas";
        }
        newSublineColour = colours::info;
    }
    else if (shared->protectionActive.load())
    {
        newSubline = "CLIP " + formatDb(shared->protectOffsetDb.load());
        newSublineColour = newNameColour = colours::meterHigh;
    }
    else if (shared->noSignal.load())
    {
        newSubline = "sem sinal";
        newSublineColour = colours::warning;
    }
    else if (! on)
    {
        newSubline = "desativado";
    }
    else if (agcActive)
    {
        newSubline = "AGC " + formatDb(agcDb);
        newSublineColour = colours::warning;
    }
    else if (shared->riderOn != nullptr && shared->riderOn->load() > 0.5f)
    {
        newSubline = "rider " + formatDb(shared->riderOffsetDb.load());
        newSublineColour = colours::accent;
    }

    const auto newName = shared->displayName();
    if (newName != name || newSubline != subline || newNameColour != nameColour
        || newSublineColour != sublineColour)
    {
        name = newName;
        subline = newSubline;
        nameColour = newNameColour;
        sublineColour = newSublineColour;
        setTooltip(name + " (" + profileName + ")");
        repaint(nameArea);
    }
}

//==============================================================================
namespace
{
    constexpr int kMiniWidth = 440;
    constexpr int kMiniMargin = 10;
    constexpr int kMiniRowHeight = 34;
    constexpr int kMiniTopHeight = 30;
    constexpr int kMiniTopGap = 8;
    // Everything but the rows.
    constexpr int kMiniChromeHeight = 2 * kMiniMargin + kMiniTopHeight + kMiniTopGap;
} // namespace

void MiniIconButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const bool toggle = icon == Icon::power || icon == Icon::phase;
    const bool ghost = toggle || icon == Icon::bolt || icon == Icon::check;
    const bool on = getToggleState();
    const auto area = getLocalBounds().toFloat();

    if (! ghost || highlighted)
    {
        g.setColour(colours::cardOutline.brighter(down ? 0.2f : highlighted && ! ghost ? 0.1f : 0.0f));
        g.fillRoundedRectangle(area.reduced(ghost ? 1.0f : 0.0f), 6.0f);
    }

    const auto idle = colours::subtext.withAlpha(0.55f);
    g.setColour(icon == Icon::check  ? colours::info
                : icon == Icon::bolt ? (highlighted ? colours::accent : colours::subtext)
                : ! toggle           ? colours::text
                : ! on   ? idle
                         : (icon == Icon::power ? colours::accent : colours::warning));

    const auto centre = area.getCentre();
    const float cx = centre.x, cy = centre.y;
    juce::Path p;
    switch (icon)
    {
        case Icon::power:
            p.addCentredArc(cx, cy + 0.5f, 5.5f, 5.5f, 0.0f, 0.7f,
                            juce::MathConstants<float>::twoPi - 0.7f, true);
            p.startNewSubPath(cx, cy - 6.5f);
            p.lineTo(cx, cy - 0.5f);
            break;
        case Icon::phase:
            p.addEllipse(cx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
            p.startNewSubPath(cx - 6.0f, cy + 6.0f);
            p.lineTo(cx + 6.0f, cy - 6.0f);
            break;
        case Icon::expand:
            p.startNewSubPath(cx + 1.0f, cy - 6.0f);
            p.lineTo(cx + 6.0f, cy - 6.0f);
            p.lineTo(cx + 6.0f, cy - 1.0f);
            p.startNewSubPath(cx + 6.0f, cy - 6.0f);
            p.lineTo(cx + 1.5f, cy - 1.5f);
            p.startNewSubPath(cx - 1.0f, cy + 6.0f);
            p.lineTo(cx - 6.0f, cy + 6.0f);
            p.lineTo(cx - 6.0f, cy + 1.0f);
            p.startNewSubPath(cx - 6.0f, cy + 6.0f);
            p.lineTo(cx - 1.5f, cy + 1.5f);
            break;
        case Icon::cancel:
            p.startNewSubPath(cx - 4.5f, cy - 4.5f);
            p.lineTo(cx + 4.5f, cy + 4.5f);
            p.startNewSubPath(cx + 4.5f, cy - 4.5f);
            p.lineTo(cx - 4.5f, cy + 4.5f);
            break;
        case Icon::bolt:
            p.startNewSubPath(cx + 1.5f, cy - 7.0f);
            p.lineTo(cx - 4.5f, cy + 1.0f);
            p.lineTo(cx - 0.5f, cy + 1.0f);
            p.lineTo(cx - 1.5f, cy + 7.0f);
            p.lineTo(cx + 4.5f, cy - 1.0f);
            p.lineTo(cx + 0.5f, cy - 1.0f);
            p.closeSubPath();
            g.fillPath(p);
            return;
        case Icon::check:
            p.startNewSubPath(cx - 5.0f, cy + 0.5f);
            p.lineTo(cx - 1.5f, cy + 4.0f);
            p.lineTo(cx + 5.5f, cy - 4.0f);
            break;
    }
    g.strokePath(p, juce::PathStrokeType(1.8f, juce::PathStrokeType::curved,
                                         juce::PathStrokeType::rounded));
}

void MiniOutlineButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const auto area = getLocalBounds().toFloat().reduced(0.5f);
    if (highlighted)
    {
        g.setColour(hoverColour.withAlpha(down ? 0.25f : 0.12f));
        g.fillRoundedRectangle(area, 6.0f);
    }
    g.setColour(highlighted ? hoverColour : colours::cardOutline.brighter(0.15f));
    g.drawRoundedRectangle(area, 6.0f, 1.0f);
    g.setColour(highlighted ? hoverColour : findColour(juce::TextButton::textColourOffId));
    g.setFont(juce::Font(juce::FontOptions(12.0f)));
    g.drawText(getButtonText(), getLocalBounds(), juce::Justification::centred, false);
}

MiniPanelRow::MiniPanelRow(std::shared_ptr<ChannelShared> channel) : shared(std::move(channel))
{
    // Real cancel here (like the full panel row): "Fim" moved to its own
    // quickButton below, so this one keeps its usual meaning everywhere.
    styleRegButton(regButton, shared);

    quickButton.onClick = [this]
    {
        if (shared->measuring.load())
            measurement::finishChannelNow(shared); // only shown for a drum channel
        else
            measurement::startChannelFast(shared);
    };

    // Quick include/exclude from "Regular ganhos de todos os canais", and
    // polarity invert, without leaving the compact view — e.g. a channel
    // that's off for this song, or a mic wired backwards.
    automationToggle.setClickingTogglesState(true);
    automationToggle.setTooltip("Canal ativo");
    automationToggle.onClick = [this]
    { writeBoolParam(shared->automationParam, automationToggle.getToggleState()); };
    phaseToggle.setClickingTogglesState(true);
    phaseToggle.setTooltip("Inverter fase");
    phaseToggle.onClick = [this]
    { writeBoolParam(shared->phaseParam, phaseToggle.getToggleState()); };

    outMeter.setReadoutVisible(false);
    outMeter.setHotDb(0.0f);
    // The row's own tooltip (full name) must work over the meter too.
    outMeter.setInterceptsMouseClicks(false, false);

    for (auto* c : std::initializer_list<juce::Component*> {
             &automationToggle, &phaseToggle, &outMeter, &quickButton, &regButton })
        addAndMakeVisible(c);
}

void MiniPanelRow::resized()
{
    auto r = getLocalBounds();
    automationToggle.setBounds(r.removeFromLeft(22).withSizeKeepingCentre(22, 22));
    phaseToggle.setBounds(r.removeFromLeft(22).withSizeKeepingCentre(22, 22));
    r.removeFromLeft(6);
    regButton.setBounds(r.removeFromRight(58).reduced(0, 6));
    r.removeFromRight(4);
    quickButton.setBounds(r.removeFromRight(24).withSizeKeepingCentre(24, 24));
    r.removeFromRight(8);
    gainArea = r.removeFromRight(54);
    r.removeFromRight(6);
    nameArea = r.removeFromLeft(96);
    r.removeFromLeft(6);
    meterArea = r;
    layoutMeter();
}

void MiniPanelRow::layoutMeter()
{
    // Measuring: the progress text takes the top of the meter column and the
    // bar slims down below it, so the live level never disappears.
    outMeter.setBounds(display.progress.isEmpty()
                           ? meterArea.withSizeKeepingCentre(meterArea.getWidth(), 12)
                           : meterArea.withTrimmedTop(20).withHeight(6));
}

void MiniPanelRow::paint(juce::Graphics& g)
{
    g.setColour(colours::cardOutline.withAlpha(0.5f));
    g.fillRect(0, 0, getWidth(), 1);

    g.setColour(display.nameColour);
    g.setFont(juce::Font(juce::FontOptions(14.0f)));
    g.drawText(display.name, nameArea, juce::Justification::centredLeft, true);

    if (display.progress.isNotEmpty())
    {
        g.setColour(colours::info);
        g.setFont(juce::Font(juce::FontOptions(11.0f)));
        g.drawText(display.progress, meterArea.withTrimmedTop(5).withHeight(13),
                   juce::Justification::centredLeft, true);
    }

    auto gain = gainArea;
    if (display.tag.isNotEmpty())
    {
        gain = gainArea.withTrimmedTop(4).withHeight(15);
        g.setColour(display.tagColour);
        g.setFont(juce::Font(juce::FontOptions(10.5f, juce::Font::bold)));
        g.drawText(display.tag, gainArea.withTrimmedTop(18).withHeight(12),
                   juce::Justification::centredRight, false);
    }
    g.setColour(display.gainColour);
    g.setFont(juce::Font(juce::FontOptions(14.0f, juce::Font::bold)));
    g.drawText(display.gain, gain, juce::Justification::centredRight, false);
}

void MiniPanelRow::refresh()
{
    const bool on = shared->isAutomationOn();
    automationToggle.setToggleState(on, juce::dontSendNotification);
    phaseToggle.setToggleState(shared->phaseOn != nullptr && shared->phaseOn->load() > 0.5f,
                               juce::dontSendNotification);
    const bool drumProfile = dsp::profileFor((int) shared->profile->load()).hitBased;
    const bool measuringNow = shared->measuring.load();
    refreshMeasureButtons(regButton, quickButton, *shared);

    const auto signedDb = [](float db)
    { return (db >= 0.0f ? "+" : "") + juce::String(db, 1); };
    const float agcDb = shared->agcOffsetDb.load();
    const bool agcActive = std::abs(agcDb) > 0.05f;

    Display next;
    next.name = shared->displayName();
    next.gain = signedDb(shared->trimDb != nullptr ? shared->trimDb->load() : 0.0f);
    next.nameColour = next.gainColour = on ? colours::text : colours::subtext.withAlpha(0.6f);
    next.tagColour = colours::subtext;

    // Same priority as the full panel's status column.
    if (measuringNow)
    {
        next.progress = utf8("aguardando sinal…");
        if (shared->measStarted.load())
            next.progress = utf8("medindo…")
                            + (drumProfile ? " " + juce::String((int) shared->measHitCount.load())
                                                 + " bat."
                                           : juce::String());
    }
    else if (shared->protectionActive.load())
    {
        next.tag = "CLIP " + signedDb(shared->protectOffsetDb.load());
        next.tagColour = next.nameColour = colours::meterHigh;
    }
    else if (shared->noSignal.load())
    {
        next.tag = "sem sinal";
        next.tagColour = colours::warning;
    }
    else if (! on)
    {
        next.tag = "desativado";
    }
    else if (agcActive)
    {
        next.tag = "AGC " + signedDb(agcDb);
        next.tagColour = colours::warning;
    }

    if (! (next == display))
    {
        const bool relayout = next.progress.isEmpty() != display.progress.isEmpty();
        display = next;
        setTooltip(display.name);
        if (relayout)
            layoutMeter();
        repaint();
    }

    outMeter.setAlpha(on ? 1.0f : 0.4f);
    outMeter.setLevelLin(shared->peakPostTrim.load(), sourceLive(*shared));
    outMeter.setAgcTint(agcActive);
    outMeter.setTickDb(shared->targetDb != nullptr ? shared->targetDb->load()
                                                   : dsp::kDefaultTargetDb);
}

MiniPanelView::MiniPanelView(AutoTrimProcessor& processor) : proc(processor)
{
    measureButton.onClick = [] { measurement::start(registry::measDurationS.load()); };
    measureButton.setTooltip("Regular ganhos de todos os canais ativos");
    cancelButton.onClick = [] { measurement::cancel(); };
    cancelButton.setTooltip(utf8("Cancelar medição"));
    expandButton.onClick = [this] { proc.shared->panelCompact.store(false); };
    expandButton.setTooltip("Abrir painel completo");

    viewport.setViewedComponent(&rowContainer, false);
    viewport.setScrollBarsShown(true, false);
    progressBar.setTextToDisplay(utf8("medindo…"));

    styleCaption(lufsCaption, "LUFS");
    lufsCaption.setFont(juce::Font(juce::FontOptions(12.0f)));
    lufsMeter.setUnit({}); // the caption already says it
    lufsMeter.setHotDb(dsp::kLufsTargetDb);
    lufsMeter.setTickDb(dsp::kLufsTargetDb);

    for (auto* c : std::initializer_list<juce::Component*> { &measureButton, &cancelButton,
                                                             &expandButton, &progressBar, &viewport,
                                                             &lufsCaption, &lufsMeter })
        addAndMakeVisible(c);
    progressBar.setVisible(false);
    cancelButton.setVisible(false);
}

void MiniPanelView::resized()
{
    auto r = getLocalBounds().reduced(kMiniMargin);
    auto top = r.removeFromTop(kMiniTopHeight);
    expandButton.setBounds(top.removeFromRight(kMiniTopHeight));
    top.removeFromRight(8);
    auto measure = top.removeFromLeft(156);
    measureButton.setBounds(measure);
    cancelButton.setBounds(measure.removeFromRight(kMiniTopHeight));
    measure.removeFromRight(4);
    progressBar.setBounds(measure);
    top.removeFromLeft(10);
    lufsCaption.setBounds(top.removeFromLeft(42));
    lufsMeter.setBounds(top.reduced(0, 7));
    r.removeFromTop(kMiniTopGap);
    viewport.setBounds(r);
    layoutRows();
}

void MiniPanelView::refresh()
{
    measurement::poll();
    const bool running = measurement::isRunning();
    progressValue = running ? (double) measurement::progress() : 0.0;
    measureButton.setVisible(! running);
    progressBar.setVisible(running);
    cancelButton.setVisible(running);

    lufsMeter.setLevelLin(dsp::dbToGain(proc.shared->lufsShort.load()), sourceLive(*proc.shared));

    rebuildRowsIfNeeded();
    for (auto& row : rows)
        row->refresh();
}

int MiniPanelView::desiredHeight() const
{
    const int numRows = juce::jmax(1, (int) registry::channels().size());
    return juce::jmin(640, kMiniChromeHeight + numRows * kMiniRowHeight);
}

void MiniPanelView::rebuildRowsIfNeeded()
{
    auto channels = registry::channels();
    const bool changed = channels.size() != rows.size()
                         || ! std::equal(channels.begin(), channels.end(), rows.begin(),
                                         [](const auto& ch, const auto& row)
                                         { return ch == row->shared; });
    if (! changed)
        return;

    rows.clear();
    for (auto& ch : channels)
    {
        rows.push_back(std::make_unique<MiniPanelRow>(ch));
        rowContainer.addAndMakeVisible(*rows.back());
    }
    layoutRows();
}

void MiniPanelView::layoutRows()
{
    // Only give up width to the scrollbar when there is one.
    const int contentHeight = (int) rows.size() * kMiniRowHeight;
    const bool scrolls = contentHeight > viewport.getHeight();
    const int width = juce::jmax(
        0, viewport.getWidth() - (scrolls ? viewport.getScrollBarThickness() + 4 : 0));
    rowContainer.setSize(width, contentHeight);
    int y = 0;
    for (auto& row : rows)
    {
        row->setBounds(0, y, width, kMiniRowHeight);
        y += kMiniRowHeight;
    }
}

//==============================================================================
PanelView::PanelView(AutoTrimProcessor& processor) : proc(processor)
{
    styleCaption(durationCaption, "Medir instrumentos");
    styleCaption(drumWindowCaption, "Medir bateria");
    styleCaption(peakPctCaption, "Picos frequentes");
    styleCaption(maxTrimCaption, "Limite de trim");
    for (auto* caption : { &durationCaption, &drumWindowCaption, &peakPctCaption, &maxTrimCaption })
        caption->setFont(juce::Font(juce::FontOptions(12.5f)));
    styleCaption(emptyLabel, utf8("Nenhum canal registrado. Insira o AutoTrim nos canais da sessão."));

    durationSlider.setRange(1.0, 60.0, 0.5);
    styleCompactBar(durationSlider, " s", (double) dsp::kDefaultMeasDurationS);
    durationSlider.setValue(registry::measDurationS.load(), juce::dontSendNotification);
    durationSlider.onValueChange = [this]
    { registry::measDurationS.store((float) durationSlider.getValue()); };

    drumWindowSlider.setRange((double) dsp::kDrumWindowMinS, (double) dsp::kDrumWindowMaxS, 1.0);
    styleCompactBar(drumWindowSlider, " s", (double) dsp::kDrumWindowDefaultS);
    drumWindowSlider.setValue(registry::measDrumWindowS.load(), juce::dontSendNotification);
    drumWindowSlider.onValueChange = [this]
    { registry::measDrumWindowS.store((float) drumWindowSlider.getValue()); };

    peakPctSlider.setRange((double) dsp::kPeakFrequentPctMin, (double) dsp::kPeakFrequentPctMax, 1.0);
    styleCompactBar(peakPctSlider, " %", (double) dsp::kDefaultPeakFrequentPct);
    peakPctSlider.setValue(registry::peakFrequentPct.load(), juce::dontSendNotification);
    peakPctSlider.onValueChange = [this]
    { registry::peakFrequentPct.store((int) peakPctSlider.getValue()); };

    maxTrimSlider.setRange(1.0, (double) dsp::kTrimParamRangeDb, 0.5);
    styleCompactBar(maxTrimSlider, " dB", (double) dsp::kDefaultMaxTrimDb);
    maxTrimSlider.setValue(registry::maxTrimDb.load(), juce::dontSendNotification);
    maxTrimSlider.onValueChange = [this]
    { registry::maxTrimDb.store((float) maxTrimSlider.getValue()); };

    // Plain outlined value fields: a partial fill behind the number reads as
    // a glitch at this size.
    for (auto* slider : { &durationSlider, &drumWindowSlider, &peakPctSlider, &maxTrimSlider })
    {
        slider->setColour(juce::Slider::trackColourId, juce::Colours::transparentBlack);
        slider->setColour(juce::Slider::textBoxOutlineColourId,
                          colours::cardOutline.brighter(0.15f));
        slider->setTooltip("Arraste ou clique duas vezes para voltar ao valor inicial");
    }

    measureButton.onClick = [] { measurement::start(registry::measDurationS.load()); };
    cancelButton.onClick = [] { measurement::cancel(); };
    cancelButton.setButtonText("Cancelar");
    cancelButton.setColour(juce::TextButton::textColourOffId, colours::text);

    // Zeroing every channel's Ganho discards the whole calibration — confirm
    // first so a mis-click can't wipe the show mid-set.
    resetButton.setButtonText("Zerar ganhos");
    resetButton.hoverColour = colours::warning;
    resetButton.setColour(juce::TextButton::textColourOffId, colours::warning);
    resetButton.onClick = []
    {
        auto options =
            juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::WarningIcon)
                .withTitle(utf8("Zerar ganhos"))
                .withMessage(utf8("Coloca o Ganho de todos os canais em 0 dB e limpa "
                                  "rider/AGC/proteção. A calibração atual será perdida."))
                .withButton(utf8("Zerar"))
                .withButton(utf8("Cancelar"));
        juce::AlertWindow::showAsync(options, [](int result)
                                     { if (result == 1) measurement::resetAll(); });
    };

    compactButton.setButtonText("Modo compacto");
    compactButton.setColour(juce::TextButton::textColourOffId, colours::text);
    compactButton.onClick = [this] { proc.shared->panelCompact.store(true); };

    progressBar.setTextToDisplay(utf8("medindo…"));

    styleCaption(lufsCaption, "LUFS");
    lufsMeter.setUnit({}); // the caption already says it
    lufsMeter.setHotDb(dsp::kLufsTargetDb);
    lufsMeter.setTickDb(dsp::kLufsTargetDb);
    addAndMakeVisible(lufsCaption);
    addAndMakeVisible(lufsMeter);

    channelModeButton.setButtonText("Voltar ao modo canal");
    channelModeButton.setColour(juce::TextButton::textColourOffId, colours::text);
    channelModeButton.onClick = [this] { proc.shared->panelMode.store(false); };

    viewport.setViewedComponent(&rowContainer, false);
    viewport.setScrollBarsShown(true, false);

    for (auto* c : std::initializer_list<juce::Component*> {
             &durationCaption, &drumWindowCaption, &peakPctCaption, &maxTrimCaption,
             &durationSlider, &drumWindowSlider, &peakPctSlider, &maxTrimSlider, &measureButton,
             &cancelButton, &resetButton,
             &progressBar, &viewport, &emptyLabel, &channelModeButton, &compactButton })
        addAndMakeVisible(c);
    progressBar.setVisible(false);
    cancelButton.setVisible(false);
}

void PanelView::resized()
{
    auto r = getLocalBounds().reduced(16);

    // Actions + master loudness on one line.
    auto top = r.removeFromTop(34);
    auto measure = top.removeFromLeft(180);
    measureButton.setBounds(measure);
    cancelButton.setBounds(measure.removeFromRight(72));
    progressBar.setBounds(measure.withTrimmedRight(6));
    top.removeFromLeft(8);
    resetButton.setBounds(top.removeFromLeft(104));
    top.removeFromLeft(20);
    lufsCaption.setBounds(top.removeFromLeft(48));
    lufsMeter.setBounds(top.reduced(0, 9));
    r.removeFromTop(10);

    // Set-once parameters in a quiet strip: caption + draggable value each.
    settingsArea = r.removeFromTop(38);
    auto settings = settingsArea.reduced(12, 7);
    const std::pair<juce::Label*, juce::Slider*> items[] = {
        { &durationCaption, &durationSlider },
        { &drumWindowCaption, &drumWindowSlider },
        { &peakPctCaption, &peakPctSlider },
        { &maxTrimCaption, &maxTrimSlider },
    };
    const int captionWidths[] = { 124, 92, 108, 94 };
    constexpr int valueWidth = 70;
    int used = 4 * valueWidth;
    for (int w : captionWidths)
        used += w;
    const int gap = (settings.getWidth() - used) / 3;
    for (int i = 0; i < 4; ++i)
    {
        items[i].first->setBounds(settings.removeFromLeft(captionWidths[i]));
        items[i].second->setBounds(settings.removeFromLeft(valueWidth));
        settings.removeFromLeft(gap);
    }
    r.removeFromTop(10);

    auto bottomRow = r.removeFromBottom(28);
    compactButton.setBounds(bottomRow.removeFromRight(120));
    channelModeButton.setBounds(bottomRow.removeFromLeft(150));
    r.removeFromBottom(10);

    headerArea = r.removeFromTop(18);
    viewport.setBounds(r);
    emptyLabel.setBounds(r.removeFromTop(40));
    layoutRows();
}

void PanelView::paint(juce::Graphics& g)
{
    g.setColour(colours::card);
    g.fillRoundedRectangle(settingsArea.toFloat(), 8.0f);

    if (rows.empty())
        return;
    g.setColour(colours::subtext);
    g.setFont(juce::Font(juce::FontOptions(11.0f)));
    const int left = headerArea.getX(), right = left + rowContainer.getWidth();
    const auto caption = [&](const juce::String& text, int x)
    { g.drawText(text, x, headerArea.getY(), 160, 14, juce::Justification::centredLeft, false); };
    caption("Canal", left + kPanelNameX);
    caption(utf8("Entrada (E) / Saída (S)"), left + kPanelMeterX);
    caption("Ganho", right - kPanelGainRight + 42);
    caption("Preset", right - kPanelPresetRight + 2);
}

void PanelView::refresh()
{
    measurement::poll();

    const bool running = measurement::isRunning();
    progressValue = running ? (double) measurement::progress() : 0.0;
    measureButton.setVisible(! running);
    progressBar.setVisible(running);
    cancelButton.setVisible(running);
    lufsMeter.setLevelLin(dsp::dbToGain(proc.shared->lufsShort.load()), sourceLive(*proc.shared));

    rebuildRowsIfNeeded();
    for (auto& row : rows)
        row->refresh();
    emptyLabel.setVisible(rows.empty());
}

void PanelView::rebuildRowsIfNeeded()
{
    auto channels = registry::channels();
    const bool changed = channels.size() != rows.size()
                         || ! std::equal(channels.begin(), channels.end(), rows.begin(),
                                         [](const auto& ch, const auto& row)
                                         { return ch == row->shared; });
    if (! changed)
        return;

    rows.clear();
    for (size_t i = 0; i < channels.size(); ++i)
    {
        auto row = std::make_unique<PanelRow>(channels[i]);
        if (i > 0)
            row->onMoveUp = [this, i] { swapOrder(i, i - 1); };
        if (i + 1 < channels.size())
            row->onMoveDown = [this, i] { swapOrder(i, i + 1); };
        rowContainer.addAndMakeVisible(*row);
        // Built before it had a parent: re-sync so the slider textboxes pick
        // up our LookAndFeel instead of JUCE's default boxed style.
        row->sendLookAndFeelChange();
        rows.push_back(std::move(row));
    }
    layoutRows();
}

void PanelView::layoutRows()
{
    // Only give up width to the scrollbar when there is one.
    const int contentHeight = (int) rows.size() * kRowHeight;
    const bool scrolls = contentHeight > viewport.getHeight();
    const int width = juce::jmax(
        0, viewport.getWidth() - (scrolls ? viewport.getScrollBarThickness() + 6 : 0));
    rowContainer.setSize(width, contentHeight);
    repaint(); // the header captions follow the row width
    int y = 0;
    for (auto& row : rows)
    {
        row->setBounds(0, y, width, kRowHeight);
        y += kRowHeight;
    }
}

void PanelView::swapOrder(size_t a, size_t b)
{
    auto channels = registry::channels();
    if (a >= channels.size() || b >= channels.size())
        return;
    const int orderA = channels[a]->order.load();
    const int orderB = channels[b]->order.load();
    channels[a]->order.store(orderB);
    channels[b]->order.store(orderA);
}

//==============================================================================
AutoTrimEditor::AutoTrimEditor(AutoTrimProcessor& processor)
    : AudioProcessorEditor(processor), proc(processor)
{
    setLookAndFeel(&lookAndFeel);
    rebuildView();
    startTimerHz(30);
}

AutoTrimEditor::~AutoTrimEditor()
{
    setLookAndFeel(nullptr);
}

void AutoTrimEditor::paint(juce::Graphics& g)
{
    g.fillAll(colours::background);
}

void AutoTrimEditor::resized()
{
    if (view != nullptr)
        view->setBounds(getLocalBounds());
}

AutoTrimEditor::ViewMode AutoTrimEditor::currentMode() const
{
    if (! proc.shared->panelMode.load())
        return ViewMode::channel;
    return proc.shared->panelCompact.load() ? ViewMode::mini : ViewMode::panel;
}

void AutoTrimEditor::timerCallback()
{
    if (currentMode() != viewMode)
        rebuildView();

    switch (viewMode)
    {
        case ViewMode::panel:
            static_cast<PanelView*>(view.get())->refresh();
            break;
        case ViewMode::mini:
        {
            auto* mini = static_cast<MiniPanelView*>(view.get());
            mini->refresh();
            // Follow the channel count so the window stays exactly as tall as
            // the list needs.
            if (getHeight() != mini->desiredHeight())
                setSize(kMiniWidth, mini->desiredHeight());
            break;
        }
        case ViewMode::channel:
        {
            auto* channel = static_cast<ChannelView*>(view.get());
            channel->refresh();
            if (getHeight() != channel->desiredHeight())
                setSize(kChannelWidth, channel->desiredHeight());
            break;
        }
    }
}

void AutoTrimEditor::rebuildView()
{
    viewMode = currentMode();
    switch (viewMode)
    {
        case ViewMode::panel:
            view = std::make_unique<PanelView>(proc);
            setSize(kPanelWidth, kPanelHeight);
            break;
        case ViewMode::mini:
        {
            auto mini = std::make_unique<MiniPanelView>(proc);
            const int h = mini->desiredHeight();
            view = std::move(mini);
            setSize(kMiniWidth, h);
            break;
        }
        case ViewMode::channel:
        {
            auto channel = std::make_unique<ChannelView>(proc);
            const int h = channel->desiredHeight();
            view = std::move(channel);
            setSize(kChannelWidth, h);
            break;
        }
    }
    addAndMakeVisible(*view);
    // The view is created after setLookAndFeel, so slider textboxes were
    // built while the default LookAndFeel was in effect; force a re-sync so
    // the fonts and justification from our LookAndFeel actually apply.
    view->sendLookAndFeelChange();
    resized();
}
} // namespace autotrim
