#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <vector>
#include <cmath>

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
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{"sustain", 1}, "Sustain", 0.990f, 0.9995f, 0.997f));
        return l;
    }

    void prepareToPlay(double sr, int) override { sampleRate = sr; }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals nd;
        buffer.clear();
        float bright = *params.getRawParameterValue("bright");
        float sus = *params.getRawParameterValue("sustain");
        int n = buffer.getNumSamples();
        auto* l = buffer.getWritePointer(0);
        auto* r = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : nullptr;
        auto it = midi.begin();

        for (int i = 0; i < n; ++i)
        {
            while (it != midi.end() && (*it).samplePosition <= i)
            {
                handle((*it).getMessage());
                ++it;
            }
            float s = 0.0f;
            for (auto& v : voices)
                if (v.active) s += v.next(bright, sus);
            s *= 0.25f;
            l[i] = s;
            if (r) r[i] = s;
        }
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
    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor(*this); }

    void getStateInformation(juce::MemoryBlock& d) override
    {
        if (auto xml = params.copyState().createXml()) copyXmlToBinary(*xml, d);
    }
    void setStateInformation(const void* d, int sz) override
    {
        if (auto xml = getXmlFromBinary(d, sz)) params.replaceState(juce::ValueTree::fromXml(*xml));
    }

private:
    juce::AudioProcessorValueTreeState params;
    std::array<PluckVoice, 8> voices;
    double sampleRate = 44100.0;
    int nextVoice = 0;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AfroGuitarProcessor(); }
