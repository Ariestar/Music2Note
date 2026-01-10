#pragma once
#include <vector>

// 音符结构
struct Note {
    int pitch;       // MIDI 音高，60=C4，69=A4
    float duration;  // 时值，0.25=十六分，0.5=八分，1.0=四分
    int accidental;  // 升降号：0=还原，1=升号，-1=降号
};

// 和弦结构
struct Chords {
    std::vector<Note> notes;  // 和弦中的音
    float duration = 0.0f;    // 持续时值
    int measure = 0;          // 所在小节
};

// 符杠分组（用于连杆绘制）
struct NoteGroup {
    std::vector<size_t> chordIndices;  // 这组中的和弦索引
    float duration = 0.25f;             // 音符时值（决定符杠层数）
    bool stemUp = true;                 // 符干方向
    int measure = 0;                    // 所在小节
    int preferredStaff = 0;             // 0=Auto, 1=Treble, 2=Bass
};
