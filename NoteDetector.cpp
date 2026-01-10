#include "NoteDetector.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <numeric>
#include <map>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <unordered_set>
#include <unordered_map>
#include <memory>
#include <Windows.h>

// 引入 Aquila (根据项目配置，可能是静态库或源码)
// 这里假设已经有 FFT 实现或使用 Aquila
#include "AquilaFft.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

extern "C" {
#include "aubio/src/aubio.h"
}

// 常量定义
const size_t FFT_SIZE_ONSET = 2048;     // Onset检测用的FFT
const size_t FFT_SIZE_PITCH = 8192;     // 音高检测 (8192 samples @ 44.1k ~= 186ms)
const size_t HOP_SIZE_PITCH = 1024;     // Restored to 1024 for better temporal resolution
const float MIN_FREQ = 65.0f;           // C2 = 65.4Hz - raised from 20Hz to avoid sub-harmonic detection for melody
const float MAX_FREQ = 8000.0f;          // Keep high for A8 (7040Hz) test

// 将 int16_t PCM 数据转换为 double 数组 (用于 Aquila FFT)
static std::vector<double> ConvertToDouble(const int16_t* data, size_t size) {
    std::vector<double> output(size);
    for (size_t i = 0; i < size; ++i) {
        output[i] = static_cast<double>(data[i]);
    }
    return output;
}

// 执行 FFT
void NoteDetector::FFT(std::vector<Complex>& data) {
    // 假设 AquilaFft 处理 std::vector<std::complex<double>>，这里我们做适配
    // 如果没有现成的 FFT 包装器，需要实现一个
    // 由于 NoteDetector 之前调用了 FFT(fftData)，这里保留该接口但改为调用 Aquila
    // 实际项目中应优化，避免不必要的转换
    
    // 这里的 data 是 std::complex<float>。Aquila 用 complex<double>
    if (data.empty()) return;

    size_t size = data.size();
    static AquilaFft fftService(size); // 可能会导致线程安全问题，注意
    
    // 转换输入
    std::vector<double> input(size);
    for (size_t i = 0; i < size; ++i) {
        input[i] = data[i].real(); // 忽略虚部，通常是实数输入
    }

    auto spectrum = fftService.fft(input.data());

    // 转换输出
    for (size_t i = 0; i < size && i < spectrum.size(); ++i) {
        data[i] = Complex(static_cast<float>(spectrum[i].real()), static_cast<float>(spectrum[i].imag()));
    }
}

// YIN 算法辅助函数
// 1. 计算差分函数 d(tau)
static void YinDifference(const float* input, size_t size, std::vector<float>& buffer) {
    size_t yinSize = buffer.size();
    for (size_t tau = 0; tau < yinSize; ++tau) {
        float sum = 0.0f;
        for (size_t i = 0; i < yinSize; ++i) {
            float delta = input[i] - input[i + tau];
            sum += delta * delta;
        }
        buffer[tau] = sum;
    }
}

// 2. 累积均值归一化 d'(tau)
static void YinCumulativeMeanNormalizedDifference(std::vector<float>& buffer) {
    size_t yinSize = buffer.size();
    float runningSum = 0.0f;
    buffer[0] = 1.0f;
    for (size_t tau = 1; tau < yinSize; ++tau) {
        runningSum += buffer[tau];
        buffer[tau] *= tau / runningSum;
    }
}

// 3. 抛物线插值优化
static float YinParabolicInterpolation(const std::vector<float>& buffer, size_t tau) {
    if (tau == 0 || tau >= buffer.size() - 1) return static_cast<float>(tau);
    
    float s0 = buffer[tau - 1];
    float s1 = buffer[tau];
    float s2 = buffer[tau + 1];
    float adjustment = (s2 - s0) / (2.0f * (2.0f * s1 - s2 - s0));
    return static_cast<float>(tau) + adjustment;
}

// 计算基频 (YIN算法实现)
float NoteDetector::GetFundamentalFrequency(const int16_t* data, size_t size, uint32_t sampleRate, float* outConfidence) {
    // YIN 需要至少两个周期的窗口，对于低频 (27.5Hz)，周期约 1600 采样 @ 44.1k
    if (outConfidence) *outConfidence = 0.0f;
    if (size < 1024) return 0.0f;

    // 1. 预处理：归一化为 float
    std::vector<float> input(size);
    double sumSq = 0.0;
    for (size_t i = 0; i < size; ++i) {
        input[i] = static_cast<float>(data[i]) / 32768.0f;
        sumSq += static_cast<double>(input[i]) * static_cast<double>(input[i]);
    }
    float rms = 0.0f;
    if (size > 0) rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(size)));
    if (rms < 0.010f) return 0.0f;

    // 2. 初始化 YIN 缓冲区 (W/2)
    size_t yinSize = size / 2;
    std::vector<float> yinBuffer(yinSize, 0.0f);

    // 3. 差分函数
    YinDifference(input.data(), size, yinBuffer);

    // 4. 累积均值归一化
    YinCumulativeMeanNormalizedDifference(yinBuffer);

    float threshold = 0.08f;
    if (rms > 0.0f) {
        float t = 0.08f + (0.015f - rms) * 2.0f;
        threshold = std::clamp(t, 0.06f, 0.14f);
    }

    size_t tauMin = 2;
    size_t tauMax = yinSize - 1;
    if (sampleRate > 0) {
        size_t minFromMaxFreq = static_cast<size_t>(sampleRate / MAX_FREQ);
        size_t maxFromMinFreq = static_cast<size_t>(sampleRate / MIN_FREQ);
        if (minFromMaxFreq > tauMin) tauMin = minFromMaxFreq;
        if (maxFromMinFreq < tauMax) tauMax = maxFromMinFreq;
    }
    if (tauMax <= tauMin) return 0.0f;

    float bestCmnd = yinBuffer[tauMin];
    size_t bestTau = tauMin;
    for (size_t t = tauMin + 1; t < tauMax; ++t) {
        if (yinBuffer[t] < bestCmnd) {
            bestCmnd = yinBuffer[t];
            bestTau = t;
        }
    }

    size_t tau = 0;
    for (size_t t = tauMin; t < tauMax; ++t) {
        if (yinBuffer[t] < threshold) {
            size_t best = t;
            while (best + 1 < tauMax && yinBuffer[best + 1] <= yinBuffer[best]) best++;
            tau = best;
            break;
        }
    }

    if (tau == 0) {
        if (outConfidence) {
            float c = 1.0f - (std::min)(1.0f, (std::max)(0.0f, bestCmnd));
            *outConfidence = c;
        }
        // 放宽回退策略：高频音符通常能量较弱，CMND 值较高
        // 从 0.40 提升到 0.55 以允许更多高频检测
        if (bestCmnd >= 0.55f) return 0.0f;
        tau = bestTau;
    }

    if (tau < 2 || tau >= yinSize - 1) return 0.0f;
    float chosenCmnd = yinBuffer[tau];
    if (outConfidence) {
        float c = 1.0f - (std::min)(1.0f, (std::max)(0.0f, chosenCmnd));
        *outConfidence = c;
    }

    // 6. 二次插值优化精度
    float refinedTau = YinParabolicInterpolation(yinBuffer, tau);

    // 7. 转换为频率
    if (refinedTau < 2.0f) return 0.0f;
    float frequency = static_cast<float>(sampleRate) / refinedTau;

    // 8. 八度校正：仅当检测到的频率较低时才应用
    // 对于低频(<350Hz)，YIN 容易检测到次谐波（低八度），需要校正
    // 对于高频，YIN 通常准确，不需要校正
    if (frequency < 350.0f) {
        for (int divisor = 4; divisor >= 2; --divisor) {
            size_t candTau = tau / static_cast<size_t>(divisor);
            if (candTau >= tauMin && candTau < tauMax && candTau >= 2) {
                float candCmnd = yinBuffer[candTau];
                // 候选谷值必须足够低才接受
                if (candCmnd < 0.5f && candCmnd < chosenCmnd * 4.0f) {
                    float candFreq = static_cast<float>(sampleRate) / static_cast<float>(candTau);
                    if (candFreq >= MIN_FREQ && candFreq <= MAX_FREQ) {
                        frequency = candFreq;
                        chosenCmnd = candCmnd;
                        if (outConfidence) {
                            *outConfidence = 1.0f - (std::min)(1.0f, (std::max)(0.0f, candCmnd));
                        }
                        break;
                    }
                }
            }
        }
    }

    // 频率范围过滤
    if (frequency < MIN_FREQ || frequency > MAX_FREQ) return 0.0f;

    return frequency;
}

// 获取频谱峰值
// 二次插值优化峰值频率
static float QuadraticInterpolation(float y1, float y2, float y3) {
    float d = (y1 - 2 * y2 + y3);
    if (d == 0.0f) return 0.0f;
    return 0.5f * (y1 - y3) / d;
}

// 内部辅助结构
struct PeakInfo {
    float freq;
    float mag;
};

// 获取频谱峰值（改进版：插值 + 泛音过滤）
std::vector<float> NoteDetector::GetSpectralPeaks(const std::vector<Complex>& spectrum,
    uint32_t sampleRate,
    size_t fftSize) {
    std::vector<PeakInfo> rawPeaks;
    
    // 1. 基础寻峰
    // const float threshold = 15.0f; // 动态阈值更佳，这里先用绝对阈值
    // 动态计算噪声底
    float noiseFloor = 0.0f;
    for (size_t i = 0; i < fftSize / 2; ++i) noiseFloor += std::abs(spectrum[i]);
    noiseFloor /= (fftSize / 2);
    float threshold = noiseFloor * 3.0f; // 3倍信噪比

    const size_t maxPeaks = 40;     
    
    // 优化：搜索范围覆盖钢琴全音域 (27.5Hz - 4186Hz)
    const size_t minBin = static_cast<size_t>(MIN_FREQ * fftSize / sampleRate);
    const size_t maxBin = static_cast<size_t>(MAX_FREQ * fftSize / sampleRate);
    
    if (minBin < 1 || maxBin >= fftSize/2) return {};

    for (size_t i = minBin; i < maxBin; ++i) {
        float mag = std::abs(spectrum[i]);
        if (mag < threshold) continue;

        float prevMag = std::abs(spectrum[i - 1]);
        float nextMag = std::abs(spectrum[i + 1]);
        
        if (mag > prevMag && mag > nextMag) {
            // 二次插值修正频率
            float offset = QuadraticInterpolation(prevMag, mag, nextMag);
            float realBin = static_cast<float>(i) + offset;
            float freq = realBin * sampleRate / fftSize;
            
            rawPeaks.push_back({ freq, mag });
        }
    }

    // 按能量降序排序
    std::sort(rawPeaks.begin(), rawPeaks.end(), [](const auto& a, const auto& b) {
        return a.mag > b.mag;
    });
    
    if (rawPeaks.size() > maxPeaks) rawPeaks.resize(maxPeaks);

    // 2. 泛音过滤 (Harmonic Filtering)
    // 如果一个峰是另一个更强/更低频峰的整数倍频率，且幅度没有显著更强，则认为是泛音
    std::vector<float> finalPeaks;
    std::vector<bool> isHarmonic(rawPeaks.size(), false);

    // 重新按频率排序以便检查谐波关系
    std::sort(rawPeaks.begin(), rawPeaks.end(), [](const auto& a, const auto& b) {
        return a.freq < b.freq;
    });

    for (size_t i = 0; i < rawPeaks.size(); ++i) {
        if (isHarmonic[i]) continue;
        
        finalPeaks.push_back(rawPeaks[i].freq); // 确认为基频

        // 检查后续峰是否为该峰的泛音
        for (size_t j = i + 1; j < rawPeaks.size(); ++j) {
            if (isHarmonic[j]) continue;

            float ratio = rawPeaks[j].freq / rawPeaks[i].freq;
            float roundedRatio = std::round(ratio);
            
            // 判定为整数倍（容差 5%）
            if (std::abs(ratio - roundedRatio) < 0.05f) {
                // 如果是泛音，检查幅度。
                // 泛音通常比基频弱，或者是基频的一定比例。
                // 策略：如果它是谐波，除非它非常强（比如是基频的2倍以上，可能也是另一个独立的音），否则剔除
                // 钢琴中简单的八度泛音很强，这里激进一点：如果是谐波就干掉
                // 但是要小心八度双音。
                
                // 简单策略：只要是谐波就剔除。
                // 改进策略：如果是低次谐波(2,3,4)，幅度必须显著大于基频预期衰减曲线才能算独立音。
                // 这里采用简单策略：如果是近似整数倍，标记为泛音
                isHarmonic[j] = true;
            }
        }
    }

    return finalPeaks;
}

float NoteDetector::GetFundamentalFrequencyHz(const int16_t* data, size_t size, uint32_t sampleRate) {
    return GetFundamentalFrequency(data, size, sampleRate, nullptr);
}

int NoteDetector::FrequencyToMidi(float frequencyHz) {
    return FrequencyToPitch(frequencyHz);
}

// 频率转MIDI音高
int NoteDetector::FrequencyToPitch(float frequency) {
    if (frequency < 20.0f) return -1;

    // A4 = 440Hz = MIDI 69
    int pitch = static_cast<int>(12.0f * log2(frequency / 440.0f) + 69.0f + 0.5f);

    // 限制在合理范围内
    if (pitch < 0 || pitch > 127) return -1;

    return pitch;
}

// 计算音高类轮廓（PCP）
std::vector<float> NoteDetector::CalculatePCP(const std::vector<float>& frequencies,
    const std::vector<float>& magnitudes) {
    std::vector<float> pcp(12, 0.0f); // 12个半音

    for (size_t i = 0; i < frequencies.size() && i < magnitudes.size(); ++i) {
        int pitch = FrequencyToPitch(frequencies[i]);
        if (pitch >= 0) {
            int pitchClass = pitch % 12;
            pcp[pitchClass] += magnitudes[i];
        }
    }

    // 归一化
    float maxVal = *std::max_element(pcp.begin(), pcp.end());
    if (maxVal > 0.0f) {
        for (float& val : pcp) {
            val /= maxVal;
        }
    }

    return pcp;
}

// 检测和弦类型
std::string NoteDetector::DetectChordType(const std::vector<int>& pitches) {
    if (pitches.empty()) return "";

    // 计算音程
    std::set<int> pitchClasses;
    for (int pitch : pitches) {
        pitchClasses.insert(pitch % 12);
    }

    // 常见和弦模式
    static const std::map<std::set<int>, std::string> chordPatterns = {
        {{0, 4, 7}, "Major"},           // 大三和弦
        {{0, 3, 7}, "Minor"},           // 小三和弦
        {{0, 4, 7, 11}, "Major 7th"},   // 大七和弦
        {{0, 3, 7, 10}, "Minor 7th"},   // 小七和弦
        {{0, 7}, "Perfect 5th"},        // 纯五度
        {{0, 5, 7}, "Sus4"},            // 挂四和弦
    };

    // 尝试匹配
    for (const auto& [pattern, name] : chordPatterns) {
        if (pitchClasses == pattern) {
            return name;
        }
    }

    return "Unknown";
}

