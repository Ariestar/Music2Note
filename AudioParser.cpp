#include "AudioParser.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <cctype>

// minimp3 实现
#define MINIMP3_IMPLEMENTATION
#include "third_party/minimp3_ex.h"

// dr_flac 实现
#define DR_FLAC_IMPLEMENTATION
#include "third_party/dr_flac.h"

// stb_vorbis - 直接包含 .c 文件作为头文件使用
#include "third_party/stb_vorbis.c"

// Convert wide string to UTF-8 for std::ifstream paths
std::string AudioParser::WideToUTF8(const std::wstring& wstr) {
    if (wstr.empty()) return {};
    int size_needed = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()),
                                          nullptr, 0, nullptr, nullptr);
    if (size_needed <= 0) return {};
    std::string out(size_needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), static_cast<int>(wstr.size()),
                        out.data(), size_needed, nullptr, nullptr);
    return out;
}

uint32_t AudioParser::FourCC(const char* str) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(str[0])) << 0) |
           (static_cast<uint32_t>(static_cast<uint8_t>(str[1])) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(str[2])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(str[3])) << 24);
}

uint32_t AudioParser::ReadUint32LE(std::istream& stream) {
    uint8_t b[4];
    if (!stream.read(reinterpret_cast<char*>(b), 4)) {
        throw std::runtime_error("Failed to read 4 bytes");
    }
    return b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24);
}

uint16_t AudioParser::ReadUint16LE(std::istream& stream) {
    uint8_t b[2];
    if (!stream.read(reinterpret_cast<char*>(b), 2)) {
        throw std::runtime_error("Failed to read 2 bytes");
    }
    return b[0] | (b[1] << 8);
}

bool AudioParser::LoadWav(const std::wstring& filePath,
                          std::vector<int16_t>& pcmData,
                          WavHeader& header) {
    pcmData.clear();

    std::string path = WideToUTF8(filePath);
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        std::cerr << "Failed to open file: " << path << std::endl;
        return false;
    }

    const std::streamsize fileSize = file.tellg();
    file.seekg(0, std::ios::beg);
    if (fileSize < static_cast<std::streamsize>(sizeof(WavHeader))) {
        std::cerr << "File too small for WAV header\n";
        return false;
    }

    header.chunkId = ReadUint32LE(file);
    header.chunkSize = ReadUint32LE(file);
    header.format = ReadUint32LE(file);
    if (header.chunkId != FourCC("RIFF") || header.format != FourCC("WAVE")) {
        std::cerr << "Invalid RIFF/WAVE header\n";
        return false;
    }

    bool foundFmt = false;
    while (!foundFmt && file.good() && file.tellg() < fileSize) {
        uint32_t id = ReadUint32LE(file);
        uint32_t size = ReadUint32LE(file);
        if (id == FourCC("fmt ")) {
            foundFmt = true;
            header.subchunk1Id = id;
            header.subchunk1Size = size;
            header.audioFormat = ReadUint16LE(file);
            header.numChannels = ReadUint16LE(file);
            header.sampleRate = ReadUint32LE(file);
            header.byteRate = ReadUint32LE(file);
            header.blockAlign = ReadUint16LE(file);
            header.bitsPerSample = ReadUint16LE(file);
            if (size > 16) {
                file.seekg(size - 16, std::ios::cur);
            }
        } else {
            file.seekg(size + (size & 1), std::ios::cur); // skip chunk + pad
        }
    }

    if (!foundFmt) {
        std::cerr << "fmt chunk not found\n";
        return false;
    }

    bool foundData = false;
    while (!foundData && file.good() && file.tellg() < fileSize) {
        uint32_t id = ReadUint32LE(file);
        uint32_t size = ReadUint32LE(file);
        if (id == FourCC("data")) {
            foundData = true;
            header.subchunk2Id = id;
            header.subchunk2Size = size;
        } else {
            file.seekg(size + (size & 1), std::ios::cur);
        }
    }

    if (!foundData || header.subchunk2Size == 0) {
        std::cerr << "data chunk missing or empty\n";
        return false;
    }

    if (!ValidateWavFormat(header)) {
        std::cerr << "Unsupported WAV format: fmt=" << header.audioFormat
                  << " bits=" << header.bitsPerSample << "\n";
        return false;
    }

    const size_t sampleSize = header.bitsPerSample / 8;
    const size_t sampleCount = header.subchunk2Size / sampleSize;
    if (header.subchunk2Size % sampleSize != 0) {
        std::cerr << "Data size not aligned to sample size\n";
        return false;
    }

    std::vector<uint8_t> raw(header.subchunk2Size);
    if (!file.read(reinterpret_cast<char*>(raw.data()), raw.size())) {
        std::cerr << "Failed to read PCM data\n";
        return false;
    }

    pcmData.resize(sampleCount);

    if (header.bitsPerSample == 8) {
        for (size_t i = 0; i < sampleCount; ++i) {
            pcmData[i] = static_cast<int16_t>((static_cast<int32_t>(raw[i]) - 128) * 256);
        }
    } else if (header.bitsPerSample == 16) {
        std::memcpy(pcmData.data(), raw.data(), raw.size());
    } else if (header.bitsPerSample == 24) {
        Convert24BitTo16Bit(raw.data(), pcmData.data(), sampleCount);
    } else if (header.bitsPerSample == 32) {
        if (header.audioFormat == 1) { // PCM int32
            Convert32BitIntTo16Bit(raw.data(), pcmData.data(), sampleCount);
        } else { // IEEE float
            Convert32BitFloatTo16Bit(raw.data(), pcmData.data(), sampleCount);
        }
    }

    if (header.numChannels > 1) {
        ConvertToMono(pcmData, header.numChannels);
    }

    return true;
}

