#include "NoteDetector.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <numeric>
#include <map>
#include <iostream>
#include <Windows.h>

// 引入 Aquila (根据项目配置，可能是静态库或源码)
// 这里假设已经有 FFT 实现或使用 Aquila
#include "AquilaFft.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// 常量定义
const size_t FFT_SIZE_ONSET = 2048;     // Onset检测用的FFT
const size_t FFT_SIZE_PITCH = 4096;     // 音高检测 (4096 samples @ 44.1k ~= 93ms)
const size_t HOP_SIZE_PITCH = 512;      // 步长 (512 samples @ 44.1k ~= 11.6ms)
const float MIN_FREQ = 27.5f;           // A0
const float MAX_FREQ = 4186.0f;         // C8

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
float NoteDetector::GetFundamentalFrequency(const int16_t* data, size_t size, uint32_t sampleRate) {
    // YIN 需要至少两个周期的窗口，对于低频 (27.5Hz)，周期约 1600 采样 @ 44.1k
    if (size < 1024) return 0.0f;

    // 1. 预处理：归一化为 float
    std::vector<float> input(size);
    for (size_t i = 0; i < size; ++i) {
        input[i] = static_cast<float>(data[i]) / 32768.0f;
    }

    // 2. 初始化 YIN 缓冲区 (W/2)
    size_t yinSize = size / 2;
    std::vector<float> yinBuffer(yinSize, 0.0f);

    // 3. 差分函数
    YinDifference(input.data(), size, yinBuffer);

    // 4. 累积均值归一化
    YinCumulativeMeanNormalizedDifference(yinBuffer);

    // 5. 绝对阈值搜索
    // 寻找第一个低于阈值的谷值
    float threshold = 0.15f; // 常见阈值 0.1 - 0.15
    size_t tau = 0;
    
    // 找到第一个低于阈值的点
    size_t i = 0;
    for (; i < yinSize; ++i) {
        if (yinBuffer[i] < threshold) {
            break;
        }
    }
    
    // 在这个谷中找到最小值
    float globalMin = 100.0f; 
    
    // 如果没找到低于阈值的，寻找全局最小值
    // 但通常我们从 i 开始找局部最小值
    if (i < yinSize) {
        // 已经进入低谷，寻找谷底
        for (; i < yinSize; ++i) {
             if (yinBuffer[i+1] > yinBuffer[i]) {
                 tau = i;
                 break;
             }
        }
        // 如果一直下降到末尾
        if (i == yinSize && tau == 0) tau = yinSize - 1;
    } else {
         // 没找到满足阈值的，视为无音高或寻找全局最小
         // 这里简单返回 0，也可以寻找全局最小
         // return 0.0f;
    }

    // B. 如果没找到，寻找全局最小值
    if (tau >= yinSize || yinBuffer[tau] >= threshold) {
        tau = 0;
        float minVal = 100.0f;
        for (size_t i = 2; i < yinSize; ++i) {
            if (yinBuffer[i] < minVal) {
                minVal = yinBuffer[i];
                tau = i;
            }
        }
    }

    if (tau < 2 || tau >= yinSize) return 0.0f;

    // 6. 二次插值优化精度
    float refinedTau = YinParabolicInterpolation(yinBuffer, tau);

    // 7. 转换为频率
    if (refinedTau < 2.0f) return 0.0f;
    float frequency = static_cast<float>(sampleRate) / refinedTau;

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

    std::vector<Complex> prevSpectrum(FFT_SIZE_ONSET, Complex(0, 0));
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

        // Convert to our Complex type if needed (typedef std::complex<double> Complex) - matching
        // 计算谱通量（从第二帧开始）
        float flux = 0.0f;
        if (frame > 0) {
            for (size_t i = 0; i < FFT_SIZE_ONSET / 2; ++i) {
                float mag2 = std::abs(currentSpectrum[i]);
                float mag1 = std::abs(prevSpectrum[i]);
                if (mag2 > mag1) {
                    flux += mag2 - mag1;
                }
            }
        }
        // 早期噪声门限
        if (flux < 1.0f) flux = 0.0f;
        
        odfCurve.push_back(flux);
        prevSpectrum = std::move(currentSpectrum);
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

    // 2. 自适应峰值检测 (Adaptive Peak Picking)
    const float multiplier = 0.8f;      // 阈值倍率
    const float thresholdBase = 0.5f;   // 基础阈值

    for (size_t i = 2; i < spectralFlux.size() - 2; ++i) {
        // 计算局部均值和中位数
        size_t start = (i >= 3) ? i - 3 : 0;
        size_t end = (std::min)(i + 3, spectralFlux.size() - 1);
        
        std::vector<float> window;
        window.reserve(end - start + 1);
        float sum = 0.0f;
        for (size_t j = start; j <= end; ++j) {
            window.push_back(spectralFlux[j]);
            sum += spectralFlux[j];
        }
        
        float mean = sum / window.size();
        std::sort(window.begin(), window.end());
        float median = window[window.size() / 2];

        // 动态阈值
        float adaptiveThreshold = median + mean * multiplier + thresholdBase;

        // 峰值判断
        if (spectralFlux[i] > adaptiveThreshold &&
            spectralFlux[i] > spectralFlux[i - 1] &&
            spectralFlux[i] > spectralFlux[i + 1]) {
            
            float time = static_cast<float>((i + 1) * hopSize) / sampleRate;
            // Debouncing (50ms)
            if (onsets.empty() || time - onsets.back() > 0.05f) {
                onsets.push_back(time);
            }
        }
    }

    return onsets;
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

    // 3. 应用 Rayleigh 加权 (Perceptual Weighting)
    // 偏好 120 BPM
    float preferredBPM = 120.0f;
    float rayParam = 60.0f * sampleRate / (preferredBPM * hopSize); // RayParam in frames
    
    // Rayleigh Curve: x / s^2 * exp(-x^2 / 2s^2)
    // 这里我们只关心形状，简化为权重乘数
    float maxWeightedVal = 0.0f;
    size_t bestLag = 0;

    for (size_t tau = minLag; tau <= maxLag; ++tau) {
        float x = (float)tau;
        float weight = (x / (rayParam * rayParam)) * expf(-(x * x) / (2.0f * rayParam * rayParam));
        
        float weightedVal = acf[tau] * weight;
        if (weightedVal > maxWeightedVal) {
            maxWeightedVal = weightedVal;
            bestLag = tau;
        }
    }

    if (bestLag == 0) return 120;

    // 4. 计算 BPM
    float avgInterval = static_cast<float>(bestLag * hopSize) / sampleRate;
    if (avgInterval <= 0.001f) return 120;
    
    int estimatedBPM = static_cast<int>(60.0f / avgInterval + 0.5f);
    
    // 范围限制
    if (estimatedBPM < 40) estimatedBPM = 40;
    if (estimatedBPM > 250) estimatedBPM = 250;

    return estimatedBPM;
}