// 滤波和弦音符
std::vector<Note> NoteDetector::FilterChordNotes(std::vector<Note> notes) {
    if (notes.size() <= 1) return notes;

    // 按音高排序
    std::sort(notes.begin(), notes.end(),
        [](const Note& a, const Note& b) {
            return a.pitch < b.pitch;
        });

    // 去重
    auto last = std::unique(notes.begin(), notes.end(),
        [](const Note& a, const Note& b) {
            return a.pitch == b.pitch;
        });
    notes.erase(last, notes.end());

    // 限制音符数量（最多5个）
    if (notes.size() > 5) {
        notes.resize(5);
    }

    return notes;
}

// 计算短时能量
std::vector<float> NoteDetector::CalculateEnergy(const std::vector<int16_t>& pcmData, size_t frameSize) {
    std::vector<float> energy;
    const size_t totalFrames = pcmData.size() / frameSize;
    energy.reserve(totalFrames);

    // 优化 energy 计算

    for (size_t i = 0; i < totalFrames; ++i) {
        float sum = 0.0f;
        const size_t start = i * frameSize;
        const size_t end = start + frameSize; // Use fixed size if possible for perf
        if (end > pcmData.size()) break;

        for (size_t j = start; j < end; ++j) {
            float sample = static_cast<float>(pcmData[j]) / 32768.0f; // 归一化
            sum += sample * sample;
        }

        energy.push_back(sum / (end - start));
    }

    return energy;
}

// 计算谱通量
std::vector<float> NoteDetector::CalculateSpectralFlux(const std::vector<Complex>& spectrum1,
    const std::vector<Complex>& spectrum2) {
    std::vector<float> flux(spectrum1.size(), 0.0f);

    for (size_t i = 0; i < spectrum1.size(); ++i) {
        float mag1 = std::abs(spectrum1[i]);
        float mag2 = std::abs(spectrum2[i]);
        flux[i] = (std::max)(0.0f, mag2 - mag1);
    }

    return flux;
}

// 峰值检测
std::vector<size_t> NoteDetector::DetectPeaks(const std::vector<float>& data, float threshold) {
    std::vector<size_t> peaks;

    if (data.size() < 3) return peaks;

    for (size_t i = 1; i < data.size() - 1; ++i) {
        if (data[i] > threshold &&
            data[i] > data[i - 1] &&
            data[i] > data[i + 1]) {
            peaks.push_back(i);
        }
    }

    return peaks;
}

// 计算 ODF (Onset Detection Function)
std::vector<float> NoteDetector::ComputeODF(const std::vector<int16_t>& pcmData, uint32_t sampleRate, size_t hopSize) {
    if (pcmData.size() < FFT_SIZE_ONSET) return {};
    
    if (hopSize == 0) hopSize = FFT_SIZE_ONSET / 2;
    const size_t frameSize = FFT_SIZE_ONSET;
    const size_t totalFrames = (pcmData.size() - frameSize) / hopSize + 1;

    std::vector<float> prevLogMag(FFT_SIZE_ONSET / 2, 0.0f);
    std::vector<float> odfCurve;
    odfCurve.reserve(totalFrames);

    // 计算每个帧的谱通量
    for (size_t frame = 0; frame < totalFrames; ++frame) {
        size_t start = frame * hopSize;
        if (start + frameSize > pcmData.size()) break;

        // 准备 FFT 数据
        std::vector<double> inputSignal(FFT_SIZE_ONSET);
        for (size_t i = 0; i < FFT_SIZE_ONSET; ++i) {
            float window = 0.54f - 0.46f * cosf(2.0f * M_PI * i / (FFT_SIZE_ONSET - 1));
            // 归一化并加窗
            if (start + i < pcmData.size()) {
                inputSignal[i] = static_cast<double>(pcmData[start + i]) * window / 32768.0;
            } else {
                inputSignal[i] = 0.0;
            }
        }
        
        static AquilaFft fftOnset(FFT_SIZE_ONSET);
        auto currentSpectrum = fftOnset.fft(inputSignal.data()); // Returns std::vector<std::complex<double>>

        std::vector<float> curLogMag(FFT_SIZE_ONSET / 2, 0.0f);
        for (size_t i = 1; i < FFT_SIZE_ONSET / 2; ++i) {
            float mag = static_cast<float>(std::abs(currentSpectrum[i]));
            curLogMag[i] = std::log1p(mag);
        }

        float flux = 0.0f;
        if (frame > 0) {
            const int r = 3;
            for (size_t k = 1; k < FFT_SIZE_ONSET / 2; ++k) {
                float prevMax = 0.0f;
                size_t kk = k;
                size_t startK = (kk >= static_cast<size_t>(r)) ? (kk - static_cast<size_t>(r)) : 1;
                size_t endK = (std::min)(FFT_SIZE_ONSET / 2 - 1, kk + static_cast<size_t>(r));
                for (size_t j = startK; j <= endK; ++j) {
                    prevMax = (std::max)(prevMax, prevLogMag[j]);
                }
                float d = curLogMag[k] - prevMax;
                if (d > 0.0f) flux += d;
            }
        }

        odfCurve.push_back(flux);
        prevLogMag = std::move(curLogMag);
    }

    if (odfCurve.size() >= 8) {
        std::vector<float> tmp = odfCurve;
        auto medianIt = tmp.begin() + (tmp.size() / 2);
        std::nth_element(tmp.begin(), medianIt, tmp.end());
        float median = *medianIt;

        auto p90It = tmp.begin() + (tmp.size() * 9 / 10);
        std::nth_element(tmp.begin(), p90It, tmp.end());
        float p90 = *p90It;

        float scale = (std::max)(1e-6f, p90 - median);
        for (float& v : odfCurve) {
            float x = v - median;
            if (x < 0.0f) x = 0.0f;
            v = x / scale;
        }
    }
    return odfCurve;
}

// 检测音符起始点 (使用 ComputeODF 和 Adaptive Peak Picking)
std::vector<float> NoteDetector::DetectOnsets(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    std::vector<float> onsets;
    const size_t hopSize = FFT_SIZE_ONSET / 2;

    // 1. 获取 ODF 曲线
    std::vector<float> spectralFlux = ComputeODF(pcmData, sampleRate, hopSize);
    if (spectralFlux.empty()) return onsets;

    int bpmHint = DetectBPM(pcmData, sampleRate);
    if (bpmHint < 40) bpmHint = 40;
    if (bpmHint > 250) bpmHint = 250;
    float secondsPerBeat = 60.0f / static_cast<float>(bpmHint);
    float debounceSec = (std::max)(0.05f, (std::min)(0.12f, secondsPerBeat * 0.125f));

    const float minPeak = 0.25f;

    for (size_t i = 2; i < spectralFlux.size() - 2; ++i) {
        if (spectralFlux[i] < minPeak) continue;

        size_t start = (i >= 3) ? i - 3 : 0;
        size_t end = (std::min)(i + 3, spectralFlux.size() - 1);
        
        std::vector<float> window;
        window.reserve(end - start + 1);
        for (size_t j = start; j <= end; ++j) {
            window.push_back(spectralFlux[j]);
        }
        
        std::sort(window.begin(), window.end());
        float median = window[window.size() / 2];

        std::vector<float> dev;
        dev.reserve(window.size());
        for (float v : window) dev.push_back(std::abs(v - median));
        std::nth_element(dev.begin(), dev.begin() + (dev.size() / 2), dev.end());
        float mad = dev[dev.size() / 2];

        float adaptiveThreshold = median + (std::max)(0.08f, mad * 3.5f);

        // 峰值判断
        float prev = spectralFlux[i - 1];
        float next = spectralFlux[i + 1];
        if (spectralFlux[i] > adaptiveThreshold &&
            spectralFlux[i] >= prev &&
            spectralFlux[i] >= next &&
            (spectralFlux[i] > prev || spectralFlux[i] > next)) {
            
            float time = static_cast<float>((i + 1) * hopSize) / sampleRate;
            if (onsets.empty() || time - onsets.back() > debounceSec) {
                onsets.push_back(time);
            }
        }
    }

    return onsets;
}

// 节拍追踪 (使用 aubio)
BeatInfo NoteDetector::DetectBeats(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    BeatInfo result;
    if (pcmData.empty() || sampleRate == 0) return result;
    
    // aubio tempo detection configuration
    const uint_t bufSize = 1024;
    const uint_t hopSize = 512;
    
    // 创建 aubio tempo 检测器
    aubio_tempo_t* tempo = new_aubio_tempo("default", bufSize, hopSize, sampleRate);
    if (!tempo) return result;
    
    // 创建输入输出缓冲区
    fvec_t* input = new_fvec(hopSize);
    fvec_t* output = new_fvec(1);
    
    size_t totalHops = pcmData.size() / hopSize;
    
    for (size_t hop = 0; hop < totalHops; ++hop) {
        // 填充输入 (int16 → float)
        for (uint_t i = 0; i < hopSize; ++i) {
            size_t idx = hop * hopSize + i;
            input->data[i] = (idx < pcmData.size()) 
                ? static_cast<smpl_t>(pcmData[idx]) / 32768.0f 
                : 0.0f;
        }
        
        // 执行节拍检测
        aubio_tempo_do(tempo, input, output);
        
        // 如果检测到节拍 (output[0] != 0)
        if (output->data[0] != 0) {
            // 获取以秒为单位的节拍时间 (last beat detected)
            // smpl_t beat_s = aubio_tempo_get_last_s(tempo); -> This actually returns frame index converted to seconds?
            // Actually aubio_tempo_get_last_s returns the time of the *last detected beat*.
            // Note: aubio's output->data[0] is the beat location in seconds (delay) relative to current frame? 
            // Wait, documentation says: `output` contains 0 if no beat, or a value > 0 if beat found.
            // Actually, aubio_tempo_do output contains the beat locations.
            // Let's rely on `aubio_tempo_get_last_s` which is reliable.
            float beatTime = aubio_tempo_get_last_s(tempo);
            
            // Avoid duplicate beats if any
            if (result.beatTimes.empty() || beatTime > result.beatTimes.back() + 0.05f) {
                result.beatTimes.push_back(beatTime);
            }
        }
    }
    
    // 获取最终 BPM 和置信度
    result.bpm = aubio_tempo_get_bpm(tempo);
    result.confidence = aubio_tempo_get_confidence(tempo);
    
    // 清理
    del_fvec(input);
    del_fvec(output);
    del_aubio_tempo(tempo);
    
    return result;
}

// 拍号检测 (3/4, 4/4, 6/8 等)
void NoteDetector::DetectTimeSignature(BeatInfo& beatInfo, const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    if (beatInfo.beatTimes.size() < 8) {
        beatInfo.beatsPerMeasure = 4;
        beatInfo.beatUnit = 4;
        return;
    }
    
    // 计算 ODF 用来评估 beat 强度
    // We use a hop size of 512 to match typical beat resolution
    const size_t odfHop = 512;
    std::vector<float> odf = ComputeODF(pcmData, sampleRate, odfHop);
    
    // Extract ODF strength at each beat time
    std::vector<float> beatStrengths;
    beatStrengths.reserve(beatInfo.beatTimes.size());
    
    for (float beatTime : beatInfo.beatTimes) {
        size_t frameIdx = static_cast<size_t>(beatTime * sampleRate / odfHop);
        float strength = 0.0f;
        
        // Look around the beat frame for max strength (tolerance window)
        size_t window = 2; 
        size_t start = (frameIdx > window) ? frameIdx - window : 0;
        size_t end = (std::min)(frameIdx + window + 1, odf.size());
        
        for (size_t i = start; i < end; ++i) {
            if (odf[i] > strength) strength = odf[i];
        }
        beatStrengths.push_back(strength);
    }
    
    if (beatStrengths.empty()) return;

    // 评估不同拍号的周期性
    // Score based on how often the downbeat (every Nth beat) is stronger than its neighbors or previous beat.
    auto evaluateMeter = [&](int beatsPerMeasure) -> float {
        float score = 0.0f;
        int count = 0;
        
        // Start from index 'beatsPerMeasure' to compare with previous measure
        for (size_t i = beatsPerMeasure; i < beatStrengths.size(); ++i) {
            // Check if this is a downbeat position for this meter
            // We assume the first beat (index 0) is a downbeat or close to it. 
            // Better approach: Try different phases (offset 0, 1, ... N-1) and pick best phase.
            
            // Let's assume phase 0 for now (first detected beat is downbeat).
            // A more robust way is scanning offsets.
            bool isDownbeat = (i % beatsPerMeasure == 0);
            
            if (isDownbeat) {
                float currentStrength = beatStrengths[i];
                float prevBeatStrength = beatStrengths[i - 1]; // weak beat
                
                // Downbeat should be stronger than the preceding upbeats
                if (currentStrength > prevBeatStrength * 1.05f) {
                    score += 1.0f;
                }
                count++;
            }
        }
        return count > 0 ? score / count : 0.0f;
    };
    
    // Try to find best phase for each meter
    auto evaluateMeterBestPhase = [&](int beatsPerMeasure) -> float {
        float maxScore = 0.0f;
        for (int offset = 0; offset < beatsPerMeasure; ++offset) {
            float score = 0.0f;
            int count = 0;
            for (size_t i = offset; i < beatStrengths.size(); ++i) {
                if ((i - offset) % beatsPerMeasure == 0) { // Downbeat
                   // Compare to average of other beats in measure?
                   // Or just local comparison
                   if (i > 0) {
                       if (beatStrengths[i] > beatStrengths[i-1]) score += 1.0f;
                   }
                   count++; 
                }
            }
            float avg = count > 0 ? score / count : 0.0f;
            if (avg > maxScore) maxScore = avg;
        }
        return maxScore;
    };

    // Simplify as per plan: just execute logic from plan but maybe slightly robust
    // The plan Logic:
    /*
        for (size_t i = beatsPerMeasure; i < beatStrengths.size(); ++i) {
            if (i % beatsPerMeasure == 0) {
                float prev = beatStrengths[i - 1];
                float curr = beatStrengths[i];
                if (curr > prev * 1.1f) score += 1.0f;
                count++;
            }
        }
    */
    
    // Actually, let's stick to the plan's logic closely but ensure it compiles
    auto evaluateMeterPlan = [&](int beatsPerMeasure) -> float {
        float score = 0.0f;
        int count = 0;
        for (size_t i = beatsPerMeasure; i < beatStrengths.size(); ++i) {
             if (i % beatsPerMeasure == 0) {
                float prev = beatStrengths[i - 1];
                float curr = beatStrengths[i];
                if (curr > prev * 1.1f) score += 1.0f;
                count++;
             }
        }
        return count > 0 ? score / count : 0.0f;
    };

    float score3 = evaluateMeterPlan(3);
    float score4 = evaluateMeterPlan(4);
    float score6 = evaluateMeterPlan(6);
    
    // Simple heuristic selection
    if (score3 > score4 && score3 > score6) {
        beatInfo.beatsPerMeasure = 3;
        beatInfo.beatUnit = 4;
    } else if (score6 > score4 && score6 > score3) {
        beatInfo.beatsPerMeasure = 6;
        beatInfo.beatUnit = 8;
    } else {
        beatInfo.beatsPerMeasure = 4;
        beatInfo.beatUnit = 4;
    }
}