float AudioParser::GetDuration(const WavHeader& header) {
    const size_t sampleCount = header.subchunk2Size / (header.bitsPerSample / 8);
    return static_cast<float>(sampleCount) / header.sampleRate / header.numChannels;
}

void AudioParser::ConvertToMono(std::vector<int16_t>& pcmData, int numChannels) {
    if (numChannels == 1 || pcmData.empty()) return;
    const size_t frameCount = pcmData.size() / numChannels;
    std::vector<int16_t> mono(frameCount);
    for (size_t i = 0; i < frameCount; ++i) {
        int32_t sum = 0;
        for (int ch = 0; ch < numChannels; ++ch) {
            sum += pcmData[i * numChannels + ch];
        }
        mono[i] = static_cast<int16_t>(sum / numChannels);
    }
    pcmData.swap(mono);
}

bool AudioParser::ValidateWavFormat(const WavHeader& header) {
    if (header.chunkId != FourCC("RIFF") || header.format != FourCC("WAVE")) return false;
    if (header.subchunk1Id != FourCC("fmt ")) return false;
    if (header.audioFormat != 1 && header.audioFormat != 3) return false; // PCM or IEEE float
    if (header.sampleRate < 6000 || header.sampleRate > 384000) return false;
    if (header.numChannels < 1 || header.numChannels > 12) return false;
    if (header.bitsPerSample != 8 &&
        header.bitsPerSample != 16 &&
        header.bitsPerSample != 24 &&
        header.bitsPerSample != 32) return false;
    return true;
}

void AudioParser::Convert24BitTo16Bit(const uint8_t* src, int16_t* dst, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        int32_t sample = (static_cast<int32_t>(src[i * 3 + 0]) << 0) |
                         (static_cast<int32_t>(src[i * 3 + 1]) << 8) |
                         (static_cast<int32_t>(src[i * 3 + 2]) << 16);
        if (sample & 0x00800000) sample |= 0xFF000000; // sign-extend
        sample >>= 8;
        sample = std::clamp(sample, -32768, 32767);
        dst[i] = static_cast<int16_t>(sample);
    }
}

void AudioParser::Convert32BitIntTo16Bit(const uint8_t* src, int16_t* dst, size_t count) {
    // 扫描最大值进行归一化
    int32_t maxVal = 0;
    std::vector<int32_t> temp(count);
    
    for (size_t i = 0; i < count; ++i) {
        int32_t sample = (static_cast<int32_t>(src[i * 4 + 0]) << 0) |
                         (static_cast<int32_t>(src[i * 4 + 1]) << 8) |
                         (static_cast<int32_t>(src[i * 4 + 2]) << 16) |
                         (static_cast<int32_t>(src[i * 4 + 3]) << 24);
        temp[i] = sample;
        if (std::abs(sample) > maxVal) maxVal = std::abs(sample);
    }

    double scale = 1.0;
    if (maxVal > 0) {
        scale = 32767.0 / static_cast<double>(maxVal);
    }

    for (size_t i = 0; i < count; ++i) {
        double s = static_cast<double>(temp[i]) * scale;
        int32_t sample = static_cast<int32_t>(std::round(s));
        dst[i] = static_cast<int16_t>(std::clamp(sample, -32768, 32767));
    }
}

