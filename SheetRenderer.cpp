#include "SheetRenderer.h"
#include "GdiHelper.h"
#include <cmath>
#include <algorithm>
#include <map>
#include <set>

// 主绘制函数
void SheetRenderer::Draw(HDC hdc, const RECT& rect, const std::vector<Chords>& chords,
    const std::vector<NoteGroup>& noteGroups) {

    StaffConfig config;
    config.leftMargin = 80;
    config.rightMargin = 30;
    config.staffTop = 60;
    config.lineSpacing = 12;
    config.staffWidth = rect.right - rect.left - config.leftMargin - config.rightMargin;
    if (config.staffWidth <= 0) config.staffWidth = 800;

    // 使用 RAII 包装创建绘图工具
    ScopedPen thinPen(PS_SOLID, 1, RGB(0, 0, 0));
    ScopedPen thickPen(PS_SOLID, 2, RGB(0, 0, 0));
    ScopedBrush whiteBrush(RGB(255, 255, 255));
    ScopedBrush blackBrush(RGB(0, 0, 0));
    
    HGDIOBJ oldPen = SelectObject(hdc, thinPen);
    HGDIOBJ oldBrush = SelectObject(hdc, whiteBrush);

    // 设置背景
    SetBkColor(hdc, RGB(255, 255, 255));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(0, 0, 0));

    // 绘制背景
    RECT dcRect = { 0, 0, rect.right - rect.left, rect.bottom - rect.top };
    FillRect(hdc, &dcRect, whiteBrush);

    // 绘制第一行谱表
    DrawStaff(hdc, rect, config);
    DrawTrebleClef(hdc, rect, config);
    DrawTimeSignature(hdc, rect, rect.left + config.leftMargin + 50, config);

    // 计算音符起始位置
    int currentX = rect.left + config.leftMargin + 90;
    int currentStaffTop = config.staffTop;
    int currentMeasure = 0;
    const int lineHeight = 120;
    int lineCount = 1;

    for (size_t i = 0; i < chords.size(); ++i) {
        const auto& chord = chords[i];

        // 绘制小节线
        if (chord.measure > currentMeasure) {
            SelectObject(hdc, thinPen);
            DrawMeasureBar(hdc, rect, currentX, currentStaffTop, config);
            currentMeasure = chord.measure;
            currentX += 15;
        }

        // 计算音符间距
        int spacing = GetNoteSpacing(chord.duration);

        // 绘制和弦
        StaffConfig chordConfig = config;
        chordConfig.staffTop = currentStaffTop;
        SelectObject(hdc, thickPen);
        SelectObject(hdc, blackBrush);
        DrawChord(hdc, rect, currentX, chord.notes, chord.duration, chordConfig);

        currentX += spacing;

        // 换行检查
        const int rightBoundary = rect.right - config.rightMargin - 30;
        if (currentX > rightBoundary && i < chords.size() - 1) {
            currentX = rect.left + config.leftMargin + 90;
            currentStaffTop += lineHeight;
            lineCount++;

            // 检查是否超出窗口高度
            if (currentStaffTop + 80 > rect.bottom) {
                break;
            }

            // 绘制新一行的谱表和谱号
            StaffConfig nextLineConfig = config;
            nextLineConfig.staffTop = currentStaffTop;
            SelectObject(hdc, thinPen);
            DrawStaff(hdc, rect, nextLineConfig);
            DrawTrebleClef(hdc, rect, nextLineConfig);
            currentMeasure = 0;
        }
    }

    // 绘制终止线（双线）
    SelectObject(hdc, thinPen);
    DrawMeasureBar(hdc, rect, currentX, currentStaffTop, config);
    SelectObject(hdc, thickPen);
    MoveToEx(hdc, currentX + 4, rect.top + currentStaffTop, NULL);
    LineTo(hdc, currentX + 4, rect.top + currentStaffTop + 4 * config.lineSpacing);

    // 恢复 GDI 对象（RAII 包装会自动释放资源）
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
}

// 绘制五线谱
void SheetRenderer::DrawStaff(HDC hdc, const RECT& rect, const StaffConfig& config) {
    const int staffLeft = rect.left + config.leftMargin;
    const int staffRight = staffLeft + config.staffWidth;

    ScopedPen staffPen(PS_SOLID, 1, RGB(0, 0, 0));
    ScopedSelectObject selectPen(hdc, staffPen);

    // 绘制5条线
    for (int i = 0; i < 5; ++i) {
        int y = rect.top + config.staffTop + i * config.lineSpacing;
        MoveToEx(hdc, staffLeft, y, NULL);
        LineTo(hdc, staffRight, y);
    }
}

