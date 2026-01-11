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
#include <exception>
#include <Windows.h>

extern "C" {
#include "aubio/src/aubio.h"
}

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// 常数定义
const size_t FFT_SIZE_ONSET = 2048;
const uint_t AUDIO_BUF_SIZE = 2048;
const uint_t AUDIO_HOP_SIZE = 512;
const float MIN_FREQ = 27.5f;
const float MAX_FREQ = 12000.0f;

const size_t FFT_SIZE_PITCH = 8192;
const size_t HOP_SIZE_PITCH = 1024;


static void LogND(const std::string& msg) {
    std::ofstream logFile("debug_log.txt", std::ios::app);
    if (logFile) {
        logFile << "[NoteDetector] " << msg << std::endl;
    }
#ifdef _WIN32
    OutputDebugStringA((msg + "\n").c_str());
#else
    std::cerr << "[NoteDetector] " << msg << "\n";
#endif
}

float NoteDetector::GetFundamentalFrequency(const int16_t* data, size_t size, uint32_t sampleRate, float* outConfidence) {
    if (outConfidence) *outConfidence = 0.0f;
    if (size == 0) return 0.0f;

    uint_t bufSize = 2048;
    uint_t hopSize = 512;
    if (size < hopSize) return 0.0f;

    // Use "yin" instead of "default" (yinfft) for better stability on simple signals without complex spectral config 
    aubio_pitch_t* pitchObj = new_aubio_pitch("yin", bufSize, hopSize, sampleRate);
    if (!pitchObj) return 0.0f;

    aubio_pitch_set_unit(pitchObj, "Hz");
    aubio_pitch_set_tolerance(pitchObj, 0.15);

    fvec_t* input = new_fvec(hopSize);
    fvec_t* output = new_fvec(1);

    float bestFreq = 0.0f;
    float maxConf = 0.0f;
    
    // Process as much as possible
    size_t numHops = size / hopSize;
    // To avoid initial transients (zeros in buffer), we might want to skip first few?
    // Aubio pitch usually stabilizes after ~1-2 buffers (4 hops).
    
    for (size_t h = 0; h < numHops; ++h) {
        size_t start = h * hopSize;
        for (uint_t i = 0; i < hopSize; ++i) {
            if (start + i < size) {
                input->data[i] = static_cast<smpl_t>(data[start + i]) / 32768.0f;
            } else {
                input->data[i] = 0.0f;
            }
        }
        
        aubio_pitch_do(pitchObj, input, output);
        float f = output->data[0];
        float c = aubio_pitch_get_confidence(pitchObj);
        


        // Skip results with very low confidence or extreme frequencies
        if (f > MIN_FREQ && f < MAX_FREQ) {
             // For sine wave, confidence should be high.
             // If we found a valid frequency with ANY reasonable confidence, track it.
             if (c > maxConf && c > 0.70f) { // Increased threshold to 0.70 for better accuracy
                 maxConf = c;
                 bestFreq = f;
             }
        }
    }

    if (outConfidence) *outConfidence = maxConf;
    
    del_fvec(input);
    del_fvec(output);
    del_aubio_pitch(pitchObj);

    return bestFreq;
}

// 获取频谱峰值
// 二次插值优化峰值频率
static float QuadraticInterpolation(float y1, float y2, float y3) {
    float d = (y1 - 2 * y2 + y3);
    if (d == 0.0f) return 0.0f;
    return 0.5f * (y1 - y3) / d;
}

// 内部辅助结构


float NoteDetector::GetFundamentalFrequencyHz(const int16_t* data, size_t size, uint32_t sampleRate) {
    return GetFundamentalFrequency(data, size, sampleRate, nullptr);
}

int NoteDetector::FrequencyToMidi(float frequencyHz) {
    return FrequencyToPitch(frequencyHz);
}

