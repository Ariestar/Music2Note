#include "NoteDetector.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

static std::vector<int16_t> MakeSineWithTwoAttacks(uint32_t sampleRate, double frequencyHz) {
    const double totalSec = 0.70;
    const size_t totalSamples = static_cast<size_t>(std::llround(totalSec * sampleRate));

    std::vector<int16_t> pcm(totalSamples, 0);

    const double twoPiF = 2.0 * 3.14159265358979323846 * frequencyHz;
    for (size_t i = 0; i < totalSamples; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(sampleRate);

        double amp = 0.0;
        if (t < 0.02) amp = 0.90 * (t / 0.02);
        else if (t < 0.28) amp = 0.90;
        else if (t < 0.33) amp = 0.45;
        else if (t < 0.35) amp = 0.45 + (0.90 - 0.45) * ((t - 0.33) / 0.02);
        else if (t < 0.65) amp = 0.90;
        else if (t < 0.70) amp = 0.90 * (1.0 - (t - 0.65) / 0.05);
        else amp = 0.0;

        double s = amp * std::sin(twoPiF * t);
        int32_t v = static_cast<int32_t>(std::llround(s * 32767.0));
        v = (std::max)(-32768, (std::min)(32767, v));
        pcm[i] = static_cast<int16_t>(v);
    }

    return pcm;
}

static std::vector<int16_t> MakeTwoNotes(uint32_t sampleRate, double f1, double f2) {
    const double totalSec = 0.70;
    const size_t totalSamples = static_cast<size_t>(std::llround(totalSec * sampleRate));

    std::vector<int16_t> pcm(totalSamples, 0);
    for (size_t i = 0; i < totalSamples; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(sampleRate);

        double amp = 0.0;
        if (t < 0.02) amp = 0.85 * (t / 0.02);
        else if (t < 0.30) amp = 0.85;
        else if (t < 0.32) amp = 0.25;
        else if (t < 0.34) amp = 0.25 + (0.85 - 0.25) * ((t - 0.32) / 0.02);
        else if (t < 0.65) amp = 0.85;
        else if (t < 0.70) amp = 0.85 * (1.0 - (t - 0.65) / 0.05);
        else amp = 0.0;

        double f = (t < 0.32) ? f1 : f2;
        double s = amp * std::sin(2.0 * 3.14159265358979323846 * f * t);
        int32_t v = static_cast<int32_t>(std::llround(s * 32767.0));
        v = (std::max)(-32768, (std::min)(32767, v));
        pcm[i] = static_cast<int16_t>(v);
    }

    return pcm;
}

static uint32_t NextRand(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return state;
}

static std::vector<int16_t> MakeWhiteNoise(uint32_t sampleRate, double totalSec, double amplitude) {
    const size_t totalSamples = static_cast<size_t>(std::llround(totalSec * sampleRate));
    std::vector<int16_t> pcm(totalSamples, 0);

    uint32_t rng = 0x12345678u;
    for (size_t i = 0; i < totalSamples; ++i) {
        uint32_t r = NextRand(rng);
        double x = (static_cast<int32_t>(r >> 1) / static_cast<double>(0x3FFFFFFF));
        double s = amplitude * x;
        int32_t v = static_cast<int32_t>(std::llround(s * 32767.0));
        v = (std::max)(-32768, (std::min)(32767, v));
        pcm[i] = static_cast<int16_t>(v);
    }
    return pcm;
}

static std::vector<int16_t> MakeNoisySine(uint32_t sampleRate, double totalSec, double frequencyHz, double sineAmp, double noiseAmp) {
    const size_t totalSamples = static_cast<size_t>(std::llround(totalSec * sampleRate));
    std::vector<int16_t> pcm(totalSamples, 0);
    uint32_t rng = 0x87654321u;
    const double twoPiF = 2.0 * 3.14159265358979323846 * frequencyHz;

    for (size_t i = 0; i < totalSamples; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(sampleRate);
        uint32_t r = NextRand(rng);
        double x = (static_cast<int32_t>(r >> 1) / static_cast<double>(0x3FFFFFFF));
        double s = sineAmp * std::sin(twoPiF * t) + noiseAmp * x;
        int32_t v = static_cast<int32_t>(std::llround(s * 32767.0));
        v = (std::max)(-32768, (std::min)(32767, v));
        pcm[i] = static_cast<int16_t>(v);
    }
    return pcm;
}

