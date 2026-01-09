#include "SheetRenderer.h"
#include <cmath>
#include <algorithm>
#include <numeric>

ULONG_PTR SheetRenderer::gdiplusToken = 0;

// 基础行高常量
static const int BASE_LINE_HEIGHT = 100;  // 五线谱本身的高度 + 基础间距
static const int MIN_LINE_SPACING = 30;   // 行间最小间距

void SheetRenderer::InitGdiPlus() {
    Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusStartupInput, NULL);
}

void SheetRenderer::ShutdownGdiPlus() {
    if (gdiplusToken) {
        Gdiplus::GdiplusShutdown(gdiplusToken);
        gdiplusToken = 0;
    }
}

// 归一化音高到合理显示范围
std::vector<Chords> SheetRenderer::NormalizePitchRange(const std::vector<Chords>& chords) {
    if (chords.empty()) return chords;

    int minPitch = 127, maxPitch = 0;
    for (const auto& chord : chords) {
        for (const auto& note : chord.notes) {
            minPitch = std::min(minPitch, note.pitch);
            maxPitch = std::max(maxPitch, note.pitch);
        }
    }
    if (minPitch > maxPitch) return chords;

    const int TARGET_CENTER = 71;
    int currentCenter = (minPitch + maxPitch) / 2;
    int octaveShift = ((TARGET_CENTER - currentCenter + 6) / 12) * 12;

    std::vector<Chords> normalized = chords;
    for (auto& chord : normalized) {
        for (auto& note : chord.notes) {
            note.pitch += octaveShift;
            if (note.pitch < 48) note.pitch = 48 + (note.pitch % 12);
            else if (note.pitch > 96) note.pitch = 84 + (note.pitch % 12);
        }
    }
    return normalized;
}

// 计算每行的音符索引范围
std::vector<std::pair<size_t, size_t>> SheetRenderer::CalculateLineRanges(
    const RECT& rect, const std::vector<Chords>& chords) {
    
    std::vector<std::pair<size_t, size_t>> lineRanges;
    if (chords.empty()) return lineRanges;

    StaffConfig config;
    config.staffWidth = rect.right - rect.left - config.leftMargin - config.rightMargin;
    if (config.staffWidth <= 0) config.staffWidth = 800;

    int currentX = config.leftMargin + 100;
    int currentMeasure = 0;
    size_t lineStart = 0;

    for (size_t i = 0; i < chords.size(); ++i) {
        if (chords[i].measure > currentMeasure) {
            currentMeasure = chords[i].measure;
            currentX += 20;
        }
        currentX += GetNoteSpacing(chords[i].duration);

        const int rightBoundary = rect.right - rect.left - config.rightMargin - 40;
        if (currentX > rightBoundary && i < chords.size() - 1) {
            lineRanges.push_back({lineStart, i});
            lineStart = i + 1;
            currentX = config.leftMargin + 100;
            currentMeasure = 0;
        }
    }
    lineRanges.push_back({lineStart, chords.size() - 1});
    return lineRanges;
}

// 计算指定范围内音符的最高/最低音
std::pair<int, int> SheetRenderer::GetPitchRange(const std::vector<Chords>& chords, 
    size_t start, size_t end) {
    
    int minPitch = 127, maxPitch = 0;
    for (size_t i = start; i <= end && i < chords.size(); ++i) {
        for (const auto& note : chords[i].notes) {
            minPitch = std::min(minPitch, note.pitch);
            maxPitch = std::max(maxPitch, note.pitch);
        }
    }
    return {minPitch, maxPitch};
}

// 根据音高范围计算行高
int SheetRenderer::CalculateLineHeight(int minPitch, int maxPitch, const StaffConfig& config) {
    // 使用音级位置计算（考虑黑白键）
    int e4Pos = PitchToStaffPosition(64);   // E4 底线
    int f5Pos = PitchToStaffPosition(77);   // F5 顶线
    int minPos = PitchToStaffPosition(minPitch);
    int maxPos = PitchToStaffPosition(maxPitch);
    
    // 计算超出五线谱的音级数
    int extraLow = std::max(0, e4Pos - minPos);   // 低于底线的音级数
    int extraHigh = std::max(0, maxPos - f5Pos);  // 高于顶线的音级数
    
    // 每个音级占据 lineSpacing/2 像素
    int halfSpacing = config.lineSpacing / 2;
    int extraLowHeight = extraLow * halfSpacing + 45;   // 加上符干长度
    int extraHighHeight = extraHigh * halfSpacing + 45;
    
    // 基础五线谱高度 + 上下额外空间 + 间距
    return BASE_LINE_HEIGHT + extraLowHeight + extraHighHeight + MIN_LINE_SPACING;
}

