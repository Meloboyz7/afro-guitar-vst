#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "SfzEngine.h"
#include "GuitarSvg.h"
#include <array>
#include <vector>
#include <random>
#include <cmath>

struct GuitarPreset
{
    const char* name;
    int instrumentIndex; // 0 = Electric Clean, 1 = Nylon
    float brightness;
    float sustain;
    float palmMute;
    float volume;
};

static const std::array<GuitarPreset, 6> kPresets = {{
    { "Highlife clean", 0, 0.81f, 0.999f, 0.16f, 0.57f },
    { "Afro pluck",     1, 0.72f, 0.55f,  0.22f, 0.75f },
    { "Palm groove",    0, 0.35f, 0.25f,  0.85f, 0.78f },
    { "Nylon ballad",   1, 0.58f, 0.90f,  0.05f, 0.72f },
    { "Clean chord",    0, 0.68f, 0.88f,  0.00f, 0.70f },
    { "Muted chop",     1, 0.40f, 0.18f,  0.78f, 0.76f }
}};

static juce::File resolveSampleFile(const juce::String& relativeSubpath)
{
    const juce::String rel = relativeSubpath.replace("/", "\\");
    const std::array<juce::File, 4> roots = {{
        juce::File("C:\\ProgramData\\MELOBOYZ"),
        juce::File("C:\\Program Files (x86)\\MELOBOYZ"),
        juce::File("C:\\Program Files\\MELOBOYZ"),
        juce::File::getSpecialLocation(juce::File::commonApplicationDataDirectory).getChildFile("MELOBOYZ")
    }};

    for (const auto& root : roots)
    {
        juce::File candidate = root.getChildFile(rel);
        if (candidate.existsAsFile())
            return candidate;
    }

    return roots[0].getChildFile(rel);
}

class AfroGuitarAudioProcessor : public juce::AudioProcessor
{
public:
    struct Voice
    {
        bool active = false;
        bool heldByKey = false;
        bool sustained = false;
        int midiNote = 60;
        float velocity = 0.8f;

        bool useSample = false;
        const SfzRegion* region = nullptr;
        double samplePos = 0.0;
        double stepRatio = 1.0;

        double phase = 0.0;
        double synthFreq = 440.0;

        float env = 0.0f;
        float lpState = 0.0f;
        float releaseRate = 1.5f;
    };

    AfroGuitarAudioProcessor()
        : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          apvts(*this, nullptr, "PARAMS", createParameterLayout()),
          electricInst("Electric Clean", resolveSampleFile("EGuitarFSBS\\EGuitarFSBS-clean bridge 20260807.sfz")),
          nylonInst("Nylon Classical", resolveSampleFile("MDM_Classical\\MDM Classical Guitar v1.01.sfz"))
    {
        formatManager.registerBasicFormats();
        reloadSamples();
        applyPreset(0);
    }

    void reloadSamples()
    {
        electricInst = SfzInstrument("Electric Clean", resolveSampleFile("EGuitarFSBS\\EGuitarFSBS-clean bridge 20260807.sfz"));
        nylonInst = SfzInstrument("Nylon Classical", resolveSampleFile("MDM_Classical\\MDM Classical Guitar v1.01.sfz"));
        electricInst.load(formatManager);
        nylonInst.load(formatManager);
    }

    int getCurrentPresetIndex() const
    {
        return juce::jlimit(0, (int)kPresets.size() - 1, currentPresetIndex);
    }

    juce::String getCurrentPresetName() const
    {
        return kPresets[(size_t)getCurrentPresetIndex()].name;
    }

    void applyPreset(int index)
    {
        currentPresetIndex = juce::jlimit(0, (int)kPresets.size() - 1, index);
        const auto& p = kPresets[(size_t)currentPresetIndex];

        if (auto* instParam = dynamic_cast<juce::AudioParameterChoice*>(apvts.getParameter("instrument")))
            *instParam = p.instrumentIndex;

        setParamNormalized("brightness", p.brightness);
        setParamNormalized("sustain",    p.sustain);
        setParamNormalized("palmMute",   p.palmMute);
        setParamNormalized("volume",     p.volume);
    }

