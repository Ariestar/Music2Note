#pragma once
#include <vector>
#include <cstdint>
#include <string>
#include <fstream>
#include <iostream>
#include <windows.h>

// 音频格式枚举
enum class AudioFormat {
    Unknown,
    WAV,
    MP3,
    FLAC,  // 预留
    OGG    // 预留
};

// 统一的音频信息结构
struct AudioInfo {
    uint32_t sampleRate = 0;    // 采样率
    uint16_t channels = 0;      // 声道数
    uint16_t bitsPerSample = 0; // 位深
    float duration = 0.0f;      // 时长（秒）
    AudioFormat format = AudioFormat::Unknown; // 源文件格式
};

#pragma pack(push, 1)
struct WavHeader {
    uint32_t chunkId;       // "RIFF"
    uint32_t chunkSize;     // File size - 8
    uint32_t format;        // "WAVE"
    uint32_t subchunk1Id;   // "fmt "
    uint32_t subchunk1Size; // For PCM this is 16
    uint16_t audioFormat;   // 1 = PCM, 3 = IEEE float
    uint16_t numChannels;
    uint32_t sampleRate;
    uint32_t byteRate;
    uint16_t blockAlign;
    uint16_t bitsPerSample;
    uint32_t subchunk2Id;   // "data"
    uint32_t subchunk2Size; // Data size in bytes
};
#pragma pack(pop)

class AudioParser {
public:
    // 统一加载接口 - 自动检测格式
    static bool LoadAudio(const std::wstring& filePath,
        std::vector<int16_t>& pcmData,
        AudioInfo& info);

    // 格式检测
    static AudioFormat DetectFormat(const std::wstring& filePath);

    // WAV 加载（内部使用，保持兼容）
    static bool LoadWav(const std::wstring& filePath,
        std::vector<int16_t>& pcmData,
        WavHeader& header);

    // MP3 加载
    static bool LoadMp3(const std::wstring& filePath,
        std::vector<int16_t>& pcmData,
        AudioInfo& info);

    // FLAC 加载
    static bool LoadFlac(const std::wstring& filePath,
        std::vector<int16_t>& pcmData,
        AudioInfo& info);

    // OGG 加载
    static bool LoadOgg(const std::wstring& filePath,
        std::vector<int16_t>& pcmData,
        AudioInfo& info);

    static float GetDuration(const WavHeader& header);
    static void ConvertToMono(std::vector<int16_t>& pcmData, int numChannels);
    static bool ValidateWavFormat(const WavHeader& header);
    
    // 工具函数
    static std::string WideToUTF8(const std::wstring& wstr);
    
    // 应用高通滤波器（消除低频噪声）
    static void ApplyHighPassFilter(std::vector<int16_t>& pcmData, uint32_t sampleRate, float cutoffFreq = 50.0f);

private:
    static uint32_t FourCC(const char* str);
    static void Convert24BitTo16Bit(const uint8_t* src, int16_t* dst, size_t count);
    static void Convert32BitIntTo16Bit(const uint8_t* src, int16_t* dst, size_t count);
    static void Convert32BitFloatTo16Bit(const uint8_t* src, int16_t* dst, size_t count);
    static uint32_t ReadUint32LE(std::istream& stream);
    static uint16_t ReadUint16LE(std::istream& stream);
    
    // 根据扩展名检测格式
    static AudioFormat DetectFormatByExtension(const std::wstring& filePath);
};