// 计算内容总高度（使用智能行高）
int SheetRenderer::CalculateContentHeight(const RECT& rect, const std::vector<Chords>& chords, float scale) {
    if (chords.empty()) return 200;

    auto lineRanges = CalculateLineRanges(rect, chords);
    StaffConfig config;
    
    int totalHeight = 80; // 顶部边距
    for (const auto& range : lineRanges) {
        auto [minPitch, maxPitch] = GetPitchRange(chords, range.first, range.second);
        totalHeight += CalculateLineHeight(minPitch, maxPitch, config);
    }
    totalHeight += 80; // 底部边距
    
    // 应用缩放
    return (int)(totalHeight * scale);
}

// 主绘制函数（双缓冲，智能行高，支持缩放）
void SheetRenderer::Draw(HDC hdc, const RECT& rect, const std::vector<Chords>& chords,
    const std::vector<NoteGroup>& noteGroups, int scrollY, float scale) {

    const int originalWidth = rect.right - rect.left;
    const int originalHeight = rect.bottom - rect.top;

    // 双缓冲
    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP memBitmap = CreateCompatibleBitmap(hdc, originalWidth, originalHeight);
    HBITMAP oldBitmap = (HBITMAP)SelectObject(memDC, memBitmap);

    Gdiplus::Graphics graphics(memDC);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);

    // 白色背景（固定）
    Gdiplus::SolidBrush whiteBrush(Gdiplus::Color(255, 255, 255, 255));
    graphics.FillRectangle(&whiteBrush, 0, 0, originalWidth, originalHeight);

    // 计算缩放后的逻辑尺寸
    int width = (scale != 1.0f) ? (int)(originalWidth / scale) : originalWidth;
    int height = (scale != 1.0f) ? (int)(originalHeight / scale) : originalHeight;

    // 应用缩放变换
    if (scale != 1.0f) {
        graphics.ScaleTransform(scale, scale);
    }

    StaffConfig config;
    config.staffWidth = width - config.leftMargin - config.rightMargin;
    if (config.staffWidth <= 0) config.staffWidth = 800;

    // 预计算每行的范围和行高（使用缩放后的尺寸）
    RECT scaledRect = { 0, 0, width, height };
    auto lineRanges = CalculateLineRanges(scaledRect, chords);
    std::vector<int> lineHeights;
    for (const auto& range : lineRanges) {
        auto [minPitch, maxPitch] = GetPitchRange(chords, range.first, range.second);
        lineHeights.push_back(CalculateLineHeight(minPitch, maxPitch, config));
    }

    int currentX = config.leftMargin + 100;
    // scrollY 是屏幕像素坐标，需要转换到逻辑坐标系
    int logicalScrollY = (scale != 1.0f) ? (int)(scrollY / scale) : scrollY;
    int currentStaffTop = config.staffTop - logicalScrollY;
    int currentMeasure = 0;
    size_t currentLine = 0;

    // 第一行谱表
    if (currentStaffTop + 4 * config.lineSpacing > 0 && currentStaffTop < height) {
        DrawStaffAt(graphics, currentStaffTop, config);
        DrawTrebleClefAt(graphics, currentStaffTop, config);
        DrawTimeSignatureAt(graphics, config.leftMargin + 55, currentStaffTop, config);
    }

    for (size_t i = 0; i < chords.size(); ++i) {
        const auto& chord = chords[i];

        if (chord.measure > currentMeasure) {
            if (currentStaffTop + 4 * config.lineSpacing > 0 && currentStaffTop < height) {
                DrawMeasureBarAt(graphics, currentX, currentStaffTop, config);
            }
            currentMeasure = chord.measure;
            currentX += 20;
        }

        int spacing = GetNoteSpacing(chord.duration);

        // 扩大可见区域检测范围
        int visibleMargin = 150;
        if (currentStaffTop + visibleMargin > 0 && currentStaffTop - visibleMargin < height) {
            DrawChordAt(graphics, currentX, currentStaffTop, chord.notes, chord.duration, config);
        }

        currentX += spacing;

        const int rightBoundary = width - config.rightMargin - 40;
        if (currentX > rightBoundary && i < chords.size() - 1) {
            // 使用当前行的计算高度
            int lineHeight = (currentLine < lineHeights.size()) ? lineHeights[currentLine] : 180;
            
            currentX = config.leftMargin + 100;
            currentStaffTop += lineHeight;
            currentLine++;

            if (currentStaffTop + 4 * config.lineSpacing > 0 && currentStaffTop < height) {
                DrawStaffAt(graphics, currentStaffTop, config);
                DrawTrebleClefAt(graphics, currentStaffTop, config);
            }
            currentMeasure = 0;
        }
    }

    if (currentStaffTop + 4 * config.lineSpacing > 0 && currentStaffTop < height) {
        DrawEndBarAt(graphics, currentX, currentStaffTop, config);
    }

    BitBlt(hdc, rect.left, rect.top, originalWidth, originalHeight, memDC, 0, 0, SRCCOPY);

    SelectObject(memDC, oldBitmap);
    DeleteObject(memBitmap);
    DeleteDC(memDC);
}

