#pragma once
#include <vector>
#include <cstdint>
#include <complex>
#include <string>
#include <functional>
#include "MusicData.h"

// FFT 复数类型定义
typedef std::complex<double> Complex;

// 节拍信息
struct BeatInfo {
    std::vector<float> beatTimes;      // 节拍时间点（秒）
    std::vector<float> downbeatTimes;  // 小节强拍时间点
    int beatsPerMeasure = 4;           // 每小节拍数 (分子)
    int beatUnit = 4;                  // 拍号单位 (分母)
    float bpm = 120.0f;                // 检测到的 BPM
    float confidence = 0.0f;           // 置信度
};

// 调号信息
struct KeySignature {
    int fifths = 0;         // -7 到 +7，负数表示降号数量，正数表示升号数量
    bool isMinor = false;   // true=小调，false=大调
    std::wstring name;      // 调名，如 "C Major", "A Minor"
};

enum class DetectionPreset { Stable, Sensitive, PolyphonicStable, PolyphonicSensitive };

struct DetectionTuning {
    float onsetMinPeak = 0.25f;
    float onsetMadK = 3.5f;
    float onsetMinBase = 0.08f;
    float onsetDebounceBeatFraction = 0.125f;
    float onsetDebounceMinSec = 0.05f;
    float onsetDebounceMaxSec = 0.12f;
    float boundaryMinIntervalSec = 0.07f;
    float boundaryMinIntervalBeatFraction = 0.25f;
    float hardSplitMinOnsetStrength = 0.40f;
    float hardSplitEnergyDelta = 0.12f;
    float noteMinRmsFactor = 1.10f;
    float noteLongSec = 0.12f;
    float minNoteDurationSec = 0.08f;
    int pitchHangoverFrames = 5;
    int pitchOnsetConfirmFrames = 3;
    int pitchChangeConfirmFrames = 2;
    int pitchOffConfirmFrames = 3;
    float maxFreqHz = 5000.0f;
    float pitchMinConfidence = 0.60f;
    bool polyphonic = true;
    int polyMaxNotes = 4;
    int polySplitPitch = 60;
    float gridStepBeats = 0.25f;
    float polyFlatnessMax = 0.62f;
    float polyPeakNoiseMul = 7.0f;
    float polyPeakSnrMin = 10.0f;
    float polyPeakNeighborRatio = 1.25f;
    float polyHarmonicRatioMin = 1.00f;
    float polyFundamentalMinH2Ratio = 0.12f;
    float polyPeakRelMaxMin = 0.08f;
    float polySecondMinScoreRatio = 0.55f;
    float polySecondMinVoicedRatio = 0.30f;
    float polySecondMinCountRatio = 0.60f;
    bool polyEnableSecondVoice = false;
    bool polySecondConsonantOnly = true;
    int polySecondMaxInterval = 24;
    bool viterbiEnabled = true;
    int viterbiMaxCandidatesPerFrame = 6;
    float viterbiNotePrior = 0.20f;
    float viterbiPitchChangePenalty = 0.08f;
    float viterbiSilencePenalty = 0.10f;
    bool debugDumpCsv = false;
    std::string debugDumpCsvPath;
};

class NoteDetector {
public:
    // 检测和弦序列
    static std::vector<Chords> DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm = -1, std::function<void(int)> progressCallback = nullptr);
    static std::vector<Chords> DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback, DetectionPreset preset);
    static std::vector<Chords> DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback, const DetectionTuning& tuning);
    static int EstimateBeatsPerMeasure(const std::vector<Chords>& chords);

    // 检测调号（基于 Krumhansl-Schmuckler 算法）
    static KeySignature DetectKey(const std::vector<Chords>& chords);

    // 检测 BPM（节拍速度）
    static int DetectBPM(const std::vector<int16_t>& pcmData, uint32_t sampleRate);

    // 检测音符起始点（Onset Detection）
    static std::vector<float> DetectOnsets(const std::vector<int16_t>& pcmData, uint32_t sampleRate);

    // 节拍追踪 (使用 aubio)
    static BeatInfo DetectBeats(const std::vector<int16_t>& pcmData, uint32_t sampleRate);
    
    // 拍号检测 (3/4, 4/4, 6/8 等)
    static void DetectTimeSignature(BeatInfo& beatInfo, const std::vector<int16_t>& pcmData, uint32_t sampleRate);
    
    // 下拍检测 (小节起始)
    static void DetectDownbeats(BeatInfo& beatInfo, const std::vector<int16_t>& pcmData, uint32_t sampleRate);

    // 获取频谱能量

    // 获取频谱能量
    static std::vector<float> GetSpectralEnergy(const std::vector<int16_t>& pcmData, uint32_t sampleRate);

    static float GetFundamentalFrequencyHz(const int16_t* data, size_t size, uint32_t sampleRate);
    static int FrequencyToMidi(float frequencyHz);

private:
    // FFT 变换（Cooley-Tukey 算法）
    static void FFT(std::vector<Complex>& data);

    // 获取基频
    static float GetFundamentalFrequency(const int16_t* data, size_t size, uint32_t sampleRate, float* outConfidence);

    // 获取频谱峰值
    static std::vector<float> GetSpectralPeaks(const std::vector<Complex>& spectrum,
        uint32_t sampleRate,
        size_t fftSize);

    // 频率转 MIDI 音高
    static int FrequencyToPitch(float frequency);

    // 计算音高类轮廓（PCP）
    static std::vector<float> CalculatePCP(const std::vector<float>& frequencies,
        const std::vector<float>& magnitudes);

    // 检测和弦类型
    static std::string DetectChordType(const std::vector<int>& pitches);

    // 过滤和弦音符
    static std::vector<Note> FilterChordNotes(std::vector<Note> notes);

    // 计算短时能量
    static std::vector<float> CalculateEnergy(const std::vector<int16_t>& pcmData, size_t frameSize);

    // 计算 Onset Detection Function (ODF) 曲线
    static std::vector<float> ComputeODF(const std::vector<int16_t>& pcmData, uint32_t sampleRate, size_t hopSize = 0);

    // 计算谱通量（用于 onset 检测）
    static std::vector<float> CalculateSpectralFlux(const std::vector<Complex>& spectrum1,
        const std::vector<Complex>& spectrum2);

    // 峰值检测
    static std::vector<size_t> DetectPeaks(const std::vector<float>& data,
        float threshold = 0.0f);
};
