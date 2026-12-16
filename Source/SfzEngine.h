#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>
#include <random>
#include <cmath>

struct SfzRegion
{
    int loKey = 0;
    int hiKey = 127;
    int pitchKeyCenter = -1;
    int loVel = 1;
    int hiVel = 127;
    float loRand = 0.0f;
    float hiRand = 1.0f;
    float releaseSec = 1.0f;
    juce::String relativeSamplePath;
    juce::AudioBuffer<float> buffer;
    double sampleRate = 44100.0;
    bool loaded = false;
};

class SfzInstrument
{
public:
    SfzInstrument(juce::String instrumentName, juce::File sfzFilePath)
        : name(std::move(instrumentName)), sfzFile(std::move(sfzFilePath)) {}

    void load(juce::AudioFormatManager& formatManager)
    {
        regions.clear();
        loadedCount = 0;

        if (!sfzFile.existsAsFile())
            return;

        juce::File baseDir = sfzFile.getParentDirectory();
        juce::StringArray lines;
        sfzFile.readLines(lines);

        float globalRelease = 1.0f;
        int groupLoKey = 0, groupHiKey = 127, groupPitchCenter = -1;
        int groupLoVel = 1, groupHiVel = 127;
        float groupRelease = 1.0f;
        bool inGroup = false;

        for (auto rawLine : lines)
        {
            juce::String line = rawLine.trim();
            int commentIdx = line.indexOf("//");
            if (commentIdx >= 0)
                line = line.substring(0, commentIdx).trim();

            if (line.isEmpty())
                continue;

            if (line.startsWith("<global>"))
            {
                inGroup = false;
                parseOpcodes(line.fromFirstOccurrenceOf("<global>", false, false),
                             globalRelease, groupLoKey, groupHiKey, groupPitchCenter,
                             groupLoVel, groupHiVel, groupRelease, true);
                continue;
            }

            if (line.startsWith("<group>"))
            {
                inGroup = true;
                groupLoKey = 0;
                groupHiKey = 127;
                groupPitchCenter = -1;
                groupLoVel = 1;
                groupHiVel = 127;
                groupRelease = globalRelease;
                parseOpcodes(line.fromFirstOccurrenceOf("<group>", false, false),
                             globalRelease, groupLoKey, groupHiKey, groupPitchCenter,
                             groupLoVel, groupHiVel, groupRelease, false);
                continue;
            }

            if (line.startsWith("<region>"))
            {
                SfzRegion reg;
                reg.loKey = inGroup ? groupLoKey : 0;
                reg.hiKey = inGroup ? groupHiKey : 127;
                reg.pitchKeyCenter = inGroup ? groupPitchCenter : -1;
                reg.loVel = inGroup ? groupLoVel : 1;
                reg.hiVel = inGroup ? groupHiVel : 127;
                reg.releaseSec = inGroup ? groupRelease : globalRelease;

                juce::String rest = line.fromFirstOccurrenceOf("<region>", false, false).trim();
                extractSampleAndOpcodes(rest, reg);

                if (reg.relativeSamplePath.isNotEmpty())
                {
                    juce::String normalizedRel = reg.relativeSamplePath.replace("\\", "/");
                    juce::File audioFile = baseDir.getChildFile(normalizedRel);

                    if (audioFile.existsAsFile())
                    {
                        std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(audioFile));
                        if (reader != nullptr && reader->lengthInSamples > 0)
                        {
                            const int numSamples = (int)juce::jmin<juce::int64>(reader->lengthInSamples, 10 * 48000);
                            reg.buffer.setSize((int)juce::jmax<unsigned int>(1, reader->numChannels), numSamples);
                            reader->read(&reg.buffer, 0, numSamples, 0, true, true);
                            reg.sampleRate = reader->sampleRate;
                            reg.loaded = true;
                            ++loadedCount;
                        }
                    }
                    regions.push_back(std::move(reg));
                }
            }
        }
    }

    const SfzRegion* findRegion(int midiNote, int velocity, float randVal) const
    {
        const SfzRegion* fallbackMatch = nullptr;

        for (const auto& r : regions)
        {
            if (midiNote >= r.loKey && midiNote <= r.hiKey)
            {
                if (fallbackMatch == nullptr)
                    fallbackMatch = &r;

                bool velOk = (velocity >= r.loVel && velocity <= r.hiVel);
                bool randOk = (randVal >= r.loRand && randVal <= r.hiRand);

                if (velOk && randOk && r.loaded)
                    return &r;
            }
        }

        if (fallbackMatch != nullptr && fallbackMatch->loaded)
            return fallbackMatch;

        for (const auto& r : regions)
            if (r.loaded)
                return &r;

        return nullptr;
    }

    bool hasLoadedSamples() const { return loadedCount > 0; }

    juce::String name;
    juce::File sfzFile;
    std::vector<SfzRegion> regions;
    int loadedCount = 0;