// ========== 绘制函数 ==========

void SheetRenderer::DrawStaffAt(Gdiplus::Graphics& g, int staffTop, const StaffConfig& config) {
    Gdiplus::Pen staffPen(Gdiplus::Color(255, 80, 80, 80), 1.0f);
    for (int i = 0; i < 5; ++i) {
        // 使用浮点坐标确保线条精确对齐（避免抗锯齿导致的模糊）
        float y = (float)(staffTop + i * config.lineSpacing) + 0.5f;
        g.DrawLine(&staffPen, (float)config.leftMargin, y, 
                   (float)(config.leftMargin + config.staffWidth), y);
    }
}

void SheetRenderer::DrawTrebleClefAt(Gdiplus::Graphics& g, int staffTop, const StaffConfig& config) {
    const int clefX = config.leftMargin + 30;
    const int clefY = staffTop + 2 * config.lineSpacing;

    Gdiplus::Pen clefPen(Gdiplus::Color(255, 26, 26, 26), 2.5f);
    clefPen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);

    Gdiplus::GraphicsPath path;
    path.AddLine(clefX, clefY - 35, clefX, clefY + 45);

    Gdiplus::PointF s1[] = {
        {(float)clefX, (float)(clefY - 30)}, {(float)(clefX + 18), (float)(clefY - 25)},
        {(float)(clefX + 15), (float)(clefY - 5)}, {(float)(clefX - 5), (float)(clefY + 5)}
    };
    path.AddBezier(s1[0], s1[1], s1[2], s1[3]);

    Gdiplus::PointF s2[] = {
        {(float)(clefX - 5), (float)(clefY + 5)}, {(float)(clefX - 15), (float)(clefY + 15)},
        {(float)(clefX + 18), (float)(clefY + 30)}, {(float)clefX, (float)(clefY + 35)}
    };
    path.AddBezier(s2[0], s2[1], s2[2], s2[3]);

    g.DrawPath(&clefPen, &path);

    Gdiplus::SolidBrush dotBrush(Gdiplus::Color(255, 26, 26, 26));
    g.FillEllipse(&dotBrush, clefX - 5, clefY + 40, 10, 10);
}

void SheetRenderer::DrawTimeSignatureAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config) {
    Gdiplus::FontFamily fontFamily(L"Times New Roman");
    Gdiplus::Font font(&fontFamily, (float)(config.lineSpacing * 2.2f), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush textBrush(Gdiplus::Color(255, 26, 26, 26));
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);

    g.DrawString(L"4", 1, &font, Gdiplus::PointF((float)x, (float)(staffTop - 5)), &format, &textBrush);
    g.DrawString(L"4", 1, &font, Gdiplus::PointF((float)x, (float)(staffTop + 2 * config.lineSpacing - 5)), &format, &textBrush);
}

void SheetRenderer::DrawMeasureBarAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config) {
    Gdiplus::Pen barPen(Gdiplus::Color(255, 96, 96, 96), 1.2f);
    g.DrawLine(&barPen, x, staffTop, x, staffTop + 4 * config.lineSpacing);
}

void SheetRenderer::DrawEndBarAt(Gdiplus::Graphics& g, int x, int staffTop, const StaffConfig& config) {
    int bottom = staffTop + 4 * config.lineSpacing;
    Gdiplus::Pen thinPen(Gdiplus::Color(255, 96, 96, 96), 1.2f);
    g.DrawLine(&thinPen, x, staffTop, x, bottom);
    Gdiplus::Pen thickPen(Gdiplus::Color(255, 26, 26, 26), 3.0f);
    g.DrawLine(&thickPen, x + 6, staffTop, x + 6, bottom);
}