// 下拍检测 (小节起始)
void NoteDetector::DetectDownbeats(BeatInfo& beatInfo, const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    if (beatInfo.beatTimes.empty()) return;
    
    beatInfo.downbeatTimes.clear();
    
    // Currently using simple strategy: every Nth beat constitutes a downbeat
    // Ideally we should align phase with the strongest beats
    
    // Simple phase alignment:
    // Find offset (0 to beatsPerMeasure-1) that maximizes total energy
    // But since DetectTimeSignature didn't return phase, we re-evaluate or just assume 0 for now.
    // In a real app we would want DetectTimeSignature to also return the phase/offset.
    
    // For this implementation, we assume the first detector beat is "close" to a downbeat or just start counting.
    // However, aubio often finds the beat grid but establishing "measure start" needs semantic processing.
    // We will stick to the plan:
    for (size_t i = 0; i < beatInfo.beatTimes.size(); i += beatInfo.beatsPerMeasure) {
        beatInfo.downbeatTimes.push_back(beatInfo.beatTimes[i]);
    }
}

// 分析频谱能量
std::vector<float> NoteDetector::GetSpectralEnergy(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    std::vector<float> spectralEnergy;

    // 计算频谱能量 (使用 Onset 尺寸)
    const size_t hopSize = sampleRate / 100; // 10ms跳跃
    const size_t totalFrames = (pcmData.size() - FFT_SIZE_ONSET) / hopSize;

    for (size_t frame = 0; frame < totalFrames; ++frame) {
        size_t start = frame * hopSize;

        // 准备FFT数据 (使用 Onset 尺寸即可)
        std::vector<Complex> fftData(FFT_SIZE_ONSET);
        for (size_t i = 0; i < FFT_SIZE_ONSET && start + i < pcmData.size(); ++i) {
            float window = 0.54f - 0.46f * cosf(2.0f * M_PI * i / (FFT_SIZE_ONSET - 1));
            fftData[i] = Complex(static_cast<float>(pcmData[start + i]) * window / 32768.0f, 0.0f);
        }

        // 补零
        for (size_t i = pcmData.size() - start; i < FFT_SIZE_ONSET; ++i) {
            fftData[i] = Complex(0.0f, 0.0f);
        }

        // FFT变换
        FFT(fftData);

        // 计算频谱能量
        float energy = 0.0f;
        for (size_t i = 0; i < FFT_SIZE_ONSET / 2; ++i) {
            energy += std::abs(fftData[i]);
        }

        spectralEnergy.push_back(energy);
    }

    return spectralEnergy;
}

// 检测BPM（基于 ODF 自相关 + 瑞利加权）
int NoteDetector::DetectBPM(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    if (pcmData.empty()) return 120;
    
    // 1. 计算 ODF
    const size_t hopSize = FFT_SIZE_ONSET / 4; // 提高时间分辨率用于 BPM 分析 (约11ms)
    std::vector<float> odf = ComputeODF(pcmData, sampleRate, hopSize);
    
    if (odf.size() < 128) return 120; // 数据太短

    // 2. 计算 ODF 的自相关 (ACF)
    // 限制最大 Lag 对应 40 BPM (60/40 = 1.5s)
    // 最小 Lag 对应 208 BPM (60/208 = 0.28s)
    size_t minLag = static_cast<size_t>(0.28f * sampleRate / hopSize);
    size_t maxLag = static_cast<size_t>(1.5f * sampleRate / hopSize);
    
    if (maxLag >= odf.size()) maxLag = odf.size() - 1;
    if (minLag >= maxLag) return 120;

    std::vector<float> acf(maxLag + 1, 0.0f);
    
    // 简单无偏自相关
    for (size_t tau = minLag; tau <= maxLag; ++tau) {
        float sum = 0.0f;
        size_t n = 0;
        for (size_t i = 0; i < odf.size() - tau; ++i) {
            sum += odf[i] * odf[i + tau];
            n++;
        }
        if (n > 0) acf[tau] = sum / n;
    }

    // 3. 在 ACF 上找局部峰值，避免强行偏向固定 BPM
    struct LagScore { size_t lag; float score; };
    std::vector<LagScore> peaks;
    peaks.reserve(64);
    for (size_t tau = minLag + 1; tau + 1 <= maxLag; ++tau) {
        float v = acf[tau];
        if (v <= 0.0f) continue;
        if (v >= acf[tau - 1] && v > acf[tau + 1]) {
            float w = std::sqrt(static_cast<float>(tau));
            peaks.push_back({ tau, v * w });
        }
    }

    if (peaks.empty()) return 120;
    std::nth_element(peaks.begin(), peaks.begin() + (std::min)(peaks.size(), static_cast<size_t>(10)) - 1, peaks.end(),
        [](const LagScore& a, const LagScore& b) { return a.score > b.score; });
    std::sort(peaks.begin(), peaks.end(), [](const LagScore& a, const LagScore& b) { return a.score > b.score; });
    if (peaks.size() > 10) peaks.resize(10);

    int bestBpm = 120;
    float bestScore = -1.0f;
    for (const auto& p : peaks) {
        float interval = static_cast<float>(p.lag * hopSize) / static_cast<float>(sampleRate);
        if (interval <= 0.001f) continue;
        int bpmCand = static_cast<int>(60.0f / interval + 0.5f);
        if (bpmCand < 40 || bpmCand > 250) continue;

        while (bpmCand < 60 && bpmCand * 2 <= 250) bpmCand *= 2;
        while (bpmCand > 180 && bpmCand / 2 >= 40) bpmCand /= 2;

        float s = p.score;
        if (s > bestScore) {
            bestScore = s;
            bestBpm = bpmCand;
        }
    }

    if (bestScore < 0.0f) return 120;

    // 4. 计算 BPM
    return bestBpm;
}

static double MedianOfSorted(std::vector<double>& v) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    size_t mid = v.size() / 2;
    if (v.size() % 2 == 1) return v[mid];
    return 0.5 * (v[mid - 1] + v[mid]);
}

static double ClampDouble(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void TryDumpDetectionCsv(
    const DetectionTuning& tuning,
    uint32_t sampleRate,
    size_t hopSize,
    const std::vector<float>& frameRmsTrack,
    float energyGateOn,
    float energyGateOff,
    const std::vector<int>& midiTrack,
    const std::vector<int>& midiStable,
    const std::vector<std::pair<float, float>>& onsetTimesWithStrength
) {
    if (!tuning.debugDumpCsv) return;
    if (tuning.debugDumpCsvPath.empty()) return;
    if (sampleRate == 0 || hopSize == 0) return;
    if (frameRmsTrack.empty() || midiTrack.empty() || midiStable.empty()) return;

    std::filesystem::path outPath(tuning.debugDumpCsvPath);
    std::error_code ec;
    if (outPath.has_parent_path()) {
        std::filesystem::create_directories(outPath.parent_path(), ec);
    }

    std::ofstream out(outPath, std::ios::binary);
    if (!out) return;

    out << "frame,timeSec,rms,energyGateOn,energyGateOff,midiRaw,midiStable,isOnset,onsetStrength\n";
    std::unordered_map<size_t, float> onsetStrengthByFrame;
    onsetStrengthByFrame.reserve(onsetTimesWithStrength.size() * 2 + 8);
    for (const auto& kv : onsetTimesWithStrength) {
        float t = kv.first;
        if (t < 0.0f) continue;
        size_t f = static_cast<size_t>(std::llround(static_cast<double>(t) * sampleRate / hopSize));
        auto it = onsetStrengthByFrame.find(f);
        if (it == onsetStrengthByFrame.end()) onsetStrengthByFrame.emplace(f, kv.second);
        else if (kv.second > it->second) it->second = kv.second;
    }

    const size_t n = (std::min)({ frameRmsTrack.size(), midiTrack.size(), midiStable.size() });
    for (size_t i = 0; i < n; ++i) {
        double timeSec = static_cast<double>(i * hopSize) / static_cast<double>(sampleRate);
        float onsetStrength = 0.0f;
        bool isOnset = false;
        auto it = onsetStrengthByFrame.find(i);
        if (it != onsetStrengthByFrame.end()) {
            isOnset = true;
            onsetStrength = it->second;
        }
        out << i << "," << timeSec << "," << frameRmsTrack[i] << ","
            << energyGateOn << "," << energyGateOff << ","
            << midiTrack[i] << "," << midiStable[i] << "," << (isOnset ? 1 : 0) << "," << onsetStrength << "\n";
    }
}

static DetectionTuning TuningForPreset(DetectionPreset preset) {
    DetectionTuning t;
    t.maxFreqHz = 5000.0f;
    if (preset == DetectionPreset::Sensitive) {
        t.onsetMinPeak = 0.10f; // 降低 Onset 阈值，避免漏音
        t.onsetMadK = 2.5f;
        t.onsetMinBase = 0.04f;
        t.onsetDebounceBeatFraction = 0.125f;
        t.onsetDebounceMinSec = 0.08f;
        t.onsetDebounceMaxSec = 0.15f;
        t.boundaryMinIntervalSec = 0.055f;
        t.boundaryMinIntervalBeatFraction = 0.25f;
        t.hardSplitMinOnsetStrength = 0.18f;
        t.hardSplitEnergyDelta = 0.10f;
        t.noteMinRmsFactor = 1.02f;
        t.noteLongSec = 0.10f;
        t.pitchMinConfidence = 0.52f; // Lowered from 0.62f
        t.minNoteDurationSec = 0.05f;
        t.pitchHangoverFrames = 3;
    }
    if (preset == DetectionPreset::Stable) {
        // Tuned for improved detection
        t.pitchMinConfidence = 0.55f;  // Lowered from 0.60f
        t.noteMinRmsFactor = 1.05f;    // Lowered from default 1.10f
        t.maxFreqHz = 5000.0f;
    }
    if (preset == DetectionPreset::PolyphonicStable) {
        t.polyphonic = true;
        t.polyMaxNotes = 6;
        t.polySplitPitch = 60;
        t.boundaryMinIntervalSec = 0.03f;
        t.boundaryMinIntervalBeatFraction = 0.0833333f;
        t.gridStepBeats = 0.125f;
        t.polyFlatnessMax = 0.70f;
        t.polyPeakNoiseMul = 6.0f;
        t.polyPeakSnrMin = 8.0f;
        t.polyPeakNeighborRatio = 1.20f;
        t.polyHarmonicRatioMin = 1.00f;
        t.polyFundamentalMinH2Ratio = 0.10f;
        t.polyPeakRelMaxMin = 0.10f;
        t.onsetMinPeak = 0.20f;
        t.onsetMadK = 3.0f;
        t.onsetMinBase = 0.06f;
        t.noteMinRmsFactor = 1.05f;
        t.noteLongSec = 0.06f;
        t.minNoteDurationSec = 0.08f;
        t.polySecondMinScoreRatio = 0.60f;
        t.polySecondMinVoicedRatio = 0.33f;
        t.polySecondMinCountRatio = 0.65f;
        t.polyEnableSecondVoice = false;
        t.polySecondConsonantOnly = true;
        t.polySecondMaxInterval = 19;
        t.hardSplitMinOnsetStrength = 0.28f;
        t.hardSplitEnergyDelta = 0.08f;
        t.pitchMinConfidence = 0.55f;
        t.viterbiEnabled = false;
        t.viterbiMaxCandidatesPerFrame = 6;
        t.viterbiNotePrior = 0.12f;
        t.viterbiPitchChangePenalty = 0.10f;
        t.viterbiSilencePenalty = 0.18f;
        t.pitchHangoverFrames = 3;
        t.maxFreqHz = 5000.0f;
    }
    if (preset == DetectionPreset::PolyphonicSensitive) {
        t = TuningForPreset(DetectionPreset::Sensitive);
        t.polyphonic = true;
        t.polyMaxNotes = 8;
        t.polySplitPitch = 60;
        t.boundaryMinIntervalSec = 0.02f;
        t.boundaryMinIntervalBeatFraction = 0.125f;
        t.gridStepBeats = 0.125f;
        t.polyFlatnessMax = 0.82f;         // Raised from 0.78
        t.polyPeakNoiseMul = 3.5f;         // Lowered from 5.0 for more sensitivity
        t.polyPeakSnrMin = 4.0f;           // Lowered from 6.5 for more sensitivity
        t.polyPeakNeighborRatio = 1.10f;   // Lowered from 1.15
        t.polyHarmonicRatioMin = 0.90f;    // Lowered from 1.00
        t.polyFundamentalMinH2Ratio = 0.05f; // Lowered from 0.08
        t.polyPeakRelMaxMin = 0.04f;       // Lowered from 0.06
        t.noteMinRmsFactor = 0.95f;        // Lowered from 1.00
        t.noteLongSec = 0.04f;             // Lowered from 0.05
        t.polySecondMinVoicedRatio = 0.22f; // Lowered from 0.28
        t.polySecondMinCountRatio = 0.50f;  // Lowered from 0.58
        t.polyEnableSecondVoice = true;
        t.polySecondConsonantOnly = false;  // Allow dissonant for more detection
        t.polySecondMaxInterval = 24;
        t.pitchMinConfidence = 0.40f;       // Lowered from 0.50
        t.viterbiEnabled = true;
        t.viterbiMaxCandidatesPerFrame = 10; // Increased from 8
        t.viterbiNotePrior = 0.06f;         // Lowered from 0.08
        t.viterbiPitchChangePenalty = 0.05f; // Lowered from 0.07
        t.viterbiSilencePenalty = 0.10f;    // Lowered from 0.14
        t.pitchHangoverFrames = 4;          // Increased from 3
        t.maxFreqHz = 5000.0f;
    }
    return t;
}

std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback) {
    return DetectChords(pcmData, sampleRate, bpm, progressCallback, TuningForPreset(DetectionPreset::PolyphonicSensitive));
}

