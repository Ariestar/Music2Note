#include "MidiPlayer.h"
#include <iostream>

MidiPlayer::MidiPlayer() {
    // 构造时不打开设备，播放时才打开
}

MidiPlayer::~MidiPlayer() {
    Stop();
}

bool MidiPlayer::OpenDevice() {
    std::lock_guard<std::mutex> lock(deviceMutex);
    if (hMidiOut != nullptr) return true;

    // 打开默认 MIDI 设备 (ID = -1)
    MMRESULT result = midiOutOpen(&hMidiOut, (UINT)-1, 0, 0, CALLBACK_NULL);
    return (result == MMSYSERR_NOERROR);
}

void MidiPlayer::CloseDevice() {
    std::lock_guard<std::mutex> lock(deviceMutex);
    if (hMidiOut) {
        midiOutReset(hMidiOut); // 停止所有声音
        midiOutClose(hMidiOut);
        hMidiOut = nullptr;
    }
}

void MidiPlayer::Stop() {
    isPlaying = false;
    if (playThread.joinable()) {
        playThread.join();
    }
    CloseDevice();
}

bool MidiPlayer::IsPlaying() const {
    return isPlaying;
}

void MidiPlayer::SendShortMsg(unsigned char status, unsigned char channel, unsigned char data1, unsigned char data2) {
    if (!hMidiOut) return;
    
    DWORD msg = (status | channel) | (data1 << 8) | (data2 << 16);
    midiOutShortMsg(hMidiOut, msg);
}

void MidiPlayer::Play(const std::vector<Chords>& chords, int bpm) {
    Stop(); // 确保之前的播放已停止

    if (chords.empty()) return;
    if (bpm <= 0) bpm = 120; // 默认 BPM

    if (!OpenDevice()) {
        OutputDebugStringW(L"MidiPlayer: 无法打开 MIDI 设备\n");
        return;
    }

    isPlaying = true;
    
    // 启动播放线程
    // 拷贝 chords 以避免外部修改影响播放
    playThread = std::thread(&MidiPlayer::PlayThreadFunc, this, chords, bpm);
}

void MidiPlayer::PlayThreadFunc(std::vector<Chords> chords, int bpm) {
    // 计算每拍时值（毫秒）
    // one beat (quarter note) = 60000 / BPM ms
    const double msPerBeat = 60000.0 / bpm;

    // 设置乐器：钢琴 (Program Change 0, Channel 0)
    {
        std::lock_guard<std::mutex> lock(deviceMutex);
        SendShortMsg(0xC0, 0, 0, 0); 
    }

    // 简单实现：顺序播放
    // 注意：这里的 chords 数据结构是顺序的，但实际上和弦内的音是同时发声的。
    // SheetRenderer 渲染也是基于顺序的 Chords 列表。
    // 为了简化，我们假设列表中的 each 'Chord' follows the previous one in time?
    // 检查 Chords 结构定义：
    // struct Chords { vector<Note> notes; float duration; int measure; };
    // 这意味着每个 Chord 持续 duration。
    
    for (const auto& chord : chords) {
        if (!isPlaying) break;

        // 1. Note On (开启和弦内的所有音符)
        if (!chord.notes.empty()) {
            std::lock_guard<std::mutex> lock(deviceMutex);
            for (const auto& note : chord.notes) {
                // Channel 0, Pitch, Velocity 100
                SendShortMsg(0x90, 0, (unsigned char)note.pitch, 100);
            }
        }

        // 2. 等待持续时间
        // duration 1.0 = one beat
        int delayMs = (int)(chord.duration * msPerBeat);
        // 稍微减少一点延迟，制造 articluation? 或者直接等待全长
        // 为了响应 Stop，我们分段等待
        const int stepMs = 50;
        int accumulated = 0;
        while (accumulated < delayMs && isPlaying) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(stepMs, delayMs - accumulated)));
            accumulated += stepMs;
        }

        // 3. Note Off (关闭和弦内的所有音符)
        if (!chord.notes.empty()) {
            std::lock_guard<std::mutex> lock(deviceMutex);
            for (const auto& note : chord.notes) {
                SendShortMsg(0x80, 0, (unsigned char)note.pitch, 0);
            }
        }
    }
    
    isPlaying = false;
    // 线程结束前可以自动关闭设备，或者留给下一次播放复用
    // CloseDevice(); // 在这里关闭会导致 Stop() 死锁 if called from main thread waiting for join
    // 最好在 Stop() 里统一关闭
}