    void nextPreset()
    {
        applyPreset((getCurrentPresetIndex() + 1) % (int)kPresets.size());
    }

    void prevPreset()
    {
        int n = (int)kPresets.size();
        applyPreset((getCurrentPresetIndex() - 1 + n) % n);
    }

    bool isElectricSelected() const
    {
        return apvts.getRawParameterValue("instrument")->load() < 0.5f;
    }

    float getBrightness() const { return apvts.getRawParameterValue("brightness")->load(); }
    float getSustainVal() const { return apvts.getRawParameterValue("sustain")->load(); }
    float getPalmMuteVal() const { return apvts.getRawParameterValue("palmMute")->load(); }
    float getVolumeVal() const { return apvts.getRawParameterValue("volume")->load(); }

    bool isSustainActive() const
    {
        return pedalDown || (getSustainVal() > 0.5f);
    }

    float getOutputMeterLevel() const
    {
        return outputLevel.load();
    }

    bool isNoteActive(int note) const
    {
        if (note < 0 || note >= 128) return false;
        return activeNotes[(size_t)note].load();
    }

    void triggerNoteFromUi(int midiNote, float velocity)
    {
        triggerNoteOn(midiNote, velocity);
    }

    void releaseNoteFromUi(int midiNote)
    {
        triggerNoteOff(midiNote);
    }

    juce::String getStatusSummary() const
    {
        const auto& activeInst = isElectricSelected() ? electricInst : nylonInst;
        if (activeInst.hasLoadedSamples())
            return activeInst.name + " : " + juce::String(activeInst.loadedCount) + " samples charges";
        return activeInst.name + " : mode synthe (MELOBOYZ)";
    }

