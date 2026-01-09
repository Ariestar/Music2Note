#pragma once
#include <windows.h>
#include <gdiplus.h>
#include <vector>
#include <utility>
#include "MainWindow.h"

#pragma comment(lib, "gdiplus.lib")

class SheetRenderer {
public:
    // 绘制乐谱（支持滚动偏移和缩放）
    static void Draw(HDC hdc, const RECT& rect, const std::vector<Chords>& chords,
        const std::vector<NoteGroup>& noteGroups, int scrollY = 0, float scale = 1.0f);

    // 计算内容总高度（用于滚动条）
    static int CalculateContentHeight(const RECT& rect, const std::vector<Chords>& chords, float scale = 1.0f);

    // 归一化音高到合理显示范围（避免超出五线谱太多）
    static std::vector<Chords> NormalizePitchRange(const std::vector<Chords>& chords);

    // GDI+ 初始化/清理
    static void InitGdiPlus();
    static void ShutdownGdiPlus();

private:
    // GDI+ token
    static ULONG_PTR gdiplusToken;

    // 谱表配置
    struct StaffConfig {
        int lineSpacing = 16;         // 线间距
        int staffWidth = 800;         // 谱表宽度
        int staffTop = 80;            // 谱表顶部Y坐标
        int leftMargin = 100;         // 左边距
        int rightMargin = 40;         // 右边距
        int measureSpacing = 200;     // 小节间距
    };

    // 颜色方案
    struct ColorScheme {
        static constexpr COLORREF background = RGB(255, 255, 255);   // 白色背景
        static constexpr COLORREF staffLine = RGB(80, 80, 80);       // 深灰五线谱
        static constexpr COLORREF measureBar = RGB(96, 96, 96);      // 中灰小节线
        static constexpr COLORREF noteColor = RGB(26, 26, 26);       // 近黑音符
        static constexpr COLORREF clefColor = RGB(26, 26, 26);       // 谱号颜色
    };

    // 绝对坐标绘制函数（用于滚动）
    static void DrawStaffAt(Gdiplus::Graphics& g, int staffTop, const StaffConfig& config);
    static void DrawTrebleClefAt(Gdiplus::Graphics& g, int staffTop, const StaffConfig& config);
    static void DrawTimeSignatureAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config);
    static void DrawMeasureBarAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config);
    static void DrawEndBarAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config);
    static void DrawChordAt(Gdiplus::Graphics& g, int x, int staffTop,
        const std::vector<Note>& notes, float duration, const StaffConfig& config);

    // 音符绘制（绝对坐标）
    static void DrawNoteHeadAt(Gdiplus::Graphics& g, int x, int y, bool isFilled,
        int accidental, const StaffConfig& config);
    static void DrawNoteStemAt(Gdiplus::Graphics& g, int x, int y, bool isUp,
        float duration, const StaffConfig& config);
    static void DrawFlagAt(Gdiplus::Graphics& g, int x, int y, bool isUp,
        float duration, const StaffConfig& config);
    static void DrawAccidentalAt(Gdiplus::Graphics& g, int x, int y, int accidental,
        const StaffConfig& config);
    static void DrawLedgerLinesAt(Gdiplus::Graphics& g, int x, int y, int staffTop, int pitch, const StaffConfig& config);

    // 智能行高计算
    static std::vector<std::pair<size_t, size_t>> CalculateLineRanges(
        const RECT& rect, const std::vector<Chords>& chords);
    static std::pair<int, int> GetPitchRange(const std::vector<Chords>& chords, 
        size_t start, size_t end);
    static int CalculateLineHeight(int minPitch, int maxPitch, const StaffConfig& config);

    // 辅助函数
    static int PitchToStaffPosition(int pitch);  // MIDI pitch 转五线谱音级
    static int GetNoteYAt(int staffTop, int pitch, const StaffConfig& config);
    static bool ShouldStemUp(const std::vector<Note>& notes);
    static int GetNoteSpacing(float duration);

    // 音符尺寸常量（优化后）
    static const int HEAD_WIDTH = 14;  
    static const int HEAD_HEIGHT = 11;  
    static const int STEM_LENGTH = 45; 
};
