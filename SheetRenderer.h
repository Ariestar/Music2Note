#pragma once
#include <windows.h>
#include <vector>
#include "MainWindow.h"

class SheetRenderer {
public:
    static void Draw(HDC hdc, const RECT& rect, const std::vector<Chords>& chords,
        const std::vector<NoteGroup>& noteGroups);

private:
    // 谱表配置
    struct StaffConfig {
        int lineSpacing = 12;         // 线间距（增大以美化）
        int staffWidth = 800;         // 谱表宽度
        int staffTop = 60;            // 谱表顶部Y坐标
        int leftMargin = 80;          // 左边距
        int rightMargin = 30;         // 右边距
        int measureSpacing = 200;     // 小节间距
    };

    static void DrawStaff(HDC hdc, const RECT& rect, const StaffConfig& config);
    static void DrawTrebleClef(HDC hdc, const RECT& rect, const StaffConfig& config);
    static void DrawTimeSignature(HDC hdc, const RECT& rect, int x, const StaffConfig& config);
    static void DrawKeySignature(HDC hdc, const RECT& rect, int x, const StaffConfig& config);
    static void DrawMeasureBar(HDC hdc, const RECT& rect, int x, int currentStaffTop, const StaffConfig& config);
    static void DrawChord(HDC hdc, const RECT& rect, int x, const std::vector<Note>& notes,
        float duration, const StaffConfig& config);
    static void DrawBeams(HDC hdc, const RECT& rect, const std::vector<NoteGroup>& groups,
        const StaffConfig& config);

    // 音符绘制
    static void DrawNoteHead(HDC hdc, int x, int y, bool isFilled,
        int accidental, const StaffConfig& config);
    static void DrawNoteStem(HDC hdc, int x, int y, bool isUp,
        float duration, const StaffConfig& config);
    static void DrawFlag(HDC hdc, int x, int y, bool isUp,
        float duration, const StaffConfig& config);
    static void DrawAccidental(HDC hdc, int x, int y, int accidental,
        const StaffConfig& config);
    static void DrawLedgerLines(HDC hdc, int x, int y, int pitch, const StaffConfig& config);

    // 辅助函数
    static int GetNoteY(const RECT& rect, int pitch, const StaffConfig& config);
    static bool ShouldStemUp(const std::vector<Note>& notes);
    static float CalculateBeamAngle(const NoteGroup& group, const StaffConfig& config);
    static int GetNoteSpacing(float duration);

    // 音符尺寸常量（增大以美化）
    static const int HEAD_WIDTH = 12;
    static const int HEAD_HEIGHT = 9;
    static const int STEM_LENGTH = 40;
};