    void prepareToPlay(double sampleRate, int) override
    {
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
        for (auto& v : voices)
            v.active = false;
        for (auto& n : activeNotes)
            n.store(false);
    }

    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override
    {
        juce::ScopedNoDenormals noDenormals;
        buffer.clear();

        for (const auto metadata : midiMessages)
        {
            const auto msg = metadata.getMessage();
            if (msg.isNoteOn())
                triggerNoteOn(msg.getNoteNumber(), msg.getFloatVelocity());
            else if (msg.isNoteOff())
                triggerNoteOff(msg.getNoteNumber());
            else if (msg.isController() && msg.getControllerNumber() == 64)
            {
                bool nowDown = msg.getControllerValue() >= 64;
                if (!nowDown && pedalDown)
                {
                    pedalDown = false;
                    releaseSustainedVoices();
                }
                pedalDown = nowDown;
            }
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
            {
                for (auto& v : voices)
                {
                    v.active = false;
                    v.heldByKey = false;
                    v.sustained = false;
                }
            }
        }

        const int numSamples = buffer.getNumSamples();
        const int numChannels = buffer.getNumChannels();

        const float bright = getBrightness();
        const float sustAmt = getSustainVal();
        const float pmAmt = getPalmMuteVal();
        const float volAmt = getVolumeVal();
        const bool sustainHold = isSustainActive();

        const double brightHz = 500.0 + std::pow((double)bright, 1.5) * 11500.0;
        const double pmHz = 280.0 + (1.0 - (double)pmAmt) * 6200.0;
        const double cutoffHz = juce::jlimit(220.0, 14000.0, brightHz * (1.0 - 0.65 * pmAmt) + pmHz * (0.65 * pmAmt));
        const float lpAlpha = (float)(1.0 - std::exp(-2.0 * juce::MathConstants<double>::pi * cutoffHz / currentSampleRate));

        float peakSample = 0.0f;

        for (auto& v : voices)
        {
            if (!v.active)
                continue;

            const float sfzRelease = juce::jmax(0.12f, v.region != nullptr ? v.region->releaseSec : 1.0f);
            const float sustainTail = 0.25f + sustAmt * (sfzRelease * 1.4f);
            const float pmTail = 0.08f + (1.0f - pmAmt) * sustainTail;
            const float effectiveRelease = pmAmt > 0.1f ? juce::jmin(sustainTail, pmTail) : sustainTail;
            v.releaseRate = 1.0f / (juce::jmax(0.06f, effectiveRelease) * (float)currentSampleRate);

            for (int i = 0; i < numSamples; ++i)
            {
                if (!v.heldByKey && !sustainHold)
                {
                    v.env -= v.releaseRate;
                    if (v.env <= 0.0f)
                    {
                        v.env = 0.0f;
                        v.active = false;
                        break;
                    }
                }

                float rawSample = 0.0f;

                if (v.useSample && v.region != nullptr && v.region->loaded)
                {
                    const auto& buf = v.region->buffer;
                    const int bufLen = buf.getNumSamples();
                    const int idx0 = (int)v.samplePos;

                    if (idx0 >= 0 && idx0 < bufLen - 1)
                    {
                        const float frac = (float)(v.samplePos - (double)idx0);
                        const float s0 = buf.getSample(0, idx0);
                        const float s1 = buf.getSample(0, idx0 + 1);
                        rawSample = s0 + frac * (s1 - s0);
                        v.samplePos += v.stepRatio;
                    }
                    else
                    {
                        v.active = false;
                        break;
                    }
                }
                else
                {
                    const double dt = v.synthFreq / currentSampleRate;
                    v.phase += dt;
                    if (v.phase >= 1.0)
                        v.phase -= 1.0;

                    float tri = 1.0f - 4.0f * std::abs((float)v.phase - 0.5f);
                    float saw = 2.0f * (float)v.phase - 1.0f;
                    rawSample = 0.65f * tri + 0.35f * saw;
                }

                const float velGain = 0.25f + 0.75f * v.velocity;
                const float shaped = rawSample * velGain * v.env;

                v.lpState += lpAlpha * (shaped - v.lpState);
                const float filtered = juce::jmap(pmAmt, shaped, v.lpState);
                const float outSample = filtered * volAmt * 0.55f;

                peakSample = juce::jmax(peakSample, std::abs(outSample));

                for (int ch = 0; ch < numChannels; ++ch)
                    buffer.addSample(ch, i, outSample);
            }
        }

        std::array<bool, 128> noteMap{};
        for (const auto& v : voices)
            if (v.active && v.midiNote >= 0 && v.midiNote < 128)
                noteMap[(size_t)v.midiNote] = true;

        for (int n = 0; n < 128; ++n)
            activeNotes[(size_t)n].store(noteMap[(size_t)n]);

        float prevPeak = outputLevel.load();
        float nextPeak = juce::jmax(peakSample, prevPeak * 0.86f);
        outputLevel.store(juce::jlimit(0.0f, 1.0f, nextPeak));
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Afro Guitar"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 2.5; }
    int getNumPrograms() override { return (int)kPresets.size(); }
    int getCurrentProgram() override { return getCurrentPresetIndex(); }
    void setCurrentProgram(int index) override { applyPreset(index); }
    const juce::String getProgramName(int index) override
    {
        int idx = juce::jlimit(0, (int)kPresets.size() - 1, index);
        return kPresets[(size_t)idx].name;
    }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& destData) override
    {
        auto state = apvts.copyState();
        state.setProperty("presetIndex", getCurrentPresetIndex(), nullptr);
        std::unique_ptr<juce::XmlElement> xml(state.createXml());
        copyXmlToBinary(*xml, destData);
    }
    void setStateInformation(const void* data, int sizeInBytes) override
    {
        std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
        if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType()))
        {
            auto vt = juce::ValueTree::fromXml(*xmlState);
            apvts.replaceState(vt);
            if (vt.hasProperty("presetIndex"))
                currentPresetIndex = (int)vt["presetIndex"];
        }
    }

    juce::AudioProcessorValueTreeState apvts;

