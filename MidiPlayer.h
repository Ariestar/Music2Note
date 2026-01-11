#pragma once
#include <windows.h>
#include <mmsystem.h>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include "MusicData.h" // For Chords/Note definitions

#pragma comment(lib, "winmm.lib")

class MidiPlayer {
public:
    MidiPlayer();
    ~MidiPlayer();

    // 播放乐谱
    void Play(const std::vector<Chords>& chords, int bpm);

    // 停止播放
    void Stop();

    // 是否正在播放
    bool IsPlaying() const;

private:
    HMIDIOUT hMidiOut = nullptr;
    
    std::atomic<bool> isPlaying = false;
    std::thread playThread;
    
    std::mutex deviceMutex;

    bool OpenDevice();
    void CloseDevice();

    void SendShortMsg(unsigned char status, unsigned char channel, unsigned char data1, unsigned char data2);

    void PlayThreadFunc(std::vector<Chords> chords, int bpm);
};