// 频率转MIDI音高
int NoteDetector::FrequencyToPitch(float frequency) {
    if (std::isnan(frequency) || std::isinf(frequency)) return -1;
    if (frequency < 20.0f) return -1;

    // A4 = 440Hz = MIDI 69
    int pitch = static_cast<int>(12.0f * log2(frequency / 440.0f) + 69.0f + 0.5f);

    // 限制在合理范围内
    if (pitch < 0 || pitch > 127) return -1;

    return pitch;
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
    std::vector<float> odfCurve;
    
    uint_t bufSize = 512;
    if (hopSize == 0) hopSize = 256;
    bufSize = (uint_t)hopSize * 2;

    aubio_onset_t* onsetObj = new_aubio_onset("default", bufSize, (uint_t)hopSize, sampleRate);
    if (!onsetObj) return odfCurve;

    fvec_t* input = new_fvec((uint_t)hopSize);
    fvec_t* output = new_fvec(1);

    size_t totalHops = pcmData.size() / hopSize;
    odfCurve.reserve(totalHops);

    for (size_t hop = 0; hop < totalHops; ++hop) {
        for (size_t i = 0; i < hopSize; ++i) {
            size_t idx = hop * hopSize + i;
            if (idx < pcmData.size()) {
                input->data[i] = static_cast<smpl_t>(pcmData[idx]) / 32768.0f;
            } else {
                input->data[i] = 0.0f;
            }
        }
        
        aubio_onset_do(onsetObj, input, output);
        float val = aubio_onset_get_thresholded_descriptor(onsetObj);
        odfCurve.push_back(val);
    }

    del_fvec(input);
    del_fvec(output);
    del_aubio_onset(onsetObj);

    return odfCurve;
}