void AudioParser::Convert32BitFloatTo16Bit(const uint8_t* src, int16_t* dst, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        float f;
        std::memcpy(&f, src + i * 4, sizeof(float));
        int32_t sample = static_cast<int32_t>(std::round(f * 32767.0f));
        sample = std::clamp(sample, -32768, 32767);
        dst[i] = static_cast<int16_t>(sample);
    }
}

// 根据扩展名检测音频格式
AudioFormat AudioParser::DetectFormatByExtension(const std::wstring& filePath) {
    size_t dotPos = filePath.rfind(L'.');
    if (dotPos == std::wstring::npos) {
        return AudioFormat::Unknown;
    }
    
    std::wstring ext = filePath.substr(dotPos);
    // 转换为小写
    for (auto& c : ext) {
        c = std::towlower(c);
    }
    
    if (ext == L".wav") return AudioFormat::WAV;
    if (ext == L".mp3") return AudioFormat::MP3;
    if (ext == L".flac") return AudioFormat::FLAC;
    if (ext == L".ogg") return AudioFormat::OGG;
    
    return AudioFormat::Unknown;
}

// 格式检测（公开接口）
AudioFormat AudioParser::DetectFormat(const std::wstring& filePath) {
    return DetectFormatByExtension(filePath);
}

// MP3 加载
bool AudioParser::LoadMp3(const std::wstring& filePath,
                          std::vector<int16_t>& pcmData,
                          AudioInfo& info) {
    pcmData.clear();
    
    mp3dec_t mp3d;
    mp3dec_file_info_t fileInfo;
    memset(&fileInfo, 0, sizeof(fileInfo));
    
    std::string path = WideToUTF8(filePath);
    int result = mp3dec_load(&mp3d, path.c_str(), &fileInfo, NULL, NULL);
    
    if (result != 0 || fileInfo.samples == 0) {
        std::cerr << "Failed to decode MP3 file: " << path << std::endl;
        if (fileInfo.buffer) {
            free(fileInfo.buffer);
        }
        return false;
    }
    
    // 复制 PCM 数据
    pcmData.assign(fileInfo.buffer, fileInfo.buffer + fileInfo.samples);
    
    // 填充音频信息
    info.sampleRate = fileInfo.hz;
    info.channels = fileInfo.channels;
    info.bitsPerSample = 16; // minimp3 始终输出 16-bit
    info.format = AudioFormat::MP3;
    info.duration = static_cast<float>(fileInfo.samples) / fileInfo.hz / fileInfo.channels;
    
    // 释放 minimp3 分配的内存
    free(fileInfo.buffer);
    
    // 如果是多声道，转换为单声道
    if (info.channels > 1) {
        ConvertToMono(pcmData, info.channels);
        info.channels = 1;
    }
    
    return true;
}

// FLAC 加载
bool AudioParser::LoadFlac(const std::wstring& filePath,
                           std::vector<int16_t>& pcmData,
                           AudioInfo& info) {
    pcmData.clear();
    
    std::string path = WideToUTF8(filePath);
    
    unsigned int channels = 0;
    unsigned int sampleRate = 0;
    drflac_uint64 totalPCMFrameCount = 0;
    
    // dr_flac 返回 interleaved 32-bit signed samples
    drflac_int32* pSampleData = drflac_open_file_and_read_pcm_frames_s32(
        path.c_str(), &channels, &sampleRate, &totalPCMFrameCount, nullptr);
    
    if (!pSampleData || totalPCMFrameCount == 0) {
        std::cerr << "Failed to decode FLAC file: " << path << std::endl;
        if (pSampleData) drflac_free(pSampleData, nullptr);
        return false;
    }
    
    // 转换为 16-bit
    size_t totalSamples = static_cast<size_t>(totalPCMFrameCount * channels);

    // 扫描最大峰值进行归一化，避免直接位移导致的量化损失
    int32_t maxVal = 0;
    for (size_t i = 0; i < totalSamples; ++i) {
        int32_t val = std::abs(pSampleData[i]);
        if (val > maxVal) maxVal = val;
    }
    pcmData.resize(totalSamples);
    for (size_t i = 0; i < totalSamples; ++i) {
        // 32-bit to 16-bit: 右移 16 位
        int32_t sample = pSampleData[i] >> 16;
        pcmData[i] = static_cast<int16_t>(std::clamp(sample, -32768, 32767));
    }
    
    drflac_free(pSampleData, nullptr);
    
    // 填充音频信息
    info.sampleRate = sampleRate;
    info.channels = static_cast<uint16_t>(channels);
    info.bitsPerSample = 16;
    info.format = AudioFormat::FLAC;
    info.duration = static_cast<float>(totalPCMFrameCount) / sampleRate;
    
    // 转换为单声道
    if (info.channels > 1) {
        ConvertToMono(pcmData, info.channels);
        info.channels = 1;
    }
    
    return true;
}

