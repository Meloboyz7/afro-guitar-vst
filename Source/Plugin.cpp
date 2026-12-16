#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include "SfzEngine.h"
#include "GuitarSvg.h"
#include <array>
#include <random>
#include <cmath>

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
          electricInst("Electric Clean", juce::File("C:\\ProgramData\\MELOBOYZ\\EGuitarFSBS\\EGuitarFSBS-clean bridge 20260807.sfz")),
          nylonInst("Nylon Classical", juce::File("C:\\ProgramData\\MELOBOYZ\\MDM_Classical\\MDM Classical Guitar v1.01.sfz"))
    {
        formatManager.registerBasicFormats();
        reloadSamples();
    }

    void reloadSamples()
    {
        electricInst.load(formatManager);
        nylonInst.load(formatManager);
    }

    bool isElectricSelected() const
    {
        return apvts.getRawParameterValue("instrument")->load() < 0.5f;
    }

    bool isPalmMuteActive() const
    {
        return apvts.getRawParameterValue("palmMute")->load() > 0.5f;
    }

    bool isSustainActive() const
    {
        return pedalDown || (apvts.getRawParameterValue("sustain")->load() > 0.5f);
    }

    juce::String getStatusSummary() const
    {
        const auto& activeInst = isElectricSelected() ? electricInst : nylonInst;
        if (activeInst.hasLoadedSamples())
            return activeInst.name + " : " + juce::String(activeInst.loadedCount) + " sons charges";
        return activeInst.name + " : mode synthe (place les packs dans C:\\ProgramData\\MELOBOYZ)";
    }

    void prepareToPlay(double sampleRate, int) override
    {
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
        for (auto& v : voices)
            v.active = false;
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
        const bool palmMute = isPalmMuteActive();

        const double cutoffHz = palmMute ? 520.0 : (isElectricSelected() ? 7500.0 : 5200.0);
        const float lpAlpha = (float)(1.0 - std::exp(-2.0 * juce::MathConstants<double>::pi * cutoffHz / currentSampleRate));

        for (auto& v : voices)
        {
            if (!v.active)
                continue;

            const float baseReleaseSec = palmMute ? 0.14f : juce::jmax(0.08f, v.region != nullptr ? v.region->releaseSec : 1.0f);
            v.releaseRate = 1.0f / (baseReleaseSec * (float)currentSampleRate);

            for (int i = 0; i < numSamples; ++i)
            {
                if (!v.heldByKey && !v.sustained)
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
                float outSample = palmMute ? v.lpState : shaped;

                for (int ch = 0; ch < numChannels; ++ch)
                    buffer.addSample(ch, i, outSample * 0.35f);
            }
        }
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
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
    void getStateInformation(juce::MemoryBlock& destData) override
    {
        auto state = apvts.copyState();
        std::unique_ptr<juce::XmlElement> xml(state.createXml());
        copyXmlToBinary(*xml, destData);
    }
    void setStateInformation(const void* data, int sizeInBytes) override
    {
        std::unique_ptr<juce::XmlElement> xmlState(getXmlFromBinary(data, sizeInBytes));
        if (xmlState != nullptr && xmlState->hasTagName(apvts.state.getType()))
            apvts.replaceState(juce::ValueTree::fromXml(*xmlState));
    }

    juce::AudioProcessorValueTreeState apvts;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
    {
        std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
        params.push_back(std::make_unique<juce::AudioParameterChoice>(
            "instrument", "Instrument", juce::StringArray{ "Electric Clean", "Nylon" }, 0));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            "palmMute", "Palm Mute", false));
        params.push_back(std::make_unique<juce::AudioParameterBool>(
            "sustain", "Sustain", false));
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
    juce::AudioFormatManager formatManager;
    SfzInstrument electricInst;
    SfzInstrument nylonInst;
    std::array<Voice, 16> voices;
    std::mt19937 rng{ std::random_device{}() };
};

class AfroGuitarAudioProcessorEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit AfroGuitarAudioProcessorEditor(AfroGuitarAudioProcessor& p)
        : AudioProcessorEditor(&p), proc(p)
    {
        setSize(580, 340);

        guitarDrawable = juce::Drawable::createFromSVG(*juce::XmlDocument::parse(kGuitarSvg));

        instBox.addItem("Electrique Clean", 1);
        instBox.addItem("Nylon Classique", 2);
        addAndMakeVisible(instBox);
        instAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            proc.apvts, "instrument", instBox);

        palmMuteButton.setButtonText("Palm Mute");
        addAndMakeVisible(palmMuteButton);
        palmMuteAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            proc.apvts, "palmMute", palmMuteButton);

        sustainButton.setButtonText("Sustain");
        addAndMakeVisible(sustainButton);
        sustainAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
            proc.apvts, "sustain", sustainButton);

        reloadButton.setButtonText("Recharger");
        reloadButton.onClick = [this] {
            proc.reloadSamples();
            updateStatusText();
        };
        addAndMakeVisible(reloadButton);

        addAndMakeVisible(statusLabel);
        statusLabel.setJustificationType(juce::Justification::centredLeft);
        updateStatusText();
        startTimerHz(4);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff0b0614));

        if (guitarDrawable != nullptr)
            guitarDrawable->drawWithin(g, juce::Rectangle<float>(20.0f, 52.0f, (float)getWidth() - 40.0f, 165.0f),
                                       juce::RectanglePlacement::centred, 0.95f);

        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(20.0f, juce::Font::bold));
        g.drawText("AFRO GUITAR  •  MELOBOYZ", 24, 14, getWidth() - 48, 28, juce::Justification::centredLeft);
    }

    void resized() override
    {
        instBox.setBounds(24, 232, 200, 34);
        palmMuteButton.setBounds(238, 232, 105, 34);
        sustainButton.setBounds(352, 232, 95, 34);
        reloadButton.setBounds(456, 232, 100, 34);
        statusLabel.setBounds(24, 278, getWidth() - 48, 42);
    }

private:
    void timerCallback() override { updateStatusText(); }

    void updateStatusText()
    {
        statusLabel.setText(proc.getStatusSummary(), juce::dontSendNotification);
    }

    AfroGuitarAudioProcessor& proc;
    std::unique_ptr<juce::Drawable> guitarDrawable;
    juce::ComboBox instBox;
    juce::ToggleButton palmMuteButton;
    juce::ToggleButton sustainButton;
    juce::TextButton reloadButton;
    juce::Label statusLabel;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> instAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> palmMuteAttachment;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> sustainAttachment;
};

juce::AudioProcessorEditor* AfroGuitarAudioProcessor::createEditor()
{
    return new AfroGuitarAudioProcessorEditor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AfroGuitarAudioProcessor();
}