std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback, DetectionPreset preset) {
    return DetectChords(pcmData, sampleRate, bpm, progressCallback, TuningForPreset(preset));
}

// 检测和弦序列 (Monophonic / Dominant Pitch driven by YIN + Smoothing)
std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback, const DetectionTuning& tuning) {
    std::vector<Chords> detectedChords;
    if (pcmData.empty()) return detectedChords;

    const size_t frameSize = FFT_SIZE_PITCH;
    const size_t hopSize = tuning.polyphonic ? 512 : HOP_SIZE_PITCH; // Increased from 256 to 512 to match increased FFT size
    if (hopSize == 0 || pcmData.size() < frameSize) return detectedChords;

    int bpmToUse = bpm;
    if (bpmToUse <= 0) bpmToUse = DetectBPM(pcmData, sampleRate);
    if (bpmToUse <= 0) bpmToUse = 120;

    auto estimateBeatTimesSecFromOdf = [&](int bpmHint) -> std::vector<double> {
        const size_t hopOdf = FFT_SIZE_ONSET / 2;
        if (sampleRate == 0) return {};
        double hopSec = static_cast<double>(hopOdf) / static_cast<double>(sampleRate);
        if (hopSec <= 0.0) return {};

        std::vector<float> flux = ComputeODF(pcmData, sampleRate, hopOdf);
        if (flux.size() < 16) return {};

        double mean = 0.0;
        for (float v : flux) mean += static_cast<double>(v);
        mean /= static_cast<double>(flux.size());

        std::vector<float> fluxSorted = flux;
        auto midIt = fluxSorted.begin() + (fluxSorted.size() / 2);
        std::nth_element(fluxSorted.begin(), midIt, fluxSorted.end());
        float median = *midIt;

        float thr = static_cast<float>(median + mean * 1.2);
        std::vector<size_t> peaks = DetectPeaks(flux, thr);
        if (peaks.size() < 4) return {};

        int bpmUse = bpmHint;
        if (bpmUse < 40) bpmUse = 40;
        if (bpmUse > 250) bpmUse = 250;
        double periodSec = 60.0 / static_cast<double>(bpmUse);
        double periodFramesF = periodSec / hopSec;
        int periodFrames = static_cast<int>(std::llround(periodFramesF));
        if (periodFrames < 2) periodFrames = 2;

        double minDt = ClampDouble(periodFramesF * 0.50, 2.0, 1e9);
        double maxDt = ClampDouble(periodFramesF * 1.50, minDt + 1.0, 1e9);

        const double alpha = 0.5 / (periodFramesF * periodFramesF + 1e-9);
        const double beta = 1.0;

        std::vector<double> dp(peaks.size(), 0.0);
        std::vector<int> prev(peaks.size(), -1);

        for (size_t i = 0; i < peaks.size(); ++i) {
            dp[i] = -beta * static_cast<double>(flux[peaks[i]]);
        }

        for (size_t i = 0; i < peaks.size(); ++i) {
            size_t pi = peaks[i];

            double lowD = static_cast<double>(pi) - maxDt;
            size_t low = (lowD <= 0.0) ? 0ull : static_cast<size_t>(std::llround(std::ceil(lowD)));

            double highD = static_cast<double>(pi) - minDt;
            if (highD < 0.0) continue;
            size_t high = static_cast<size_t>(std::llround(std::floor(highD)));

            auto beginIt = peaks.begin();
            auto endIt = peaks.begin() + static_cast<std::ptrdiff_t>(i);
            size_t jBegin = static_cast<size_t>(std::lower_bound(beginIt, endIt, low) - beginIt);
            size_t jEnd = static_cast<size_t>(std::upper_bound(beginIt, endIt, high) - beginIt);

            for (size_t j = jBegin; j < jEnd; ++j) {
                size_t pj = peaks[j];
                double dt = static_cast<double>(pi) - static_cast<double>(pj);
                double dev = dt - periodFramesF;
                double cost = dp[j] + alpha * dev * dev - beta * static_cast<double>(flux[pi]);
                if (cost < dp[i]) {
                    dp[i] = cost;
                    prev[i] = static_cast<int>(j);
                }
            }
        }

        size_t bestIdx = 0;
        for (size_t i = 1; i < dp.size(); ++i) {
            if (dp[i] < dp[bestIdx]) bestIdx = i;
        }

        std::vector<size_t> beatFrames;
        for (int cur = static_cast<int>(bestIdx); cur >= 0; cur = prev[cur]) {
            beatFrames.push_back(peaks[static_cast<size_t>(cur)]);
        }
        std::reverse(beatFrames.begin(), beatFrames.end());
        beatFrames.erase(std::unique(beatFrames.begin(), beatFrames.end()), beatFrames.end());
        if (beatFrames.size() < 2) return {};

        std::vector<double> beatTimes;
        beatTimes.reserve(beatFrames.size());
        for (size_t f : beatFrames) {
            double t = (static_cast<double>(f) + 1.0) * hopSec;
            beatTimes.push_back(t);
        }

        std::vector<double> diffs;
        diffs.reserve(beatTimes.size() - 1);
        for (size_t i = 1; i < beatTimes.size(); ++i) {
            double d = beatTimes[i] - beatTimes[i - 1];
            if (d > 0.0) diffs.push_back(d);
        }
        double medDiff = MedianOfSorted(diffs);
        if (medDiff <= 0.0) return {};

        std::vector<double> filtered;
        filtered.reserve(beatTimes.size());
        filtered.push_back(beatTimes.front());
        for (size_t i = 1; i < beatTimes.size(); ++i) {
            double d = beatTimes[i] - filtered.back();
            if (d < medDiff * 0.50) continue;
            if (d > medDiff * 2.00) continue;
            filtered.push_back(beatTimes[i]);
        }
        if (filtered.size() < 2) return {};
        return filtered;
    };

    size_t numFrames = (pcmData.size() - frameSize) / hopSize + 1;
    std::vector<float> frameRmsTrack;
    frameRmsTrack.reserve(numFrames);

    int lastProgress = 0;
    for (size_t i = 0; i < numFrames; ++i) {
        size_t startSample = i * hopSize;
        if (startSample + frameSize > pcmData.size()) break;

        double sumSq = 0.0;
        for (size_t j = 0; j < frameSize; ++j) {
            double s = static_cast<double>(pcmData[startSample + j]) / 32768.0;
            sumSq += s * s;
        }
        float frameRms = static_cast<float>(std::sqrt(sumSq / frameSize));
        frameRmsTrack.push_back(frameRms);

        if (progressCallback) {
            int progress = static_cast<int>(i * 20 / (numFrames > 0 ? numFrames : 1));
            if (progress > lastProgress) {
                progressCallback(progress);
                lastProgress = progress;
            }
        }
    }

    if (frameRmsTrack.empty()) return detectedChords;

    auto percentile = [](std::vector<float> v, float p) -> float {
        if (v.empty()) return 0.0f;
        p = (std::max)(0.0f, (std::min)(1.0f, p));
        size_t idx = static_cast<size_t>(std::llround(p * static_cast<float>(v.size() - 1)));
        std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(idx), v.end());
        return v[idx];
    };

    float p05 = percentile(frameRmsTrack, 0.05f);
    float p10 = percentile(frameRmsTrack, 0.10f);
    float p25 = percentile(frameRmsTrack, 0.25f);
    float p50 = percentile(frameRmsTrack, 0.50f);
    float noise = (p05 > 0.0f) ? p05 : p10;
    float signal = (std::max)(p25, p50);
    float dyn = (std::max)(0.0f, signal - noise);
    float energyGateOn = (std::max)(0.0025f, noise + 0.32f * dyn);
    float energyGateOff = (std::max)(0.0018f, noise + 0.10f * dyn); // Lowered for better sensitivity
    float energyGate = energyGateOn;

    auto runViterbiTrack = [&](const std::vector<std::vector<std::pair<int, float>>>& candidates) -> std::vector<int> {
        const float kEps = 1e-8f;
        std::vector<int> empty;
        if (candidates.empty()) return empty;

        std::vector<std::vector<int>> states;
        std::vector<std::vector<float>> emit;
        states.reserve(candidates.size());
        emit.reserve(candidates.size());

        for (const auto& frame : candidates) {
            std::vector<int> st;
            std::vector<float> em;
            st.reserve(frame.size() + 1);
            em.reserve(frame.size() + 1);
            st.push_back(0);
            em.push_back(frame.empty() ? (-tuning.viterbiSilencePenalty) : (-tuning.viterbiSilencePenalty * 2.5f));
            float best = 0.0f;
            for (const auto& kv : frame) best = (std::max)(best, kv.second);
            for (const auto& kv : frame) {
                int p = kv.first;
                float s = kv.second;
                if (p <= 0) continue;
                float norm = s / (best + kEps);
                float e = std::log(norm + kEps) - tuning.viterbiNotePrior;
                st.push_back(p);
                em.push_back(e);
            }
            states.push_back(std::move(st));
            emit.push_back(std::move(em));
        }

        std::vector<std::vector<float>> dp(states.size());
        std::vector<std::vector<int>> back(states.size());
        dp[0].assign(states[0].size(), -1e18f);
        back[0].assign(states[0].size(), -1);
        for (size_t j = 0; j < states[0].size(); ++j) dp[0][j] = emit[0][j];

        auto transCost = [&](int a, int b) -> float {
            if (a == b) return 0.0f;
            if (a == 0 || b == 0) return tuning.viterbiSilencePenalty;
            return tuning.viterbiPitchChangePenalty * static_cast<float>(std::abs(a - b));
        };

        for (size_t t = 1; t < states.size(); ++t) {
            dp[t].assign(states[t].size(), -1e18f);
            back[t].assign(states[t].size(), -1);
            for (size_t j = 0; j < states[t].size(); ++j) {
                float bestScore = -1e18f;
                int bestPrev = -1;
                for (size_t i = 0; i < states[t - 1].size(); ++i) {
                    float score = dp[t - 1][i] - transCost(states[t - 1][i], states[t][j]) + emit[t][j];
                    if (score > bestScore) {
                        bestScore = score;
                        bestPrev = static_cast<int>(i);
                    }
                }
                dp[t][j] = bestScore;
                back[t][j] = bestPrev;
            }
        }

        int bestLast = 0;
        float bestScore = dp.back().empty() ? -1e18f : dp.back()[0];
        for (size_t j = 1; j < dp.back().size(); ++j) {
            if (dp.back()[j] > bestScore) {
                bestScore = dp.back()[j];
                bestLast = static_cast<int>(j);
            }
        }

        std::vector<int> out(states.size(), 0);
        int idx = bestLast;
        for (long long t = static_cast<long long>(states.size()) - 1; t >= 0; --t) {
            out[static_cast<size_t>(t)] = states[static_cast<size_t>(t)][static_cast<size_t>(idx)];
            idx = back[static_cast<size_t>(t)][static_cast<size_t>(idx)];
            if (idx < 0) idx = 0;
        }
        return out;
    };

    auto extractPolyPitches = [&](const int16_t* frame) -> std::vector<std::pair<int, float>> {
        if (sampleRate == 0) return {};
        std::vector<double> inputSignal(frameSize);
        for (size_t i = 0; i < frameSize; ++i) {
            float window = 0.5f - 0.5f * cosf(2.0f * M_PI * static_cast<float>(i) / static_cast<float>(frameSize - 1));
            inputSignal[i] = (static_cast<double>(frame[i]) / 32768.0) * static_cast<double>(window);
        }

        // 使用 thread_local 缓存确保每个尺寸有独立实例
        thread_local std::unordered_map<size_t, std::unique_ptr<AquilaFft>> fftCache;
        auto& fftPitch = [&]() -> AquilaFft& {
            auto it = fftCache.find(frameSize);
            if (it == fftCache.end()) {
                fftCache[frameSize] = std::make_unique<AquilaFft>(frameSize);
            }
            return *fftCache[frameSize];
        }();
        auto spectrum = fftPitch.fft(inputSignal.data());

        std::vector<double> mag(frameSize / 2, 0.0);
        for (size_t i = 1; i < frameSize / 2; ++i) {
            mag[i] = std::abs(spectrum[i]);
        }

        double effectiveMaxFreq = (std::min)(static_cast<double>(MAX_FREQ), static_cast<double>(tuning.maxFreqHz));
        size_t minBin = static_cast<size_t>(MIN_FREQ * frameSize / sampleRate);
        size_t maxBin = static_cast<size_t>(effectiveMaxFreq * frameSize / sampleRate);
        if (minBin < 1) minBin = 1;
        if (maxBin >= frameSize / 2) maxBin = frameSize / 2 - 1;
        if (maxBin <= minBin) return {};

        std::vector<double> noiseVals;
        noiseVals.reserve((maxBin > minBin) ? (maxBin - minBin + 1) : 0);
        for (size_t i = minBin; i <= maxBin; ++i) noiseVals.push_back(mag[i]);
        if (noiseVals.empty()) return {};
        size_t noiseIdx = (std::max)(static_cast<size_t>(1), noiseVals.size() / 5) - 1;
        std::nth_element(noiseVals.begin(), noiseVals.begin() + static_cast<std::ptrdiff_t>(noiseIdx), noiseVals.end());
        double noiseFloor = noiseVals[noiseIdx];
        double maxMagRange = 0.0;
        for (size_t i = minBin; i <= maxBin; ++i) {
            if (mag[i] > maxMagRange) maxMagRange = mag[i];
        }
        if (maxMagRange <= 1e-12) return {};

        double sumMag = 0.0;
        double sumLogMag = 0.0;
        size_t nFlat = 0;
        for (size_t i = minBin; i <= maxBin; ++i) {
            double mag = std::abs(spectrum[i]);
            sumMag += mag;
            sumLogMag += std::log(mag + 1e-12);
            nFlat++;
        }
        if (nFlat < 8) return {};
        double arithMean = sumMag / static_cast<double>(nFlat);
        double geoMean = std::exp(sumLogMag / static_cast<double>(nFlat));
        double flatness = (arithMean > 1e-12) ? (geoMean / arithMean) : 1.0;
        double flatnessT = 0.0;
        if (flatness > static_cast<double>(tuning.polyFlatnessMax)) {
            double denom = (std::max)(1e-9, 1.0 - static_cast<double>(tuning.polyFlatnessMax));
            flatnessT = (std::min)(1.0, (flatness - static_cast<double>(tuning.polyFlatnessMax)) / denom);
        }

        std::unordered_map<int, float> bestScoreByMidi;
        bestScoreByMidi.reserve(24);

        // HPS (Harmonic Product Spectrum) 增强
        // 使用对数域求和 (Log-HPS)，保持 log 域便于相对比较
        std::vector<double> logHps(mag.size(), -1e9);
        double maxLogHps = -1e9;
        for (size_t i = minBin; i < mag.size() / 4; ++i) {
             double val = std::log(mag[i] + 1e-12);
             if (i * 2 < mag.size()) val += std::log(mag[i * 2] + 1e-12) * 0.85;
             if (i * 3 < mag.size()) val += std::log(mag[i * 3] + 1e-12) * 0.70;
             if (i * 4 < mag.size()) val += std::log(mag[i * 4] + 1e-12) * 0.55;
             logHps[i] = val;
             if (val > maxLogHps) maxLogHps = val;
        }

        double peakThreshold = noiseFloor * static_cast<double>(tuning.polyPeakNoiseMul) * (1.0 + 1.5 * flatnessT);
        double snrMin = static_cast<double>(tuning.polyPeakSnrMin) * (1.0 + 1.0 * flatnessT);
        
        // HPS 支持阈值：使用相对于最大值的比例
        double hpsSupportThreshold = maxLogHps - 6.0; // 约 e^6 倍差值内认为有HPS支持
        
        // 扫描原始频谱峰值
        for (size_t i = minBin + 1; i + 1 <= maxBin; ++i) {
            double prevMag = mag[i - 1];
            double curMag = mag[i];
            double nextMag = mag[i + 1];
            
            // 基础过滤
            if (curMag < maxMagRange * static_cast<double>(tuning.polyPeakRelMaxMin) * 0.5) continue;
            if (curMag <= peakThreshold * 0.8) continue;
            if (curMag < prevMag || curMag < nextMag) continue;
            
            // 检查 HPS 支持：使用相对阈值
            bool hpsSupport = false;
            if (i < logHps.size() && logHps[i] > hpsSupportThreshold) hpsSupport = true;

            // 如果没有 HPS 支持且 SNR 低，则丢弃
            double snr = curMag / (noiseFloor + 1e-12);
            if (!hpsSupport && snr < snrMin) continue;

            float offset = QuadraticInterpolation(static_cast<float>(prevMag), static_cast<float>(curMag), static_cast<float>(nextMag));
            double realBin = static_cast<double>(i) + static_cast<double>(offset);
            
            double freq = realBin * static_cast<double>(sampleRate) / static_cast<double>(frameSize);
            if (freq < MIN_FREQ || freq > MAX_FREQ) continue;
            int midi = FrequencyToPitch(static_cast<float>(freq));
            if (midi <= 0) continue;

            // 评分：加权谐波和 + HPS 增益
            double harmonicSum = 0.0;
            for (int k = 1; k <= 4; ++k) {
                size_t hk = static_cast<size_t>(std::llround(realBin * static_cast<double>(k)));
                if (hk >= mag.size()) break;
                harmonicSum += mag[hk] / static_cast<double>(k);
            }

            double score = harmonicSum * (1.0 + 0.12 * snr);
            if (hpsSupport) score *= 1.8; // 增强 HPS 支持的权重

            float fscore = static_cast<float>(score);
            auto it = bestScoreByMidi.find(midi);
            if (it == bestScoreByMidi.end()) bestScoreByMidi.emplace(midi, fscore);
            else if (fscore > it->second) it->second = fscore;
        }

        std::vector<std::pair<int, float>> out;
        out.reserve(bestScoreByMidi.size());
        for (const auto& kv : bestScoreByMidi) out.push_back({ kv.first, kv.second });
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        if (out.size() > static_cast<size_t>((std::max)(1, tuning.polyMaxNotes))) out.resize(static_cast<size_t>((std::max)(1, tuning.polyMaxNotes)));
        return out;
    };

    auto estimateFreqFromSpectrum = [&](const int16_t* frame) -> float {
        auto cands = extractPolyPitches(frame);
        if (cands.empty()) return 0.0f;
        float bestMag = -1.0f;
        int bestMidi = 0;
        for (const auto& kv : cands) {
            if (kv.second > bestMag) {
                bestMag = kv.second;
                bestMidi = kv.first;
            }
        }
        if (bestMidi <= 0) return 0.0f;
        float freq = 440.0f * std::pow(2.0f, (static_cast<float>(bestMidi) - 69.0f) / 12.0f);
        if (freq > tuning.maxFreqHz) return 0.0f;
        return freq;
    };

    std::vector<int> midiTrack;
    std::vector<int> low1Track;
    std::vector<int> low2Track;
    std::vector<int> high1Track;
    std::vector<int> high2Track;
    std::vector<std::vector<std::pair<int, float>>> lowCandidates;
    std::vector<std::vector<std::pair<int, float>>> highCandidates;
    std::vector<uint8_t> voicedTrack;
    midiTrack.reserve(frameRmsTrack.size());
    voicedTrack.reserve(frameRmsTrack.size());
    if (tuning.polyphonic) {
        low1Track.reserve(frameRmsTrack.size());
        low2Track.reserve(frameRmsTrack.size());
        high1Track.reserve(frameRmsTrack.size());
        high2Track.reserve(frameRmsTrack.size());
        if (tuning.viterbiEnabled) {
            lowCandidates.reserve(frameRmsTrack.size());
            highCandidates.reserve(frameRmsTrack.size());
        }
    }

    bool voiced = false;
    int lastMidiHangover = 0;
    int hangoverLeft = 0;
    for (size_t i = 0; i < frameRmsTrack.size(); ++i) {
        size_t startSample = i * hopSize;
        int midi = 0;
        int low1 = 0;
        int low2 = 0;
        int high1 = 0;
        int high2 = 0;
        float rms = frameRmsTrack[i];
        if (voiced) {
            if (rms <= energyGateOff) voiced = false;
        } else {
            if (rms >= energyGateOn) voiced = true;
        }
        if (voiced) {
            if (tuning.polyphonic) {
                auto cands = extractPolyPitches(pcmData.data() + startSample);
                float low1Score = 0.0f, low2Score = 0.0f, high1Score = 0.0f, high2Score = 0.0f;
                auto isConsonant = [&](int a, int b) -> bool {
                    int diff = std::abs(a - b);
                    if (diff > tuning.polySecondMaxInterval) return false;
                    int m = diff % 12;
                    return m == 0 || m == 3 || m == 4 || m == 7 || m == 8 || m == 9;
                };
                for (const auto& kv : cands) {
                    int p = kv.first;
                    float score = kv.second;
                    if (p < tuning.polySplitPitch) {
                        if (low1 == 0) {
                            low1 = p;
                            low1Score = score;
                        } else if (tuning.polyEnableSecondVoice && low2 == 0 && p != low1 &&
                            score >= low1Score * tuning.polySecondMinScoreRatio &&
                            (!tuning.polySecondConsonantOnly || isConsonant(low1, p))) {
                            low2 = p;
                            low2Score = score;
                        }
                    } else {
                        if (high1 == 0) {
                            high1 = p;
                            high1Score = score;
                        } else if (tuning.polyEnableSecondVoice && high2 == 0 && p != high1 &&
                            score >= high1Score * tuning.polySecondMinScoreRatio &&
                            (!tuning.polySecondConsonantOnly || isConsonant(high1, p))) {
                            high2 = p;
                            high2Score = score;
                        }
                    }
                    if (tuning.polyEnableSecondVoice) {
                        if (low1 && low2 && high1 && high2) break;
                    } else {
                        if (low1 && high1) break;
                    }
                }
                if (tuning.viterbiEnabled) {
                    std::vector<std::pair<int, float>> low;
                    std::vector<std::pair<int, float>> high;
                    low.reserve(static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame));
                    high.reserve(static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame));
                    for (const auto& kv : cands) {
                        if (kv.first < tuning.polySplitPitch) low.push_back(kv);
                        else high.push_back(kv);
                        if (low.size() >= static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame) &&
                            high.size() >= static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame)) break;
                    }
                    if (low.size() > static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame)) low.resize(static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame));
                    if (high.size() > static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame)) high.resize(static_cast<size_t>(tuning.viterbiMaxCandidatesPerFrame));
                    lowCandidates.push_back(std::move(low));
                    highCandidates.push_back(std::move(high));
                }
                midi = (high1 > 0) ? high1 : low1;
                if (cands.size() <= 1) {
                    float yinConf = 0.0f;
                    float pitchFreq = GetFundamentalFrequency(pcmData.data() + startSample, frameSize, sampleRate, &yinConf);
                    if (pitchFreq > tuning.maxFreqHz) pitchFreq = 0.0f;
                    int yinPitch = FrequencyToPitch(pitchFreq);
                    if (yinPitch > 0 && yinConf >= tuning.pitchMinConfidence) {
                        if (yinPitch >= tuning.polySplitPitch) {
                            high1 = yinPitch;
                        } else {
                            low1 = yinPitch;
                        }
                        midi = yinPitch;
                    }
                }
                if (midi == 0) {
                    float yinConf = 0.0f;
                    float pitchFreq = GetFundamentalFrequency(pcmData.data() + startSample, frameSize, sampleRate, &yinConf);
                    if (pitchFreq > tuning.maxFreqHz) pitchFreq = 0.0f;
                    int p = FrequencyToPitch(pitchFreq);
                    float minConf = tuning.pitchMinConfidence;
                    if (rms >= energyGateOn * 1.35f) minConf = (std::max)(0.0f, minConf - 0.15f);
                    if (p > 0 && yinConf >= minConf) midi = p;
                    else {
                        float specFreq = estimateFreqFromSpectrum(pcmData.data() + startSample);
                        int sp = FrequencyToPitch(specFreq);
                        bool allowJump = (lastMidiHangover == 0);
                        bool withinOctave = (lastMidiHangover > 0) ? (std::abs(sp - lastMidiHangover) <= 12) : true;
                        if (sp > 0 && rms >= energyGateOn * 1.05f && (allowJump || withinOctave)) midi = sp;
                    }
                }
            } else {
                float yinConf = 0.0f;
                float pitchFreq = GetFundamentalFrequency(pcmData.data() + startSample, frameSize, sampleRate, &yinConf);
                if (pitchFreq > tuning.maxFreqHz) pitchFreq = 0.0f;
                int p = FrequencyToPitch(pitchFreq);
                float minConf = tuning.pitchMinConfidence;
                if (rms >= energyGateOn * 1.35f) minConf = (std::max)(0.0f, minConf - 0.15f);
                if (p > 0 && yinConf >= minConf) midi = p;
                else {
                    float specFreq = estimateFreqFromSpectrum(pcmData.data() + startSample);
                    int sp = FrequencyToPitch(specFreq);
                    bool allowJump = (lastMidiHangover == 0);
                    bool withinOctave = (lastMidiHangover > 0) ? (std::abs(sp - lastMidiHangover) <= 12) : true;
                    if (sp > 0 && rms >= energyGateOn * 1.05f && (allowJump || withinOctave)) midi = sp;
                }
            }
        }

        if (voiced) {
            if (midi > 0) {
                lastMidiHangover = midi;
                hangoverLeft = tuning.pitchHangoverFrames;
            } else if (lastMidiHangover > 0 && hangoverLeft > 0) {
                midi = lastMidiHangover;
                hangoverLeft--;
            } else {
                hangoverLeft = 0;
            }
        } else {
            hangoverLeft = 0;
            lastMidiHangover = 0;
        }
        midiTrack.push_back(midi);
        voicedTrack.push_back(static_cast<uint8_t>(voiced ? 1 : 0));
        if (tuning.polyphonic) {
            low1Track.push_back(low1);
            low2Track.push_back(low2);
            high1Track.push_back(high1);
            high2Track.push_back(high2);
            if (tuning.viterbiEnabled && !voiced) {
                lowCandidates.push_back({});
                highCandidates.push_back({});
            }
        }

        if (progressCallback) {
            int progress = 20 + static_cast<int>(i * 50 / (frameRmsTrack.size() > 0 ? frameRmsTrack.size() : 1));
            if (progress > lastProgress) {
                progressCallback(progress);
                lastProgress = progress;
            }
        }
    }

    if (midiTrack.empty()) return detectedChords;

    // Helper to fill short gaps of 0s with the surrounding value if they match
    auto fillGaps = [&](std::vector<int>& track, int maxGap) {
        if (track.empty()) return;
        int lastVal = 0;
        size_t lastValEnd = 0;
        
        for (size_t i = 0; i < track.size(); ++i) {
            if (track[i] != 0) {
                if (track[i] == lastVal) {
                    size_t gap = i - lastValEnd;
                    if (gap > 0 && gap <= static_cast<size_t>(maxGap)) {
                        for (size_t k = lastValEnd; k < i; ++k) {
                            track[k] = lastVal;
                        }
                    }
                }
                lastVal = track[i];
                lastValEnd = i + 1;
            }
        }
    };

    // Apply Gap Filling (Hysteresis) before filtering
    // 8 frames @ 1024 hop ~ 180ms - 增强填补能力，防止长音断裂
    const int gapFillFrames = 8; 
    fillGaps(midiTrack, gapFillFrames);
    if (tuning.polyphonic) {
        fillGaps(low1Track, gapFillFrames);
        fillGaps(low2Track, gapFillFrames);
        fillGaps(high1Track, gapFillFrames);
        fillGaps(high2Track, gapFillFrames);
    }

    const int medianFilterSize = 5; // Reduced from 7 to preserve more note detail
    const int medianMargin = medianFilterSize / 2;
    auto medianFilterNonZero = [&](const std::vector<int>& track) -> std::vector<int> {
        std::vector<int> filtered = track;
        if (track.size() >= static_cast<size_t>(medianFilterSize)) {
            for (size_t i = medianMargin; i < track.size() - medianMargin; ++i) {
                std::vector<int> window;
                window.reserve(medianFilterSize);
                for (int j = -medianMargin; j <= medianMargin; ++j) {
                    int v = track[i + j];
                    if (v > 0) window.push_back(v);
                }
                if (window.empty()) filtered[i] = 0;
                else {
                    std::sort(window.begin(), window.end());
                    filtered[i] = window[window.size() / 2];
                }
            }
        }
        return filtered;
    };

    auto stableFilter = [&](const std::vector<int>& track) -> std::vector<int> {
        std::vector<int> stableOut;
        stableOut.reserve(track.size());
        int stable = 0;
        int candidate = 0;
        int candidateCount = 0;
        auto neededFor = [&](int stablePitch, int candPitch) -> int {
            if (stablePitch == 0 && candPitch > 0) return (std::max)(1, tuning.pitchOnsetConfirmFrames);
            if (stablePitch > 0 && candPitch == 0) return (std::max)(1, tuning.pitchOffConfirmFrames);
            return (std::max)(1, tuning.pitchChangeConfirmFrames);
        };
        for (size_t i = 0; i < track.size(); ++i) {
            int v = track[i];
            if (v == stable) {
                candidate = 0;
                candidateCount = 0;
            } else if (v == candidate) {
                candidateCount++;
                int needed = neededFor(stable, v);
                if (candidateCount >= needed) {
                    stable = candidate;
                    candidate = 0;
                    candidateCount = 0;
                }
            } else {
                candidate = v;
                candidateCount = 1;
            }
            stableOut.push_back(stable);
        }
        return stableOut;
    };

    std::vector<int> midiStable = stableFilter(medianFilterNonZero(midiTrack));
    std::vector<int> lowStable;
    std::vector<int> highStable;
    std::vector<int> low2Stable;
    std::vector<int> high2Stable;
    if (tuning.polyphonic) {
        if (tuning.viterbiEnabled && lowCandidates.size() == midiStable.size() && highCandidates.size() == midiStable.size()) {
            low1Track = runViterbiTrack(lowCandidates);
            high1Track = runViterbiTrack(highCandidates);
        }
        std::vector<int> low1Stable = stableFilter(medianFilterNonZero(low1Track));
        std::vector<int> low2StableLocal = stableFilter(medianFilterNonZero(low2Track));
        std::vector<int> high1Stable = stableFilter(medianFilterNonZero(high1Track));
        std::vector<int> high2StableLocal = stableFilter(medianFilterNonZero(high2Track));

        if (low1Stable.size() != midiStable.size()) low1Stable.assign(midiStable.size(), 0);
        if (low2StableLocal.size() != midiStable.size()) low2StableLocal.assign(midiStable.size(), 0);
        if (high1Stable.size() != midiStable.size()) high1Stable.assign(midiStable.size(), 0);
        if (high2StableLocal.size() != midiStable.size()) high2StableLocal.assign(midiStable.size(), 0);

        lowStable = std::move(low1Stable);
        highStable = std::move(high1Stable);
        low2Stable = std::move(low2StableLocal);
        high2Stable = std::move(high2StableLocal);
    }

    auto detectOnsetsWithStrength = [&]() -> std::vector<std::pair<float, float>> {
        std::vector<std::pair<float, float>> out;
        const size_t hopOdf = FFT_SIZE_ONSET / 2;
        std::vector<float> flux = ComputeODF(pcmData, sampleRate, hopOdf);
        if (flux.size() < 8 || sampleRate == 0) return out;

        int bpmHint = bpmToUse;
        if (bpmHint < 40) bpmHint = 40;
        if (bpmHint > 250) bpmHint = 250;
        float secondsPerBeat = 60.0f / static_cast<float>(bpmHint);
        float debounceSec = (std::max)(tuning.onsetDebounceMinSec, (std::min)(tuning.onsetDebounceMaxSec, secondsPerBeat * tuning.onsetDebounceBeatFraction));

        for (size_t i = 2; i + 2 < flux.size(); ++i) {
            size_t pitchFrame = static_cast<size_t>(std::llround(static_cast<double>((i + 1) * hopOdf) / static_cast<double>(hopSize)));
            if (pitchFrame < frameRmsTrack.size()) {
                if (frameRmsTrack[pitchFrame] < energyGateOff * 0.70f) continue;
            }
            float v = flux[i];
            if (v < tuning.onsetMinPeak) continue;

            size_t start = (i >= 3) ? i - 3 : 0;
            size_t end = (std::min)(i + 3, flux.size() - 1);
            std::vector<float> window;
            window.reserve(end - start + 1);
            for (size_t j = start; j <= end; ++j) window.push_back(flux[j]);
            std::sort(window.begin(), window.end());
            float median = window[window.size() / 2];

            std::vector<float> dev;
            dev.reserve(window.size());
            for (float x : window) dev.push_back(std::abs(x - median));
            std::nth_element(dev.begin(), dev.begin() + (dev.size() / 2), dev.end());
            float mad = dev[dev.size() / 2];

            float thr = median + (std::max)(tuning.onsetMinBase, mad * tuning.onsetMadK);
            if (v <= thr) continue;
            float prev = flux[i - 1];
            float next = flux[i + 1];
            if (v < prev || v < next) continue;
            if (v == prev && v == next) continue;

            float time = static_cast<float>((i + 1) * hopOdf) / static_cast<float>(sampleRate);
            if (out.empty() || time - out.back().first > debounceSec) {
                out.push_back({ time, v });
            }
        }
        return out;
    };

    std::vector<std::pair<float, float>> onsetTimesWithStrength = detectOnsetsWithStrength();
    TryDumpDetectionCsv(tuning, sampleRate, hopSize, frameRmsTrack, energyGateOn, energyGateOff, midiTrack, midiStable, onsetTimesWithStrength);
    std::vector<size_t> onsetBoundaries;
    onsetBoundaries.reserve(onsetTimesWithStrength.size() + 2);
    std::unordered_map<size_t, float> onsetStrengthByFrame;
    onsetStrengthByFrame.reserve(onsetTimesWithStrength.size() * 2 + 8);
    onsetBoundaries.push_back(0);
    for (const auto& kv : onsetTimesWithStrength) {
        float t = kv.first;
        float strength = kv.second;
        if (t < 0.0f) continue;
        size_t f = static_cast<size_t>(std::llround(static_cast<double>(t) * sampleRate / hopSize));
        if (f > 0 && f < midiStable.size()) {
            onsetBoundaries.push_back(f);
            auto it = onsetStrengthByFrame.find(f);
            if (it == onsetStrengthByFrame.end()) {
                onsetStrengthByFrame.emplace(f, strength);
            } else if (strength > it->second) {
                it->second = strength;
            }
        }
    }
    onsetBoundaries.push_back(midiStable.size());
    std::sort(onsetBoundaries.begin(), onsetBoundaries.end());
    onsetBoundaries.erase(std::unique(onsetBoundaries.begin(), onsetBoundaries.end()), onsetBoundaries.end());
    onsetBoundaries.erase(std::remove_if(onsetBoundaries.begin(), onsetBoundaries.end(), [&](size_t f) {
        return f > midiStable.size();
    }), onsetBoundaries.end());

    std::vector<size_t> pitchBoundaries;
    pitchBoundaries.reserve(midiStable.size() / 8 + 2);
    pitchBoundaries.push_back(0);
    for (size_t i = 1; i < midiStable.size(); ++i) {
        bool changed = (midiStable[i] != midiStable[i - 1]);
        if (tuning.polyphonic) {
            changed = changed || (lowStable[i] != lowStable[i - 1]) || (highStable[i] != highStable[i - 1]) ||
                (low2Stable[i] != low2Stable[i - 1]) || (high2Stable[i] != high2Stable[i - 1]);
        }
        if (changed) pitchBoundaries.push_back(i);
    }
    pitchBoundaries.push_back(midiStable.size());
    std::sort(pitchBoundaries.begin(), pitchBoundaries.end());
    pitchBoundaries.erase(std::unique(pitchBoundaries.begin(), pitchBoundaries.end()), pitchBoundaries.end());

    std::vector<size_t> energyBoundaries;
    std::unordered_set<size_t> energyBoundarySet;
    if (tuning.polyphonic && !frameRmsTrack.empty()) {
        energyBoundaries.reserve(frameRmsTrack.size() / 8 + 2);
        energyBoundaries.push_back(0);
        float minDelta = tuning.hardSplitEnergyDelta * 0.90f;
        const size_t w = 4;
        for (size_t i = w; i + w < frameRmsTrack.size(); ++i) {
            if (frameRmsTrack[i] < energyGateOff * 0.70f) continue;

            float pre = 0.0f;
            float post = 0.0f;
            for (size_t k = 0; k < w; ++k) {
                pre += frameRmsTrack[i - w + k];
                post += frameRmsTrack[i + k];
            }
            pre /= static_cast<float>(w);
            post /= static_cast<float>(w);

            float denom = (std::max)(1e-6f, (std::max)(pre, post));
            float d = std::abs(post - pre) / denom;
            if (d < minDelta) continue;
            if (post <= pre) continue;

            if (i < midiStable.size()) energyBoundaries.push_back(i);
        }
        energyBoundaries.push_back(midiStable.size());
        std::sort(energyBoundaries.begin(), energyBoundaries.end());
        energyBoundaries.erase(std::unique(energyBoundaries.begin(), energyBoundaries.end()), energyBoundaries.end());
        energyBoundarySet.reserve(energyBoundaries.size() * 2 + 8);
        for (size_t b : energyBoundaries) {
            if (b == 0 || b == midiStable.size()) continue;
            energyBoundarySet.insert(b);
        }
    }

    std::vector<size_t> boundaries = onsetBoundaries;
    if (tuning.polyphonic && energyBoundaries.size() >= 2) {
        boundaries.insert(boundaries.end(), energyBoundaries.begin(), energyBoundaries.end());
        std::sort(boundaries.begin(), boundaries.end());
        boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    }
    if (boundaries.size() < 2) boundaries = pitchBoundaries;
    if (boundaries.size() < 2) return detectedChords;

    std::unordered_set<size_t> onsetBoundarySet;
    std::unordered_map<size_t, float> onsetBoundaryStrength;
    {
        const float quantGrid[] = { 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f };
        auto nearestGrid = [&](float beats) -> float {
            float best = quantGrid[0];
            float bestDiff = std::abs(beats - best);
            for (float g : quantGrid) {
                float d = std::abs(beats - g);
                if (d < bestDiff) {
                    bestDiff = d;
                    best = g;
                }
            }
            return best;
        };

        auto scoreBpm = [&](int candidateBpm) -> float {
            if (candidateBpm <= 0) return 1e9f;
            float sum = 0.0f;
            int count = 0;
            for (size_t b = 0; b + 1 < boundaries.size(); ++b) {
                size_t startFrame = boundaries[b];
                size_t endFrame = boundaries[b + 1];
                if (endFrame <= startFrame) continue;
                float durationSec = static_cast<float>(endFrame - startFrame) * hopSize / static_cast<float>(sampleRate);
                if (durationSec <= 0.0f) continue;
                float beats = durationSec * static_cast<float>(candidateBpm) / 60.0f;
                if (beats <= 0.0f) continue;
                float q = nearestGrid(beats);
                sum += std::abs(beats - q);
                count++;
            }
            if (count == 0) return 1e9f;
            return sum / static_cast<float>(count);
        };

        std::vector<int> candidates;
        candidates.reserve(3);
        candidates.push_back(bpmToUse);
        if (bpmToUse * 2 <= 250) candidates.push_back(bpmToUse * 2);
        if (bpmToUse / 2 >= 40) candidates.push_back(bpmToUse / 2);
        std::sort(candidates.begin(), candidates.end());
        candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());

        int bestBpm = bpmToUse;
        float bestScore = scoreBpm(bestBpm);
        for (int cand : candidates) {
            float s = scoreBpm(cand);
            if (s < bestScore - 1e-6f) {
                bestScore = s;
                bestBpm = cand;
            } else if (std::abs(s - bestScore) <= 1e-6f) {
                if (std::abs(cand - bpmToUse) < std::abs(bestBpm - bpmToUse)) bestBpm = cand;
            }
        }
        bpmToUse = bestBpm;
    }

    std::vector<double> beatTimesSec = estimateBeatTimesSecFromOdf(bpmToUse);
    double fallbackPeriodSec = 60.0 / static_cast<double>(bpmToUse);
    double beatPeriodSec = fallbackPeriodSec;
    if (beatTimesSec.size() >= 2) {
        std::vector<double> diffs;
        diffs.reserve(beatTimesSec.size() - 1);
        for (size_t i = 1; i < beatTimesSec.size(); ++i) {
            double d = beatTimesSec[i] - beatTimesSec[i - 1];
            if (d > 0.0) diffs.push_back(d);
        }
        double med = MedianOfSorted(diffs);
        if (med > 0.0) beatPeriodSec = med;
    }

    auto secToBeat = [&](double sec) -> double {
        if (beatTimesSec.size() < 2) return sec / fallbackPeriodSec;
        if (sec <= beatTimesSec.front()) return (sec - beatTimesSec.front()) / beatPeriodSec;
        if (sec >= beatTimesSec.back()) return (static_cast<double>(beatTimesSec.size() - 1)) + (sec - beatTimesSec.back()) / beatPeriodSec;
        auto it = std::upper_bound(beatTimesSec.begin(), beatTimesSec.end(), sec);
        size_t idx = static_cast<size_t>(it - beatTimesSec.begin());
        if (idx == 0) return (sec - beatTimesSec.front()) / beatPeriodSec;
        double t0 = beatTimesSec[idx - 1];
        double t1 = beatTimesSec[idx];
        double frac = (t1 > t0) ? (sec - t0) / (t1 - t0) : 0.0;
        return static_cast<double>(idx - 1) + ClampDouble(frac, 0.0, 1.0);
    };

    auto beatToSec = [&](double beat) -> double {
        if (beatTimesSec.size() < 2) return beat * fallbackPeriodSec;
        if (beat <= 0.0) return beatTimesSec.front() + beat * beatPeriodSec;
        double lastBeat = static_cast<double>(beatTimesSec.size() - 1);
        if (beat >= lastBeat) return beatTimesSec.back() + (beat - lastBeat) * beatPeriodSec;
        double iBeatF = std::floor(beat);
        size_t iBeat = static_cast<size_t>(iBeatF);
        double frac = beat - iBeatF;
        double t0 = beatTimesSec[iBeat];
        double t1 = beatTimesSec[iBeat + 1];
        return t0 + ClampDouble(frac, 0.0, 1.0) * (t1 - t0);
    };

    {
        auto windowRmsAtSample = [&](size_t startSample, size_t window) -> float {
            if (pcmData.empty() || window == 0) return 0.0f;
            if (startSample >= pcmData.size()) return 0.0f;
            size_t endSample = startSample + window;
            if (endSample > pcmData.size()) endSample = pcmData.size();
            double sumSq = 0.0;
            size_t n = 0;
            for (size_t i = startSample; i < endSample; ++i) {
                double s = static_cast<double>(pcmData[i]) / 32768.0;
                sumSq += s * s;
                n++;
            }
            if (n == 0) return 0.0f;
            return static_cast<float>(std::sqrt(sumSq / static_cast<double>(n)));
        };

        float secondsPerBeat = 60.0f / static_cast<float>(bpmToUse);
        float minIntervalSec = (std::max)(tuning.boundaryMinIntervalSec, secondsPerBeat * tuning.boundaryMinIntervalBeatFraction);
        size_t minIntervalFrames = static_cast<size_t>(std::llround(static_cast<double>(minIntervalSec) * sampleRate / hopSize));
        if (minIntervalFrames < 1) minIntervalFrames = 1;

        float maxShiftSec = (std::min)(0.10f, secondsPerBeat / 8.0f);
        size_t maxShiftFrames = static_cast<size_t>(std::llround(static_cast<double>(maxShiftSec) * sampleRate / hopSize));
        if (maxShiftFrames < 1) maxShiftFrames = 1;

        const float gridStepBeats = tuning.gridStepBeats;
        double bestPhase = 0.0;
        {
            double bestCost = 1e18;
            const int phaseSteps = 8;
            for (int p = 0; p < phaseSteps; ++p) {
                double phase = static_cast<double>(p) * (static_cast<double>(gridStepBeats) / static_cast<double>(phaseSteps));
                double cost = 0.0;
                int count = 0;
                for (size_t bi = 1; bi + 1 < boundaries.size(); ++bi) {
                    double sec = static_cast<double>(boundaries[bi]) * static_cast<double>(hopSize) / static_cast<double>(sampleRate);
                    double beat = secToBeat(sec);
                    double snapped = std::round((beat - phase) / static_cast<double>(gridStepBeats)) * static_cast<double>(gridStepBeats) + phase;
                    cost += std::abs(beat - snapped);
                    count++;
                }
                if (count > 0) cost /= static_cast<double>(count);
                if (cost < bestCost) {
                    bestCost = cost;
                    bestPhase = phase;
                }
            }
        }

        std::vector<size_t> filtered;
        filtered.reserve(boundaries.size());
        filtered.push_back(0);
        size_t lastKept = 0;

        auto energyDeltaAtFrameLocal = [&](size_t f) -> float {
            if (frameRmsTrack.empty()) return 0.0f;
            if (f >= frameRmsTrack.size()) f = frameRmsTrack.size() - 1;
            size_t preStart = (f >= 2) ? (f - 2) : 0;
            size_t preEnd = f;
            size_t postStart = f;
            size_t postEnd = (std::min)(frameRmsTrack.size(), f + 2);

            float pre = 0.0f;
            size_t preN = 0;
            for (size_t i = preStart; i < preEnd; ++i) {
                pre += frameRmsTrack[i];
                preN++;
            }
            if (preN > 0) pre /= static_cast<float>(preN);

            float post = 0.0f;
            size_t postN = 0;
            for (size_t i = postStart; i < postEnd; ++i) {
                post += frameRmsTrack[i];
                postN++;
            }
            if (postN > 0) post /= static_cast<float>(postN);

            float denom = (std::max)(1e-6f, (std::max)(pre, post));
            return std::abs(post - pre) / denom;
        };

        for (size_t i = 1; i + 1 < boundaries.size(); ++i) {
            size_t f = boundaries[i];
            if (f <= lastKept) continue;
            if (f - lastKept < minIntervalFrames) continue;

            size_t sampleAt = f * hopSize;
            float onsetRms = windowRmsAtSample(sampleAt, (std::min)(static_cast<size_t>(2048), pcmData.size() - (std::min)(sampleAt, pcmData.size())));
            if (onsetRms < energyGateOff * 0.8f) continue;

            float onsetStrength = 0.0f;
            auto itStrength = onsetStrengthByFrame.find(f);
            if (itStrength != onsetStrengthByFrame.end()) onsetStrength = itStrength->second;
            float eDelta = energyDeltaAtFrameLocal(f);
            bool hasOnsetEvidence = (onsetStrength >= tuning.onsetMinPeak) || (eDelta >= tuning.hardSplitEnergyDelta * 0.85f);
            if (!hasOnsetEvidence) continue;

            double sec = static_cast<double>(f) * static_cast<double>(hopSize) / static_cast<double>(sampleRate);
            double beat = secToBeat(sec);
            double snappedBeat = std::round((beat - bestPhase) / static_cast<double>(gridStepBeats)) * static_cast<double>(gridStepBeats) + bestPhase;
            double snappedSec = beatToSec(snappedBeat);
            long long snappedFrameSigned = static_cast<long long>(std::llround(snappedSec * sampleRate / hopSize));
            if (snappedFrameSigned < 0) snappedFrameSigned = 0;
            size_t snappedFrame = static_cast<size_t>(snappedFrameSigned);
            if (snappedFrame > midiStable.size()) snappedFrame = midiStable.size();

            size_t chosen = f;
            if (snappedFrame > lastKept && std::llabs(static_cast<long long>(snappedFrame) - static_cast<long long>(f)) <= static_cast<long long>(maxShiftFrames)) {
                chosen = snappedFrame;
            }

            if (chosen <= lastKept) continue;
            filtered.push_back(chosen);
            lastKept = chosen;

            auto it2 = onsetBoundaryStrength.find(chosen);
            if (it2 == onsetBoundaryStrength.end()) {
                onsetBoundaryStrength.emplace(chosen, onsetStrength);
            } else if (onsetStrength > it2->second) {
                it2->second = onsetStrength;
            }
        }

        if (filtered.back() != midiStable.size()) filtered.push_back(midiStable.size());
        std::sort(filtered.begin(), filtered.end());
        filtered.erase(std::unique(filtered.begin(), filtered.end()), filtered.end());

        onsetBoundarySet.reserve(filtered.size() * 2 + 8);
        for (size_t f : filtered) onsetBoundarySet.insert(f);

        std::vector<size_t> snappedPitch;
        snappedPitch.reserve(pitchBoundaries.size());
        snappedPitch.push_back(0);
        size_t lastKeptPitch = 0;
        for (size_t i = 1; i + 1 < pitchBoundaries.size(); ++i) {
            size_t f = pitchBoundaries[i];
            if (f <= lastKeptPitch) continue;
            if (f - lastKeptPitch < minIntervalFrames) continue;

            double sec = static_cast<double>(f) * static_cast<double>(hopSize) / static_cast<double>(sampleRate);
            double beat = secToBeat(sec);
            double snappedBeat = std::round((beat - bestPhase) / static_cast<double>(gridStepBeats)) * static_cast<double>(gridStepBeats) + bestPhase;
            double snappedSec = beatToSec(snappedBeat);
            long long snappedFrameSigned = static_cast<long long>(std::llround(snappedSec * sampleRate / hopSize));
            if (snappedFrameSigned < 0) snappedFrameSigned = 0;
            size_t snappedFrame = static_cast<size_t>(snappedFrameSigned);
            if (snappedFrame > midiStable.size()) snappedFrame = midiStable.size();

            size_t chosen = f;
            bool allowSnapPitch = !(tuning.polyphonic && tuning.gridStepBeats <= 0.125f);
            if (allowSnapPitch && snappedFrame > lastKeptPitch && std::llabs(static_cast<long long>(snappedFrame) - static_cast<long long>(f)) <= static_cast<long long>(maxShiftFrames)) chosen = snappedFrame;
            if (chosen <= lastKeptPitch) chosen = f;
            if (chosen <= lastKeptPitch) continue;
            snappedPitch.push_back(chosen);
            lastKeptPitch = chosen;
        }
        if (snappedPitch.back() != midiStable.size()) snappedPitch.push_back(midiStable.size());
        std::sort(snappedPitch.begin(), snappedPitch.end());
        snappedPitch.erase(std::unique(snappedPitch.begin(), snappedPitch.end()), snappedPitch.end());

        std::vector<size_t> merged;
        merged.reserve(filtered.size() + snappedPitch.size());
        merged.insert(merged.end(), filtered.begin(), filtered.end());
        merged.insert(merged.end(), snappedPitch.begin(), snappedPitch.end());
        std::sort(merged.begin(), merged.end());
        merged.erase(std::unique(merged.begin(), merged.end()), merged.end());

        boundaries = std::move(merged);
        if (boundaries.size() >= 3) {
            std::vector<size_t> cleaned;
            cleaned.reserve(boundaries.size());
            cleaned.push_back(0);
            size_t last = 0;
            for (size_t i = 1; i < boundaries.size(); ++i) {
                size_t f = boundaries[i];
                if (f == 0) continue;
                if (f != midiStable.size() && f - last < minIntervalFrames) continue;
                if (f <= last) continue;
                cleaned.push_back(f);
                last = f;
            }
            if (cleaned.back() != midiStable.size()) cleaned.push_back(midiStable.size());
            boundaries = std::move(cleaned);
        }
        if (boundaries.size() < 2) return detectedChords;
    }

    auto bestOctaveAdjusted = [](int midi, int prev) -> int {
        if (midi <= 0 || prev <= 0) return midi;
        int rawDiff = std::abs(midi - prev);
        if (rawDiff >= 19) return midi;

        int best = midi;
        int bestDiff = rawDiff;
        int up = midi + 12;
        int down = midi - 12;
        if (up <= 127 && std::abs(up - prev) < bestDiff) {
            best = up;
            bestDiff = std::abs(up - prev);
        }
        if (down >= 0 && std::abs(down - prev) < bestDiff) {
            best = down;
        }
        return best;
    };

    int lastMidi = 0;
    int lastLowMidi = 0;
    int lastLow2Midi = 0;
    int lastHighMidi = 0;
    int lastHigh2Midi = 0;
    const float beatsPerMeasure = 4.0f;
    float accumulatedBeats = 0.0f;

    std::vector<size_t> segmentStarts;
    segmentStarts.reserve(boundaries.size());
    for (size_t b = 0; b + 1 < boundaries.size(); ++b) {
        size_t startFrame = boundaries[b];
        size_t endFrame = boundaries[b + 1];
        if (endFrame <= startFrame) continue;

        float durationSec = static_cast<float>(endFrame - startFrame) * hopSize / static_cast<float>(sampleRate);
        if (durationSec <= 0.0f) continue;
        double startSec = static_cast<double>(startFrame) * static_cast<double>(hopSize) / static_cast<double>(sampleRate);
        double endSec = static_cast<double>(endFrame) * static_cast<double>(hopSize) / static_cast<double>(sampleRate);
        float durationBeats = static_cast<float>(secToBeat(endSec) - secToBeat(startSec));
        if (durationBeats <= 0.0f) continue;

        std::map<int, int> counts;
        std::map<int, int> countsLow;
        std::map<int, int> countsLow2;
        std::map<int, int> countsHigh;
        std::map<int, int> countsHigh2;
        int totalFrames = static_cast<int>(endFrame - startFrame);
        float segRmsSum = 0.0f;
        int segRmsN = 0;
        for (size_t i = startFrame; i < endFrame; ++i) {
            int m = midiStable[i];
            if (m > 0) counts[m]++;
            if (tuning.polyphonic) {
                int lo = lowStable[i];
                int hi = highStable[i];
                if (lo > 0) countsLow[lo]++;
                if (hi > 0) countsHigh[hi]++;
                if (tuning.polyEnableSecondVoice) {
                    int lo2 = low2Stable[i];
                    int hi2 = high2Stable[i];
                    if (lo2 > 0) countsLow2[lo2]++;
                    if (hi2 > 0) countsHigh2[hi2]++;
                }
            }
            if (i < frameRmsTrack.size()) {
                segRmsSum += frameRmsTrack[i];
                segRmsN++;
            }
        }

        auto chooseMode = [&](const std::map<int, int>& cts, int& outCount) -> int {
            int chosen = 0;
            int best = 0;
            for (const auto& kv : cts) {
                if (kv.second > best) {
                    best = kv.second;
                    chosen = kv.first;
                }
            }
            outCount = best;
            return chosen;
        };

        int bestCount = 0;
        int chosenMidi = chooseMode(counts, bestCount);

        int bestCountLow = 0;
        int bestCountHigh = 0;
        int chosenLow = tuning.polyphonic ? chooseMode(countsLow, bestCountLow) : 0;
        int chosenHigh = tuning.polyphonic ? chooseMode(countsHigh, bestCountHigh) : 0;
        int bestCountLow2 = 0;
        int bestCountHigh2 = 0;
        int chosenLow2 = (tuning.polyphonic && tuning.polyEnableSecondVoice) ? chooseMode(countsLow2, bestCountLow2) : 0;
        int chosenHigh2 = (tuning.polyphonic && tuning.polyEnableSecondVoice) ? chooseMode(countsHigh2, bestCountHigh2) : 0;

        int minCount = (std::max)(1, totalFrames / 5);
        float segRmsMean = (segRmsN > 0) ? (segRmsSum / static_cast<float>(segRmsN)) : 0.0f;
        bool loudEnough = (segRmsMean >= energyGateOff * tuning.noteMinRmsFactor) || (durationSec >= tuning.noteLongSec);
        float startOnsetStrength = 0.0f;
        auto itStartOnset = onsetBoundaryStrength.find(startFrame);
        if (itStartOnset != onsetBoundaryStrength.end()) startOnsetStrength = itStartOnset->second;
        bool shortSegment = durationSec < tuning.minNoteDurationSec;
        bool shortSegmentOk = (!shortSegment) || (startOnsetStrength >= tuning.onsetMinPeak * 0.50f) || (segRmsMean >= energyGateOn * 1.10f);
        float voicedRatio = (totalFrames > 0) ? static_cast<float>(bestCount) / static_cast<float>(totalFrames) : 0.0f;
        bool hasNote = (bestCount >= minCount) && (voicedRatio >= 0.25f) && loudEnough && shortSegmentOk;
        float voicedRatioLow = (totalFrames > 0) ? static_cast<float>(bestCountLow) / static_cast<float>(totalFrames) : 0.0f;
        float voicedRatioHigh = (totalFrames > 0) ? static_cast<float>(bestCountHigh) / static_cast<float>(totalFrames) : 0.0f;
        bool hasLow = tuning.polyphonic && (bestCountLow >= minCount) && (voicedRatioLow >= 0.20f) && loudEnough && shortSegmentOk;
        bool hasHigh = tuning.polyphonic && (bestCountHigh >= minCount) && (voicedRatioHigh >= 0.20f) && loudEnough && shortSegmentOk;
        float voicedRatioLow2 = (totalFrames > 0) ? static_cast<float>(bestCountLow2) / static_cast<float>(totalFrames) : 0.0f;
        float voicedRatioHigh2 = (totalFrames > 0) ? static_cast<float>(bestCountHigh2) / static_cast<float>(totalFrames) : 0.0f;
        bool hasLow2 = (tuning.polyphonic && tuning.polyEnableSecondVoice) && (bestCountLow2 >= minCount) && (voicedRatioLow2 >= tuning.polySecondMinVoicedRatio) && loudEnough && shortSegmentOk &&
            (bestCountLow > 0 ? (static_cast<float>(bestCountLow2) >= static_cast<float>(bestCountLow) * tuning.polySecondMinCountRatio) : true);
        bool hasHigh2 = (tuning.polyphonic && tuning.polyEnableSecondVoice) && (bestCountHigh2 >= minCount) && (voicedRatioHigh2 >= tuning.polySecondMinVoicedRatio) && loudEnough && shortSegmentOk &&
            (bestCountHigh > 0 ? (static_cast<float>(bestCountHigh2) >= static_cast<float>(bestCountHigh) * tuning.polySecondMinCountRatio) : true);

        Chords chord;
        chord.duration = durationBeats;
        chord.measure = static_cast<int>(accumulatedBeats / beatsPerMeasure);

        auto pushNote = [&](int& last, int pitch) {
            pitch = bestOctaveAdjusted(pitch, last);
            Note note;
            note.pitch = pitch;
            note.duration = chord.duration;
            note.accidental = 0;
            chord.notes.push_back(note);
            last = pitch;
        };

        if (tuning.polyphonic) {
            bool keepLow = hasLow && chosenLow > 0;
            bool keepHigh = hasHigh && chosenHigh > 0 && chosenHigh != chosenLow;
            if (keepLow && keepHigh) {
                int diff = std::abs(chosenHigh - chosenLow);
                bool nearUnison = diff <= 1;
                bool nearOctave = diff >= 11 && diff <= 13;
                float sLow = static_cast<float>(bestCountLow);
                float sHigh = static_cast<float>(bestCountHigh);
                if (nearUnison) {
                    if (sHigh > sLow * 1.15f) keepLow = false;
                    else if (sLow > sHigh * 1.15f) keepHigh = false;
                    else {
                        if (chosenHigh >= tuning.polySplitPitch) keepLow = false;
                        else keepHigh = false;
                    }
                } else if (nearOctave) {
                    if (sHigh < sLow * 0.55f) keepHigh = false;
                    else if (sLow < sHigh * 0.55f) keepLow = false;
                }
            }

            if (keepLow) pushNote(lastLowMidi, chosenLow);
            if (keepHigh) pushNote(lastHighMidi, chosenHigh);

            if (keepLow && hasLow2 && chosenLow2 > 0 && chosenLow2 != chosenLow) {
                int diff2 = std::abs(chosenLow2 - chosenLow);
                if (diff2 >= 2 && diff2 != 12) pushNote(lastLow2Midi, chosenLow2);
            }
            if (keepHigh && hasHigh2 && chosenHigh2 > 0 && chosenHigh2 != chosenHigh && chosenHigh2 != chosenLow) {
                int diff2 = std::abs(chosenHigh2 - chosenHigh);
                if (diff2 >= 2 && diff2 != 12) pushNote(lastHigh2Midi, chosenHigh2);
            }
            if (chord.notes.empty() && hasNote) pushNote(lastMidi, chosenMidi);
            std::sort(chord.notes.begin(), chord.notes.end(), [](const Note& a, const Note& b) { return a.pitch < b.pitch; });
        } else {
            if (hasNote) pushNote(lastMidi, chosenMidi);
        }

        detectedChords.push_back(chord);
        segmentStarts.push_back(startFrame);
        accumulatedBeats += durationBeats;

        if (progressCallback) {
            int progress = 70 + static_cast<int>((b + 1) * 30 / (boundaries.size() - 1));
            if (progress > lastProgress) {
                progressCallback(progress);
                lastProgress = progress;
            }
        }
    }

    if (!detectedChords.empty()) {
        std::vector<Chords> merged;
        merged.reserve(detectedChords.size());
        std::vector<size_t> mergedStarts;
        mergedStarts.reserve(detectedChords.size());

        auto energyDeltaAtFrame = [&](size_t f) -> float {
            if (frameRmsTrack.empty()) return 0.0f;
            if (f >= frameRmsTrack.size()) f = frameRmsTrack.size() - 1;
            size_t preStart = (f >= 2) ? (f - 2) : 0;
            size_t preEnd = f;
            size_t postStart = f;
            size_t postEnd = (std::min)(frameRmsTrack.size(), f + 2);

            float pre = 0.0f;
            size_t preN = 0;
            for (size_t i = preStart; i < preEnd; ++i) {
                pre += frameRmsTrack[i];
                preN++;
            }
            if (preN > 0) pre /= static_cast<float>(preN);

            float post = 0.0f;
            size_t postN = 0;
            for (size_t i = postStart; i < postEnd; ++i) {
                post += frameRmsTrack[i];
                postN++;
            }
            if (postN > 0) post /= static_cast<float>(postN);

            float denom = (std::max)(1e-6f, (std::max)(pre, post));
            return std::abs(post - pre) / denom;
        };

        auto pitchesOf = [](const Chords& c) -> std::vector<int> {
            std::vector<int> p;
            p.reserve(c.notes.size());
            for (const auto& n : c.notes) p.push_back(n.pitch);
            std::sort(p.begin(), p.end());
            p.erase(std::unique(p.begin(), p.end()), p.end());
            return p;
        };

        for (size_t i = 0; i < detectedChords.size(); ++i) {
            const auto& c = detectedChords[i];
            if (merged.empty()) {
                merged.push_back(c);
                mergedStarts.push_back(segmentStarts[i]);
                continue;
            }
            auto& last = merged.back();
            auto lastPitches = pitchesOf(last);
            auto curPitches = pitchesOf(c);
            bool isOnsetSplit = onsetBoundarySet.find(segmentStarts[i]) != onsetBoundarySet.end();
            bool isEnergySplit = energyBoundarySet.find(segmentStarts[i]) != energyBoundarySet.end();
            float energyDelta = energyDeltaAtFrame(segmentStarts[i]);
            float onsetStrength = 0.0f;
            auto itOnset = onsetBoundaryStrength.find(segmentStarts[i]);
            if (itOnset != onsetBoundaryStrength.end()) onsetStrength = itOnset->second;
            bool hardSplit = (isOnsetSplit && (energyDelta >= tuning.hardSplitEnergyDelta) && (onsetStrength >= tuning.hardSplitMinOnsetStrength)) ||
                (isEnergySplit && (energyDelta >= tuning.hardSplitEnergyDelta * 0.85f));
            if (!hardSplit && lastPitches == curPitches) {
                last.duration += c.duration;
                for (auto& n : last.notes) n.duration = last.duration;
            } else {
                merged.push_back(c);
                mergedStarts.push_back(segmentStarts[i]);
            }
        }

        accumulatedBeats = 0.0f;
        for (auto& c : merged) {
            c.measure = static_cast<int>(accumulatedBeats / beatsPerMeasure);
            accumulatedBeats += c.duration;
        }

        if (tuning.polyphonic && !merged.empty()) {
            auto hasSimilarInChord = [&](const Chords& c, int pitch, bool lowSide) -> bool {
                for (const auto& n : c.notes) {
                    if ((n.pitch < tuning.polySplitPitch) != lowSide) continue;
                    if (std::abs(n.pitch - pitch) <= 1) return true;
                }
                return false;
            };

            auto isSupported = [&](size_t idx, int pitch, bool lowSide) -> bool {
                if (pitch <= 0) return false;
                if (idx > 0 && hasSimilarInChord(merged[idx - 1], pitch, lowSide)) return true;
                if (idx + 1 < merged.size() && hasSimilarInChord(merged[idx + 1], pitch, lowSide)) return true;
                return false;
            };

            auto onsetEvidenceStrong = [&](size_t startFrame) -> bool {
                bool isOnset = onsetBoundarySet.find(startFrame) != onsetBoundarySet.end();
                if (!isOnset) return false;
                float onsetStrength = 0.0f;
                auto it = onsetBoundaryStrength.find(startFrame);
                if (it != onsetBoundaryStrength.end()) onsetStrength = it->second;
                float energyDelta = energyDeltaAtFrame(startFrame);
                return (onsetStrength >= tuning.hardSplitMinOnsetStrength) && (energyDelta >= tuning.hardSplitEnergyDelta);
            };

            for (size_t i = 0; i < merged.size(); ++i) {
                auto& c = merged[i];
                if (c.notes.empty()) continue;

                int bestLow = 0;
                int bestHigh = 0;
                for (const auto& n : c.notes) {
                    if (n.pitch < tuning.polySplitPitch) {
                        if (bestLow == 0 || n.pitch < bestLow) bestLow = n.pitch;
                    } else {
                        if (bestHigh == 0 || n.pitch > bestHigh) bestHigh = n.pitch;
                    }
                }

                size_t startFrame = (i < mergedStarts.size()) ? mergedStarts[i] : 0;
                bool strongOnset = onsetEvidenceStrong(startFrame);
                float shortLimit = (std::max)(0.125f, tuning.gridStepBeats);

                std::vector<Note> kept;
                kept.reserve(2);
                auto keepIfValid = [&](int pitch, bool lowSide) {
                    if (pitch <= 0) return;
                    bool supported = isSupported(i, pitch, lowSide);
                    if (!supported && c.duration <= shortLimit && !strongOnset) return;
                    Note n;
                    n.pitch = pitch;
                    n.duration = c.duration;
                    n.accidental = 0;
                    kept.push_back(n);
                };

                keepIfValid(bestLow, true);
                keepIfValid(bestHigh, false);
                c.notes = std::move(kept);
            }
        }

        detectedChords = std::move(merged);
    }

    if (progressCallback) progressCallback(100);
    return detectedChords;
}