// OGG 加载
bool AudioParser::LoadOgg(const std::wstring& filePath,
                          std::vector<int16_t>& pcmData,
                          AudioInfo& info) {
    pcmData.clear();
    
    std::string path = WideToUTF8(filePath);
    
    int channels = 0;
    int sampleRate = 0;
    short* output = nullptr;
    
    // stb_vorbis 直接解码为 interleaved 16-bit signed samples
    int samples = stb_vorbis_decode_filename(path.c_str(), &channels, &sampleRate, &output);
    
    if (samples <= 0 || !output) {
        std::cerr << "Failed to decode OGG file: " << path << std::endl;
        if (output) free(output);
        return false;
    }
    
    // 复制 PCM 数据
    size_t totalSamples = static_cast<size_t>(samples * channels);
    pcmData.assign(output, output + totalSamples);
    
    free(output);
    
    // 填充音频信息
    info.sampleRate = static_cast<uint32_t>(sampleRate);
    info.channels = static_cast<uint16_t>(channels);
    info.bitsPerSample = 16;
    info.format = AudioFormat::OGG;
    info.duration = static_cast<float>(samples) / sampleRate;
    
    // 转换为单声道
    if (info.channels > 1) {
        ConvertToMono(pcmData, info.channels);
        info.channels = 1;
    }
    
    return true;
}

// 统一加载接口
bool AudioParser::LoadAudio(const std::wstring& filePath,
                            std::vector<int16_t>& pcmData,
                            AudioInfo& info) {
    AudioFormat format = DetectFormat(filePath);
    bool success = false;
    
    switch (format) {
    case AudioFormat::WAV: {
        WavHeader header;
        if (LoadWav(filePath, pcmData, header)) {
            info.sampleRate = header.sampleRate;
            info.channels = 1;
            info.bitsPerSample = 16;
            info.format = AudioFormat::WAV;
            info.duration = GetDuration(header);
            success = true;
        }
        break;
    }
    
    case AudioFormat::MP3:
        success = LoadMp3(filePath, pcmData, info);
        break;
    
    case AudioFormat::FLAC:
        success = LoadFlac(filePath, pcmData, info);
        break;
    
    case AudioFormat::OGG:
        success = LoadOgg(filePath, pcmData, info);
        break;
    
    default:
        std::cerr << "Unknown audio format\n";
        return false;
    }

    if (success) {
        // 应用高通滤波器，滤除 80Hz 以下的低频噪音 (以及直流偏移)
        ApplyHighPassFilter(pcmData, info.sampleRate, 80.0f);
    }

    return success;
}

// 简单的一阶 IIR 高通滤波器
void AudioParser::ApplyHighPassFilter(std::vector<int16_t>& pcmData, uint32_t sampleRate, float cutoffFreq) {
    if (pcmData.empty() || sampleRate == 0) return;

    // RC = 1 / (2 * pi * fc)
    // alpha = RC / (RC + dt)
    // dt = 1 / fs
    const float dt = 1.0f / static_cast<float>(sampleRate);
    const float rc = 1.0f / (2.0f * 3.14159265359f * cutoffFreq);
    const float alpha = rc / (rc + dt);

    float prevInput = static_cast<float>(pcmData[0]);
    float prevOutput = static_cast<float>(pcmData[0]);

    // 原地处理
    for (size_t i = 1; i < pcmData.size(); ++i) {
        float input = static_cast<float>(pcmData[i]);
        float output = alpha * (prevOutput + input - prevInput);
        
        // 更新状态
        prevInput = input;
        prevOutput = output;

        // 写入结果 (带限幅)
        if (output > 32767.0f) output = 32767.0f;
        if (output < -32768.0f) output = -32768.0f;
        pcmData[i] = static_cast<int16_t>(output);
    }
}