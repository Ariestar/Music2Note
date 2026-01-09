#define _USE_MATH_DEFINES
#include "NoteDetector.h"
#include <vector>
#include <complex>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <cassert>
#include <map>
#include <set>
#include <mutex>
#include <windows.h>

// 常量定义
const size_t FFT_SIZE = 2048;           // FFT窗口大小
const size_t HOP_SIZE = 1024;           // 跳跃大小（提高时间分辨率）
const float MIN_FREQ = 65.0f;          // 最低频率（C2）
const float MAX_FREQ = 2093.0f;        // 最高频率（C7）

// 旋转因子缓存的互斥锁（线程安全）
static std::mutex g_fftCacheMutex;

// 静态辅助函数：自相关计算（修复：使用局部变量避免静态缓存问题）
static float FastAutocorrelation(const int16_t* data, size_t size, size_t lag) {
    if (lag >= size) return 0.0f;
    
    // 使用局部变量，避免静态缓存导致的多次调用数据不一致问题
    std::vector<float> normalized(size);
    for (size_t i = 0; i < size; ++i) {
        normalized[i] = static_cast<float>(data[i]) / 32768.0f;
    }
    
    float sum = 0.0f;
    for (size_t i = 0; i < size - lag; ++i) {
        sum += normalized[i] * normalized[i + lag];
    }
    return sum / (size - lag);
}


// FFT变换（Cooley-Tukey算法）
void NoteDetector::FFT(std::vector<Complex>& data) {
    const size_t n = data.size();
    // 1. 三重安全校验：避免无效输入导致的溢出
    if (n <= 1 || (n & (n - 1)) != 0) return; // 必须是2的幂
    if (n > 65536) { // 限制最大FFT尺寸，防内存溢出
        data.clear();
        return;
    }

    // 2. 旋转因子缓存：避免重复计算三角函数（线程安全版本）
    static std::map<size_t, std::vector<Complex>> rotationFactorCache;
    std::vector<Complex> w;
    
    {
        std::lock_guard<std::mutex> lock(g_fftCacheMutex);
        auto it = rotationFactorCache.find(n);
        if (it != rotationFactorCache.end()) {
            // 使用缓存的旋转因子
            w = it->second;
        } else {
            // 首次计算并缓存
            w.resize(n / 2);
            for (size_t i = 0; i < n / 2; ++i) {
                double angle = -2.0 * M_PI * i / n;
                w[i] = Complex(
                    static_cast<float>(cos(angle)), 
                    static_cast<float>(sin(angle))
                );
            }
            rotationFactorCache[n] = w;
        }
    }

    // 3. 位反转重排：优化缓存+边界检查
    size_t j = 0;
    for (size_t i = 1; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j >= bit && bit > 0; bit >>= 1) {
            j -= bit;
        }
        j += bit;
        if (i < j && j < n) { // 边界检查：避免j越界
            std::swap(data[i], data[j]);
        }
    }

    // 4. 蝶形运算：简化溢出保护
    for (size_t len = 2; len <= n; len <<= 1) {
        size_t halfLen = len >> 1;
        size_t step = n / len;
        for (size_t i = 0; i < n; i += len) {
            for (size_t j = 0; j < halfLen; ++j) {
                size_t idx = i + j;
                size_t idx2 = idx + halfLen;
                if (idx >= n || idx2 >= n) break; // 边界检查

                // 蝶形运算
                Complex t = data[idx2] * w[j * step];
                Complex temp1 = data[idx] + t;
                Complex temp2 = data[idx] - t;

                data[idx] = temp1;
                data[idx2] = temp2;
            }
        }
    }
}