// 绘制高音谱号（简化但更美观的版本）
void SheetRenderer::DrawTrebleClef(HDC hdc, const RECT& rect, const StaffConfig& config) {
    const int clefX = rect.left + config.leftMargin + 25;
    const int clefY = rect.top + config.staffTop + 2 * config.lineSpacing; // G线位置

    ScopedPen clefPen(PS_SOLID, 2, RGB(0, 0, 0));
    ScopedSelectObject selectPen(hdc, clefPen);

    // 绘制简化的高音谱号
    // 主垂直线
    MoveToEx(hdc, clefX, clefY - 25, NULL);
    LineTo(hdc, clefX, clefY + 35);

    // 上部螺旋
    Arc(hdc, clefX - 12, clefY - 20, clefX + 8, clefY + 5,
        clefX + 8, clefY - 8, clefX - 12, clefY - 8);

    // 中部曲线
    Arc(hdc, clefX - 8, clefY - 5, clefX + 12, clefY + 20,
        clefX - 8, clefY + 8, clefX + 12, clefY + 8);

    // 底部小圆
    Ellipse(hdc, clefX - 5, clefY + 28, clefX + 5, clefY + 38);
}

// 绘制拍号
void SheetRenderer::DrawTimeSignature(HDC hdc, const RECT& rect, int x, const StaffConfig& config) {
    // 创建更大的字体
    ScopedFont hFont(
        config.lineSpacing * 3,  // 字体高度
        0, 0, 0,
        FW_BOLD,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_SWISS,
        L"Arial"
    );
    ScopedSelectObject selectFont(hdc, hFont);

    SetTextAlign(hdc, TA_CENTER | TA_TOP);
    TextOutW(hdc, x, rect.top + config.staffTop - 2, L"4", 1);
    TextOutW(hdc, x, rect.top + config.staffTop + 2 * config.lineSpacing - 2, L"4", 1);
    SetTextAlign(hdc, TA_LEFT | TA_TOP);
}

// 绘制调号（C大调，无升降号）
void SheetRenderer::DrawKeySignature(HDC hdc, const RECT& rect, int x, const StaffConfig& config) {
    // C大调无升降号
}

// 绘制小节线
void SheetRenderer::DrawMeasureBar(HDC hdc, const RECT& rect, int x, int currentStaffTop, const StaffConfig& config) {
    const int top = rect.top + currentStaffTop;
    const int bottom = top + 4 * config.lineSpacing;

    MoveToEx(hdc, x, top, NULL);
    LineTo(hdc, x, bottom);
}

// 绘制和弦
void SheetRenderer::DrawChord(HDC hdc, const RECT& rect, int x, const std::vector<Note>& notes,
    float duration, const StaffConfig& config) {
    if (notes.empty()) return;

    bool isUpward = ShouldStemUp(notes);

    // 绘制每个音符
    for (const auto& note : notes) {
        int y = GetNoteY(rect, note.pitch, config);
        bool isFilled = (duration <= 0.5f);

        // 绘制加线
        DrawLedgerLines(hdc, x, y, note.pitch, config);

        // 绘制符头
        DrawNoteHead(hdc, x, y, isFilled, note.accidental, config);

        // 绘制符干（只给最高/最低音绘制）
        if ((isUpward && note.pitch == notes.back().pitch) ||
            (!isUpward && note.pitch == notes.front().pitch)) {
            DrawNoteStem(hdc, x, y, isUpward, duration, config);
        }
    }
}

