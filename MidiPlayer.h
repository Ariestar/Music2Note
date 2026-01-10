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

    // 开始播放
    // chords: 和弦序列
    // bpm: 每分钟拍数
    void Play(const std::vector<Chords>& chords, int bpm);

    // 停止播放
    void Stop();

    // 是否正在播放
    bool IsPlaying() const;

private:
    // MIDI 输出设备句柄
    HMIDIOUT hMidiOut = nullptr;
    
    // 播放控制
    std::atomic<bool> isPlaying = false;
    std::thread playThread;
    
    // 互斥锁（保护设备访问）
    std::mutex deviceMutex;

    // 打开/关闭 MIDI 设备
    bool OpenDevice();
    void CloseDevice();

    // 发送 MIDI 消息
    // status: 0x90=NoteOn, 0x80=NoteOff
    // channel: 0-15
    // data1: pitch (0-127)
    // data2: velocity (0-127)
    void SendShortMsg(unsigned char status, unsigned char channel, unsigned char data1, unsigned char data2);

    // 播放线程函数
    void PlayThreadFunc(std::vector<Chords> chords, int bpm);
};
