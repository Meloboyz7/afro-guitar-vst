#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <array>
#include <atomic>
#include <vector>
#include <cmath>
#include "GuitarSvg.h"

struct PluckVoice
{
    bool active = false, releasing = false;
    int note = -1, pos = 0, len = 2;
    float vel = 0, env = 1;
    std::vector<float> buf;

    void start(int n, float v, double sr)
    {
        note = n; vel = v;
        float f = 440.0f * std::pow(2.0f, (n - 69) / 12.0f);
        len = juce::jmax(2, (int)(sr / f));
        buf.assign((size_t)len, 0.0f);
        juce::Random r;
        for (auto& s : buf) s = r.nextFloat() * 2.0f - 1.0f;
        pos = 0; env = 1.0f; releasing = false; active = true;
    }

    float next(float bright, float decay)
    {
        float out = buf[(size_t)pos];
        float nxt = buf[(size_t)((pos + 1) % len)];
        buf[(size_t)pos] = (bright * out + (1.0f - bright) * nxt) * decay;
        pos = (pos + 1) % len;
        if (releasing) { env *= 0.995f; if (env < 0.001f) active = false; }
        return out * vel * env;
    }
};

class AfroGuitarProcessor : public juce::AudioProcessor
{
public:
    AfroGuitarProcessor()
        : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          params(*this, nullptr, "PARAMS", layout()) {}

    static juce::AudioProcessorValueTreeState::ParameterLayout layout()
    {
        juce::AudioProcessorValueTreeState::ParameterLayout l;
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"bright", 1}, "Brightness", 0.5f, 1.0f, 0.85f));
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"sustain", 1}, "Sustain", 0.0f, 1.0f, 0.74f));
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"mute", 1}, "Palm Mute", 0.0f, 1.0f, 0.0f));
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"volume", 1}, "Volume", 0.0f, 1.0f, 0.7f));
        return l;
    }

    void prepareToPlay(double sr, int) override { sampleRate = sr; }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals nd;
        buffer.clear();
        int n = buffer.getNumSamples();
        keyboardState.processNextMidiBuffer(midi, 0, n, true);

        float bright = *params.getRawParameterValue("bright");
        float susKnob = *params.getRawParameterValue("sustain");
        float sus = 0.990f + 0.0095f * susKnob;
        float mute = *params.getRawParameterValue("mute");
        float vol = *params.getRawParameterValue("volume");
        float effBright = bright + mute * (0.5f - bright);
        float effSus = juce::jmax(0.97f, sus - mute * 0.012f);

        auto* l = buffer.getWritePointer(0);
        auto* r = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        auto it = midi.begin();
        float peak = 0.0f;

        for (int i = 0; i < n; ++i)
        {
            while (it != midi.end() && (*it).samplePosition <= i)
            {
                handle((*it).getMessage());
                ++it;
            }
            float s = 0.0f;
            for (auto& v : voices)
                if (v.active) s += v.next(effBright, effSus);
            s *= 0.4f * vol;
            l[i] = s;
            if (r) r[i] = s;
            peak = juce::jmax(peak, std::abs(s));
        }
        level.store(juce::jmax(peak, level.load() * 0.9f));
    }

    void handle(const juce::MidiMessage& m)
    {
        if (m.isNoteOn())
        {
            PluckVoice* target = nullptr;
            for (auto& v : voices) if (!v.active) { target = &v; break; }
            if (!target) { target = &voices[(size_t)(nextVoice++ % 8)]; }
            target->start(m.getNoteNumber(), m.getFloatVelocity(), sampleRate);
        }
        else if (m.isNoteOff())
        {
            for (auto& v : voices)
                if (v.active && v.note == m.getNoteNumber()) v.releasing = true;
        }
    }

    const juce::String getName() const override { return "Afro Guitar"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;

    void getStateInformation(juce::MemoryBlock& d) override
    {
        if (auto xml = params.copyState().createXml()) copyXmlToBinary(*xml, d);
    }
    void setStateInformation(const void* d, int sz) override
    {
        if (auto xml = getXmlFromBinary(d, sz)) params.replaceState(juce::ValueTree::fromXml(*xml));
    }

    juce::AudioProcessorValueTreeState params;
    juce::MidiKeyboardState keyboardState;
    std::atomic<float> level { 0.0f };

private:
    std::array<PluckVoice, 8> voices;
    double sampleRate = 44100.0;
    int nextVoice = 0;
};