void SheetRenderer::DrawChordAt(Gdiplus::Graphics& g, int x, int staffTop,
    const std::vector<Note>& notes, float duration, const StaffConfig& config) {
    if (notes.empty()) return;

    bool isUpward = ShouldStemUp(notes);

    for (const auto& note : notes) {
        int y = GetNoteYAt(staffTop, note.pitch, config);
        bool isFilled = (duration <= 0.5f);

        DrawLedgerLinesAt(g, x, y, staffTop, note.pitch, config);
        DrawNoteHeadAt(g, x, y, isFilled, note.accidental, config);

        if ((isUpward && note.pitch == notes.back().pitch) ||
            (!isUpward && note.pitch == notes.front().pitch)) {
            DrawNoteStemAt(g, x, y, isUpward, duration, config);
        }
    }
}

// MIDI pitch 转五线谱音级位置（考虑黑白键）
int SheetRenderer::PitchToStaffPosition(int pitch) {
    // C0 = pitch 12, 音级 0
    // 一个八度有 7 个音级（白键位置）
    int octave = pitch / 12;
    int noteInOctave = pitch % 12;
    
    // 每个八度内半音到音级的映射（C=0, D=1, E=2, F=3, G=4, A=5, B=6）
    // 半音: C(0), C#(1), D(2), D#(3), E(4), F(5), F#(6), G(7), G#(8), A(9), A#(10), B(11)
    static const int semitoneToPosition[] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
    
    return octave * 7 + semitoneToPosition[noteInOctave];
}

int SheetRenderer::GetNoteYAt(int staffTop, int pitch, const StaffConfig& config) {
    // E4 = pitch 64，在五线谱底线（position 0 for this staff）
    // 五线谱底线 E4 的音级位置
    int e4Position = PitchToStaffPosition(64);  // E4 的绝对音级位置
    int notePosition = PitchToStaffPosition(pitch);
    
    // 相对于 E4 的音级差
    int positionDiff = notePosition - e4Position;
    
    // 底线 Y 坐标，每个音级占 lineSpacing/2 像素
    int bottomLineY = staffTop + 4 * config.lineSpacing;
    return bottomLineY - positionDiff * (config.lineSpacing / 2);
}

void SheetRenderer::DrawLedgerLinesAt(Gdiplus::Graphics& g, int x, int y, int staffTop, int pitch, const StaffConfig& config) {
    Gdiplus::Pen ledgerPen(Gdiplus::Color(255, 80, 80, 80), 1.0f);
    const float lineWidth = (float)(HEAD_WIDTH + 8);
    const int staffBottom = staffTop + 4 * config.lineSpacing;
    const int halfSpacing = config.lineSpacing / 2;

    // E4(64) 在底线，F5(77) 在顶线
    // 使用音级位置来判断加线
    int e4Pos = PitchToStaffPosition(64);
    int f5Pos = PitchToStaffPosition(77);
    int notePos = PitchToStaffPosition(pitch);

    // 下加线：音符低于 E4
    if (notePos < e4Pos) {
        // 从底线下方开始，每隔一个音级位置画一条线
        for (int pos = e4Pos - 2; pos >= notePos; pos -= 2) {
            float lineY = (float)(staffBottom + (e4Pos - pos) * halfSpacing) + 0.5f;
            g.DrawLine(&ledgerPen, (float)x - lineWidth / 2, lineY, 
                       (float)x + lineWidth / 2, lineY);
        }
    }
    // 上加线：音符高于 F5
    else if (notePos > f5Pos) {
        // 从顶线上方开始
        for (int pos = f5Pos + 2; pos <= notePos; pos += 2) {
            float lineY = (float)(staffTop - (pos - f5Pos) * halfSpacing) + 0.5f;
            g.DrawLine(&ledgerPen, (float)x - lineWidth / 2, lineY, 
                       (float)x + lineWidth / 2, lineY);
        }
    }
}

void SheetRenderer::DrawNoteHeadAt(Gdiplus::Graphics& g, int x, int y, bool isFilled,
    int accidental, const StaffConfig& config) {

    if (accidental != 0) DrawAccidentalAt(g, x - 20, y, accidental, config);

    const float hw = HEAD_WIDTH / 2.0f;
    const float hh = HEAD_HEIGHT / 2.0f;

    // 保存当前变换状态（包括缩放）
    Gdiplus::GraphicsState state = g.Save();

    g.TranslateTransform((float)x, (float)y);
    g.RotateTransform(-15.0f);

    if (isFilled) {
        Gdiplus::SolidBrush noteBrush(Gdiplus::Color(255, 26, 26, 26));
        g.FillEllipse(&noteBrush, -hw, -hh, (float)HEAD_WIDTH, (float)HEAD_HEIGHT);
    } else {
        Gdiplus::Pen notePen(Gdiplus::Color(255, 26, 26, 26), 2.0f);
        g.DrawEllipse(&notePen, -hw, -hh, (float)HEAD_WIDTH, (float)HEAD_HEIGHT);
    }

    // 恢复变换状态（保留原有的缩放变换）
    g.Restore(state);
}

