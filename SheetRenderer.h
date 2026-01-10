#pragma once
#include <windows.h>
#include <gdiplus.h>
#include <vector>
#include <utility>
#include "MainWindow.h"

struct BeatInfo;


#pragma comment(lib, "gdiplus.lib")

class SheetRenderer {
public:
    // 绘制乐谱（按页绘制，支持缩放，支持调号）
    static void Draw(HDC hdc, const RECT& rect, const std::vector<Chords>& chords,
        const std::vector<NoteGroup>& noteGroups, int currentPage = 0, float scale = 1.0f,
        int keyFifths = 0, int timeSigNumerator = 4, int timeSigDenominator = 4);

    // 计算总页数
    static int CalculateTotalPages(const RECT& rect, const std::vector<Chords>& chords, float scale = 1.0f);

    // 归一化音高到合理显示范围（避免超出五线谱太多）
    static std::vector<Chords> NormalizePitchRange(const std::vector<Chords>& chords);

    // 量化时值（将音符时值对齐到标准网格，如 1/4, 1/8, 1/16）
    static void QuantizeDurations(std::vector<Chords>& chords, const BeatInfo* beatInfo = nullptr);

    // GDI+ 初始化/清理
    static void InitGdiPlus();
    static void ShutdownGdiPlus();

private:
    // 将时间对齐到最近的节拍网格
    static float SnapToGrid(float time, const BeatInfo& beatInfo, float gridResolution = 0.25f);
    
    // 检测音符是否跨越小节边界
    static bool CrossesMeasureBoundary(float startBeat, float duration, int beatsPerMeasure);
    // GDI+ token
    static ULONG_PTR gdiplusToken;

    // 谱表配置
    struct StaffConfig {
        int lineSpacing = 16;         // 线间距
        int staffWidth = 800;         // 谱表宽度
        int staffTop = 50;            // 谱表顶部Y坐标（页面上边距）
        int leftMargin = 100;         // 左边距
        int rightMargin = 40;         // 右边距
        int measureSpacing = 200;     // 小节间距
        int grandStaffGap = 48;       // 大谱表上下谱表间距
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
    static void DrawGrandStaffAt(Gdiplus::Graphics& g, int trebleTop, const StaffConfig& config);  // 大谱表
    static void DrawTrebleClefAt(Gdiplus::Graphics& g, int staffTop, const StaffConfig& config);
    static void DrawBassClefAt(Gdiplus::Graphics& g, int staffTop, const StaffConfig& config);    // 低音谱号
    static void DrawTimeSignatureAt(Gdiplus::Graphics& g, int x, int staffTop, int numerator, int denominator, const StaffConfig& config);
    static void DrawGrandStaffTimeSignatureAt(Gdiplus::Graphics& g, int x, int trebleTop, int numerator, int denominator, const StaffConfig& config);  // 大谱表拍号
    static void DrawMeasureBarAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config);
    static void DrawGrandStaffMeasureBarAt(Gdiplus::Graphics& g, int x, int trebleTop, const StaffConfig& config);  // 大谱表小节线
    static void DrawEndBarAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config);
    static void DrawGrandStaffEndBarAt(Gdiplus::Graphics& g, int x, int trebleTop, const StaffConfig& config);  // 大谱表结束线
    static int DrawKeySignatureAt(Gdiplus::Graphics& g, int x, int staffTop, int fifths, const StaffConfig& config);
    static int DrawGrandStaffKeySignatureAt(Gdiplus::Graphics& g, int x, int trebleTop, int fifths, const StaffConfig& config);  // 大谱表调号
    static void DrawChordAt(Gdiplus::Graphics& g, int x, int staffTop,
        const std::vector<Note>& notes, float duration, const StaffConfig& config);
    static void DrawGrandStaffChordAt(Gdiplus::Graphics& g, int x, int trebleTop,
        const std::vector<Note>& notes, float duration, int splitPitch, const StaffConfig& config,
        bool skipFlag = false);  // 大谱表和弦，skipFlag=true时跳过符尾（用于符杠）

    // 音符绘制（绝对坐标）
    static void DrawNoteHeadAt(Gdiplus::Graphics& g, int x, int y, bool isFilled,
        int accidental, const StaffConfig& config);
    static void DrawNoteStemAt(Gdiplus::Graphics& g, int x, int y, bool isUp,
        float duration, const StaffConfig& config, bool skipFlag = false);
    static void DrawFlagAt(Gdiplus::Graphics& g, int x, int y, bool isUp,
        float duration, const StaffConfig& config);
    static void DrawAccidentalAt(Gdiplus::Graphics& g, int x, int y, int accidental,
        const StaffConfig& config);
    static void DrawLedgerLinesAt(Gdiplus::Graphics& g, int x, int y, int staffTop, int pitch, const StaffConfig& config);

    static void DrawOttavaAt(Gdiplus::Graphics& g, int x, int endX, int staffTop, bool isAbove, const StaffConfig& config);

    // 智能行高计算
    static std::vector<std::pair<size_t, size_t>> CalculateLineRanges(
        const RECT& rect, const std::vector<Chords>& chords);
    static std::pair<int, int> GetPitchRange(const std::vector<Chords>& chords, 
        size_t start, size_t end);
    static int CalculateLineHeight(int minPitch, int maxPitch, const StaffConfig& config);

    // 辅助函数
    static int PitchToStaffPosition(int pitch);  // MIDI pitch 转五线谱音级（高音谱号）
    static int GetNoteYAt(int staffTop, int pitch, const StaffConfig& config);  // 高音谱表Y坐标
    static int GetBassNoteYAt(int staffTop, int pitch, const StaffConfig& config);  // 低音谱表Y坐标
    static void DrawLedgerLinesForBassAt(Gdiplus::Graphics& g, int x, int y, int staffTop, int pitch, const StaffConfig& config);
    static bool ShouldStemUp(const std::vector<Note>& notes, int middleLinePitch = 71);
    static int GetNoteSpacing(float duration);
    
    // 符杠绘制
    struct StemInfo {
        int x;           // 符干X坐标
        int noteY;       // 音符头Y坐标（符干起点）
        int stemEndY;    // 符干末端Y坐标（原始计算值，用于确定符杠位置）
        float duration;  // 音符时值
    };
    static void DrawBeamGroup(Gdiplus::Graphics& g,
        const std::vector<StemInfo>& stems, bool stemUp, const StaffConfig& config);

    // 音符尺寸常量（优化后）
    static const int HEAD_WIDTH = 14;  
    static const int HEAD_HEIGHT = 11;  
    static const int STEM_LENGTH = 45; 
    static const int OTTAVA_THRESHOLD_HIGH = 84; // C6 以上使用 8va
    static const int OTTAVA_THRESHOLD_LOW = 40;  // E2 以下使用 8vb
};
