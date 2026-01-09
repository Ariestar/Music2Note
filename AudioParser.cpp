#include "AudioParser.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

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
    for (size_t i = 0; i < count; ++i) {
        int32_t sample = (static_cast<int32_t>(src[i * 4 + 0]) << 0) |
                         (static_cast<int32_t>(src[i * 4 + 1]) << 8) |
                         (static_cast<int32_t>(src[i * 4 + 2]) << 16) |
                         (static_cast<int32_t>(src[i * 4 + 3]) << 24);
        sample >>= 16;
        sample = std::clamp(sample, -32768, 32767);
        dst[i] = static_cast<int16_t>(sample);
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