int NoteDetector::EstimateBeatsPerMeasure(const std::vector<Chords>& chords) {
    if (chords.empty()) return 4;

    std::vector<double> onsetBeats;
    onsetBeats.reserve(chords.size());
    double accum = 0.0;
    for (const auto& c : chords) {
        if (!c.notes.empty()) onsetBeats.push_back(accum);
        accum += static_cast<double>(c.duration);
    }

    if (onsetBeats.size() < 4) return 4;

    auto eval = [&](int m) -> std::pair<double, double> {
        double sumDist = 0.0;
        int hits = 0;
        const double hitTol = 0.12;
        for (double b : onsetBeats) {
            double r = std::fmod(b, static_cast<double>(m));
            if (r < 0.0) r += static_cast<double>(m);
            double d = (r <= 0.5 * m) ? r : (m - r);
            sumDist += d;
            if (d <= hitTol) hits++;
        }
        double meanDist = sumDist / static_cast<double>(onsetBeats.size());
        double hitRate = static_cast<double>(hits) / static_cast<double>(onsetBeats.size());
        return { meanDist, hitRate };
    };

    auto [dist3, hit3] = eval(3);
    auto [dist4, hit4] = eval(4);

    bool strongFor3 = (hit3 >= hit4 + 0.20) && (dist3 <= dist4 - 0.10);
    return strongFor3 ? 3 : 4;
}