// ---------------------------------------------------------------- INTERFACE

static const juce::Colour kViolet(0xffb44cff);
static const juce::Colour kPink(0xffff4fd8);
static const juce::Colour kBlack(0xff07040d);
static const juce::Colour kPanel(0xff0d0717);

class MeloLookAndFeel : public juce::LookAndFeel_V4
{
public:
    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos,
                          float startAngle, float endAngle, juce::Slider&) override
    {
        auto b = juce::Rectangle<float>((float)x, (float)y, (float)w, (float)h);
        auto c = b.getCentre();
        float r = juce::jmin(b.getWidth(), b.getHeight()) * 0.5f - 14.0f;
        float ang = startAngle + pos * (endAngle - startAngle);

        juce::Path ticks;
        ticks.addCentredArc(c.x, c.y, r * 1.25f, r * 1.25f, 0.0f, startAngle, endAngle, true);
        juce::Path dashed;
        const float dashes[] = { 2.0f, 9.0f };
        juce::PathStrokeType(2.0f).createDashedStroke(dashed, ticks, dashes, 2);
        g.setColour(kViolet.withAlpha(0.4f));
        g.fillPath(dashed);

        juce::Path track;
        track.addCentredArc(c.x, c.y, r, r, 0.0f, startAngle, endAngle, true);
        g.setColour(juce::Colour(0xff2a1a44));
        g.strokePath(track, juce::PathStrokeType(6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        juce::Path val;
        val.addCentredArc(c.x, c.y, r, r, 0.0f, startAngle, ang, true);
        g.setColour(kViolet.withAlpha(0.25f));
        g.strokePath(val, juce::PathStrokeType(12.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour(kViolet);
        g.strokePath(val, juce::PathStrokeType(6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        float kr = r * 0.75f;
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff4b3570), c.x - kr * 0.4f, c.y - kr * 0.5f,
                                               juce::Colour(0xff0c0616), c.x + kr, c.y + kr, true));
        g.fillEllipse(c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f);
        g.setColour(juce::Colour(0xff5c3a8f));
        g.drawEllipse(c.x - kr, c.y - kr, kr * 2.0f, kr * 2.0f, 1.5f);

        float ir = r * 0.55f;
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff2d1d4a), c.x - ir * 0.4f, c.y - ir * 0.5f,
                                               juce::Colour(0xff0a0512), c.x + ir, c.y + ir, true));
        g.fillEllipse(c.x - ir, c.y - ir, ir * 2.0f, ir * 2.0f);

        float sx = std::sin(ang), cy = -std::cos(ang);
        g.setColour(juce::Colours::white);
        g.drawLine(c.x + sx * r * 0.2f, c.y + cy * r * 0.2f,
                   c.x + sx * r * 0.6f, c.y + cy * r * 0.6f, 3.0f);
    }
};

class AfroEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AfroEditor(AfroGuitarProcessor& p)
        : AudioProcessorEditor(&p), proc(p),
          keyboard(p.keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard)
    {
        setLookAndFeel(&laf);
        setSize(900, 640);

        setupKnob(kBright, "BRIGHTNESS", "bright", 2);
        setupKnob(kSustain, "SUSTAIN", "sustain", 2);
        setupKnob(kMute, "PALM MUTE", "mute", 2);
        setupKnob(kVolume, "VOLUME", "volume", 2);

        keyboard.setColour(juce::MidiKeyboardComponent::whiteNoteColourId, juce::Colour(0xffe9d9ff));
        keyboard.setColour(juce::MidiKeyboardComponent::blackNoteColourId, juce::Colour(0xff1a0b2e));
        keyboard.setColour(juce::MidiKeyboardComponent::keySeparatorLineColourId, juce::Colour(0xff3a2060));
        keyboard.setColour(juce::MidiKeyboardComponent::keyDownOverlayColourId, kViolet);
        keyboard.setColour(juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, kViolet.withAlpha(0.4f));
        keyboard.setKeyWidth(30.0f);
        keyboard.setLowestVisibleKey(36);
        keyboard.setScrollButtonsVisible(false);
        addAndMakeVisible(keyboard);

        buildGuitarImage();
        startTimerHz(30);
    }

    ~AfroEditor() override
    {
        stopTimer();
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(kBlack);
        g.setGradientFill(juce::ColourGradient(juce::Colour(120, 40, 200).withAlpha(0.28f), 648.0f, 243.0f,
                                               juce::Colour(7, 4, 13).withAlpha(0.0f), 1100.0f, 243.0f, true));
        g.fillRect(getLocalBounds());

        // Lueur derriere le corps
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff8a35e6).withAlpha(0.35f), 665.0f, 240.0f,
                                               juce::Colour(0xff8a35e6).withAlpha(0.0f), 665.0f, 440.0f, true));
        g.fillRect(juce::Rectangle<int>(420, 90, 480, 300));

        // En-tete : preset
        auto pill = juce::Rectangle<float>(28.0f, 28.0f, 180.0f, 34.0f);
        g.setColour(kPanel);
        g.fillRoundedRectangle(pill, 17.0f);
        g.setColour(kViolet.withAlpha(0.35f));
        g.drawRoundedRectangle(pill, 17.0f, 1.0f);
        g.setColour(kViolet);
        juce::Path left, right;
        left.addTriangle(46.0f, 45.0f, 54.0f, 40.0f, 54.0f, 50.0f);
        right.addTriangle(190.0f, 45.0f, 182.0f, 40.0f, 182.0f, 50.0f);
        g.fillPath(left);
        g.fillPath(right);
        g.setColour(juce::Colour(0xffd9b8ff));
        g.setFont(juce::Font(juce::FontOptions(14.0f)));
        g.drawText("Highlife clean", juce::Rectangle<int>(58, 28, 120, 34), juce::Justification::centred);

        // En-tete : badge VST3
        auto badge = juce::Rectangle<float>(900.0f - 28.0f - 118.0f, 30.0f, 118.0f, 30.0f);
        g.setColour(kPanel);
        g.fillRoundedRectangle(badge, 8.0f);
        g.setColour(kViolet.withAlpha(0.35f));
        g.drawRoundedRectangle(badge, 8.0f, 1.0f);
        g.setColour(juce::Colour(0xffd9b8ff));
        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)).withExtraKerningFactor(0.1f));
        g.drawText("VST3 64-BIT", badge.toNearestInt(), juce::Justification::centred);

        // Titre MELOBOYZ avec lueur
        auto titleFont = juce::Font(juce::FontOptions(46.0f, juce::Font::bold)).withExtraKerningFactor(0.22f);
        g.setFont(titleFont);
        auto titleArea = juce::Rectangle<int>(0, 20, 900, 56);
        for (int i = 4; i > 0; --i)
        {
            g.setColour(kViolet.withAlpha(0.07f));
            g.drawText("MELOBOYZ", titleArea.translated(i, 0), juce::Justification::centred);
            g.drawText("MELOBOYZ", titleArea.translated(-i, 0), juce::Justification::centred);
            g.drawText("MELOBOYZ", titleArea.translated(0, i), juce::Justification::centred);
            g.drawText("MELOBOYZ", titleArea.translated(0, -i), juce::Justification::centred);
        }
        g.setColour(juce::Colours::white);
        g.drawText("MELOBOYZ", titleArea, juce::Justification::centred);

        g.setColour(kViolet);
        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)).withExtraKerningFactor(0.5f));
        g.drawText("AFRO GUITAR", juce::Rectangle<int>(0, 74, 900, 18), juce::Justification::centred);

        // Guitare
        if (guitarImage.isValid())
            g.drawImage(guitarImage, guitarArea.toFloat());
        g.setColour(juce::Colour(0xffd9b8ff));
        g.setFont(juce::Font(juce::FontOptions(15.0f, juce::Font::bold)).withExtraKerningFactor(0.2f));
        g.drawText("MB", juce::Rectangle<int>(48, 234, 40, 20), juce::Justification::centred);

        // Panneau des boutons
        g.setColour(kPanel);
        g.fillRoundedRectangle(panelArea.toFloat(), 14.0f);
        g.setColour(kViolet.withAlpha(0.28f));
        g.drawRoundedRectangle(panelArea.toFloat().reduced(0.5f), 14.0f, 1.0f);

        drawMeter(g);
    }

    void resized() override
    {
        const int cxs[4] = { 121, 281, 441, 601 };
        Knob* ks[4] = { &kBright, &kSustain, &kMute, &kVolume };
        int py = panelArea.getY();
        for (int i = 0; i < 4; ++i)
        {
            ks[i]->slider.setBounds(cxs[i] - 54, py + 4, 108, 108);
            ks[i]->nameLabel.setBounds(cxs[i] - 60, py + 104, 120, 18);
            ks[i]->valueLabel.setBounds(cxs[i] - 40, py + 122, 80, 16);
        }
        keyboard.setBounds(keyArea);
    }

