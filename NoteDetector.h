#pragma once
#include <vector>
#include <cstdint>
#include <complex>
#include "MainWindow.h"

// FFT 复数类型定义
typedef std::complex<double> Complex;

class NoteDetector {
public:
    // 检测和弦序列
    static std::vector<Chords> DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate);

    // 检测 BPM（节拍速度）
    static int DetectBPM(const std::vector<int16_t>& pcmData, uint32_t sampleRate);

    // 检测音符起始点（Onset Detection）
    static std::vector<float> DetectOnsets(const std::vector<int16_t>& pcmData, uint32_t sampleRate);

    // 获取频谱能量
    static std::vector<float> GetSpectralEnergy(const std::vector<int16_t>& pcmData, uint32_t sampleRate);

private:
    // FFT 变换（Cooley-Tukey 算法）
    static void FFT(std::vector<Complex>& data);

    // 获取基频
    static float GetFundamentalFrequency(const int16_t* data, size_t size, uint32_t sampleRate);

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

    // 计算谱通量（用于 onset 检测）
    static std::vector<float> CalculateSpectralFlux(const std::vector<Complex>& spectrum1,
        const std::vector<Complex>& spectrum2);

    // 峰值检测
    static std::vector<size_t> DetectPeaks(const std::vector<float>& data,
        float threshold = 0.0f);
};