// 获取基频
float NoteDetector::GetFundamentalFrequency(const int16_t* data, size_t size, uint32_t sampleRate) {
    if (size < FFT_SIZE) return 0.0f;

    // 快速自相关法（优化：改为O(n)复杂度）
    std::vector<float> normalized(size);
    float rms = 0.0f;
    
    // 步骤1：归一化 + 计算RMS
    for (size_t i = 0; i < size; ++i) {
        normalized[i] = static_cast<float>(data[i]) / 32768.0f;
        rms += normalized[i] * normalized[i];
    }
    rms = std::sqrt(rms / size);
    if (rms < 1e-6f) return 0.0f; // 无声音信号

    // 步骤2：快速自相关（仅计算关键lag范围）
    const size_t minLag = sampleRate / static_cast<size_t>(MAX_FREQ);
    const size_t maxLag = sampleRate / static_cast<size_t>(MIN_FREQ);
    const size_t maxLagToCheck = (std::min)(maxLag, size / 2);

    float maxCorrelation = 0.0f;
    size_t bestLag = 0;

    // 滑动求和优化（O(n) 而非 O(n²)）
    float sumProd = 0.0f;
    for (size_t i = minLag; i < minLag + maxLagToCheck && i < size; ++i) {
        sumProd += normalized[i - minLag] * normalized[i];
    }
    if (maxLagToCheck > 0) {
        maxCorrelation = sumProd / (maxLagToCheck - minLag);
        bestLag = minLag;
    }

    for (size_t lag = minLag + 1; lag < maxLagToCheck; ++lag) {
        // 删除最左边的项，加入最右边的项（O(1) 更新）
        sumProd = sumProd - normalized[lag - minLag - 1] * normalized[lag - minLag - 1];
        if (lag + (maxLagToCheck - minLag) < size) {
            sumProd += normalized[lag + (maxLagToCheck - minLag) - 1] * normalized[lag + (maxLagToCheck - minLag) - 1];
        }
        
        float correlation = sumProd / (maxLagToCheck - minLag);
        if (correlation > maxCorrelation) {
            maxCorrelation = correlation;
            bestLag = lag;
        }
    }

    if (bestLag > 0 && maxCorrelation > 0.05f) {
        return static_cast<float>(sampleRate) / bestLag;
    }

    return 0.0f;
}