void SheetRenderer::DrawNoteStemAt(Gdiplus::Graphics& g, int x, int y, bool isUp,
    float duration, const StaffConfig& config) {
    if (duration >= 1.0f) return;

    Gdiplus::Pen stemPen(Gdiplus::Color(255, 26, 26, 26), 1.5f);
    int stemX = isUp ? x + HEAD_WIDTH / 2 - 2 : x - HEAD_WIDTH / 2 + 2;
    int endY = isUp ? y - STEM_LENGTH : y + STEM_LENGTH;

    g.DrawLine(&stemPen, stemX, y, stemX, endY);
    if (duration <= 0.5f) DrawFlagAt(g, stemX, endY, isUp, duration, config);
}

void SheetRenderer::DrawFlagAt(Gdiplus::Graphics& g, int x, int y, bool isUp,
    float duration, const StaffConfig& config) {

    Gdiplus::Pen flagPen(Gdiplus::Color(255, 26, 26, 26), 2.0f);
    flagPen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);

    int flagCount = (duration <= 0.125f) ? 3 : (duration <= 0.25f) ? 2 : 1;

    for (int i = 0; i < flagCount; ++i) {
        int offsetY = i * 10;
        Gdiplus::GraphicsPath flagPath;

        if (isUp) {
            Gdiplus::PointF pts[] = {
                {(float)x, (float)(y + offsetY)}, {(float)(x + 5), (float)(y + offsetY + 8)},
                {(float)(x + 12), (float)(y + offsetY + 18)}, {(float)(x + 8), (float)(y + offsetY + 22)}
            };
            flagPath.AddBeziers(pts, 4);
        } else {
            Gdiplus::PointF pts[] = {
                {(float)x, (float)(y - offsetY)}, {(float)(x + 5), (float)(y - offsetY - 8)},
                {(float)(x + 12), (float)(y - offsetY - 18)}, {(float)(x + 8), (float)(y - offsetY - 22)}
            };
            flagPath.AddBeziers(pts, 4);
        }
        g.DrawPath(&flagPen, &flagPath);
    }
}

void SheetRenderer::DrawAccidentalAt(Gdiplus::Graphics& g, int x, int y, int accidental,
    const StaffConfig& config) {

    Gdiplus::Pen accPen(Gdiplus::Color(255, 26, 26, 26), 1.5f);

    switch (accidental) {
    case 1: {
        g.DrawLine(&accPen, x - 3, y - 12, x - 3, y + 12);
        g.DrawLine(&accPen, x + 3, y - 12, x + 3, y + 12);
        Gdiplus::Pen thickPen(Gdiplus::Color(255, 26, 26, 26), 2.5f);
        g.DrawLine(&thickPen, x - 6, y - 4, x + 6, y - 6);
        g.DrawLine(&thickPen, x - 6, y + 6, x + 6, y + 4);
        break;
    }
    case -1: {
        g.DrawLine(&accPen, x, y - 14, x, y + 6);
        Gdiplus::GraphicsPath bPath;
        Gdiplus::PointF pts[] = {
            {(float)x, (float)(y + 6)}, {(float)(x + 10), (float)(y + 4)},
            {(float)(x + 10), (float)(y - 4)}, {(float)x, (float)(y - 2)}
        };
        bPath.AddBeziers(pts, 4);
        g.DrawPath(&accPen, &bPath);
        break;
    }
    case 2: {
        Gdiplus::Pen thickPen(Gdiplus::Color(255, 26, 26, 26), 2.0f);
        g.DrawLine(&thickPen, x - 5, y - 5, x + 5, y + 5);
        g.DrawLine(&thickPen, x + 5, y - 5, x - 5, y + 5);
        break;
    }
    case -2:
        DrawAccidentalAt(g, x - 6, y, -1, config);
        DrawAccidentalAt(g, x + 6, y, -1, config);
        break;
    }
}

bool SheetRenderer::ShouldStemUp(const std::vector<Note>& notes) {
    if (notes.empty()) return true;
    int avgPitch = 0;
    for (const auto& note : notes) avgPitch += note.pitch;
    return (avgPitch / (int)notes.size()) < 71;
}

int SheetRenderer::GetNoteSpacing(float duration) {
    if (duration >= 1.0f) return 65;
    if (duration >= 0.5f) return 45;
    if (duration >= 0.25f) return 36;
    if (duration >= 0.125f) return 28;
    return 22;
}