private:
    void setParamNormalized(const char* paramId, float value)
    {
        if (auto* p = apvts.getParameter(paramId))
        {
            float norm = p->getNormalisableRange().convertTo0to1(juce::jlimit(0.0f, 1.0f, value));
            p->setValueNotifyingHost(norm);
        }
    }

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
    {
        std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            "instrument", "Instrument", juce::StringArray{ "Electric Clean", "Nylon" }, 0));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            "brightness", "Brightness", juce::NormalisableRange<float>(0.0f, 1.0f), 0.81f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            "sustain", "Sustain", juce::NormalisableRange<float>(0.0f, 1.0f), 0.999f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            "palmMute", "Palm Mute", juce::NormalisableRange<float>(0.0f, 1.0f), 0.16f));
        params.push_back(std::make_unique<juce::AudioParameterFloat>(
            "volume", "Volume", juce::NormalisableRange<float>(0.0f, 1.0f), 0.57f));
        return { params.begin(), params.end() };
    }

    void triggerNoteOn(int midiNote, float velocity)
    {
        std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        const float randVal = dist(rng);
        const int velMidi = juce::jlimit(1, 127, (int)std::round(velocity * 127.0f));

        Voice* v = findFreeVoice(midiNote);
        if (v == nullptr)
            return;

        v->active = true;
        v->heldByKey = true;
        v->sustained = isSustainActive();
        v->midiNote = midiNote;
        v->velocity = juce::jlimit(0.05f, 1.0f, velocity);
        v->env = 1.0f;
        v->lpState = 0.0f;
        v->samplePos = 0.0;
        v->synthFreq = 440.0 * std::pow(2.0, (midiNote - 69) / 12.0);
        v->phase = 0.0;

        const auto& activeInst = isElectricSelected() ? electricInst : nylonInst;
        const SfzRegion* reg = activeInst.findRegion(midiNote, velMidi, randVal);

        if (reg != nullptr && reg->loaded)
        {
            v->useSample = true;
            v->region = reg;
            const int rootNote = (reg->pitchKeyCenter > 0) ? reg->pitchKeyCenter : midiNote;
            const double pitchRatio = std::pow(2.0, (midiNote - rootNote) / 12.0);
            v->stepRatio = pitchRatio * (reg->sampleRate / currentSampleRate);
        }
        else
        {
            v->useSample = false;
            v->region = nullptr;
            v->stepRatio = 1.0;
        }
    }

    void triggerNoteOff(int midiNote)
    {
        for (auto& v : voices)
        {
            if (v.active && v.midiNote == midiNote)
            {
                v.heldByKey = false;
                v.sustained = isSustainActive();
            }
        }
    }

    void releaseSustainedVoices()
    {
        for (auto& v : voices)
            v.sustained = false;
    }

    Voice* findFreeVoice(int midiNote)
    {
        for (auto& v : voices)
            if (!v.active)
                return &v;

        for (auto& v : voices)
            if (v.midiNote == midiNote)
                return &v;

        return &voices[0];
    }

    double currentSampleRate = 44100.0;
    bool pedalDown = false;
    int currentPresetIndex = 0;
    juce::AudioFormatManager formatManager;
    SfzInstrument electricInst;
    SfzInstrument nylonInst;
    std::array<Voice, 16> voices;
    std::array<std::atomic<bool>, 128> activeNotes{};
    std::atomic<float> outputLevel{ 0.0f };
    std::mt19937 rng{ std::random_device{}() };
};