// 检测音符起始点
std::vector<float> NoteDetector::DetectOnsets(const std::vector<int16_t>& pcmData, uint32_t sampleRate) {
    std::vector<float> onsets;
    const size_t hopSize = FFT_SIZE_ONSET / 2;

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
    
    // aubio tempo detection configuration (Optimized for 44.1kHz temporal resolution)
    const uint_t bufSize = 512;
    const uint_t hopSize = 256;
    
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
    // Improved algorithm: check internal beat strength patterns within measures
    auto evaluateMeterPlan = [&](int beatsPerMeasure) -> float {
        if (beatStrengths.size() < beatsPerMeasure * 2) return 0.0f;  // Not enough data
        
        float totalScore = 0.0f;
        int measureCount = 0;
        
        // Try different phase offsets to find the best alignment
        for (int phaseOffset = 0; phaseOffset < beatsPerMeasure; ++phaseOffset) {
            float phaseScore = 0.0f;
            int phaseCount = 0;
            
            // For each measure, evaluate its internal pattern
            for (size_t i = phaseOffset + beatsPerMeasure; i < beatStrengths.size(); i += beatsPerMeasure) {
                // Get all beats in this measure
                std::vector<float> measureBeats;
                for (int j = 0; j < beatsPerMeasure; ++j) {
                    if (phaseOffset + (i / beatsPerMeasure - 1) * beatsPerMeasure + j < beatStrengths.size()) {
                        measureBeats.push_back(beatStrengths[phaseOffset + (i / beatsPerMeasure - 1) * beatsPerMeasure + j]);
                    }
                }
                
                if (measureBeats.size() < beatsPerMeasure) continue;
                
                // Check if first beat is strongest (this is typical for all meters)
                float firstBeat = measureBeats[0];
                float secondBeat = (beatsPerMeasure > 1) ? measureBeats[1] : 0.0f;
                float thirdBeat = (beatsPerMeasure > 2) ? measureBeats[2] : 0.0f;
                float fourthBeat = (beatsPerMeasure > 3) ? measureBeats[3] : 0.0f;
                float fifthBeat = (beatsPerMeasure > 4) ? measureBeats[4] : 0.0f;
                float sixthBeat = (beatsPerMeasure > 5) ? measureBeats[5] : 0.0f;
                
                // Pattern recognition for each meter type
                if (beatsPerMeasure == 3) {
                    // 3/4: Strong-weak-weak pattern
                    if (firstBeat > secondBeat * 1.0f && firstBeat > thirdBeat * 1.0f) {
                        phaseScore += 2.0f;
                    }
                    phaseCount++;
                } else if (beatsPerMeasure == 4) {
                    // 4/4: Strong-weak-semi-strong-weak pattern
                    if (firstBeat > secondBeat * 1.0f && firstBeat > thirdBeat * 0.9f && 
                        firstBeat > fourthBeat * 1.0f && thirdBeat > secondBeat * 1.0f) {
                        phaseScore += 2.5f;  // Highest bonus for classic 4/4 pattern
                    } else if (firstBeat > secondBeat * 1.0f && firstBeat > fourthBeat * 1.0f) {
                        phaseScore += 1.5f;
                    }
                    phaseCount++;
                } else if (beatsPerMeasure == 6) {
                    // 6/8: Two strong groups - beats 1 and 4 are strong
                    if (firstBeat > secondBeat * 1.0f && firstBeat > thirdBeat * 1.0f &&
                        fourthBeat > fifthBeat * 1.0f && fourthBeat > sixthBeat * 1.0f &&
                        firstBeat > fourthBeat * 0.8f) {  // Both groups strong but first stronger
                        phaseScore += 2.0f;
                    } else if (firstBeat > fourthBeat * 0.7f && fourthBeat > fifthBeat * 1.0f) {
                        phaseScore += 0.5f;
                    }
                    phaseCount++;
                }
            }
            
            if (phaseCount > 0) {
                totalScore += phaseScore / static_cast<float>(phaseCount);
            }
        }
        
        return totalScore / static_cast<float>(beatsPerMeasure);  // Average across phases
    };

    float score3 = evaluateMeterPlan(3);
    float score4 = evaluateMeterPlan(4);
    float score6 = evaluateMeterPlan(6);
    
    // Improved heuristic: 4/4 is most common, give it preference
    // Only switch from 4/4 if another meter is significantly better
    const float switchThreshold = 1.3f;  // Must be 30% better to switch
    
    if (score3 > score4 * switchThreshold && score3 > score6 * switchThreshold) {
        beatInfo.beatsPerMeasure = 3;
        beatInfo.beatUnit = 4;
    } else if (score6 > score4 * switchThreshold && score6 > score3 * switchThreshold) {
        beatInfo.beatsPerMeasure = 6;
        beatInfo.beatUnit = 8;
    } else {
        // Default to 4/4 (most common time signature)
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
    if (preset == DetectionPreset::Stable) {
        t.pitchMinConfidence = 0.65f;
        t.noteMinRmsFactor = 1.12f;
        t.minNoteDurationSec = 0.12f;  // Increased from 0.10 to match global default
        t.pitchHangoverFrames = 6;
        t.pitchChangeConfirmFrames = 4;  // Increased from default
        t.pitchOnsetConfirmFrames = 4;  // Increased for stability
        t.viterbiEnabled = true;
        t.maxFreqHz = 5000.0f;
        t.onsetMinPeak = 0.35f;  // Increased onset threshold
        t.onsetMadK = 4.0f;
    }
    if (preset == DetectionPreset::PolyphonicStable) {
        t.polyphonic = true;
        t.polyMaxNotes = 5;
        t.polySplitPitch = 60;
        // Onset debounce: shorter debounce but much stricter split conditions
        t.onsetDebounceBeatFraction = 0.22f;   // Moderate - allow notes to be recognized promptly
        t.onsetDebounceMinSec = 0.10f;         // 100ms minimum between detections
        t.onsetDebounceMaxSec = 0.20f;         // reasonable max debounce
        // Hard split conditions: require very strong onsets to split notes
        t.hardSplitMinOnsetStrength = 0.60f;   // Increased from 0.55 - require extremely strong energy peaks to split
        t.hardSplitEnergyDelta = 0.22f;        // Increased from 0.18 - require much larger energy jumps for note splits
        // Boundary detection: slightly stricter
        t.boundaryMinIntervalSec = 0.05f;      // Slightly relaxed from 0.03
        t.boundaryMinIntervalBeatFraction = 0.10f;
        t.gridStepBeats = 0.125f;
        t.polyFlatnessMax = 0.68f;
        t.polyPeakNoiseMul = 6.5f;
        t.polyPeakSnrMin = 12.0f;
        t.polyPeakNeighborRatio = 1.25f;
        t.polyHarmonicRatioMin = 1.05f;
        t.polyFundamentalMinH2Ratio = 0.12f;
        t.polyPeakRelMaxMin = 0.10f;
        // Onset detection: balanced - not too strict, not too lenient
        t.onsetMinPeak = 0.40f;                // Increased from 0.25 to reduce false note triggers
        t.onsetMadK = 3.0f;                    // Back to reasonable value
        t.onsetMinBase = 0.06f;                // Balanced from 0.07
        t.pitchMinConfidence = 0.70f;
        t.noteMinRmsFactor = 1.20f;            // Increased from 1.09 for stricter energy gate
        t.noteLongSec = 0.10f;                 // Back to 0.10 - avoid making notes too long
        t.minNoteDurationSec = 0.12f;          // Increased from 0.10 to reduce note fragmentation
        t.polySecondMinScoreRatio = 0.65f;
        t.polySecondMinVoicedRatio = 0.35f;
        t.polySecondMinCountRatio = 0.70f;
        t.polyEnableSecondVoice = true;
        t.viterbiEnabled = true;
        t.maxFreqHz = 5000.0f;
        t.pitchChangeConfirmFrames = 4;        // Back to 4
        // KEY FIX: Faster pitch tracking for rapid music like Canons
        t.pitchOnsetConfirmFrames = 3;         // Balanced from 2 - avoid premature note start detection
        t.pitchOffConfirmFrames = 4;           // Back to 4 - stable note end detection
        t.pitchHangoverFrames = 5;             // Increased from 3 to 5 for better continuity and less fragmentation
    }
    return t;
}

std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback, const BeatInfo* beatInfo) {
    return DetectChords(pcmData, sampleRate, bpm, progressCallback, TuningForPreset(DetectionPreset::PolyphonicStable), beatInfo);
}