static std::vector<int16_t> MakeTwoToneSimul(uint32_t sampleRate, double totalSec, double f1, double f2, double amp) {
    const size_t totalSamples = static_cast<size_t>(std::llround(totalSec * sampleRate));
    std::vector<int16_t> pcm(totalSamples, 0);
    const double w1 = 2.0 * 3.14159265358979323846 * f1;
    const double w2 = 2.0 * 3.14159265358979323846 * f2;
    for (size_t i = 0; i < totalSamples; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(sampleRate);
        double s = amp * (0.5 * std::sin(w1 * t) + 0.5 * std::sin(w2 * t));
        int32_t v = static_cast<int32_t>(std::llround(s * 32767.0));
        v = (std::max)(-32768, (std::min)(32767, v));
        pcm[i] = static_cast<int16_t>(v);
    }
    return pcm;
}

static std::vector<int16_t> MakeFastAlternatingNotes(uint32_t sampleRate, double totalSec, double fA, double fB, double noteSec) {
    const size_t totalSamples = static_cast<size_t>(std::llround(totalSec * sampleRate));
    std::vector<int16_t> pcm(totalSamples, 0);
    const double wA = 2.0 * 3.14159265358979323846 * fA;
    const double wB = 2.0 * 3.14159265358979323846 * fB;

    for (size_t i = 0; i < totalSamples; ++i) {
        double t = static_cast<double>(i) / static_cast<double>(sampleRate);
        int idx = static_cast<int>(std::floor(t / noteSec));
        double local = t - idx * noteSec;
        double env = 1.0;
        double attack = 0.008;
        double release = 0.012;
        if (local < attack) env = local / attack;
        else if (local > noteSec - release) env = (noteSec - local) / release;
        if (env < 0.0) env = 0.0;
        if (env > 1.0) env = 1.0;

        double w = (idx % 2 == 0) ? wA : wB;
        double s = 0.85 * env * std::sin(w * t);
        int32_t v = static_cast<int32_t>(std::llround(s * 32767.0));
        v = (std::max)(-32768, (std::min)(32767, v));
        pcm[i] = static_cast<int16_t>(v);
    }
    return pcm;
}

static int GetPitchOrZero(const Chords& c) {
    if (c.notes.empty()) return 0;
    return c.notes.front().pitch;
}

static bool ChordHasPitch(const Chords& c, int pitch) {
    for (const auto& n : c.notes) {
        if (n.pitch == pitch) return true;
    }
    return false;
}