class NeonKnob : public juce::Component
{
public:
    NeonKnob(juce::AudioProcessorValueTreeState& apvts, const juce::String& paramId, const juce::String& titleText)
        : param(apvts.getParameter(paramId)), title(titleText)
    {
        setRepaintsOnMouseActivity(true);
    }

    void paint(juce::Graphics& g) override
    {
        const float val = getValue();
        auto bounds = getLocalBounds().toFloat();
        const float labelHeight = 20.0f;
        const float valHeight = 18.0f;
        auto knobArea = bounds.withTrimmedBottom(labelHeight + valHeight);
        const float radius = juce::jmin(knobArea.getWidth(), knobArea.getHeight()) * 0.36f;
        const auto center = knobArea.getCentre();

        const int numTicks = 21;
        const float startAngle = juce::MathConstants<float>::pi * 0.75f;
        const float endAngle = juce::MathConstants<float>::pi * 2.25f;

        for (int i = 0; i < numTicks; ++i)
        {
            float t = (float)i / (float)(numTicks - 1);
            float ang = startAngle + t * (endAngle - startAngle);
            float r1 = radius + 6.0f;
            float r2 = radius + (i % 5 == 0 ? 11.5f : 9.0f);
            bool lit = t <= val;
            g.setColour(lit ? juce::Colour(0xffc99bff) : juce::Colour(0xff5b4a7a));
            g.drawLine(center.x + std::cos(ang) * r1, center.y + std::sin(ang) * r1,
                       center.x + std::cos(ang) * r2, center.y + std::sin(ang) * r2, 1.5f);
        }

        juce::ColourGradient grad(juce::Colour(0xff3c2466), center.x, center.y - radius,
                               juce::Colour(0xff140926), center.x, center.y + radius, false);
        g.setGradientFill(grad);
        g.fillEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f);

        g.setColour(juce::Colour(0xffc294ff));
        g.drawEllipse(center.x - radius, center.y - radius, radius * 2.0f, radius * 2.0f, 2.0f);

        float pointerAngle = startAngle + val * (endAngle - startAngle);
        float px = center.x + std::cos(pointerAngle) * (radius * 0.78f);
        float py = center.y + std::sin(pointerAngle) * (radius * 0.78f);
        g.setColour(juce::Colours::white);
        g.drawLine(center.x, center.y, px, py, 2.5f);

        g.setColour(juce::Colour(0xffe7dbff));
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.drawText(title, 0, (int)(bounds.getBottom() - labelHeight - valHeight), getWidth(), (int)valHeight, juce::Justification::centred);

        g.setColour(juce::Colour(0xffb49ee0));
        g.setFont(juce::FontOptions(11.0f));
        g.drawText(juce::String(val, val >= 0.995f ? 3 : 2), 0, (int)(bounds.getBottom() - labelHeight), getWidth(), (int)labelHeight, juce::Justification::centred);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragStartY = (float)e.position.y;
        dragStartVal = getValue();
        if (param != nullptr)
            param->beginChangeGesture();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        float delta = (dragStartY - (float)e.position.y) / 140.0f;
        setValue(juce::jlimit(0.0f, 1.0f, dragStartVal + delta));
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (param != nullptr)
            param->endChangeGesture();
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        setValue(0.5f);
    }

private:
    float getValue() const
    {
        if (param == nullptr) return 0.5f;
        return param->getNormalisableRange().convertFrom0to1(param->getValue());
    }

    void setValue(float v)
    {
        if (param == nullptr) return;
        float norm = param->getNormalisableRange().convertTo0to1(juce::jlimit(0.0f, 1.0f, v));
        param->setValueNotifyingHost(norm);
        repaint();
    }

    juce::RangedAudioParameter* param = nullptr;
    juce::String title;
    float dragStartY = 0.0f;
    float dragStartVal = 0.5f;
};