// Krumhansl-Schmuckler 调性轮廓（大调和小调）
static const float KS_MAJOR_PROFILE[12] = {
    6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f,
    2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f
};

static const float KS_MINOR_PROFILE[12] = {
    6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f,
    2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f
};

// 大调调号名称（按五度圈顺序）
static const wchar_t* MAJOR_KEY_NAMES[15] = {
    L"Cb Major", L"Gb Major", L"Db Major", L"Ab Major", L"Eb Major",
    L"Bb Major", L"F Major", L"C Major", L"G Major", L"D Major",
    L"A Major", L"E Major", L"B Major", L"F# Major", L"C# Major"
};

// 小调调号名称（按五度圈顺序）
static const wchar_t* MINOR_KEY_NAMES[15] = {
    L"Ab Minor", L"Eb Minor", L"Bb Minor", L"F Minor", L"C Minor",
    L"G Minor", L"D Minor", L"A Minor", L"E Minor", L"B Minor",
    L"F# Minor", L"C# Minor", L"G# Minor", L"D# Minor", L"A# Minor"
};

// 计算皮尔逊相关系数
static float PearsonCorrelation(const float* x, const float* y, int n) {
    float sumX = 0, sumY = 0, sumXY = 0, sumX2 = 0, sumY2 = 0;
    for (int i = 0; i < n; ++i) {
        sumX += x[i];
        sumY += y[i];
        sumXY += x[i] * y[i];
        sumX2 += x[i] * x[i];
        sumY2 += y[i] * y[i];
    }
    float num = n * sumXY - sumX * sumY;
    float den = std::sqrt((n * sumX2 - sumX * sumX) * (n * sumY2 - sumY * sumY));
    return (den > 0.0001f) ? (num / den) : 0.0f;
}

