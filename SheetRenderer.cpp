#include "SheetRenderer.h"
#include "NoteDetector.h"
#include <cmath>
#include <algorithm>
#include <numeric>
#include <set>
#include <map>

ULONG_PTR SheetRenderer::gdiplusToken = 0;

// 行高常量（Dorico 风格：紧凑但清晰）
static const int STAFF_HEIGHT = 64;       // 五线谱本身高度 (4 * lineSpacing)
static const int LINE_MARGIN_TOP = 6;     // 每行上方间距
static const int LINE_MARGIN_BOTTOM = 6;  // 每行下方间距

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

// 归一化音高到合理显示范围（整体移动八度使音符更靠近谱表中心）
std::vector<Chords> SheetRenderer::NormalizePitchRange(const std::vector<Chords>& chords) {
    if (chords.empty()) return chords;

    long long totalPitch = 0;
    int count = 0;
    for (const auto& chord : chords) {
        for (const auto& note : chord.notes) {
            totalPitch += note.pitch;
            count++;
        }
    }
    if (count == 0) return chords;

    // 计算整体平均音高的偏移量
    const int TARGET_CENTER = 60; // 中央C (MIDI 60)
    int avgPitch = static_cast<int>(totalPitch / count);
    
    // 只进行完整的八度偏移
    int octaveShift = ((TARGET_CENTER - avgPitch + 6) / 12) * 12;

    // 如果偏移量绝对值超过半个八度才进行调整
    if (std::abs(octaveShift) < 12) return chords;

    std::vector<Chords> normalized = chords;
    for (auto& chord : normalized) {
        for (auto& note : chord.notes) {
            note.pitch += octaveShift;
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
    if (lineStart < chords.size()) {
        lineRanges.push_back({lineStart, chords.size() - 1});
    }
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

// 根据音高范围计算行高（大谱表模式：考虑加线需求）
int SheetRenderer::CalculateLineHeight(int minPitch, int maxPitch, const StaffConfig& config) {
    // 基础高度：高音谱表(4格) + 间距(48) + 低音谱表(4格)
    const int GRAND_STAFF_HEIGHT = STAFF_HEIGHT + config.grandStaffGap + STAFF_HEIGHT;
    
    // 计算加线所需的额外高度
    // 高音谱表上方加线 (F5=77 以上)
    int topLedger = 0;
    if (maxPitch > 77) {
        int posDiff = PitchToStaffPosition(maxPitch) - PitchToStaffPosition(77);
        topLedger = (posDiff / 2 + 1) * (config.lineSpacing / 2);
    }
    
    // 低音谱表下方加线 (G2=43 以下)
    int bottomLedger = 0;
    if (minPitch < 43 && minPitch > 0) {
        int posDiff = PitchToStaffPosition(43) - PitchToStaffPosition(minPitch);
        bottomLedger = (posDiff / 2 + 1) * (config.lineSpacing / 2);
    }

    // 限制最大加线高度，避免单行过高
    topLedger = std::min(topLedger, 60);
    bottomLedger = std::min(bottomLedger, 60);
    
    return GRAND_STAFF_HEIGHT + LINE_MARGIN_TOP + LINE_MARGIN_BOTTOM + topLedger + bottomLedger + 20;
}

// 计算每页能显示多少行
static int CalculateLinesPerPage(int viewHeight, const std::vector<int>& lineHeights, int startLine) {
    if (lineHeights.empty()) return 1;
    
    const int PAGE_MARGIN = 70; // 页面上下边距（为调号/高音符预留空间）
    int usedHeight = PAGE_MARGIN;
    int lines = 0;
    
    for (size_t i = startLine; i < lineHeights.size(); ++i) {
        int nextHeight = usedHeight + lineHeights[i];
        if (nextHeight > viewHeight - PAGE_MARGIN && lines > 0) break;
        usedHeight = nextHeight;
        lines++;
    }
    
    return std::max(1, lines);
}

// 计算总页数（考虑缩放）
int SheetRenderer::CalculateTotalPages(const RECT& rect, const std::vector<Chords>& chords, float scale) {
    if (chords.empty()) return 1;

    // 缩放后的逻辑尺寸
    int width = (scale != 1.0f) ? (int)((rect.right - rect.left) / scale) : (rect.right - rect.left);
    int height = (scale != 1.0f) ? (int)((rect.bottom - rect.top) / scale) : (rect.bottom - rect.top);
    RECT scaledRect = { 0, 0, width, height };

    auto lineRanges = CalculateLineRanges(scaledRect, chords);
    if (lineRanges.empty()) return 1;
    
    StaffConfig config;
    std::vector<int> lineHeights;
    for (const auto& range : lineRanges) {
        auto [minPitch, maxPitch] = GetPitchRange(chords, range.first, range.second);
        lineHeights.push_back(CalculateLineHeight(minPitch, maxPitch, config));
    }
    
    int pages = 0;
    size_t currentLine = 0;
    
    while (currentLine < lineRanges.size()) {
        int linesThisPage = CalculateLinesPerPage(height, lineHeights, (int)currentLine);
        currentLine += linesThisPage;
        pages++;
    }
    
    return std::max(1, pages);
}

// 主绘制函数（双缓冲，智能行高，按页绘制，支持缩放，支持调号）
void SheetRenderer::Draw(HDC hdc, const RECT& rect, const std::vector<Chords>& chords,
    const std::vector<NoteGroup>& noteGroups, int currentPage, float scale, int keyFifths, int timeSigNumerator, int timeSigDenominator) {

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

    if (chords.empty()) {
        BitBlt(hdc, rect.left, rect.top, originalWidth, originalHeight, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBitmap);
        DeleteObject(memBitmap);
        DeleteDC(memDC);
        return;
    }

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

    // Dorico 式智能分界点计算：
    // 使用音高中位数作为分界点（但限制在 C3=48 到 C5=72 范围内）
    // 这样可以确保高低音谱表的音符分布更均衡
    int splitPitch = 60;  // 默认中央C
    if (!chords.empty()) {
        std::vector<int> allPitches;
        for (const auto& chord : chords) {
            for (const auto& note : chord.notes) {
                allPitches.push_back(note.pitch);
            }
        }
        
        if (!allPitches.empty()) {
            std::sort(allPitches.begin(), allPitches.end());
            int median = allPitches[allPitches.size() / 2];
            
            // 限制分界点在合理范围内（G3=55 到 C5=72）
            // 之前的 48(C3) 太低了，会导致原本属于低音谱表的音符（如D3）被分到高音谱表
            splitPitch = std::max(55, std::min(72, median));
        }
    }

    // 预计算每行的范围和行高（使用缩放后的尺寸）
    RECT scaledRect = { 0, 0, width, height };
    auto lineRanges = CalculateLineRanges(scaledRect, chords);
    std::vector<int> lineHeights;
    for (const auto& range : lineRanges) {
        auto [minPitch, maxPitch] = GetPitchRange(chords, range.first, range.second);
        lineHeights.push_back(CalculateLineHeight(minPitch, maxPitch, config));
    }

    // 确定当前页要显示的行范围
    size_t startLineIdx = 0;
    for (int p = 0; p < currentPage && startLineIdx < lineRanges.size(); ++p) {
        int linesThisPage = CalculateLinesPerPage(height, lineHeights, (int)startLineIdx);
        startLineIdx += linesThisPage;
    }
    
    int linesThisPage = CalculateLinesPerPage(height, lineHeights, (int)startLineIdx);
    size_t endLineIdx = std::min(startLineIdx + linesThisPage, lineRanges.size());
    
    if (startLineIdx >= lineRanges.size()) {
        BitBlt(hdc, rect.left, rect.top, originalWidth, originalHeight, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBitmap);
        DeleteObject(memBitmap);
        DeleteDC(memDC);
        return;
    }

    // 获取当前页的和弦索引范围
    size_t chordStart = lineRanges[startLineIdx].first;
    size_t chordEnd = lineRanges[endLineIdx - 1].second;

    // Dorico 风格：计算当前页内容总高度，垂直均匀分布
    int pageLineCount = (int)(endLineIdx - startLineIdx);
    int totalContentHeight = 0;
    for (size_t i = startLineIdx; i < endLineIdx; ++i) {
        totalContentHeight += lineHeights[i];
    }
    
    // 计算额外间距（均匀分配到各行之间）
    const int PAGE_MARGIN = 70;  // 页面边距（为调号/高音符预留空间）
    int availableHeight = height - 2 * PAGE_MARGIN;
    int extraSpace = std::max(0, availableHeight - totalContentHeight);
    int extraPerGap = (pageLineCount > 1) ? extraSpace / (pageLineCount - 1) : 0;
    
    // 如果只有一行，垂直居中
    int startY = PAGE_MARGIN;
    if (pageLineCount == 1) {
        startY = (height - totalContentHeight) / 2;
    }

    // 构建需要符杠连接的和弦索引集合，以及首选谱表
    std::set<size_t> beamedChordIndices;
    std::map<size_t, int> chordPreferredStaff;
    
    for (const auto& group : noteGroups) {
        for (size_t idx : group.chordIndices) {
            beamedChordIndices.insert(idx);
            if (group.preferredStaff != 0) {
                chordPreferredStaff[idx] = group.preferredStaff;
            }
        }
    }
    
    // 存储每个和弦的绘制位置（用于后续绘制符杠）
    struct ChordPosition {
        int x;
        int staffTop;
        int splitPitchUsed;
    };
    std::vector<ChordPosition> chordPositions(chords.size());

    int currentX = config.leftMargin + 100;
    int currentStaffTop = startY;
    int currentMeasure = (chordStart > 0) ? chords[chordStart].measure : 0;
    size_t currentLineIdx = startLineIdx;

    // 绘制第一行谱表（大谱表）
    DrawGrandStaffAt(graphics, currentStaffTop, config);
    int startX = config.leftMargin + 65;
    int keyWidth = DrawGrandStaffKeySignatureAt(graphics, startX, currentStaffTop, keyFifths, config);
    startX += keyWidth;
    
    if (currentPage == 0) {
        DrawGrandStaffTimeSignatureAt(graphics, startX, currentStaffTop, timeSigNumerator, timeSigDenominator, config);
        startX += 40; 
    } else {
        startX += 10;
    }

    currentX = startX;

    for (size_t i = chordStart; i <= chordEnd && i < chords.size(); ++i) {
        const auto& chord = chords[i];

        if (chord.measure > currentMeasure) {
            DrawGrandStaffMeasureBarAt(graphics, currentX, currentStaffTop, config);
            currentMeasure = chord.measure;
            currentX += 20;
        }

        int currentSplitPitch = splitPitch;
        if (chordPreferredStaff.count(i)) {
            int pref = chordPreferredStaff[i];
            if (pref == 1) currentSplitPitch = 0;    // Force Treble
            else if (pref == 2) currentSplitPitch = 128; // Force Bass
        }

        // 记录这个和弦的绘制位置
        chordPositions[i] = { currentX, currentStaffTop, currentSplitPitch };
        
        int spacing = GetNoteSpacing(chord.duration);
        
        // 如果这个和弦是符杠组的一部分，跳过符尾绘制
        bool skipFlag = (beamedChordIndices.count(i) > 0);
        DrawGrandStaffChordAt(graphics, currentX, currentStaffTop, chord.notes, chord.duration, currentSplitPitch, config, skipFlag);
        currentX += spacing;

        const int rightBoundary = width - config.rightMargin - 40;
        if (currentX > rightBoundary && i < chordEnd) {
            // 原始行高 + 额外分配的间距
            int lineHeight = (currentLineIdx < lineHeights.size()) ? lineHeights[currentLineIdx] : 180;
            lineHeight += extraPerGap;
            
            currentStaffTop += lineHeight;
            currentLineIdx++;

            if (currentLineIdx < endLineIdx) {
                DrawGrandStaffAt(graphics, currentStaffTop, config);
                int kWidth = DrawGrandStaffKeySignatureAt(graphics, config.leftMargin + 65, currentStaffTop, keyFifths, config);
                currentX = config.leftMargin + 65 + kWidth + 10;
            } else {
                currentX = config.leftMargin + 100;
            }
            currentMeasure = 0;
        }
    }

    // 绘制符杠
    for (const auto& group : noteGroups) {
        if (group.chordIndices.empty()) continue;

        // 按行分组（处理跨行的情况）
        std::vector<std::vector<size_t>> subGroups;
        std::vector<size_t> currentSubGroup;
        int currentTop = -1;

        for (size_t idx : group.chordIndices) {
            // 检查索引有效性
            if (idx >= chordPositions.size()) continue;
            // 检查是否在当前页
            if (idx < chordStart || idx > chordEnd) continue;

            int thisTop = chordPositions[idx].staffTop;
            if (currentTop == -1) currentTop = thisTop;

            if (thisTop != currentTop) {
                // 换行了，保存上一组
                if (!currentSubGroup.empty()) {
                    subGroups.push_back(currentSubGroup);
                }
                currentSubGroup.clear();
                currentTop = thisTop;
            }
            currentSubGroup.push_back(idx);
        }
        // 保存最后一组
        if (!currentSubGroup.empty()) {
            subGroups.push_back(currentSubGroup);
        }
        
        // 对每个子组分别处理
        for (const auto& indices : subGroups) {
            if (indices.empty()) continue;

            // 如果子组只有1个音符（因换行导致落单），需要补画符尾
            // 因为之前在主循环中，所有 group 成员都设置了 skipFlag=true
            if (indices.size() < 2) {
                size_t idx = indices[0];
                const auto& chord = chords[idx];
                const auto& pos = chordPositions[idx];
                // 重画一次该和弦，不跳过符尾
                DrawGrandStaffChordAt(graphics, pos.x, pos.staffTop, chord.notes, chord.duration, pos.splitPitchUsed, config, false);
                continue;
            }

            // --- 以下是正常的符杠绘制逻辑（针对同一行的 >=2 个音符）---
            
            // 分别收集高音谱表和低音谱表的符干信息
            std::vector<StemInfo> trebleStems;
            std::vector<StemInfo> bassStems;
            
            std::vector<Note> allTrebleNotes; 
            std::vector<Note> allBassNotes;
            
            int firstStaffTop = chordPositions[indices[0]].staffTop;
            int trebleTop = firstStaffTop;
            int bassTop = trebleTop + 4 * config.lineSpacing + config.grandStaffGap;
            
            for (size_t idx : indices) {
                const auto& chord = chords[idx];
                const auto& pos = chordPositions[idx];
                int splitPitch = pos.splitPitchUsed;
                
                if (chord.notes.empty()) continue;
                
                // 将和弦里的音符分离
                std::vector<Note> tNotes, bNotes;
                for (const auto& note : chord.notes) {
                    if (note.pitch >= splitPitch) tNotes.push_back(note);
                    else bNotes.push_back(note);
                }
                
                if (!tNotes.empty()) {
                    allTrebleNotes.insert(allTrebleNotes.end(), tNotes.begin(), tNotes.end());
                }
                if (!bNotes.empty()) {
                    allBassNotes.insert(allBassNotes.end(), bNotes.begin(), bNotes.end());
                }
            }
            
            // 重新计算方向（分别使用高音/低音谱表中线 71/50）
            bool trebleStemUp = ShouldStemUp(allTrebleNotes, 71);
            bool bassStemUp = ShouldStemUp(allBassNotes, 50);
            
            // 生成 StemInfo
            for (size_t idx : indices) {
                const auto& chord = chords[idx];
                const auto& pos = chordPositions[idx];
                int splitPitch = pos.splitPitchUsed;
                
                std::vector<Note> tNotes, bNotes;
                for (const auto& note : chord.notes) {
                    if (note.pitch >= splitPitch) tNotes.push_back(note);
                    else bNotes.push_back(note);
                }
                
                // --- 统一 8va/8vb 检测逻辑 ---
                int tOffset = 0;
                int bOffset = 0;
                
                if (!tNotes.empty()) {
                    int maxP = 0;
                    for(auto& n : tNotes) maxP = std::max(maxP, n.pitch);
                    if (maxP >= OTTAVA_THRESHOLD_HIGH) tOffset = -12;
                }
                if (!bNotes.empty()) {
                    int minP = 127;
                    for(auto& n : bNotes) minP = std::min(minP, n.pitch);
                    if (minP <= OTTAVA_THRESHOLD_LOW && minP > 0) bOffset = 12;
                }

                // --- 高音谱表符干 ---
                if (!tNotes.empty()) {
                    int noteY;
                    if (trebleStemUp) { 
                        int minPitch = tNotes[0].pitch + tOffset;
                        for(auto& n : tNotes) minPitch = std::min(minPitch, n.pitch + tOffset);
                        noteY = GetNoteYAt(trebleTop, minPitch, config);
                    } else { 
                        int maxPitch = tNotes[0].pitch + tOffset;
                        for(auto& n : tNotes) maxPitch = std::max(maxPitch, n.pitch + tOffset);
                        noteY = GetNoteYAt(trebleTop, maxPitch, config);
                    }
                    
                    int stemX = trebleStemUp ? pos.x + HEAD_WIDTH / 2 - 2 : pos.x - HEAD_WIDTH / 2 + 2;
                    int stemEndY = trebleStemUp ? noteY - STEM_LENGTH : noteY + STEM_LENGTH;
                    trebleStems.push_back({ stemX, noteY, stemEndY, chord.duration });
                }
                
                // --- 低音谱表符干 ---
                if (!bNotes.empty()) {
                    int noteY;
                    if (bassStemUp) { 
                        int minPitch = bNotes[0].pitch + bOffset;
                        for(auto& n : bNotes) minPitch = std::min(minPitch, n.pitch + bOffset);
                        noteY = GetBassNoteYAt(bassTop, minPitch, config);
                    } else {
                        int maxPitch = bNotes[0].pitch + bOffset;
                        for(auto& n : bNotes) maxPitch = std::max(maxPitch, n.pitch + bOffset);
                        noteY = GetBassNoteYAt(bassTop, maxPitch, config);
                    }
                    
                    int stemX = bassStemUp ? pos.x + HEAD_WIDTH / 2 - 2 : pos.x - HEAD_WIDTH / 2 + 2;
                    int stemEndY = bassStemUp ? noteY - STEM_LENGTH : noteY + STEM_LENGTH;
                    bassStems.push_back({ stemX, noteY, stemEndY, chord.duration });
                }
            }
            
            // 绘制
            if (trebleStems.size() >= 2) {
                DrawBeamGroup(graphics, trebleStems, trebleStemUp, config);
            } else if (trebleStems.size() == 1) {
                // 如果在高音谱表拆分后只剩一个音符落单（虽然整体可能不少于2个，但分谱表后可能落单）
                // 这种情况比较特殊，通常是因为该位置没有高音音符。
                // 如果本来有音符但没连上，我们需要补画符尾。
                // 简单起见，这里我们就不做那么细致的“分谱表落单补救”了，因为通常如果不成组，它本身就应该有符尾。
                // 但因为我们前面统一 skipFlag=false 补救了整个和弦，所以这里不需要额外操作。
                // 等等，上面 skipFlag=false 补救仅针对 indices.size()<2 的情况。
                // 如果 indices.size() >= 2，但分到高音谱表只有 1 个？
                // 这种情况下，我们需要给这单独的一个音符画符尾！
                
                // 确实，如果一个跨谱表的和弦组，高音部分只有1个音符，低音部分有3个。
                // 低音部分会连起来，高音部分那个音符如果没有符尾就会很怪。
                // 让我们补救一下：
                // 既然 StemInfo 里有位置信息，我们可以调用 DrawFlagAt。
                 DrawFlagAt(graphics, trebleStems[0].x, trebleStems[0].stemEndY, trebleStemUp, trebleStems[0].duration, config);
            }

            if (bassStems.size() >= 2) {
                DrawBeamGroup(graphics, bassStems, bassStemUp, config);
            } else if (bassStems.size() == 1) {
                // 同理，低音谱表落单补救
                DrawFlagAt(graphics, bassStems[0].x, bassStems[0].stemEndY, bassStemUp, bassStems[0].duration, config);
            }
        }
    }

    // 最后一行绘制结束线（仅在最后一页）
    if (chordEnd >= chords.size() - 1) {
        DrawGrandStaffEndBarAt(graphics, currentX, currentStaffTop, config);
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

void SheetRenderer::DrawTimeSignatureAt(Gdiplus::Graphics& g, int x, int staffTop, int numerator, int denominator, const StaffConfig& config) {
    Gdiplus::FontFamily fontFamily(L"Times New Roman");
    Gdiplus::Font font(&fontFamily, (float)(config.lineSpacing * 2.2f), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush textBrush(Gdiplus::Color(255, 26, 26, 26));
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);

    wchar_t numBuf[8] = {};
    wchar_t denBuf[8] = {};
    _snwprintf_s(numBuf, _countof(numBuf), _TRUNCATE, L"%d", numerator);
    _snwprintf_s(denBuf, _countof(denBuf), _TRUNCATE, L"%d", denominator);

    g.DrawString(numBuf, 1, &font, Gdiplus::PointF((float)x, (float)(staffTop - 5)), &format, &textBrush);
    g.DrawString(denBuf, 1, &font, Gdiplus::PointF((float)x, (float)(staffTop + 2 * config.lineSpacing - 5)), &format, &textBrush);
}

// 绘制调号（返回调号占用的宽度）
int SheetRenderer::DrawKeySignatureAt(Gdiplus::Graphics& g, int x, int staffTop, int fifths, const StaffConfig& config) {
    if (fifths == 0) return 0;  // C大调/A小调无调号

    const int accidentalSpacing = 10;  // 升降号之间的间距
    int count = abs(fifths);
    
    // 升号在五线谱上的位置（从顶线算起的半音级偏移，0=第5线F5）
    // 顺序：F C G D A E B（五度圈）
    // 高音谱号中的行位置（0=第5线，正数向下，负数向上）
    static const int sharpPositions[] = { 0, 3, -1, 2, 5, 1, 4 };  // F# C# G# D# A# E# B#
    
    // 降号在五线谱上的位置
    // 顺序：B E A D G C F（五度圈反向）
    static const int flatPositions[] = { 4, 1, 5, 2, 6, 3, 7 };   // Bb Eb Ab Db Gb Cb Fb

    Gdiplus::Pen accPen(Gdiplus::Color(255, 26, 26, 26), 1.5f);
    
    for (int i = 0; i < count && i < 7; ++i) {
        int posX = x + i * accidentalSpacing;
        int linePos = (fifths > 0) ? sharpPositions[i] : flatPositions[i];
        int posY = staffTop + linePos * (config.lineSpacing / 2);
        
        if (fifths > 0) {
            // 绘制升号 #
            g.DrawLine(&accPen, posX - 3, posY - 10, posX - 3, posY + 10);
            g.DrawLine(&accPen, posX + 3, posY - 10, posX + 3, posY + 10);
            Gdiplus::Pen thickPen(Gdiplus::Color(255, 26, 26, 26), 2.5f);
            g.DrawLine(&thickPen, posX - 6, posY - 3, posX + 6, posY - 5);
            g.DrawLine(&thickPen, posX - 6, posY + 5, posX + 6, posY + 3);
        } else {
            // 绘制降号 b
            g.DrawLine(&accPen, posX, posY - 12, posX, posY + 4);
            Gdiplus::GraphicsPath bPath;
            Gdiplus::PointF pts[] = {
                {(float)posX, (float)(posY + 4)}, {(float)(posX + 8), (float)(posY + 2)},
                {(float)(posX + 8), (float)(posY - 4)}, {(float)posX, (float)(posY - 2)}
            };
            bPath.AddBeziers(pts, 4);
            g.DrawPath(&accPen, &bPath);
        }
    }
    
    return count * accidentalSpacing + 5;  // 返回占用宽度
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

// ========== 大谱表绘制函数 ==========

// 绘制大谱表（双五线谱 + 大括号 + 谱号）
void SheetRenderer::DrawGrandStaffAt(Gdiplus::Graphics& g, int trebleTop, const StaffConfig& config) {
    int bassTop = trebleTop + 4 * config.lineSpacing + config.grandStaffGap;
    
    // 绘制上下两个五线谱
    DrawStaffAt(g, trebleTop, config);
    DrawStaffAt(g, bassTop, config);
    
    // 绘制左侧连接线
    Gdiplus::Pen connectPen(Gdiplus::Color(255, 26, 26, 26), 2.0f);
    int leftX = config.leftMargin;
    int topY = trebleTop;
    int bottomY = bassTop + 4 * config.lineSpacing;
    g.DrawLine(&connectPen, leftX, topY, leftX, bottomY);
    
    // 绘制大括号（简化版：用弧线模拟）
    Gdiplus::Pen bracePen(Gdiplus::Color(255, 26, 26, 26), 2.5f);
    bracePen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
    int braceX = config.leftMargin - 8;
    int midY = (topY + bottomY) / 2;
    
    // 上半部分弧线
    Gdiplus::GraphicsPath topBrace;
    topBrace.AddBezier(
        Gdiplus::PointF((float)braceX, (float)topY),
        Gdiplus::PointF((float)(braceX - 12), (float)(topY + (midY - topY) / 3)),
        Gdiplus::PointF((float)(braceX - 12), (float)(midY - (midY - topY) / 3)),
        Gdiplus::PointF((float)(braceX - 4), (float)midY));
    g.DrawPath(&bracePen, &topBrace);
    
    // 下半部分弧线
    Gdiplus::GraphicsPath bottomBrace;
    bottomBrace.AddBezier(
        Gdiplus::PointF((float)(braceX - 4), (float)midY),
        Gdiplus::PointF((float)(braceX - 12), (float)(midY + (bottomY - midY) / 3)),
        Gdiplus::PointF((float)(braceX - 12), (float)(bottomY - (bottomY - midY) / 3)),
        Gdiplus::PointF((float)braceX, (float)bottomY));
    g.DrawPath(&bracePen, &bottomBrace);
    
    // 绘制谱号
    DrawTrebleClefAt(g, trebleTop, config);
    DrawBassClefAt(g, bassTop, config);
}

// 绘制低音谱号
void SheetRenderer::DrawBassClefAt(Gdiplus::Graphics& g, int staffTop, const StaffConfig& config) {
    const int clefX = config.leftMargin + 25;
    const int clefY = staffTop + config.lineSpacing;  // 第4线位置
    
    Gdiplus::Pen clefPen(Gdiplus::Color(255, 26, 26, 26), 2.5f);
    clefPen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
    
    // 绘制主体曲线（类似倒置的C形）
    Gdiplus::GraphicsPath path;
    Gdiplus::PointF pts[] = {
        {(float)clefX, (float)(clefY - 8)},
        {(float)(clefX + 15), (float)(clefY - 8)},
        {(float)(clefX + 18), (float)(clefY + 20)},
        {(float)(clefX - 5), (float)(clefY + 28)}
    };
    path.AddBeziers(pts, 4);
    g.DrawPath(&clefPen, &path);
    
    // 绘制两个点（在第3和第4线之间，第2和第3线之间）
    Gdiplus::SolidBrush dotBrush(Gdiplus::Color(255, 26, 26, 26));
    int dotX = clefX + 22;
    int dot1Y = staffTop + config.lineSpacing / 2;     // 第4-5线之间
    int dot2Y = staffTop + config.lineSpacing * 3 / 2; // 第3-4线之间
    g.FillEllipse(&dotBrush, dotX - 3, dot1Y - 3, 6, 6);
    g.FillEllipse(&dotBrush, dotX - 3, dot2Y - 3, 6, 6);
}

// 大谱表拍号
void SheetRenderer::DrawGrandStaffTimeSignatureAt(Gdiplus::Graphics& g, int x, int trebleTop, int numerator, int denominator, const StaffConfig& config) {
    int bassTop = trebleTop + 4 * config.lineSpacing + config.grandStaffGap;
    DrawTimeSignatureAt(g, x, trebleTop, numerator, denominator, config);
    DrawTimeSignatureAt(g, x, bassTop, numerator, denominator, config);
}

// 大谱表调号
int SheetRenderer::DrawGrandStaffKeySignatureAt(Gdiplus::Graphics& g, int x, int trebleTop, int fifths, const StaffConfig& config) {
    int bassTop = trebleTop + 4 * config.lineSpacing + config.grandStaffGap;
    int width = DrawKeySignatureAt(g, x, trebleTop, fifths, config);
    
    // 低音谱号的调号位置需要调整（与高音谱号不同）
    if (fifths != 0) {
        const int accidentalSpacing = 10;
        int count = abs(fifths);
        
        // 低音谱号升号位置（比高音谱号低1个八度，位置调整）
        static const int sharpPositionsBass[] = { 2, 5, 1, 4, 7, 3, 6 };  // F# C# G# D# A# E# B#
        // 低音谱号降号位置
        static const int flatPositionsBass[] = { 6, 3, 7, 4, 8, 5, 9 };   // Bb Eb Ab Db Gb Cb Fb
        
        Gdiplus::Pen accPen(Gdiplus::Color(255, 26, 26, 26), 1.5f);
        
        for (int i = 0; i < count && i < 7; ++i) {
            int posX = x + i * accidentalSpacing;
            int linePos = (fifths > 0) ? sharpPositionsBass[i] : flatPositionsBass[i];
            int posY = bassTop + linePos * (config.lineSpacing / 2);
            
            if (fifths > 0) {
                // 绘制升号 #
                g.DrawLine(&accPen, posX - 3, posY - 10, posX - 3, posY + 10);
                g.DrawLine(&accPen, posX + 3, posY - 10, posX + 3, posY + 10);
                Gdiplus::Pen thickPen(Gdiplus::Color(255, 26, 26, 26), 2.5f);
                g.DrawLine(&thickPen, posX - 6, posY - 3, posX + 6, posY - 5);
                g.DrawLine(&thickPen, posX - 6, posY + 5, posX + 6, posY + 3);
            } else {
                // 绘制降号 b
                g.DrawLine(&accPen, posX, posY - 12, posX, posY + 4);
                Gdiplus::GraphicsPath bPath;
                Gdiplus::PointF pts[] = {
                    {(float)posX, (float)(posY + 4)}, {(float)(posX + 8), (float)(posY + 2)},
                    {(float)(posX + 8), (float)(posY - 4)}, {(float)posX, (float)(posY - 2)}
                };
                bPath.AddBeziers(pts, 4);
                g.DrawPath(&accPen, &bPath);
            }
        }
    }
    return width;
}

// 大谱表小节线（贯穿两个谱表）
void SheetRenderer::DrawGrandStaffMeasureBarAt(Gdiplus::Graphics& g, int x, int trebleTop, const StaffConfig& config) {
    int bassBottom = trebleTop + 4 * config.lineSpacing + config.grandStaffGap + 4 * config.lineSpacing;
    Gdiplus::Pen barPen(Gdiplus::Color(255, 96, 96, 96), 1.2f);
    g.DrawLine(&barPen, x, trebleTop, x, bassBottom);
}

// 大谱表结束线
void SheetRenderer::DrawGrandStaffEndBarAt(Gdiplus::Graphics& g, int x, int trebleTop, const StaffConfig& config) {
    int bassBottom = trebleTop + 4 * config.lineSpacing + config.grandStaffGap + 4 * config.lineSpacing;
    Gdiplus::Pen thinPen(Gdiplus::Color(255, 96, 96, 96), 1.2f);
    g.DrawLine(&thinPen, x, trebleTop, x, bassBottom);
    Gdiplus::Pen thickPen(Gdiplus::Color(255, 26, 26, 26), 3.0f);
    g.DrawLine(&thickPen, x + 6, trebleTop, x + 6, bassBottom);
}

// 大谱表和弦绘制（按音高分配到上下谱表 + 8va支持）
void SheetRenderer::DrawGrandStaffChordAt(Gdiplus::Graphics& g, int x, int trebleTop,
    const std::vector<Note>& notes, float duration, int splitPitch, const StaffConfig& config,
    bool skipFlag) {
    if (notes.empty()) return;
    
    int bassTop = trebleTop + 4 * config.lineSpacing + config.grandStaffGap;
    
    // 分离高音和低音
    std::vector<Note> trebleNotes, bassNotes;
    for (const auto& note : notes) {
        if (note.pitch >= splitPitch) trebleNotes.push_back(note);
        else bassNotes.push_back(note);
    }
    
    // 绘制高音谱表
    if (!trebleNotes.empty()) {
        bool isUpward = ShouldStemUp(trebleNotes, 71);
        
        // --- 8va 逻辑 ---
        int offset = 0;
        bool has8va = false;
        int maxP = 0;
        for(auto& n : trebleNotes) maxP = std::max(maxP, n.pitch);
        if (maxP >= OTTAVA_THRESHOLD_HIGH) {
            offset = -12;
            has8va = true;
        }

        for (const auto& note : trebleNotes) {
            int effectivePitch = note.pitch + offset;
            int y = GetNoteYAt(trebleTop, effectivePitch, config);
            bool isFilled = (duration <= 1.0f);
            DrawLedgerLinesAt(g, x, y, trebleTop, effectivePitch, config);
            DrawNoteHeadAt(g, x, y, isFilled, note.accidental, config);
            
            if ((isUpward && note.pitch == trebleNotes.back().pitch) ||
                (!isUpward && note.pitch == trebleNotes.front().pitch)) {
                DrawNoteStemAt(g, x, y, isUpward, duration, config, skipFlag);
            }
        }
        
        if (has8va) {
            DrawOttavaAt(g, x - 5, x + 20, trebleTop, true, config);
        }
    }
    
    // 绘制低音谱表
    if (!bassNotes.empty()) {
        bool isUpward = ShouldStemUp(bassNotes, 50);

        // --- 8vb 逻辑 ---
        int offset = 0;
        bool has8vb = false;
        int minP = 127;
        for(auto& n : bassNotes) minP = std::min(minP, n.pitch);
        if (minP <= OTTAVA_THRESHOLD_LOW) {
            offset = 12;
            has8vb = true;
        }

        for (const auto& note : bassNotes) {
            int effectivePitch = note.pitch + offset;
            int y = GetBassNoteYAt(bassTop, effectivePitch, config);
            bool isFilled = (duration <= 1.0f);
            DrawLedgerLinesForBassAt(g, x, y, bassTop, effectivePitch, config);
            DrawNoteHeadAt(g, x, y, isFilled, note.accidental, config);
            
            if ((isUpward && note.pitch == bassNotes.back().pitch) ||
                (!isUpward && note.pitch == bassNotes.front().pitch)) {
                DrawNoteStemAt(g, x, y, isUpward, duration, config, skipFlag);
            }
        }

        if (has8vb) {
            // 8vb 绘制在低音谱表下方
            DrawOttavaAt(g, x - 5, x + 20, bassTop + 4 * config.lineSpacing, false, config);
        }
    }
}

void SheetRenderer::DrawChordAt(Gdiplus::Graphics& g, int x, int staffTop,
    const std::vector<Note>& notes, float duration, const StaffConfig& config) {
    if (notes.empty()) return;

    bool isUpward = ShouldStemUp(notes);

    for (const auto& note : notes) {
        int y = GetNoteYAt(staffTop, note.pitch, config);
        bool isFilled = (duration <= 1.0f);

        DrawLedgerLinesAt(g, x, y, staffTop, note.pitch, config);
        DrawNoteHeadAt(g, x, y, isFilled, note.accidental, config);

        if ((isUpward && note.pitch == notes.back().pitch) ||
            (!isUpward && note.pitch == notes.front().pitch)) {
            DrawNoteStemAt(g, x, y, isUpward, duration, config);
        }
    }
}

// 绘制 8va/8vb 标记
void SheetRenderer::DrawOttavaAt(Gdiplus::Graphics& g, int x, int endX, int staffTop, bool isAbove, const StaffConfig& config) {
    Gdiplus::FontFamily fontFamily(L"Times New Roman");
    Gdiplus::Font font(&fontFamily, 14.0f, Gdiplus::FontStyleItalic, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush textBrush(Gdiplus::Color(255, 26, 26, 26));
    Gdiplus::Pen dashPen(Gdiplus::Color(255, 60, 60, 60), 1.0f);
    dashPen.SetDashStyle(Gdiplus::DashStyleDash);

    int y = isAbove ? (staffTop - 25) : (staffTop + 25);
    const wchar_t* text = isAbove ? L"8va" : L"8vb";

    g.DrawString(text, (int)wcslen(text), &font, Gdiplus::PointF((float)x, (float)(y - 12)), &textBrush);
    
    // 绘制虚线
    g.DrawLine(&dashPen, (float)(x + 25), (float)y, (float)endX, (float)y);
    // 虚线末端垂直折线
    g.DrawLine(&dashPen, (float)endX, (float)y, (float)endX, (float)(y + (isAbove ? 5 : -5)));
}

// MIDI pitch 转五线谱音级位置（考虑黑白键）
int SheetRenderer::PitchToStaffPosition(int pitch) {
    // C0 = pitch 12, 音级 0
    // 一个八度有 7 个音级（白键位置）
    int octave = pitch / 12;
    int noteInOctave = pitch % 12;
    if (noteInOctave < 0) {
        noteInOctave += 12;
        octave -= 1;
    }
    // Safety check
    if (noteInOctave < 0 || noteInOctave >= 12) noteInOctave = 0;
    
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

// 低音谱表的音符Y坐标计算
// 低音谱号：G2(43) 在底线，A3(57) 在顶线
int SheetRenderer::GetBassNoteYAt(int staffTop, int pitch, const StaffConfig& config) {
    int g2Position = PitchToStaffPosition(43);  // G2 在底线
    int notePosition = PitchToStaffPosition(pitch);
    
    int positionDiff = notePosition - g2Position;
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

// 低音谱表的加线绘制
// G2(43) 在底线，A3(57) 在顶线
void SheetRenderer::DrawLedgerLinesForBassAt(Gdiplus::Graphics& g, int x, int y, int staffTop, int pitch, const StaffConfig& config) {
    (void)y;  // 未使用
    Gdiplus::Pen ledgerPen(Gdiplus::Color(255, 80, 80, 80), 1.0f);
    const float lineWidth = (float)(HEAD_WIDTH + 8);
    const int staffBottom = staffTop + 4 * config.lineSpacing;
    const int halfSpacing = config.lineSpacing / 2;

    int g2Pos = PitchToStaffPosition(43);  // G2 在底线
    int a3Pos = PitchToStaffPosition(57);  // A3 在顶线
    int notePos = PitchToStaffPosition(pitch);

    // 下加线：音符低于 G2
    if (notePos < g2Pos) {
        for (int pos = g2Pos - 2; pos >= notePos; pos -= 2) {
            float lineY = (float)(staffBottom + (g2Pos - pos) * halfSpacing) + 0.5f;
            g.DrawLine(&ledgerPen, (float)x - lineWidth / 2, lineY, 
                       (float)x + lineWidth / 2, lineY);
        }
    }
    // 上加线：音符高于 A3（包括 C4=60 的中央C加线）
    else if (notePos > a3Pos) {
        for (int pos = a3Pos + 2; pos <= notePos; pos += 2) {
            float lineY = (float)(staffTop - (pos - a3Pos) * halfSpacing) + 0.5f;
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
    float duration, const StaffConfig& config, bool skipFlag) {
    if (duration >= 4.0f) return;
    
    // 如果是符杠组的一部分，完全跳过符干绘制（将在 DrawBeamGroup 中绘制）
    if (skipFlag) return;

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

// 确定符干方向（使用“最远音符”原则）
bool SheetRenderer::ShouldStemUp(const std::vector<Note>& notes, int middleLinePitch) {
    if (notes.empty()) return true;

    int furthestPitch = -1;
    int maxAbsDist = -1;

    for (const auto& note : notes) {
        int dist = std::abs(note.pitch - middleLinePitch);
        if (dist > maxAbsDist) {
            maxAbsDist = dist;
            furthestPitch = note.pitch;
        }
        else if (dist == maxAbsDist) {
            // 如果距离相等，优先选择导致符干朝下的那个音（即较高音）
            // 规则：最远音符在中线以上 -> 符干朝下
            if (note.pitch > middleLinePitch) {
                furthestPitch = note.pitch;
            }
        }
    }

    // 中线上的音符（距离0）通常符干朝下（返回 false）
    if (maxAbsDist == 0) return false;

    // 最远音符在中线以上(>71) -> 符干朝下(false)
    // 最远音符在中线以下(<71) -> 符干朝上(true)
    return (furthestPitch < middleLinePitch);
}

int SheetRenderer::GetNoteSpacing(float duration) {
    if (duration >= 4.0f) return 80;
    if (duration >= 2.0f) return 70;
    if (duration >= 1.0f) return 60;
    if (duration >= 0.5f) return 45;
    if (duration >= 0.25f) return 36;
    if (duration >= 0.125f) return 28;
    return 22;
}

// 绘制符杠组（连接多个音符的横杠）
void SheetRenderer::DrawBeamGroup(Gdiplus::Graphics& g,
    const std::vector<StemInfo>& stems, bool stemUp, const StaffConfig& config) {
    
    if (stems.size() < 2) return;
    
    (void)config;  // 暂时未使用
    
    const float BEAM_THICKNESS = 5.0f;   // 符杠厚度
    const float BEAM_GAP = 4.0f;         // 多层符杠间距
    
    Gdiplus::SolidBrush beamBrush(Gdiplus::Color(255, 26, 26, 26));
    Gdiplus::Pen stemPen(Gdiplus::Color(255, 26, 26, 26), 1.5f);
    
    // 确定符杠层数（基于最短音符的时值）
    float minDuration = 1.0f;
    for (const auto& stem : stems) {
        minDuration = std::min(minDuration, stem.duration);
    }
    
    int beamCount = 0;
    if (minDuration <= 0.125f) beamCount = 3;       // 三十二分音符
    else if (minDuration <= 0.25f) beamCount = 2;   // 十六分音符
    else if (minDuration <= 0.5f) beamCount = 1;    // 八分音符
    
    if (beamCount == 0) return;
    
    // 计算符杠的 Y 位置：使用第一个和最后一个符干的末端位置
    int firstBeamY = stems.front().stemEndY;
    int lastBeamY = stems.back().stemEndY;
    int totalWidth = stems.back().x - stems.front().x;
    
    if (totalWidth > 0) {
        // 1. 限制最大斜率 (Slope Damping)
        // 标准排版中，符杠斜率不宜过大，通常限制在 0.25 - 0.5 之间
        float slope = (float)(lastBeamY - firstBeamY) / totalWidth;
        const float MAX_SLOPE = 0.25f;
        
        if (std::abs(slope) > MAX_SLOPE) {
            // 如果斜率过大，以中心点为支点压平符杠
            float centerX = (stems.front().x + stems.back().x) / 2.0f;
            float centerY = (firstBeamY + lastBeamY) / 2.0f;
            
            slope = (slope > 0) ? MAX_SLOPE : -MAX_SLOPE;
            
            float halfWidth = totalWidth / 2.0f;
            firstBeamY = (int)(centerY - slope * halfWidth);
            lastBeamY = (int)(centerY + slope * halfWidth);
        }
        
        // 2. 确保最小符干长度
        // 检查组内每个音符的符干长度，如果过短，则整体平移符杠
        const int MIN_STEM_LENGTH = 20; // 最小符干长度（像素）
        int maxShiftNeeded = 0;
        
        for (size_t i = 0; i < stems.size(); ++i) {
            float t = (stems.size() > 1) ? (float)i / (stems.size() - 1) : 0.0f;
            int beamY = (int)(firstBeamY + t * (lastBeamY - firstBeamY));
            
            // 计算当前符干长度 (注意 Y 轴方向：向下增加)
            int currentStemLen;
            if (stemUp) {
                // 符干朝上：符杠在上方 (beamY < noteY)
                currentStemLen = stems[i].noteY - beamY;
                if (currentStemLen < MIN_STEM_LENGTH) {
                    // 需要向上移动符杠 (减小 beamY)
                    maxShiftNeeded = std::max(maxShiftNeeded, MIN_STEM_LENGTH - currentStemLen);
                }
            } else {
                // 符干朝下：符杠在下方 (beamY > noteY)
                currentStemLen = beamY - stems[i].noteY;
                if (currentStemLen < MIN_STEM_LENGTH) {
                    // 需要向下移动符杠 (增加 beamY)
                    maxShiftNeeded = std::max(maxShiftNeeded, MIN_STEM_LENGTH - currentStemLen);
                }
            }
        }
        
        // 应用必要的平移
        if (maxShiftNeeded > 0) {
            if (stemUp) {
                firstBeamY -= maxShiftNeeded;
                lastBeamY -= maxShiftNeeded;
            } else {
                firstBeamY += maxShiftNeeded;
                lastBeamY += maxShiftNeeded;
            }
        }
    }
    
    // 先绘制所有符干（从音符头到符杠）
    for (size_t i = 0; i < stems.size(); ++i) {
        const auto& stem = stems[i];
        
        // 插值计算这个符干应该连接到符杠的位置
        float t = (stems.size() > 1) ? (float)i / (stems.size() - 1) : 0.0f;
        int beamY = (int)(firstBeamY + t * (lastBeamY - firstBeamY));
        
        // 绘制符干：从音符头到符杠
        g.DrawLine(&stemPen, stem.x, stem.noteY, stem.x, beamY);
    }
    
    // 绘制每一层符杠
    for (int layer = 0; layer < beamCount; ++layer) {
        float layerOffset = layer * (BEAM_THICKNESS + BEAM_GAP);
        if (!stemUp) layerOffset = -layerOffset;
        
        // 创建符杠的四个顶点（梯形/平行四边形）
        Gdiplus::PointF points[4];
        float y1 = (float)firstBeamY + layerOffset;
        float y2 = (float)lastBeamY + layerOffset;
        
        if (stemUp) {
            // 符干朝上，符杠在顶部
            points[0] = { (float)stems.front().x, y1 };
            points[1] = { (float)stems.back().x, y2 };
            points[2] = { (float)stems.back().x, y2 + BEAM_THICKNESS };
            points[3] = { (float)stems.front().x, y1 + BEAM_THICKNESS };
        } else {
            // 符干朝下，符杠在底部
            points[0] = { (float)stems.front().x, y1 };
            points[1] = { (float)stems.back().x, y2 };
            points[2] = { (float)stems.back().x, y2 - BEAM_THICKNESS };
            points[3] = { (float)stems.front().x, y1 - BEAM_THICKNESS };
        }
        
        g.FillPolygon(&beamBrush, points, 4);
    }
}
// 量化时值
void SheetRenderer::QuantizeDurations(std::vector<Chords>& chords, const BeatInfo* beatInfo) {
    if (chords.empty()) return;
    
    // 目标时值网格（仅允许：全音符、二分、四分、八分、十六分）
    const std::vector<float> grid = { 4.0f, 2.0f, 1.0f, 0.5f, 0.25f };
    
    int beatsPerMeasure = beatInfo ? beatInfo->beatsPerMeasure : 4;
    // float beatDuration = beatInfo ? (60.0f / beatInfo->bpm) : 0.5f; // Unused for now as we work in beats

    float currentBeat = 0.0f;
    
    for (auto& chord : chords) {
        // 计算当前在小节中的位置
        float positionInMeasure = std::fmod(currentBeat, static_cast<float>(beatsPerMeasure));
        float beatsUntilBarline = beatsPerMeasure - positionInMeasure;
        
        // 量化到网格
        float desired = chord.duration;
        float bestDuration = 0.25f;
        float minDiff = 1000.0f;
        
        for (float target : grid) {
            // 优先选择不跨小节的时值
            bool crossesBar = (target > beatsUntilBarline + 0.001f) && (positionInMeasure > 0.01f);
            float penalty = crossesBar ? 0.3f : 0.0f;
            
            float diff = std::abs(desired - target) + penalty;
            if (diff < minDiff) {
                minDiff = diff;
                bestDuration = target;
            }
        }
        
        // 如果时值会跨小节，考虑缩短到小节边界
        if (bestDuration > beatsUntilBarline + 0.001f && positionInMeasure > 0.01f) {
             // 尝试缩短到小节边界 (Find largest grid value <= beatsUntilBarline)
            for (float target : grid) {
                if (target <= beatsUntilBarline + 0.001f) {
                    bestDuration = target;
                    break;
                }
            }
        }
        
        chord.duration = bestDuration;
        chord.measure = static_cast<int>(currentBeat / beatsPerMeasure);
        
        for (auto& n : chord.notes) n.duration = chord.duration;
        
        currentBeat += bestDuration;
    }
}

float SheetRenderer::SnapToGrid(float time, const BeatInfo& beatInfo, float gridResolution) {
    if (beatInfo.beatTimes.empty()) return time;
    
    float beatDuration = (beatInfo.bpm > 0) ? 60.0f / beatInfo.bpm : 0.5f;
    // float gridStep = beatDuration * gridResolution; 
    
    // Snap to nearest grid position (in beats)
    float beats = time / beatDuration;
    float snappedBeats = std::round(beats / gridResolution) * gridResolution;
    
    return snappedBeats * beatDuration;
}

bool SheetRenderer::CrossesMeasureBoundary(float startBeat, float duration, int beatsPerMeasure) {
    float endBeat = startBeat + duration;
    int startMeasure = static_cast<int>(startBeat / beatsPerMeasure);
    // Use a small tolerance to handle float precision issues
    int endMeasure = static_cast<int>((endBeat - 0.001f) / beatsPerMeasure);
    return startMeasure != endMeasure;
}