private:
    static int noteNameToMidi(juce::String token)
    {
        token = token.trim().toLowerCase();
        if (token.containsOnly("0123456789"))
            return token.getIntValue();

        int idx = 0;
        int semitone = 0;
        juce::juce_wchar c = token[0];
        if (c == 'c') semitone = 0;
        else if (c == 'd') semitone = 2;
        else if (c == 'e') semitone = 4;
        else if (c == 'f') semitone = 5;
        else if (c == 'g') semitone = 7;
        else if (c == 'a') semitone = 9;
        else if (c == 'b') semitone = 11;
        else return -1;

        idx = 1;
        if (idx < token.length() && (token[idx] == '#' || token[idx] == 's'))
        {
            semitone += 1;
            ++idx;
        }
        else if (idx < token.length() && token[idx] == 'b')
        {
            semitone -= 1;
            ++idx;
        }

        int octave = token.substring(idx).getIntValue();
        return (octave + 1) * 12 + semitone;
    }

    static void parseOpcodes(const juce::String& text, float& globalRelease,
                             int& loKey, int& hiKey, int& pitchCenter,
                             int& loVel, int& hiVel, float& releaseSec, bool isGlobal)
    {
        juce::StringArray tokens;
        tokens.addTokens(text, true);
        for (auto t : tokens)
        {
            if (!t.contains("=")) continue;
            auto k = t.upToFirstOccurrenceOf("=", false, false).trim().toLowerCase();
            auto v = t.fromFirstOccurrenceOf("=", false, false).trim();

            if (k == "ampeg_release")
            {
                if (isGlobal) globalRelease = v.getFloatValue();
                else releaseSec = v.getFloatValue();
            }
            else if (k == "lokey") loKey = noteNameToMidi(v);
            else if (k == "hikey") hiKey = noteNameToMidi(v);
            else if (k == "key")
            {
                int m = noteNameToMidi(v);
                loKey = hiKey = m;
                if (pitchCenter < 0) pitchCenter = m;
            }
            else if (k == "pitch_keycenter") pitchCenter = noteNameToMidi(v);
            else if (k == "lovel") loVel = v.getIntValue();
            else if (k == "hivel") hiVel = v.getIntValue();
        }
    }

    static void extractSampleAndOpcodes(const juce::String& text, SfzRegion& reg)
    {
        int sampleIdx = text.indexOfIgnoreCase("sample=");
        if (sampleIdx >= 0)
        {
            juce::String afterSample = text.substring(sampleIdx + 7).trimStart();
            int endIdx = -1;

            int wavIdx = afterSample.indexOfIgnoreCase(".wav");
            int flacIdx = afterSample.indexOfIgnoreCase(".flac");

            if (wavIdx >= 0 && (flacIdx < 0 || wavIdx < flacIdx))
                endIdx = wavIdx + 4;
            else if (flacIdx >= 0)
                endIdx = flacIdx + 5;

            if (endIdx > 0)
            {
                reg.relativeSamplePath = afterSample.substring(0, endIdx).trim();
                juce::String beforeSample = text.substring(0, sampleIdx);
                juce::String afterPath = afterSample.substring(endIdx);
                float dummy = reg.releaseSec;
                parseOpcodes(beforeSample + " " + afterPath, dummy,
                             reg.loKey, reg.hiKey, reg.pitchKeyCenter,
                             reg.loVel, reg.hiVel, reg.releaseSec, false);
                return;
            }
        }

        float dummy = reg.releaseSec;
        parseOpcodes(text, dummy, reg.loKey, reg.hiKey, reg.pitchKeyCenter,
                     reg.loVel, reg.hiVel, reg.releaseSec, false);
    }
};