// 调号检测
KeySignature NoteDetector::DetectKey(const std::vector<Chords>& chords) {
    KeySignature result;
    result.fifths = 0;
    result.isMinor = false;
    result.name = L"C Major";

    if (chords.empty()) return result;

    // 统计各音高类出现的加权频率（按时值加权）
    float pitchClass[12] = { 0 };
    for (const auto& chord : chords) {
        for (const auto& note : chord.notes) {
            int pc = note.pitch % 12;
            pitchClass[pc] += chord.duration;
        }
    }

    // 与所有调的轮廓进行相关性计算
    float bestCorr = -2.0f;
    int bestKey = 0;  // 0-11 表示 C-B 大调，12-23 表示 C-B 小调

    for (int key = 0; key < 24; ++key) {
        // 旋转轮廓以匹配当前调
        float rotatedProfile[12];
        const float* profile = (key < 12) ? KS_MAJOR_PROFILE : KS_MINOR_PROFILE;
        int keyRoot = key % 12;

        for (int i = 0; i < 12; ++i) {
            rotatedProfile[i] = profile[(12 + i - keyRoot) % 12];
        }

        float corr = PearsonCorrelation(pitchClass, rotatedProfile, 12);
        if (corr > bestCorr) {
            bestCorr = corr;
            bestKey = key;
        }
    }

    // 转换为五度圈表示
    // 音高类到五度圈位置的映射: C=0, G=1, D=2, A=3, E=4, B=5, F#=6, Db=-5, Ab=-4, Eb=-3, Bb=-2, F=-1
    static const int PC_TO_FIFTHS[12] = { 0, -5, 2, -3, 4, -1, 6, 1, -4, 3, -2, 5 };
    
    int keyRoot = bestKey % 12;
    result.isMinor = (bestKey >= 12);
    result.fifths = PC_TO_FIFTHS[keyRoot];

    // 获取调名
    int nameIndex = result.fifths + 7;  // -7..+7 映射到 0..14
    if (nameIndex < 0) nameIndex = 0;
    if (nameIndex > 14) nameIndex = 14;
    result.name = result.isMinor ? MINOR_KEY_NAMES[nameIndex] : MAJOR_KEY_NAMES[nameIndex];

    return result;
}