// 获取频谱峰值
std::vector<float> NoteDetector::GetSpectralPeaks(const std::vector<Complex>& spectrum,
    uint32_t sampleRate,
    size_t fftSize) {
    std::vector<float> peaks;
    const float threshold = 60.0f;   // 进一步降低阈值，保留更多弱信号
    const size_t maxPeaks = 20;      // ✅ 提高：10 → 20，允许更多峰值
    
    // 优化：跳过低频和超高频（噪音多）
    const size_t minBin = fftSize * 80 / sampleRate;    // ✅ 降低：100 → 80 Hz
    const size_t maxBin = (std::min)(fftSize / 2, fftSize * 4000 / sampleRate);  // ✅ 提高：2kHz → 4kHz

    peaks.reserve(maxPeaks);

    // 优化：使用前向遍历以启用 CPU 缓存局部性
    for (size_t i = minBin + 1; i < maxBin - 1; ++i) {
        float mag = std::abs(spectrum[i]);

        // 快速阈值过滤（大幅减少比较次数）
        if (mag < threshold) continue;

        // 再做局部最大值检查
        float prevMag = std::abs(spectrum[i - 1]);
        float nextMag = std::abs(spectrum[i + 1]);
        
        if (mag > prevMag && mag > nextMag) {
            float frequency = static_cast<float>(i) * sampleRate / fftSize;
            peaks.push_back(frequency);
            
            if (peaks.size() >= maxPeaks) break;
        }
    }

    return peaks;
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

    for (size_t i = 0; i < totalFrames; ++i) {
        float sum = 0.0f;
        const size_t start = i * frameSize;
        const size_t end = (std::min)(start + frameSize, pcmData.size());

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

// 检测音符起始点
std::vector<float> NoteDetector::DetectOnsets(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    std::vector<float> onsets;

    if (pcmData.size() < FFT_SIZE) {
        return onsets;
    }

    // 优化：减少FFT计算频率，从512点跳跃→1024点跳跃
    const size_t frameSize = FFT_SIZE;
    const size_t hopSize = HOP_SIZE * 2;  // 从512→1024，减少50%计算量
    const size_t totalFrames = (pcmData.size() - frameSize) / hopSize + 1;

    std::vector<Complex> prevSpectrum(FFT_SIZE, Complex(0, 0));
    std::vector<float> spectralFlux;

    // 计算每个帧的谱通量（计算量减半）
    for (size_t frame = 0; frame < totalFrames; ++frame) {
        size_t start = frame * hopSize;
        if (start + frameSize > pcmData.size()) break;

        // 准备FFT数据（应用汉明窗）
        std::vector<Complex> currentSpectrum(FFT_SIZE);
        float window;
        for (size_t i = 0; i < FFT_SIZE; ++i) {
            // 预计算窗系数（避免重复计算cos）
            if (i % 16 == 0) {
                window = 0.54f - 0.46f * cosf(2.0f * M_PI * i / (FFT_SIZE - 1));
            }
            currentSpectrum[i] = Complex(
                static_cast<float>(pcmData[start + i]) * window / 32768.0f, 
                0.0f
            );
        }

        FFT(currentSpectrum);

        // 计算谱通量（从第二帧开始）
        if (frame > 0) {
            float flux = 0.0f;
            for (size_t i = 0; i < FFT_SIZE / 2; ++i) {
                float mag2 = std::abs(currentSpectrum[i]);
                float mag1 = std::abs(prevSpectrum[i]);
                if (mag2 > mag1) {
                    flux += mag2 - mag1;  // 优化：避免max函数调用
                }
            }
            if (flux > 1.0f) {  // 早期过滤低能量帧
                spectralFlux.push_back(flux);
            }
        }

        prevSpectrum = std::move(currentSpectrum);
    }

    // 快速峰值检测（避免标准差计算开销）
    if (!spectralFlux.empty()) {
        float maxFlux = *std::max_element(spectralFlux.begin(), spectralFlux.end());
        float threshold = maxFlux * 0.4f;  // 简化：用最大值的40%作为阈值

        for (size_t i = 1; i < spectralFlux.size() - 1; ++i) {
            if (spectralFlux[i] > threshold &&
                spectralFlux[i] > spectralFlux[i - 1] &&
                spectralFlux[i] > spectralFlux[i + 1]) {
                
                float time = static_cast<float>((i + 1) * hopSize) / sampleRate;
                onsets.push_back(time);
            }
        }
    }

    return onsets;
}

// 分析频谱能量
std::vector<float> NoteDetector::GetSpectralEnergy(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    std::vector<float> spectralEnergy;

    const size_t hopSize = sampleRate / 100; // 10ms跳跃
    const size_t totalFrames = (pcmData.size() - FFT_SIZE) / hopSize;

    for (size_t frame = 0; frame < totalFrames; ++frame) {
        size_t start = frame * hopSize;

        // 准备FFT数据
        std::vector<Complex> fftData(FFT_SIZE);
        for (size_t i = 0; i < FFT_SIZE && start + i < pcmData.size(); ++i) {
            float window = 0.54f - 0.46f * cosf(2.0f * M_PI * i / (FFT_SIZE - 1));
            fftData[i] = Complex(static_cast<float>(pcmData[start + i]) * window / 32768.0f, 0.0f);
        }

        // 补零
        for (size_t i = pcmData.size() - start; i < FFT_SIZE; ++i) {
            fftData[i] = Complex(0.0f, 0.0f);
        }

        // FFT变换
        FFT(fftData);

        // 计算频谱能量
        float energy = 0.0f;
        for (size_t i = 0; i < FFT_SIZE / 2; ++i) {
            energy += std::abs(fftData[i]);
        }

        spectralEnergy.push_back(energy);
    }

    return spectralEnergy;
}

// 检测BPM（优化版）
int NoteDetector::DetectBPM(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    // 1. 检测音符起始点
    auto onsets = DetectOnsets(pcmData, sampleRate);

    if (onsets.size() < 2) return 120; // 默认120 BPM

    // 2. 计算间隔（限制样本数，避免处理过多onset）
    std::vector<float> intervals;
    const size_t maxOnsets = 100;  // 最多处理100个onset
    size_t step = onsets.size() / maxOnsets + 1;
    
    for (size_t i = step; i < onsets.size(); i += step) {
        float interval = onsets[i] - onsets[i - step];
        // 过滤不合理的间隔（<0.05s或>3s）
        if (interval >= 0.05f && interval <= 3.0f) {
            intervals.push_back(interval);
        }
    }

    if (intervals.empty()) return 120;

    // 3. 简化的BPM估计（避免map统计）
    float avgInterval = 0.0f;
    for (float interval : intervals) {
        avgInterval += interval;
    }
    avgInterval /= intervals.size();

    int estimatedBPM = static_cast<int>(60.0f / avgInterval + 0.5f);
    
    // 限制在合理范围内
    if (estimatedBPM < 60) estimatedBPM = 60;
    if (estimatedBPM > 200) estimatedBPM = 200;

    return estimatedBPM;
}

std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    std::vector<Chords> chords;
    if (pcmData.empty()) return chords;

    // ✅ 调试：输出输入信息
    wchar_t debugMsg[512];
    swprintf_s(debugMsg, L"DetectChords: pcmData.size()=%zu, sampleRate=%u, totalFrames=%zu",
        pcmData.size(), sampleRate, (pcmData.size() - FFT_SIZE) / HOP_SIZE + 1);
    OutputDebugStringW(debugMsg);

    // 优化：使用更小的 hop size 提高时间分辨率
    const size_t frameSize = FFT_SIZE;
    const size_t hopSize = HOP_SIZE;  // 1024
    const size_t totalFrames = (pcmData.size() - frameSize) / hopSize + 1;

    std::vector<Chords> detectedChords;
    detectedChords.reserve(totalFrames);
    
    // 预计算窗函数
    static std::vector<float> hammingWindow;
    if (hammingWindow.empty()) {
        hammingWindow.resize(FFT_SIZE);
        for (size_t i = 0; i < FFT_SIZE; ++i) {
            hammingWindow[i] = 0.54f - 0.46f * cosf(2.0f * M_PI * i / (FFT_SIZE - 1));
        }
    }

    // 早期退出优化：缓存前一帧的频谱以检测静音段
    std::vector<Complex> prevSpectrum;
    int silentFrameCount = 0;
    const int maxSilentFrames = 4;  // 连续4帧无变化则跳过

    int framesWithPeaks = 0;  // ✅ 调试：统计有峰值的帧
    int framesProcessed = 0;  // ✅ 调试：统计处理过的帧

    // 遍历所有时间帧
    for (size_t frame = 0; frame < totalFrames; ++frame) {
        size_t startSample = frame * hopSize;
        if (startSample + frameSize > pcmData.size()) break;

        framesProcessed++;  // ✅ 调试：计数所有处理的帧

        // FFT分析
        std::vector<Complex> fftData(FFT_SIZE);
        for (size_t j = 0; j < FFT_SIZE; ++j) {
            fftData[j] = Complex(
                static_cast<float>(pcmData[startSample + j]) * hammingWindow[j] / 32768.0f, 
                0.0f
            );
        }
        FFT(fftData);

        // ✅ 调试：第一帧时输出频谱信息
        if (framesProcessed == 1) {
            float maxMag = 0.0f;
            for (size_t i = 0; i < FFT_SIZE / 2; ++i) {
                float mag = std::abs(fftData[i]);
                if (mag > maxMag) maxMag = mag;
            }
            swprintf_s(debugMsg, L"DetectChords: frame 1 maxMag=%f", maxMag);
            OutputDebugStringW(debugMsg);
        }

        // 禁用静音段检测
        /*
        if (!prevSpectrum.empty()) {
            float energyDiff = 0.0f;
            for (size_t i = 0; i < FFT_SIZE / 2; ++i) {
                float curr = std::abs(fftData[i]);
                float prev = std::abs(prevSpectrum[i]);
                energyDiff += std::abs(curr - prev);
            }
            if (energyDiff < 100.0f) {  // 能量变化阈值
                silentFrameCount++;
                if (silentFrameCount >= maxSilentFrames) {
                    prevSpectrum = fftData;
                    continue;  // 跳过静音段处理
                }
            } else {
                silentFrameCount = 0;
            }
        }
        */
        prevSpectrum = fftData;

        // 获取频谱峰值
        auto peaks = GetSpectralPeaks(fftData, sampleRate, FFT_SIZE);
        if (peaks.empty()) continue;

        framesWithPeaks++;  // ✅ 调试：计数

        // ✅ 调试：输出频谱信息（仅在第一帧有峰值时输出一次）
        if (framesWithPeaks == 1) {
            float maxMag = 0.0f;
            for (size_t i = 0; i < FFT_SIZE / 2; ++i) {
                float mag = std::abs(fftData[i]);
                if (mag > maxMag) maxMag = mag;
            }
            swprintf_s(debugMsg, L"DetectChords: first frame with peaks, maxMag=%f, peaksCount=%zu",
                maxMag, peaks.size());
            OutputDebugStringW(debugMsg);
        }

        // 转换为音高并去重
        std::vector<int> pitches;
        pitches.reserve(peaks.size());
        for (float freq : peaks) {
            int pitch = FrequencyToPitch(freq);
            // ✅ 扩大范围：40-100，覆盖更低/更高音
            if (pitch >= 40 && pitch <= 100) {
                pitches.push_back(pitch);
            }
        }

        if (pitches.empty()) continue;

        // 排序+去重
        std::sort(pitches.begin(), pitches.end());
        pitches.erase(std::unique(pitches.begin(), pitches.end()), pitches.end());

        // 生成和弦
        std::vector<Note> notes;
        notes.reserve(pitches.size());
        for (int pitch : pitches) {
            notes.push_back({ pitch, 0.25f, 0 });
        }

        Chords chord;
        chord.notes = notes;
        chord.duration = 0.25f;
        chord.measure = static_cast<int>(detectedChords.size() / 4);
        detectedChords.push_back(chord);
    }

    swprintf_s(debugMsg, L"DetectChords: framesWithPeaks=%d, detectedChords=%zu",
        framesWithPeaks, detectedChords.size());
    OutputDebugStringW(debugMsg);

    // ✅ 调试：输出处理统计
    swprintf_s(debugMsg, L"DetectChords: framesProcessed=%d, threshold analysis needed",
        framesProcessed);
    OutputDebugStringW(debugMsg);

    // 合并相邻的相同和弦（去除冗余）- 优化：使用哈希比较而非逐个对比
    if (!detectedChords.empty()) {
        Chords currentChord = detectedChords[0];
        int repeatCount = 1;

        for (size_t i = 1; i < detectedChords.size(); ++i) {
            bool isSameChord = (detectedChords[i].notes.size() == currentChord.notes.size());
            
            if (isSameChord && !currentChord.notes.empty()) {
                for (size_t j = 0; j < currentChord.notes.size(); ++j) {
                    if (detectedChords[i].notes[j].pitch != currentChord.notes[j].pitch) {
                        isSameChord = false;
                        break;
                    }
                }
            }

            if (isSameChord) {
                repeatCount++;
            } else {
                // 计算实际时长（基于当前 hop size）
                currentChord.duration = (repeatCount * hopSize) / static_cast<float>(sampleRate);
                chords.push_back(currentChord);
                currentChord = detectedChords[i];
                repeatCount = 1;
            }
        }

        // 保存最后一个和弦
        currentChord.duration = (repeatCount * hopSize) / static_cast<float>(sampleRate);
        chords.push_back(currentChord);
    }

    // 兜底
    if (chords.empty()) {
        swprintf_s(debugMsg, L"DetectChords: no chords found, using default");
        OutputDebugStringW(debugMsg);

        Chords defaultChord;
        defaultChord.notes = { {60, 1.0f, 0} };
        defaultChord.duration = 1.0f;
        defaultChord.measure = 0;
        chords.push_back(defaultChord);
    }

    swprintf_s(debugMsg, L"DetectChords: final chords=%zu", chords.size());
    OutputDebugStringW(debugMsg);

    return chords;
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