private:
    struct Knob
    {
        juce::Slider slider{juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox};
        juce::Label nameLabel, valueLabel;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> att;
        int decimals = 2;
    };

    void setupKnob(Knob& k, const juce::String& text, const juce::String& id, int decimals)
    {
        k.decimals = decimals;
        k.slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.25f,
                                     juce::MathConstants<float>::pi * 2.75f, true);
        addAndMakeVisible(k.slider);

        k.nameLabel.setText(text, juce::dontSendNotification);
        k.nameLabel.setJustificationType(juce::Justification::centred);
        k.nameLabel.setColour(juce::Label::textColourId, juce::Colour(0xffd9b8ff));
        k.nameLabel.setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));
        addAndMakeVisible(k.nameLabel);

        k.valueLabel.setJustificationType(juce::Justification::centred);
        k.valueLabel.setColour(juce::Label::textColourId, juce::Colour(0xffa98ad6));
        k.valueLabel.setFont(juce::Font(juce::FontOptions(12.0f)));
        addAndMakeVisible(k.valueLabel);

        k.att = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(proc.params, id, k.slider);
        k.slider.onValueChange = [&k]
        {
            k.valueLabel.setText(juce::String(k.slider.getValue(), k.decimals), juce::dontSendNotification);
        };
        k.slider.onValueChange();
    }

    void buildGuitarImage()
    {
        auto xml = juce::XmlDocument::parse(juce::String(kGuitarSvg));
        if (xml == nullptr) return;
        auto drawable = juce::Drawable::createFromSVG(*xml);
        if (drawable == nullptr) return;

        const int scale = 2;
        guitarImage = juce::Image(juce::Image::ARGB, guitarArea.getWidth() * scale,
                                  guitarArea.getHeight() * scale, true);
        juce::Graphics ig(guitarImage);
        drawable->drawWithin(ig, guitarImage.getBounds().toFloat(), juce::RectanglePlacement::centred, 1.0f);
    }

    void drawMeter(juce::Graphics& g)
    {
        float lvl = juce::jlimit(0.0f, 1.0f, proc.level.load() * 3.0f);
        int lit = juce::roundToInt(lvl * 11.0f);
        float top = (float)panelArea.getY() + 22.0f;
        for (int side = 0; side < 2; ++side)
        {
            for (int k = 0; k < 11; ++k)
            {
                float y = top + 8.0f * (float)(10 - k);
                if (k < lit) g.setColour(k >= 9 ? kPink : kViolet);
                else g.setColour(juce::Colour(0xff2a1a44));
                g.fillRoundedRectangle(745.0f + 24.0f * (float)side, y, 14.0f, 6.0f, 1.5f);
            }
        }
        g.setColour(juce::Colour(0xffd9b8ff));
        g.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)).withExtraKerningFactor(0.1f));
        g.drawText("OUT", juce::Rectangle<int>(742, panelArea.getY() + 114, 54, 16), juce::Justification::centred);
    }

    void timerCallback() override { repaint(meterArea); }

    AfroGuitarProcessor& proc;
    MeloLookAndFeel laf;
    Knob kBright, kSustain, kMute, kVolume;
    juce::MidiKeyboardComponent keyboard;
    juce::Image guitarImage;

    const juce::Rectangle<int> guitarArea { 20, 96, 860, 289 };
    const juce::Rectangle<int> panelArea { 20, 393, 860, 144 };
    const juce::Rectangle<int> keyArea { 20, 549, 860, 76 };
    const juce::Rectangle<int> meterArea { 740, 405, 62, 130 };
};

juce::AudioProcessorEditor* AfroGuitarProcessor::createEditor() { return new AfroEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AfroGuitarProcessor(); }