class OutMeterBar : public juce::Component
{
public:
    void setLevel(float l) { level = juce::jlimit(0.0f, 1.0f, l); repaint(); }

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        const int rows = 14;
        const float gap = 3.0f;
        const float barAreaH = b.getHeight() - 20.0f;
        const float segH = (barAreaH - gap * (rows - 1)) / rows;
        const float colW = (b.getWidth() - 28.0f) * 0.5f;
        const float leftX = b.getCentreX() - colW - 2.0f;
        const float rightX = b.getCentreX() + 2.0f;

        int litRows = (int)std::round(level * rows);

        for (int r = 0; r < rows; ++r)
        {
            int idxFromBottom = (rows - 1) - r;
            float y = 4.0f + r * (segH + gap);
            bool active = idxFromBottom < litRows;
            juce::Colour c = active
                ? (r < 3 ? juce::Colour(0xffff6be6) : juce::Colour(0xffb57cff))
                : juce::Colour(0xff2c1b47);
            g.setColour(c);
            g.fillRoundedRectangle(leftX, y, colW, segH, 2.0f);
            g.fillRoundedRectangle(rightX, y, colW, segH, 2.0f);
        }

        g.setColour(juce::Colour(0xffe7dbff));
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.drawText("OUT", 0, (int)(b.getBottom() - 18.0f), getWidth(), 18, juce::Justification::centred);
    }

private:
    float level = 0.0f;
};

class MiniKeyboard : public juce::Component
{
public:
    explicit MiniKeyboard(AfroGuitarAudioProcessor& p) : proc(p) {}

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();
        const int numWhiteKeys = 21;
        const float wkWidth = b.getWidth() / numWhiteKeys;

        int whiteIndex = 0;
        for (int note = 48; note <= 83; ++note)
        {
            if (!isBlackKey(note))
            {
                float x = whiteIndex * wkWidth;
                bool active = proc.isNoteActive(note);
                g.setColour(active ? juce::Colour(0xffb57cff) : juce::Colour(0xfff4eeff));
                g.fillRect(x, 0.0f, wkWidth - 1.0f, b.getHeight());
                g.setColour(juce::Colour(0xff1b0e2e));
                g.drawRect(x, 0.0f, wkWidth, b.getHeight(), 1.0f);
                ++whiteIndex;
            }
        }

