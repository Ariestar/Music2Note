#pragma once
#include <vector>

// 音符
struct Note {
    int pitch;
    float duration;
    int accidental;
};

// 和弦
struct Chords {
    std::vector<Note> notes;
    float duration = 0.0f;
    int measure = 0;
};

// 符杠分组
struct NoteGroup {
    std::vector<size_t> chordIndices;
    float duration = 0.25f;
    bool stemUp = true;
    int measure = 0;
    int preferredStaff = 0;
};