int main() {
    const uint32_t sampleRate = 44100;

    {
        auto pcm = MakeSineWithTwoAttacks(sampleRate, 440.0);
        float f0 = NoteDetector::EstimateFundamentalFrequencyHz(pcm.data(), 4096, sampleRate);
        int p0 = NoteDetector::FrequencyToMidi(f0);
        if (!(f0 > 430.0f && f0 < 450.0f && p0 == 69)) {
            std::cerr << "FAIL: fundamental frequency test failed. f0=" << f0 << " pitch=" << p0 << "\n";
            return 1;
        }
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 120, nullptr, DetectionPreset::Sensitive);

        int nonZeroCount = 0;
        int wrongPitchCount = 0;
        for (const auto& c : chords) {
            int p = GetPitchOrZero(c);
            if (p == 0) continue;
            nonZeroCount++;
            if (p != 69) wrongPitchCount++;
        }

        if (wrongPitchCount > 0 || nonZeroCount < 1 || nonZeroCount > 4) {
            std::cerr << "FAIL: unexpected fragmentation or wrong pitch on two-attacks A4 test.\n";
            std::cerr << "Detected pitches:";
            for (const auto& c : chords) {
                std::cerr << " " << GetPitchOrZero(c);
            }
            std::cerr << "\n";
            return 1;
        }
    }

    {
        auto pcm = MakeTwoNotes(sampleRate, 261.625565, 1046.502261);
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 120);

        bool sawHighC = false;
        bool sawWrongAdjusted = false;
        for (const auto& c : chords) {
            int p = GetPitchOrZero(c);
            if (p >= 83 && p <= 85) sawHighC = true;
            if (p == 72) sawWrongAdjusted = true;
        }

        if (!sawHighC) {
            std::cerr << "FAIL: expected to detect high C6 (~84).\n";
            std::cerr << "Detected pitches:";
            for (const auto& c : chords) {
                std::cerr << " " << GetPitchOrZero(c);
            }
            std::cerr << "\n";
            return 1;
        }

        if (sawWrongAdjusted) {
            std::cerr << "FAIL: detected suspicious octave-adjusted pitch 72 for C6 test.\n";
            std::cerr << "Detected pitches:";
            for (const auto& c : chords) {
                std::cerr << " " << GetPitchOrZero(c);
            }
            std::cerr << "\n";
            return 1;
        }
    }

    {
        auto pcm = MakeTwoNotes(sampleRate, 261.625565, 7040.0);
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 120);

        bool sawHighA8 = false;
        for (const auto& c : chords) {
            int p = GetPitchOrZero(c);
            if (p >= 116 && p <= 118) sawHighA8 = true;
        }

        if (!sawHighA8) {
            std::cerr << "FAIL: expected to detect very high A8 (~117).\n";
            std::cerr << "Detected pitches:";
            for (const auto& c : chords) std::cerr << " " << GetPitchOrZero(c);
            std::cerr << "\n";
            return 1;
        }
    }

    {
        auto pcm = MakeWhiteNoise(sampleRate, 1.0, 0.18);
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 120);
        int noteCount = 0;
        for (const auto& c : chords) {
            if (!c.notes.empty()) noteCount++;
        }
        if (noteCount > 2) {
            std::cerr << "FAIL: expected very few notes on pure noise, got " << noteCount << "\n";
            std::cerr << "Detected pitches:";
            for (const auto& c : chords) std::cerr << " " << GetPitchOrZero(c);
            std::cerr << "\n";
            return 1;
        }
    }

    {
        auto pcm = MakeNoisySine(sampleRate, 1.0, 440.0, 0.55, 0.12);
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 120);

        int nonZeroCount = 0;
        int wrongPitchCount = 0;
        for (const auto& c : chords) {
            int p = GetPitchOrZero(c);
            if (p == 0) continue;
            nonZeroCount++;
            if (p != 69) wrongPitchCount++;
        }

        if (wrongPitchCount > 0) {
            std::cerr << "FAIL: expected only A4(69) pitches on noisy sine.\n";
            std::cerr << "Detected pitches:";
            for (const auto& c : chords) std::cerr << " " << GetPitchOrZero(c);
            std::cerr << "\n";
            return 1;
        }

        if (nonZeroCount > 6) {
            std::cerr << "FAIL: expected limited fragmentation on noisy sine, got " << nonZeroCount << " note events.\n";
            std::cerr << "Detected pitches:";
            for (const auto& c : chords) std::cerr << " " << GetPitchOrZero(c);
            std::cerr << "\n";
            return 1;
        }
    }

    {
        auto pcm = MakeTwoToneSimul(sampleRate, 0.9, 220.0, 440.0, 0.90);
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 120, nullptr, DetectionPreset::PolyphonicStable);

        bool sawBoth = false;
        for (const auto& c : chords) {
            if (ChordHasPitch(c, 57) && ChordHasPitch(c, 69)) {
                sawBoth = true;
                break;
            }
        }

        if (!sawBoth) {
            std::cerr << "FAIL: expected polyphonic chord containing A3(57) and A4(69).\n";
            std::cerr << "Detected chords:";
            for (const auto& c : chords) {
                std::cerr << " [";
                for (const auto& n : c.notes) std::cerr << n.pitch << " ";
                std::cerr << "]";
            }
            std::cerr << "\n";
            return 1;
        }
    }

    {
        auto pcm = MakeTwoToneSimul(sampleRate, 0.9, 220.0, 277.182631, 0.90);
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 120, nullptr, DetectionPreset::PolyphonicStable);
        bool saw = false;
        for (const auto& c : chords) {
            if (ChordHasPitch(c, 57) && ChordHasPitch(c, 61)) {
                saw = true;
                break;
            }
        }
        if (!saw) {
            std::cerr << "FAIL: expected polyphonic chord containing A3(57) and C#4(61).\n";
            return 1;
        }
    }

    {
        auto pcm = MakeFastAlternatingNotes(sampleRate, 0.9, 440.0, 493.883, 0.115);
        auto chords = NoteDetector::DetectChords(pcm, sampleRate, 130, nullptr, DetectionPreset::PolyphonicStable);
        int nonZero = 0;
        int wrong = 0;
        for (const auto& c : chords) {
            if (c.notes.empty()) continue;
            nonZero++;
            for (const auto& n : c.notes) {
                if (n.pitch != 69 && n.pitch != 71) wrong++;
            }
        }
        if (wrong > 1 || nonZero < 5) {
            std::cerr << "FAIL: expected fast alternating A4/B4 to be segmented, nonZero=" << nonZero << " wrong=" << wrong << "\n";
            std::cerr << "Detected:";
            for (const auto& c : chords) std::cerr << " " << GetPitchOrZero(c);
            std::cerr << "\n";
            return 1;
        }
    }

    {
        std::vector<Chords> chords;
        for (int i = 0; i < 12; ++i) {
            Chords c;
            c.duration = 1.0f;
            chords.push_back(c);
        }
        int m = NoteDetector::EstimateBeatsPerMeasure(chords);
        if (m != 3 && m != 4) {
            std::cerr << "FAIL: time signature estimator returned unexpected " << m << "\n";
            return 1;
        }
    }

    std::cout << "OK\n";
    return 0;
}