        whiteIndex = 0;
        for (int note = 48; note <= 83; ++note)
        {
            if (!isBlackKey(note))
            {
                ++whiteIndex;
            }
            else
            {
                float x = whiteIndex * wkWidth - wkWidth * 0.32f;
                float bw = wkWidth * 0.64f;
                float bh = b.getHeight() * 0.62f;
                bool active = proc.isNoteActive(note);
                g.setColour(active ? juce::Colour(0xffd39eff) : juce::Colour(0xff140a24));
                g.fillRoundedRectangle(x, 0.0f, bw, bh, 2.0f);
                g.setColour(juce::Colour(0xff6b449e));
                g.drawRoundedRectangle(x, 0.0f, bw, bh, 2.0f, 1.0f);
            }
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        int note = hitTestNote(e.position);
        if (note >= 0)
        {
            pressedNote = note;
            proc.triggerNoteFromUi(note, 0.85f);
            repaint();
        }
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (pressedNote >= 0)
        {
            proc.releaseNoteFromUi(pressedNote);
            pressedNote = -1;
            repaint();
        }
    }

private:
    static bool isBlackKey(int midiNote)
    {
        int pc = midiNote % 12;
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    int hitTestNote(juce::Point<float> pt) const
    {
        auto b = getLocalBounds().toFloat();
        const int numWhiteKeys = 21;
        const float wkWidth = b.getWidth() / numWhiteKeys;
        float bh = b.getHeight() * 0.62f;

        if (pt.y <= bh)
        {
            int wIdx = 0;
            for (int note = 48; note <= 83; ++note)
            {
                if (!isBlackKey(note)) ++wIdx;
                else
                {
                    float x = wIdx * wkWidth - wkWidth * 0.32f;
                    float bw = wkWidth * 0.64f;
                    if (pt.x >= x && pt.x <= x + bw)
                        return note;
                }
            }
        }

        int targetWhite = juce::jlimit(0, numWhiteKeys - 1, (int)(pt.x / wkWidth));
        int wIdx = 0;
        for (int note = 48; note <= 83; ++note)
        {
            if (!isBlackKey(note))
            {
                if (wIdx == targetWhite)
                    return note;
                ++wIdx;
            }
        }
        return 60;
    }

    AfroGuitarAudioProcessor& proc;
    int pressedNote = -1;
};

class AfroGuitarAudioProcessorEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AfroGuitarAudioProcessorEditor(AfroGuitarAudioProcessor& p)
        : AudioProcessorEditor(&p),
          proc(p),
          brightnessKnob(p.apvts, "brightness", "BRIGHTNESS"),
          sustainKnob(p.apvts, "sustain", "SUSTAIN"),
          palmMuteKnob(p.apvts, "palmMute", "PALM MUTE"),
          volumeKnob(p.apvts, "volume", "VOLUME"),
          keyboard(p)
    {
        setSize(760, 480);

        if (auto xml = juce::XmlDocument::parse(kGuitarSvg))
            guitarDrawable = juce::Drawable::createFromSVG(*xml);

        prevPresetBtn.setButtonText("<");
        prevPresetBtn.onClick = [this] { proc.prevPreset(); updatePresetLabel(); repaint(); };
        addAndMakeVisible(prevPresetBtn);

        nextPresetBtn.setButtonText(">");
        nextPresetBtn.onClick = [this] { proc.nextPreset(); updatePresetLabel(); repaint(); };
        addAndMakeVisible(nextPresetBtn);

        presetLabel.setJustificationType(juce::Justification::centred);
        presetLabel.setColour(juce::Label::textColourId, juce::Colour(0xffeae0ff));
        presetLabel.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        addAndMakeVisible(presetLabel);

        reloadBtn.setButtonText("Reload");
        reloadBtn.onClick = [this] {
            proc.reloadSamples();
            updateStatusLabel();
        };
        addAndMakeVisible(reloadBtn);

        statusLabel.setJustificationType(juce::Justification::centredRight);
        statusLabel.setColour(juce::Label::textColourId, juce::Colour(0xffbfa6f0));
        statusLabel.setFont(juce::FontOptions(11.0f));
        addAndMakeVisible(statusLabel);

        addAndMakeVisible(brightnessKnob);
        addAndMakeVisible(sustainKnob);
        addAndMakeVisible(palmMuteKnob);
        addAndMakeVisible(volumeKnob);
        addAndMakeVisible(outMeter);
        addAndMakeVisible(keyboard);

        updatePresetLabel();
        updateStatusLabel();
        startTimerHz(24);
    }