// 绘制加线（上加线/下加线）
void SheetRenderer::DrawLedgerLines(HDC hdc, int x, int y, int pitch, const StaffConfig& config) {
    // E4 = 64 对应底线, F5 = 77 对应顶线
    // 低于 E4 需要下加线，高于 F5 需要上加线

    ScopedPen ledgerPen(PS_SOLID, 1, RGB(0, 0, 0));
    ScopedSelectObject selectPen(hdc, ledgerPen);

    const int lineWidth = HEAD_WIDTH + 6;

    if (pitch <= 60) { // C4 及以下，需要下加线
        // 计算需要多少条下加线
        int linesNeeded = (64 - pitch + 1) / 2;
        for (int i = 0; i < linesNeeded; ++i) {
            int lineY = y - i * config.lineSpacing;
            // 只在音高对应位置绘制
            if ((64 - pitch) % 2 == 0 || i < linesNeeded - 1) {
                MoveToEx(hdc, x - lineWidth / 2, lineY, NULL);
                LineTo(hdc, x + lineWidth / 2, lineY);
            }
        }
    }
    else if (pitch >= 81) { // A5 及以上，需要上加线
        int linesNeeded = (pitch - 77 + 1) / 2;
        for (int i = 0; i < linesNeeded; ++i) {
            int lineY = y + i * config.lineSpacing;
            if ((pitch - 77) % 2 == 0 || i < linesNeeded - 1) {
                MoveToEx(hdc, x - lineWidth / 2, lineY, NULL);
                LineTo(hdc, x + lineWidth / 2, lineY);
            }
        }
    }
}

// 绘制符头
void SheetRenderer::DrawNoteHead(HDC hdc, int x, int y, bool isFilled,
    int accidental, const StaffConfig& config) {

    // 绘制升降号
    if (accidental != 0) {
        DrawAccidental(hdc, x - 18, y, accidental, config);
    }

    // 保存当前画刷
    HGDIOBJ oldBrush = GetCurrentObject(hdc, OBJ_BRUSH);

    if (isFilled) {
        // 实心符头
        ScopedBrush fillBrush(RGB(0, 0, 0));
        SelectObject(hdc, fillBrush);

        // 绘制略微倾斜的椭圆符头
        Ellipse(hdc, x - HEAD_WIDTH / 2, y - HEAD_HEIGHT / 2,
            x + HEAD_WIDTH / 2, y + HEAD_HEIGHT / 2);

        SelectObject(hdc, oldBrush);
    }
    else {
        // 空心符头
        ScopedBrush whiteBrush(RGB(255, 255, 255));
        SelectObject(hdc, whiteBrush);

        // 外椭圆
        Ellipse(hdc, x - HEAD_WIDTH / 2, y - HEAD_HEIGHT / 2,
            x + HEAD_WIDTH / 2, y + HEAD_HEIGHT / 2);

        SelectObject(hdc, oldBrush);
    }
}

// 绘制符干
void SheetRenderer::DrawNoteStem(HDC hdc, int x, int y, bool isUp,
    float duration, const StaffConfig& config) {

    // 全音符不需要符干
    if (duration >= 1.0f) return;

    ScopedPen stemPen(PS_SOLID, 1, RGB(0, 0, 0));
    ScopedSelectObject selectPen(hdc, stemPen);

    int stemX = isUp ? x + HEAD_WIDTH / 2 - 1 : x - HEAD_WIDTH / 2 + 1;
    int endY = isUp ? y - STEM_LENGTH : y + STEM_LENGTH;

    MoveToEx(hdc, stemX, y, NULL);
    LineTo(hdc, stemX, endY);

    // 绘制符尾（八分音符及以下）
    if (duration <= 0.5f) {
        DrawFlag(hdc, stemX, endY, isUp, duration, config);
    }
}

// 绘制符尾
void SheetRenderer::DrawFlag(HDC hdc, int x, int y, bool isUp,
    float duration, const StaffConfig& config) {

    ScopedPen flagPen(PS_SOLID, 2, RGB(0, 0, 0));
    ScopedSelectObject selectPen(hdc, flagPen);

    int flagCount = 0;
    if (duration <= 0.125f) flagCount = 3;       // 三十二分音符
    else if (duration <= 0.25f) flagCount = 2;  // 十六分音符
    else if (duration <= 0.5f) flagCount = 1;   // 八分音符

    for (int i = 0; i < flagCount; ++i) {
        int offsetY = i * 8;
        if (isUp) {
            // 向右下弯曲的旗帜
            MoveToEx(hdc, x, y + offsetY, NULL);
            LineTo(hdc, x + 8, y + offsetY + 12);
            LineTo(hdc, x + 6, y + offsetY + 15);
        }
        else {
            // 向右上弯曲的旗帜
            MoveToEx(hdc, x, y - offsetY, NULL);
            LineTo(hdc, x + 8, y - offsetY - 12);
            LineTo(hdc, x + 6, y - offsetY - 15);
        }
    }
}

