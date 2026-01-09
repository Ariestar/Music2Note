#pragma once
#include <vector>
#include <cstdint>
#include <string>
#include <fstream>
#include <iostream>
#include <windows.h>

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
    static bool LoadWav(const std::wstring& filePath,
        std::vector<int16_t>& pcmData,
        WavHeader& header);

    static float GetDuration(const WavHeader& header);
    static void ConvertToMono(std::vector<int16_t>& pcmData, int numChannels);
    static bool ValidateWavFormat(const WavHeader& header);

private:
    static uint32_t FourCC(const char* str);
    static void Convert24BitTo16Bit(const uint8_t* src, int16_t* dst, size_t count);
    static void Convert32BitIntTo16Bit(const uint8_t* src, int16_t* dst, size_t count);
    static void Convert32BitFloatTo16Bit(const uint8_t* src, int16_t* dst, size_t count);
    static uint32_t ReadUint32LE(std::istream& stream);
    static uint16_t ReadUint16LE(std::istream& stream);
    static std::string WideToUTF8(const std::wstring& wstr);
};