std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback, DetectionPreset preset, const BeatInfo* beatInfo) {
    return DetectChords(pcmData, sampleRate, bpm, progressCallback, TuningForPreset(preset), beatInfo);
}

// 检测和弦序列 (Monophonic / Dominant Pitch driven by YIN + Smoothing)
std::vector<Chords> NoteDetector::DetectChords(const std::vector<int16_t>& pcmData, uint32_t sampleRate, int bpm, std::function<void(int)> progressCallback, const DetectionTuning& tuning, const BeatInfo* beatInfo) {
    LogND("DetectChords started. PCM size: " + std::to_string(pcmData.size()));
    std::vector<Chords> detectedChords;

    const float quantGrid[] = { 
        0.0f, 0.125f, 0.166667f, 0.25f, 0.333333f, 0.375f, 0.5f, 0.625f, 0.666667f, 0.75f, 0.833333f, 0.875f, 1.0f 
    };
    // Rhythmic simplicity weights (lower is simpler/preferred)
    auto getSimplicityWeight = [](float val) -> float {
        float frac = val - std::floor(val);
        if (frac < 0.01f || frac > 0.99f) return 0.0f;   // Integer beat
        if (std::abs(frac - 0.5f) < 0.01f) return 0.1f;  // Half beat
        if (std::abs(frac - 0.25f) < 0.01f || std::abs(frac - 0.75f) < 0.01f) return 0.2f; // Quarter divisions
        if (std::abs(frac - 0.333333f) < 0.02f || std::abs(frac - 0.666667f) < 0.02f) return 0.35f; // Triplets
        if (std::abs(frac - 0.125f) < 0.01f || std::abs(frac - 0.375f) < 0.01f || 
            std::abs(frac - 0.625f) < 0.01f || std::abs(frac - 0.875f) < 0.01f) return 0.45f; // 1/8 divisions
        return 0.6f; // Others
    };

    auto nearestGrid = [&](float beats) -> float {
        if (beats < 0) return beats;
        float fBeats = std::floor(beats);
        float frac = beats - fBeats;
        
        float bestFrac = 0.0f;
        float bestScore = 1e9f;
        for (float g : quantGrid) {
            float w = getSimplicityWeight(g);
            float score = std::abs(frac - g) + w * 0.02f; // Reduced bias from 0.05 to 0.02
            if (score < bestScore) {
                bestScore = score;
                bestFrac = g;
            }
        }
        return fBeats + bestFrac;
    };
    if (pcmData.empty()) return detectedChords;

    const size_t frameSize = FFT_SIZE_PITCH;
    const size_t hopSize = tuning.polyphonic ? 512 : HOP_SIZE_PITCH; // Increased from 256 to 512 to match increased FFT size
    if (hopSize == 0 || pcmData.size() < frameSize) return detectedChords;

    int bpmToUse = bpm;
    if (bpmToUse <= 0) bpmToUse = DetectBPM(pcmData, sampleRate);
    if (bpmToUse <= 0) bpmToUse = 120;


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
        
        // Use Aubio FFT
        thread_local std::unordered_map<size_t, aubio_fft_t*> aubioFftCache;
        thread_local std::unordered_map<size_t, fvec_t*> aubioInputCache;
        thread_local std::unordered_map<size_t, cvec_t*> aubioOutputCache;

        aubio_fft_t* fftObj = nullptr;
        fvec_t* inVec = nullptr;
        cvec_t* outSpec = nullptr;

        auto it = aubioFftCache.find(frameSize);
        if (it != aubioFftCache.end()) {
            fftObj = it->second;
            inVec = aubioInputCache[frameSize];
            outSpec = aubioOutputCache[frameSize];
        } else {
            fftObj = new_aubio_fft((uint_t)frameSize);
            inVec = new_fvec((uint_t)frameSize);
            outSpec = new_cvec((uint_t)frameSize);
            aubioFftCache[frameSize] = fftObj;
            aubioInputCache[frameSize] = inVec;
            aubioOutputCache[frameSize] = outSpec;
        }

        // Apply window and copy to fvec
        // Simple Hanning window
        for (size_t i = 0; i < frameSize; ++i) {
            float window = 0.5f - 0.5f * cosf(2.0f * M_PI * static_cast<float>(i) / static_cast<float>(frameSize - 1));
            inVec->data[i] = (static_cast<smpl_t>(frame[i]) / 32768.0f) * window;
        }

        aubio_fft_do(fftObj, inVec, outSpec);

        // Copy magnitude to local vector for processing
        std::vector<double> mag(frameSize / 2, 0.0);
        for (size_t i = 0; i < frameSize / 2; ++i) {
            mag[i] = static_cast<double>(outSpec->norm[i]);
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
            double m = mag[i]; // mag is already magnitude (norm)
            sumMag += m;
            sumLogMag += std::log(m + 1e-12);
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

            // Using Quadratic Interpolation for magnitude (using mag array which is float/double)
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

    // Initialize Aubio Pitch ("yin" provides stable time-domain detection)
    uint_t aubioBufSize = (uint_t)frameSize;
    uint_t aubioHopSize = (uint_t)hopSize;
    aubio_pitch_t* aubioPitch = new_aubio_pitch("yin", aubioBufSize, aubioHopSize, sampleRate);
    if (aubioPitch) {
        aubio_pitch_set_unit(aubioPitch, "Hz");
        aubio_pitch_set_tolerance(aubioPitch, 0.8);
    }
    fvec_t* aubioInput = new_fvec(aubioHopSize);
    fvec_t* aubioOutput = new_fvec(1);
    
    // Ensure cleanup of aubio resources
    // Using a simple RAII-like cleanup at end or try-catch block would be better but standard C clean up here:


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
                // Polyphonic Viterbi candidates setup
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



// ... (in detection loop) ...

                // Fallback to monophonic aubio detection if polyphonic peaks failed or ambiguous
                if (cands.size() <= 1) {
                    // Update input buffer for aubio
                     for (uint_t k = 0; k < hopSize; ++k) {
                        if (startSample + k < pcmData.size()) {
                            aubioInput->data[k] = static_cast<smpl_t>(pcmData[startSample + k]) / 32768.0f;
                        } else {
                            aubioInput->data[k] = 0.0f;
                        }
                    }
                    aubio_pitch_do(aubioPitch, aubioInput, aubioOutput);
                    float pitchFreq = aubioOutput->data[0];
                    float yinConf = aubio_pitch_get_confidence(aubioPitch);
                    
                    if (pitchFreq > tuning.maxFreqHz) pitchFreq = 0.0f;
                    int yinPitch = FrequencyToPitch(pitchFreq);
                    
                    if (yinPitch > 0 && yinConf >= tuning.pitchMinConfidence) {
                        if (yinPitch >= tuning.polySplitPitch) {
                            high1 = yinPitch;
                        } else {
                            low1 = yinPitch;
                        }
                        midi = yinPitch;
                        LogND("Fallback Accepted: frame=" + std::to_string(i) + " pitch=" + std::to_string(yinPitch) + " conf=" + std::to_string(yinConf) + " thr=" + std::to_string(tuning.pitchMinConfidence));
                    } else if (yinPitch > 0) {
                        // LogND("Fallback Rejected: frame=" + std::to_string(i) + " conf=" + std::to_string(yinConf));
                    }
                } else {
                     LogND("Poly Peaks Used: frame=" + std::to_string(i) + " count=" + std::to_string(cands.size()));
                }
            } else {
                // Monophonic Case: Use Aubio Pitch
                for (uint_t k = 0; k < hopSize; ++k) {
                    if (startSample + k < pcmData.size()) {
                        aubioInput->data[k] = static_cast<smpl_t>(pcmData[startSample + k]) / 32768.0f;
                    } else {
                        aubioInput->data[k] = 0.0f;
                    }
                }
                aubio_pitch_do(aubioPitch, aubioInput, aubioOutput);
                float pitchFreq = aubioOutput->data[0];
                float yinConf = aubio_pitch_get_confidence(aubioPitch);

                if (pitchFreq > tuning.maxFreqHz) pitchFreq = 0.0f;
                int p = FrequencyToPitch(pitchFreq);
                
                if (p > 0 && yinConf >= tuning.pitchMinConfidence) {
                    midi = p;
                     LogND("Mono Pitch: frame=" + std::to_string(i) + " p=" + std::to_string(p) + " c=" + std::to_string(yinConf));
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

    del_fvec(aubioInput);
    del_fvec(aubioOutput);
    if (aubioPitch) del_aubio_pitch(aubioPitch);

    if (midiTrack.empty()) return detectedChords;

    try {
        LogND("Phase: Gap Filling");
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
    // 12 frames @ 1024 hop ~ 270ms - Further strengthened to eliminate gaps and fragments
    const int gapFillFrames = 12; 
    fillGaps(midiTrack, gapFillFrames);
    if (tuning.polyphonic) {
        fillGaps(low1Track, gapFillFrames);
        fillGaps(low2Track, gapFillFrames);
        fillGaps(high1Track, gapFillFrames);
        fillGaps(high2Track, gapFillFrames);
    }

    const int medianFilterSize = 9; // Further increased from 7 for stronger smoothing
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

    LogND("Phase: Stable Filtering");
    std::vector<int> midiStable = stableFilter(medianFilterNonZero(midiTrack));
    std::vector<int> lowStable;
    std::vector<int> highStable;
    std::vector<int> low2Stable;
    std::vector<int> high2Stable;
    if (tuning.polyphonic) {
        if (tuning.viterbiEnabled && lowCandidates.size() == midiStable.size() && highCandidates.size() == midiStable.size()) {
            LogND("Phase: Viterbi");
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
                if (frameRmsTrack[pitchFrame] < energyGateOff * 0.65f) continue; // Stricter energy threshold for cleaner detection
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

    LogND("Phase: Onset Detection");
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
        // Require at least 2 consecutive frames of different pitches to create boundary
        if (changed && i + 1 < midiStable.size()) {
            bool continues = (midiStable[i + 1] != midiStable[i - 1]);
            if (tuning.polyphonic && continues) {
                continues = continues && !((lowStable[i + 1] == lowStable[i - 1]) && (highStable[i + 1] == highStable[i - 1]));
            }
            if (continues) pitchBoundaries.push_back(i);
        }
    }
    pitchBoundaries.push_back(midiStable.size());
    std::sort(pitchBoundaries.begin(), pitchBoundaries.end());
    pitchBoundaries.erase(std::unique(pitchBoundaries.begin(), pitchBoundaries.end()), pitchBoundaries.end());

    std::vector<size_t> energyBoundaries;
    std::unordered_set<size_t> energyBoundarySet;
    if (tuning.polyphonic && !frameRmsTrack.empty()) {
        energyBoundaries.reserve(frameRmsTrack.size() / 8 + 2);
        energyBoundaries.push_back(0);
        // Use much stricter threshold to avoid splitting sustained notes
        float minDelta = tuning.hardSplitEnergyDelta * 1.20f;  // Increased from 0.90 - require much larger jumps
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
        // In polyphonic mode, rely primarily on energy boundaries (more reliable for detecting note starts)
        // Filter onsetBoundaries to only include strong onsets
        std::vector<size_t> filteredOnsets;
        for (size_t f : onsetBoundaries) {
            auto it = onsetStrengthByFrame.find(f);
            // Only keep onsets with strength >= hardSplitMinOnsetStrength (very strong onsets)
            if (it != onsetStrengthByFrame.end() && it->second >= tuning.hardSplitMinOnsetStrength) {
                filteredOnsets.push_back(f);
            }
        }
        
        boundaries = energyBoundaries;
        // Add only very strong onsets that aren't close to energy boundaries
        for (size_t f : filteredOnsets) {
            bool nearEnergy = false;
            for (size_t e : energyBoundaries) {
                if (f > e && f - e < 5) { // Within 5 frames of an energy boundary
                    nearEnergy = true;
                    break;
                }
                if (e > f && e - f < 5) {
                    nearEnergy = true;
                    break;
                }
            }
            if (!nearEnergy) boundaries.push_back(f);
        }
        
        std::sort(boundaries.begin(), boundaries.end());
        boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
    } else if (!tuning.polyphonic) {
        // For monophonic mode, keep using onsetBoundaries
        boundaries = onsetBoundaries;
    }
    if (boundaries.size() < 2) boundaries = pitchBoundaries;
    if (boundaries.size() < 2) return detectedChords;

    std::unordered_set<size_t> onsetBoundarySet;
    std::unordered_map<size_t, float> onsetBoundaryStrength;
    {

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
            if (s < bestScore - 0.05f) { // Require significant improvement to switch BPM
                bestScore = s;
                bestBpm = cand;
            } else if (std::abs(s - bestScore) <= 0.05f) {
                if (std::abs(cand - bpmToUse) < std::abs(bestBpm - bpmToUse)) bestBpm = cand;
            }
        }
        bpmToUse = bestBpm;
    }

    LogND("Phase: Beat Analysis");
    BeatInfo localBeatInfo;
    const BeatInfo* pBeatInfo = beatInfo;
    
    if (!pBeatInfo) {
        localBeatInfo = DetectBeats(pcmData, sampleRate);
        pBeatInfo = &localBeatInfo;
        if (localBeatInfo.bpm < 40) localBeatInfo.bpm = (float)bpmToUse;
    }

    double fallbackPeriodSec = 60.0 / static_cast<double>(pBeatInfo->bpm);
    double beatPeriodSec = fallbackPeriodSec;
    
    std::vector<double> beatTimesSec;
    if (!pBeatInfo->beatTimes.empty()) {
        beatTimesSec.reserve(pBeatInfo->beatTimes.size());
        for (float t : pBeatInfo->beatTimes) beatTimesSec.push_back(static_cast<double>(t));
        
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
            const int phaseSteps = 32; // Increased resolution
            for (int p = 0; p < phaseSteps; ++p) {
                double phase = static_cast<double>(p) * (static_cast<double>(gridStepBeats) / static_cast<double>(phaseSteps));
                double cost = 0.0;
                int count = 0;
                for (size_t bi = 1; bi + 1 < boundaries.size(); ++bi) {
                    double sec = static_cast<double>(boundaries[bi]) * static_cast<double>(hopSize) / static_cast<double>(sampleRate);
                    double beat = secToBeat(sec);
                    // Use nearestGrid for phase alignment as well to support mixed rhythms/triplets
                    double snapped = nearestGrid(static_cast<float>(beat - phase)) + phase;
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
            double snappedBeat = nearestGrid(static_cast<float>(beat - bestPhase)) + bestPhase;
            double snappedSec = beatToSec(snappedBeat);
            long long snappedFrameSigned = static_cast<long long>(std::llround(snappedSec * sampleRate / hopSize));
            if (snappedFrameSigned < 0) snappedFrameSigned = 0;
            size_t snappedFrame = static_cast<size_t>(snappedFrameSigned);
            if (snappedFrame > midiStable.size()) snappedFrame = midiStable.size();

            size_t chosen = f;
            if (snappedFrame > lastKept && std::llabs(static_cast<long long>(snappedFrame) - static_cast<long long>(f)) <= static_cast<long long>(maxShiftFrames)) {
                // Bias towards snapping if it's close enough and rhythmic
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
            double snappedBeat = nearestGrid(static_cast<float>(beat - bestPhase)) + bestPhase;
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
    const float beatsPerMeasure = static_cast<float>(pBeatInfo->beatsPerMeasure);
    float accumulatedBeats = 0.0f;

    std::vector<size_t> segmentStarts;
    segmentStarts.reserve(boundaries.size());
    LogND("Phase: Segment Processing Loop");
    for (size_t b = 0; b + 1 < boundaries.size(); ++b) {
        size_t startFrame = boundaries[b];
        size_t endFrame = boundaries[b + 1];
        
        // Bounds checking
        if (startFrame >= midiStable.size()) continue;
        if (endFrame > midiStable.size()) endFrame = midiStable.size();
        if (tuning.polyphonic) {
             if (endFrame > lowStable.size()) endFrame = lowStable.size();
             if (endFrame > highStable.size()) endFrame = highStable.size();
             if (tuning.polyEnableSecondVoice) {
                  if (endFrame > low2Stable.size()) endFrame = low2Stable.size();
                  if (endFrame > high2Stable.size()) endFrame = high2Stable.size();
             }
        }
        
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
        bool shortSegmentOk = (!shortSegment) || (startOnsetStrength >= tuning.onsetMinPeak * 0.80f) || (segRmsMean >= energyGateOn * 1.30f);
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
            
            // Refined Merging: Consolidate short segments with similar pitch if no hard split
            bool smallPitchChange = false;
            if (lastPitches.size() == 1 && curPitches.size() == 1) {
                if (std::abs(lastPitches[0] - curPitches[0]) <= 2) smallPitchChange = true;
            } else if (lastPitches.empty() || curPitches.empty()) {
                // Keep default behavior for rests
            } else {
                // Possibly more complex similarity check for chords
            }

            bool shouldMerge = (!hardSplit && lastPitches == curPitches);
            if (!shouldMerge && !hardSplit && smallPitchChange && (c.duration < 0.065f || last.duration < 0.065f)) {
                shouldMerge = true;
            }

            if (shouldMerge) {
                last.duration += c.duration;
                for (auto& n : last.notes) n.duration = last.duration;
                // If merging due to pitch change, we might want to pick the "longer" or "stronger" pitch
                // but for now, we'll stick to the previous pitch to keep it stable.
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
                float shortLimit = (std::max)(0.18f, tuning.gridStepBeats * 0.75f); // Carefully balanced for A8 (0.185) vs noise

                std::vector<Note> kept;
                kept.reserve(2);
                auto keepIfValid = [&](int pitch, bool lowSide) {
                    if (pitch <= 0) return;
                    bool supported = isSupported(i, pitch, lowSide);
                    
                    // Stricter noise rejection for short, unsupported notes
                    // If no neighbor support, we need a very strong onset OR longer duration
                    float minDurationForUnsupported = 0.20f; 
                    if (!supported && c.duration <= minDurationForUnsupported && !strongOnset) {
                         // Even more aggressive for very short bursts - but allow 16th notes at fast tempos
                         // For 16th note at BPM 122: 60/(122*4) = 0.122s, so threshold should be lower
                         float veryShortThreshold = 0.08f;  // Only reject truly tiny bursts (< 80ms)
                         if (c.duration <= veryShortThreshold) return;
                         // Check onset strength if it's borderline
                         float onsetStr = 0.0f;
                         auto itO = onsetBoundaryStrength.find(startFrame);
                         if (itO != onsetBoundaryStrength.end()) onsetStr = itO->second;
                         if (onsetStr < tuning.hardSplitMinOnsetStrength * 1.0f) return;  // Reduced multiplier from 1.5 to 1.0
                    }
                    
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

        // --- NEW: Bar-level Rhythm Normalization ---
        if (!detectedChords.empty()) {
            int beatsPerMeasure = EstimateBeatsPerMeasure(detectedChords);
            double currentMeasureDuration = 0.0;
            size_t measureStartIndex = 0;
            
            auto finalizeMeasure = [&](size_t endIndex, int mIdx) {
                if (endIndex <= measureStartIndex) return;
                
                double total = 0.0;
                for (size_t i = measureStartIndex; i < endIndex; ++i) {
                    total += static_cast<double>(detectedChords[i].duration);
                }

                if (std::abs(total - beatsPerMeasure) > 0.001) {
                    double scale = static_cast<double>(beatsPerMeasure) / total;
                    // Only scale if the deviation isn't too extreme (prevents weird results on very broken measures)
                    if (scale > 0.5 && scale < 2.0) {
                        for (size_t i = measureStartIndex; i < endIndex; ++i) {
                            detectedChords[i].duration = static_cast<float>(static_cast<double>(detectedChords[i].duration) * scale);
                            for (auto& n : detectedChords[i].notes) {
                                n.duration = detectedChords[i].duration;
                            }
                        }
                    }
                }
                
                // Update duration and measure index after normalization
                for (size_t i = measureStartIndex; i < endIndex; ++i) {
                    detectedChords[i].measure = mIdx;
                }
                measureStartIndex = endIndex;
            };

            double totalAccumulated = 0.0;
            int measureIdx = 0;
            for (size_t i = 0; i < detectedChords.size(); ++i) {
                double nextTotal = totalAccumulated + static_cast<double>(detectedChords[i].duration);
                // If this chord crosses a measure boundary or we're at the end
                if (nextTotal >= static_cast<double>(measureIdx + 1) * beatsPerMeasure - 0.05) {
                    finalizeMeasure(i + 1, measureIdx);
                    totalAccumulated = static_cast<double>(measureIdx + 1) * beatsPerMeasure;
                    measureIdx++;
                } else {
                    totalAccumulated = nextTotal;
                }
            }
            // Final incomplete measure if any
            finalizeMeasure(detectedChords.size(), measureIdx);
        }
    }

    if (progressCallback) progressCallback(100);
    LogND("DetectChords finishing. Chords found: " + std::to_string(detectedChords.size()));
    } catch (const std::exception& e) {
        LogND(std::string("CRASH PREVENTED in DetectChords: ") + e.what());
    } catch (...) {
        LogND("CRASH PREVENTED in DetectChords: Unknown exception");
    }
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