// 绘制升降号
void SheetRenderer::DrawAccidental(HDC hdc, int x, int y, int accidental,
    const StaffConfig& config) {

    ScopedPen accPen(PS_SOLID, 1, RGB(0, 0, 0));
    ScopedSelectObject selectPen(hdc, accPen);

    switch (accidental) {
    case 1: // 升号 #
        // 两条竖线
        MoveToEx(hdc, x - 2, y - 10, NULL);
        LineTo(hdc, x - 2, y + 10);
        MoveToEx(hdc, x + 2, y - 10, NULL);
        LineTo(hdc, x + 2, y + 10);
        // 两条斜横线
        MoveToEx(hdc, x - 5, y - 3, NULL);
        LineTo(hdc, x + 5, y - 5);
        MoveToEx(hdc, x - 5, y + 5, NULL);
        LineTo(hdc, x + 5, y + 3);
        break;

    case -1: // 降号 b
        // 竖线
        MoveToEx(hdc, x, y - 12, NULL);
        LineTo(hdc, x, y + 5);
        // 圆弧部分
        Arc(hdc, x - 2, y - 2, x + 8, y + 8, x, y + 5, x + 8, y + 3);
        break;

    case 2: // 重升号 x
        MoveToEx(hdc, x - 4, y - 4, NULL);
        LineTo(hdc, x + 4, y + 4);
        MoveToEx(hdc, x + 4, y - 4, NULL);
        LineTo(hdc, x - 4, y + 4);
        break;

    case -2: // 重降号 bb
        DrawAccidental(hdc, x - 5, y, -1, config);
        DrawAccidental(hdc, x + 5, y, -1, config);
        break;
    }
}

// 绘制符杠
void SheetRenderer::DrawBeams(HDC hdc, const RECT& rect, const std::vector<NoteGroup>& groups,
    const StaffConfig& config) {

    ScopedPen beamPen(PS_SOLID, 3, RGB(0, 0, 0));
    ScopedSelectObject selectPen(hdc, beamPen);

    for (const auto& group : groups) {
        if (group.endX <= group.startX) continue;

        float angle = CalculateBeamAngle(group, config);
        float cosA = cos(angle);
        float sinA = sin(angle);

        // 绘制符杠
        for (int offset = -2; offset <= 2; offset += 4) {
            int startX = group.startX + static_cast<int>(offset * sinA);
            int startY = rect.top + config.staffTop + group.minStemY - static_cast<int>(offset * cosA);
            int endX = group.endX + static_cast<int>(offset * sinA);
            int endY = rect.top + config.staffTop + group.maxStemY - static_cast<int>(offset * cosA);

            MoveToEx(hdc, startX, startY, NULL);
            LineTo(hdc, endX, endY);
        }
    }
}

// 获取音符Y坐标
int SheetRenderer::GetNoteY(const RECT& rect, int pitch, const StaffConfig& config) {
    // E4（64）对应五线谱底线
    const int baseY = rect.top + config.staffTop + 4 * config.lineSpacing;
    return baseY - (pitch - 64) * (config.lineSpacing / 2);
}

// 确定符干方向
bool SheetRenderer::ShouldStemUp(const std::vector<Note>& notes) {
    if (notes.empty()) return true;

    int avgPitch = 0;
    for (const auto& note : notes) {
        avgPitch += note.pitch;
    }
    avgPitch /= static_cast<int>(notes.size());

    // B4（71）为分界线，低于B4符干向上
    return avgPitch < 71;
}

// 计算符杠角度
float SheetRenderer::CalculateBeamAngle(const NoteGroup& group, const StaffConfig& config) {
    if (group.endX == group.startX) return 0.0f;

    float dy = static_cast<float>(group.maxStemY - group.minStemY);
    float dx = static_cast<float>(group.endX - group.startX);

    return atan2(dy, dx);
}

// 获取音符间距
int SheetRenderer::GetNoteSpacing(float duration) {
    if (duration >= 1.0f) return 50;      // 全音符
    if (duration >= 0.5f) return 35;      // 二分音符
    if (duration >= 0.25f) return 28;     // 四分音符
    if (duration >= 0.125f) return 22;    // 八分音符
    return 18;                            // 十六分及以下
}