    void paint(juce::Graphics& g) override
    {
        auto b = getLocalBounds().toFloat();

        juce::ColourGradient bg(juce::Colour(0xff230d45), b.getCentreX(), 0.0f,
                               juce::Colour(0xff090414), b.getCentreX(), b.getHeight(), false);
        g.setGradientFill(bg);
        g.fillAll();

        juce::ColourGradient glow(juce::Colour(0x558a3ffc), b.getCentreX(), 185.0f,
                                 juce::Colours::transparentBlack, b.getCentreX(), 185.0f, true);
        glow.addColour(0.5f, juce::Colour(0x224f1fa8));
        g.setGradientFill(glow);
        g.fillRect(0.0f, 65.0f, b.getWidth(), 230.0f);

        g.setColour(juce::Colour(0xfff5efff));
        g.setFont(juce::FontOptions(28.0f, juce::Font::bold));
        g.drawText("M E L O B O Y Z", 0, 12, getWidth(), 34, juce::Justification::centred);

        g.setColour(juce::Colour(0xffbfa6f0));
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.drawText("A F R O   G U I T A R", 0, 42, getWidth(), 18, juce::Justification::centred);

        g.setColour(juce::Colour(0xff170a2e));
        g.fillRoundedRectangle(24.0f, 20.0f, 178.0f, 30.0f, 6.0f);
        g.setColour(juce::Colour(0xff5b3a8a));
        g.drawRoundedRectangle(24.0f, 20.0f, 178.0f, 30.0f, 6.0f, 1.0f);

        g.setColour(juce::Colour(0xff170a2e));
        g.fillRoundedRectangle((float)getWidth() - 134.0f, 20.0f, 110.0f, 26.0f, 6.0f);
        g.setColour(juce::Colour(0xff9c78d4));
        g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
        g.drawText("VST3 64-BIT", getWidth() - 134, 20, 110, 26, juce::Justification::centred);

        if (guitarDrawable != nullptr)
            guitarDrawable->drawWithin(g, juce::Rectangle<float>(36.0f, 66.0f, (float)getWidth() - 72.0f, 212.0f),
                                       juce::RectanglePlacement::centred, 1.0f);

        auto panel = juce::Rectangle<float>(24.0f, 286.0f, (float)getWidth() - 48.0f, 122.0f);
        g.setColour(juce::Colour(0xaa15082b));
        g.fillRoundedRectangle(panel, 12.0f);
        g.setColour(juce::Colour(0x669d73e8));
        g.drawRoundedRectangle(panel, 12.0f, 1.2f);
    }

    void resized() override
    {
        prevPresetBtn.setBounds(28, 23, 24, 24);
        presetLabel.setBounds(54, 23, 118, 24);
        nextPresetBtn.setBounds(174, 23, 24, 24);

        reloadBtn.setBounds(24, 54, 72, 22);
        statusLabel.setBounds(104, 54, getWidth() - 128, 22);

        const int panelX = 24;
        const int panelY = 286;
        const int panelW = getWidth() - 48;
        const int panelH = 122;

        const int meterW = 68;
        const int knobsW = panelW - meterW - 16;
        const int knobW = knobsW / 4;

        juce::Component* knobs[4] = { &brightnessKnob, &sustainKnob, &palmMuteKnob, &volumeKnob };
        for (int i = 0; i < 4; ++i)
            knobs[i]->setBounds(panelX + 8 + i * knobW, panelY + 8, knobW, panelH - 16);

        outMeter.setBounds(panelX + panelW - meterW - 6, panelY + 10, meterW, panelH - 20);
        keyboard.setBounds(24, 416, getWidth() - 48, 52);
    }

private:
    void timerCallback() override
    {
        outMeter.setLevel(proc.getOutputMeterLevel());
        updateStatusLabel();
        brightnessKnob.repaint();
        sustainKnob.repaint();
        palmMuteKnob.repaint();
        volumeKnob.repaint();
        keyboard.repaint();
    }

    void updatePresetLabel()
    {
        presetLabel.setText(proc.getCurrentPresetName(), juce::dontSendNotification);
    }

    void updateStatusLabel()
    {
        statusLabel.setText(proc.getStatusSummary(), juce::dontSendNotification);
    }

    AfroGuitarAudioProcessor& proc;
    std::unique_ptr<juce::Drawable> guitarDrawable;

    juce::TextButton prevPresetBtn;
    juce::Label presetLabel;
    juce::TextButton nextPresetBtn;
    juce::TextButton reloadBtn;
    juce::Label statusLabel;

    NeonKnob brightnessKnob;
    NeonKnob sustainKnob;
    NeonKnob palmMuteKnob;
    NeonKnob volumeKnob;
    OutMeterBar outMeter;
    MiniKeyboard keyboard;
};

juce::AudioProcessorEditor* AfroGuitarAudioProcessor::createEditor()
{
    return new AfroGuitarAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AfroGuitarAudioProcessor();
}