// 检测和弦序列 (Monophonic / Dominant Pitch driven by YIN + Smoothing)
std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, std::function<void(int)> progressCallback) {
    std::vector<Chords> detectedChords;
    if (pcmData.empty()) return detectedChords;

    // 1. Frame-based analysis
    const size_t frameSize = FFT_SIZE_PITCH;
    const size_t hopSize = HOP_SIZE_PITCH;
    if (hopSize == 0) return detectedChords;
    
    size_t numFrames = (pcmData.size() - frameSize) / hopSize + 1;

    std::vector<float> rawPitchTrack;
    rawPitchTrack.reserve(numFrames);

    // 2. Extract Raw Pitch (YIN)
    int lastProgress = 0;
    for (size_t i = 0; i < numFrames; ++i) {
        size_t startSample = i * hopSize;
        if (startSample + frameSize > pcmData.size()) break;
        
        // Energy Gating
        float energy = 0.0f;
        for (size_t j = 0; j < frameSize; ++j) {
            float s = pcmData[startSample + j] / 32768.0f;
            energy += s * s;
        }
        energy = std::sqrt(energy / frameSize);

        float pitchFreq = 0.0f;
        // Silence threshold: 0.01 (-40dB)
        if (energy > 0.01f) {
            pitchFreq = GetFundamentalFrequency(pcmData.data() + startSample, frameSize, sampleRate);
        }
        rawPitchTrack.push_back(pitchFreq);

        // Update progress
        if (progressCallback) {
            int progress = static_cast<int>(i * 100 / numFrames);
            if (progress > lastProgress) {
                progressCallback(progress);
                lastProgress = progress;
            }
        }
    }

    // 3. Median Smoothing (Filter size 5)
    std::vector<float> smoothedPitch = rawPitchTrack;
    const int filterSize = 5;
    const int margin = filterSize / 2;
    
    if (rawPitchTrack.size() >= filterSize) {
        for (size_t i = margin; i < rawPitchTrack.size() - margin; ++i) {
            std::vector<float> window;
            window.reserve(filterSize);
            for (int j = -margin; j <= margin; ++j) {
                window.push_back(rawPitchTrack[i + j]);
            }
            std::sort(window.begin(), window.end());
            smoothedPitch[i] = window[filterSize / 2];
        }
    }

    // 4. Segmentation (Contour to Notes)
    float currentPitchFreq = 0.0f;
    size_t currentStartFrame = 0;
    
    // Helper to add note
    auto addNote = [&](float freq, size_t startFrame, size_t endFrame) {
        int midiPitch = FrequencyToPitch(freq);
        if (midiPitch > 0) {
            Chords chord;
            Note note;
            note.pitch = midiPitch;
            note.duration = 0; // Will be refined later or by duration field
            note.accidental = 0; // Handled by key signature logic later
            
            chord.notes.push_back(note);
            
            float durationSec = (float)(endFrame - startFrame) * hopSize / (float)sampleRate;
            
            // Minimal duration filter (e.g. 50ms)
            if (durationSec >= 0.05f) {
                // Let's assume 120BPM reference (0.5s = 1.0 duration) for consistency with previous logic
                chord.duration = durationSec * (120.0f / 60.0f); 
                for (auto& n : chord.notes) n.duration = chord.duration;
                
                detectedChords.push_back(chord);
            }
        }
    };

    for (size_t i = 0; i < smoothedPitch.size(); ++i) {
        float p = smoothedPitch[i];
        
        // Pitch change detection
        bool isPitchChanged = (std::abs(p - currentPitchFreq) > 1.0f); // >1Hz diff
        if (p > 0 && currentPitchFreq > 0) {
             // Use ratio for pitch checking (semitone ~ 6%)
             if (std::abs(p / currentPitchFreq - 1.0f) > 0.03f) { // ~0.5 semitone
                 isPitchChanged = true;
             } else {
                 isPitchChanged = false;
             }
        }

        if (isPitchChanged) {
            // End previous note
            if (currentPitchFreq > 0.0f) {
                addNote(currentPitchFreq, currentStartFrame, i);
            }
            // Start new note
            currentPitchFreq = p;
            currentStartFrame = i;
        }
    }
    
    // Final note
    if (currentPitchFreq > 0.0f) {
        addNote(currentPitchFreq, currentStartFrame, smoothedPitch.size());
    }

    // 基于累计时值重新计算 measure（假设 4/4 拍，每小节约 2 秒 @120BPM）
    // duration 是秒为单位，转换为拍数：beats = duration / (60.0 / BPM) = duration * BPM / 60
    const float BEATS_PER_MEASURE = 4.0f;
    const float ASSUMED_BPM = 120.0f;
    float accumulatedBeats = 0.0f;
    
    for (auto& c : detectedChords) {
        c.measure = static_cast<int>(accumulatedBeats / BEATS_PER_MEASURE);
        // 将秒转换为拍数
        float beatsThisChord = c.duration * ASSUMED_BPM / 60.0f;
        accumulatedBeats += beatsThisChord;
    }

    return detectedChords;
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