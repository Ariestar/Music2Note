#include "MainWindow.h"
#include "AudioParser.h"
#include "NoteDetector.h"
#include "SheetRenderer.h"
#include <cstdio>          // swprintf_s
#include <commdlg.h>       // 选择文件对话框
#include <cassert>         // 断言
#include <fstream>         // std::ofstream
#include <thread>          // 多线程
#include <algorithm>       // std::min/std::max
#include <windowsx.h>      // 获取控制参数宏
#include <shellapi.h>      // 拖拽文件支持

// 全局静态变量：窗口类的指针
static MainWindow* g_window = nullptr;

// 静态函数：窗口过程，处理所有窗口消息
LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // 确保在任何地方都能获取到主窗口实例
    if (!g_window) {
        if (msg == WM_NCCREATE) {
            CREATESTRUCT* pCreate = reinterpret_cast<CREATESTRUCT*>(lParam);
            g_window = reinterpret_cast<MainWindow*>(pCreate->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(g_window));
            return TRUE; // 继续创建窗口
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    // 当窗口实例已经创建后，直接分发消息
    return g_window->HandleMessage(hwnd, msg, wParam, lParam);
}

// 构造函数：注册窗口类并创建窗口
MainWindow::MainWindow(HINSTANCE hInstance) : hInst(hInstance) {
    const wchar_t CLASS_NAME[] = L"MusicToSheetClass";

    // 1. 初始化窗口类结构
    WNDCLASSW wc = { 0 };
    wc.lpfnWndProc = MainWindow::WndProc;    // 窗口过程回调函数
    wc.hInstance = hInstance;                // 应用实例
    wc.lpszClassName = CLASS_NAME;           // 窗口类名
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); // 背景色
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);     // 光标样式

    // 注册窗口类
    ATOM clsAtom = RegisterClassW(&wc);
    if (clsAtom == 0) {
        DWORD err = GetLastError();
        wchar_t errMsg[256];
        swprintf_s(errMsg, L"窗口类注册失败，错误代码：%d", err);
        MessageBoxW(NULL, errMsg, L"初始化错误", MB_ICONERROR | MB_OK);
        return;
    }

    // 2. 创建应用窗口
    hwnd = CreateWindowExW(
        0,                          // 扩展风格（无）
        CLASS_NAME,                 // 窗口类名
        L"音频转乐谱工具",           // 窗口标题
        WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX, // 窗口风格（禁用调整尺寸/最大化按钮）
        100, 100,                   // 窗口位置（屏幕左上x=100, y=100）
        WINDOW_WIDTH, WINDOW_HEIGHT,// 窗口尺寸（使用常数窗口宽高）
        NULL, NULL,                 // 父窗口/菜单句柄（无）
        hInstance,                  // 应用实例
        this                        // 传递MainWindow实例给WndProc
    );

    // 创建窗口失败
    if (!hwnd) {
        DWORD err = GetLastError();
        wchar_t errMsg[256];
        swprintf_s(errMsg, L"窗口创建失败，错误代码：%d", err);
        MessageBoxW(NULL, errMsg, L"初始化错误", MB_ICONERROR | MB_OK);
    }
}

// 主循环：运行窗口并处理消息
int MainWindow::Run() {
    // 确保窗口句柄有效
    if (!hwnd) {
        MessageBoxW(NULL, L"窗口尚未初始化，无法运行应用程序", L"错误", MB_ICONERROR | MB_OK);
        return -1;
    }

    // 显示窗口
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    // 消息循环
    MSG msg = { 0 };
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);  // 翻译消息
        DispatchMessageW(&msg);  // 分发消息
    }

    return static_cast<int>(msg.wParam);
}

// 消息处理：响应窗口消息
LRESULT MainWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        // 自定义消息：处理音频解析完成后的刷新
    case WM_AUDIO_PARSED: {
        // 刷新乐谱区域控件
        HWND hSheet = GetDlgItem(hwnd, ID_SHEET_AREA);
        InvalidateRect(hSheet, NULL, TRUE);
        UpdateWindow(hSheet);
        return 0;
    }

    // 自定义消息：处理错误信息显示
    case WM_SHOW_ERROR: {
        ShowError(reinterpret_cast<const wchar_t*>(lParam));
        return 0;
    }

    // 自定义消息：更新进度显示
    case WM_PROGRESS: {
        int progress = static_cast<int>(wParam);
        wchar_t status[128];
        swprintf_s(status, L"正在解析音频... %d%%", progress);
        SetWindowTextW(GetDlgItem(hwnd, ID_STATUS_TEXT), status);
        return 0;
    }

    // 创建窗口时的初始化
    case WM_CREATE: {
        // 1. 选择音频文件按钮
        CreateWindowExW(0, L"BUTTON", L"选择音频文件",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            20, 20, 150, 30,
            hwnd, (HMENU)ID_BTN_SELECT_AUDIO, hInst, NULL);

        // 2. 保存乐谱图片按钮，初始禁用
        CreateWindowExW(0, L"BUTTON", L"保存乐谱图片",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_DISABLED,
            180, 20, 150, 30,
            hwnd, (HMENU)ID_BTN_SAVE, hInst, NULL);

        // 3. 乐谱区域 - 使用 SS_OWNERDRAW 以便自定义绘制
        CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
            20, 70, SHEET_WIDTH, SHEET_HEIGHT,
            hwnd, (HMENU)ID_SHEET_AREA, hInst, NULL);

        // 4. 状态信息静态控制
        CreateWindowExW(0, L"STATIC", L"就绪（支持拖拽WAV文件到窗口）",
            WS_CHILD | WS_VISIBLE | SS_LEFT,
            20, SHEET_HEIGHT + 80, SHEET_WIDTH, 20,
            hwnd, (HMENU)ID_STATUS_TEXT, hInst, NULL);

        // 5. 启用拖拽文件支持
        DragAcceptFiles(hwnd, TRUE);

        return 0;
    }

    // 拖拽文件消息
    case WM_DROPFILES: {
        OnDropFiles(reinterpret_cast<HDROP>(wParam));
        return 0;
    }

    // 按钮点击/菜单选择消息
    case WM_COMMAND: {
        int ctrlId = LOWORD(wParam);
        if (ctrlId == ID_BTN_SELECT_AUDIO) {
            OnSelectAudio(); // 处理选择WAV音频文件
        }
        else if (ctrlId == ID_BTN_SAVE) {
            OnSaveSheet();   // 处理保存乐谱图片
        }
        return 0;
    }

    // 自绘控件消息 - 绘制乐谱区域
    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT pDIS = reinterpret_cast<LPDRAWITEMSTRUCT>(lParam);
        if (pDIS->CtlID == ID_SHEET_AREA) {
            // 填充白色背景
            HBRUSH whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
            FillRect(pDIS->hDC, &pDIS->rcItem, whiteBrush);
            DeleteObject(whiteBrush);

            if (hasNotes && !isProcessing) {
                // 绘制乐谱
                SheetRenderer::Draw(pDIS->hDC, pDIS->rcItem, chords, noteGroups);

                // 更新状态信息
                wchar_t status[256];
                swprintf_s(status, L"已检测到%zu个和弦，%zu个音符组",
                    chords.size(), noteGroups.size());
                SetWindowTextW(GetDlgItem(hwnd, ID_STATUS_TEXT), status);
            }
            else if (!hasNotes && !isProcessing) {
                // 显示提示文字
                SetBkMode(pDIS->hDC, TRANSPARENT);
                SetTextColor(pDIS->hDC, RGB(128, 128, 128));
                DrawTextW(pDIS->hDC, L"请选择或拖拽音频文件（WAV/MP3）", -1, &pDIS->rcItem,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            else if (isProcessing) {
                // 显示处理中提示
                SetBkMode(pDIS->hDC, TRANSPARENT);
                SetTextColor(pDIS->hDC, RGB(0, 0, 255));
                DrawTextW(pDIS->hDC, L"正在解析音频，请稍候...", -1, &pDIS->rcItem,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
            return TRUE;
        }
        break;
    }

    // 窗口重绘消息
    case WM_PAINT: {
        OnPaint();
        return 0;
    }

    // 键盘快捷键处理
    case WM_KEYDOWN: {
        bool ctrlPressed = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (ctrlPressed) {
            switch (wParam) {
            case 'O': // Ctrl+O: 打开文件
                OnSelectAudio();
                return 0;
            case 'S': // Ctrl+S: 保存乐谱
                if (hasNotes && !isProcessing) {
                    OnSaveSheet();
                }
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    // 窗口销毁消息
    case WM_DESTROY: {
        PostQuitMessage(0); // 退出消息循环
        return 0;
    }

    // 默认处理其它消息
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// 绘制主窗口（乐谱绘制已移至 WM_DRAWITEM）
void MainWindow::OnPaint() {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    // 主窗口不需要特殊绘制，乐谱区域由 WM_DRAWITEM 处理
    EndPaint(hwnd, &ps);
}

// 选择音频文件按钮的响应函数
void MainWindow::OnSelectAudio() {
    if (isProcessing) {
        ShowInfo(L"音频正在处理中，请稍候...");
        return;
    }

    // 打开文件选择对话框
    OPENFILENAMEW ofn = { sizeof(OPENFILENAMEW) };
    wchar_t filePath[MAX_PATH] = L"";

    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = filePath;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"音频文件 (*.wav;*.mp3)\0*.wav;*.mp3\0WAV文件 (*.wav)\0*.wav\0MP3文件 (*.mp3)\0*.mp3\0所有文件 (*.*)\0*.*\0";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_READONLY;

    if (!GetOpenFileNameW(&ofn)) {
        return; // 用户取消选择
    }

    ProcessAudioFile(filePath);
}

// 拖拽文件处理
void MainWindow::OnDropFiles(HDROP hDrop) {
    if (isProcessing) {
        ShowInfo(L"音频正在处理中，请稍候...");
        DragFinish(hDrop);
        return;
    }

    // 获取拖拽的文件数量
    UINT fileCount = DragQueryFileW(hDrop, 0xFFFFFFFF, NULL, 0);
    if (fileCount == 0) {
        DragFinish(hDrop);
        return;
    }

    // 只处理第一个文件
    wchar_t filePath[MAX_PATH] = L"";
    DragQueryFileW(hDrop, 0, filePath, MAX_PATH);
    DragFinish(hDrop);

    // 检查文件扩展名是否为支持的格式
    std::wstring path(filePath);
    size_t dotPos = path.rfind(L'.');
    if (dotPos != std::wstring::npos) {
        std::wstring ext = path.substr(dotPos);
        // 转换为小写比较
        for (auto& c : ext) c = towlower(c);
        if (ext != L".wav" && ext != L".mp3") {
            ShowError(L"只支持 WAV 和 MP3 格式的音频文件");
            return;
        }
    }

    ProcessAudioFile(filePath);
}

// 处理音频文件（共用逻辑）
void MainWindow::ProcessAudioFile(const std::wstring& filePath) {
    currentFilePath = filePath;
    isProcessing = true;
    SetWindowTextW(GetDlgItem(hwnd, ID_STATUS_TEXT), L"正在解析音频...");

    // 启动线程解析音频文件
    std::thread parseThread([this]() {
        // 解析音频文件
        auto parsedChords = ParseAudio(currentFilePath);

        // 处理数据：检测音符组
        chords = std::move(parsedChords);
        DetectNoteGroups();
        hasNotes = !chords.empty();
        isProcessing = false;

        // 更新UI：启用保存按钮，并刷新窗口
        if (hasNotes) {
            EnableWindow(GetDlgItem(hwnd, ID_BTN_SAVE), TRUE);
        }
        PostMessageW(hwnd, WM_AUDIO_PARSED, 0, 0);
        });
    parseThread.detach(); // 分离线程，允许独立运行
}

// 解析音频文件的主函数
std::vector<Chords> MainWindow::ParseAudio(const std::wstring& filePath) {
    AudioInfo info;
    std::vector<int16_t> pcmData;

    // 1. 解析音频文件（自动检测格式）
    if (!AudioParser::LoadAudio(filePath, pcmData, info)) {
        // 发送错误信息
        PostMessageW(hwnd, WM_SHOW_ERROR, 0,
            (LPARAM)L"无法读取音频文件\n确保文件是有效的 WAV 或 MP3 格式");
        return {};
    }

    // 2. 更新状态：显示音频基本信息
    wchar_t status[256];
    const wchar_t* formatName = (info.format == AudioFormat::MP3) ? L"MP3" : L"WAV";
    swprintf_s(status, L"格式:%s, 采样率:%d Hz, 时长:%.1f秒",
        formatName, info.sampleRate, info.duration);
    SetWindowTextW(GetDlgItem(hwnd, ID_STATUS_TEXT), status);

    // 3. 检测和弦信息
    return NoteDetector::DetectChords(pcmData, info.sampleRate);
}

// 检测音符组的函数：根据和弦信息推导音符的五线谱位置
void MainWindow::DetectNoteGroups() {
    noteGroups.clear();
    if (chords.empty()) {
        OutputDebugStringW(L"DetectNoteGroups: 和弦列表为空，无法检测音符组");
        return;
    }

    const float EPSILON = 0.001f; // 浮点数比较精度
    const int lineSpacing = 12;   // 与 SheetRenderer 保持一致
    const int baseY = 4 * lineSpacing; // E4（64）位于底线
    int noteCount = 0; // 当前音符组中的音符数量
    NoteGroup currentGroup{};
    bool inGroup = false; // 标记是否在一个音符组内
    const size_t totalChords = chords.size();
    const size_t MAX_PROCESS_CHORDS = 10000; // 限制处理的最大和弦数

    // 处理进度调试信息
    wchar_t debugMsg[256];
    swprintf_s(debugMsg, L"DetectNoteGroups: 开始处理和弦数据，总和弦数=%zu", totalChords);
    OutputDebugStringW(debugMsg);

    for (size_t i = 0; i < totalChords && i < MAX_PROCESS_CHORDS; ++i) {
        const Chords& chord = chords[i];

        // 定期输出处理进度
        if (i % 100 == 0) {
            swprintf_s(debugMsg, L"DetectNoteGroups: 处理进度=%.2f%% (已处理%zu/%zu)",
                (float)i / totalChords * 100, i, totalChords);
            OutputDebugStringW(debugMsg);
        }

        // 和弦音符为空，表示休止符或无音符段
        if (chord.notes.empty()) {
            if (inGroup) { // 如果之前正在一个音符组内
                if (noteCount >= 2) noteGroups.push_back(currentGroup); // 至少包含两个音符时才认为是有效音符组
                inGroup = false;
                noteCount = 0;
            }
            continue;
        }

        // 考虑到音符持续时间为0.25秒的常见情况（四分之一音符）
        if (fabs(chord.duration - 0.25f) < EPSILON) {
            // 寻找当前和弦中音符的最小和最大音高
            int minPitch = chord.notes[0].pitch;
            int maxPitch = chord.notes[0].pitch;
            for (const Note& note : chord.notes) {
                minPitch = (std::min)(minPitch, note.pitch);
                maxPitch = (std::max)(maxPitch, note.pitch);
            }

            // 使用与渲染一致的坐标：E4=底线，半音=半个线距
            const int minStemY = baseY - (minPitch - 64) * (lineSpacing / 2);
            const int maxStemY = baseY - (maxPitch - 64) * (lineSpacing / 2);
            const float avgPitch = (minPitch + maxPitch) / 2.0f;
            const bool isUpward = avgPitch < 71; // 与符干方向判断一致

            if (!inGroup) { // 新的音符组开始
                currentGroup.startX = 150 + static_cast<int>(noteCount) * 25;
                currentGroup.endX = currentGroup.startX;
                currentGroup.minStemY = minStemY;
                currentGroup.maxStemY = maxStemY;
                currentGroup.isUpward = isUpward;
                inGroup = true;
                noteCount = 1;
            }
            else { // 扩展当前音符组
                currentGroup.endX = 150 + static_cast<int>(noteCount) * 25;
                currentGroup.minStemY = (std::min)(currentGroup.minStemY, minStemY);
                currentGroup.maxStemY = (std::max)(currentGroup.maxStemY, maxStemY);
                noteCount++;

                // 每增加一个音符就判断一次是否满足提取条件
                if (noteCount >= 4) {
                    noteGroups.push_back(currentGroup);
                    inGroup = false;
                    noteCount = 0;
                }
            }
        }
        else { // 处理不规则的音符持续时间，可能是延音或其它情况
            if (inGroup && noteCount >= 2) {
                noteGroups.push_back(currentGroup);
            }
            inGroup = false;
            noteCount = 0;
        }
    }

    // 处理结束后，输出检测到的音符组数量
    if (inGroup && noteCount >= 2) {
        noteGroups.push_back(currentGroup);
    }

    swprintf_s(debugMsg, L"DetectNoteGroups: 检测完成，音符组数量=%zu，处理的和弦数=%zu",
        noteGroups.size(), (std::min)(totalChords, MAX_PROCESS_CHORDS));
    OutputDebugStringW(debugMsg);
}

// 将设备上下文中的内容保存为BMP文件
bool MainWindow::SaveDCToBMP(HDC hdc, const RECT& rect, const std::wstring& filePath) {
    // 1. 验证尺寸
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) {
        return false;
    }

    DWORD rowBytes = ((width * 24 + 31) / 32) * 4;
    DWORD bufferSize = rowBytes * height;

    // 2. 初始化BMP信息头
    BITMAPINFO bmpInfo = { 0 };
    bmpInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmpInfo.bmiHeader.biWidth = width;
    bmpInfo.bmiHeader.biHeight = -height; // 负数表示图像从上到下（BMP标准）
    bmpInfo.bmiHeader.biPlanes = 1;
    bmpInfo.bmiHeader.biBitCount = 24;    // 24位真彩色
    bmpInfo.bmiHeader.biCompression = BI_RGB; // 无压缩

    // 3. 创建DIB Section
    void* pBits = nullptr;
    HDC compatibleDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateDIBSection(
        hdc, &bmpInfo, DIB_RGB_COLORS,
        &pBits, NULL, 0
    );
    if (!bmp || !pBits) {
        if (compatibleDC) DeleteDC(compatibleDC);
        if (bmp) DeleteObject(bmp);
        return false;
    }
    HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(compatibleDC, bmp));

    RECT drawRect = { 0, 0, width, height };
    HBRUSH whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(compatibleDC, &drawRect, whiteBrush); // 填充DC背景
    DeleteObject(whiteBrush);

    // 5. 调用绘制逻辑
    SheetRenderer::Draw(compatibleDC, drawRect, this->chords, this->noteGroups);

    // 6. 写入BMP文件
    std::ofstream bmpFile(filePath.c_str(), std::ios::binary);
    if (!bmpFile.is_open()) {
        SelectObject(compatibleDC, oldBmp);
        DeleteObject(bmp);
        DeleteDC(compatibleDC);
        return false;
    }

    // BMP文件头
    BITMAPFILEHEADER fileHeader = { 0 };
    fileHeader.bfType = 0x4D42; // "BM"标识
    fileHeader.bfSize = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + bufferSize;
    fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);

    // 写入文件头、信息头和像素数据
    bmpFile.write(reinterpret_cast<const char*>(&fileHeader), sizeof(fileHeader));
    bmpFile.write(reinterpret_cast<const char*>(&bmpInfo.bmiHeader), sizeof(bmpInfo.bmiHeader));
    bmpFile.write(reinterpret_cast<const char*>(pBits), bufferSize);
    bmpFile.close();

    // 7. 释放GDI资源
    SelectObject(compatibleDC, oldBmp);
    DeleteObject(bmp);
    DeleteDC(compatibleDC);
    return true;
}

void MainWindow::OnSaveSheet() {
    if (!hasNotes || isProcessing) {
        ShowInfo(L"无可用的乐谱，或正在处理中");
        return;
    }

    // 1. 打开保存对话框
    OPENFILENAMEW saveDialog = { sizeof(OPENFILENAMEW) };
    wchar_t savePath[MAX_PATH] = L"";
    saveDialog.hwndOwner = this->hwnd;
    saveDialog.lpstrFile = savePath;
    saveDialog.nMaxFile = MAX_PATH;
    saveDialog.lpstrFilter = L"位图文件 (*.bmp)\0*.bmp\0";
    saveDialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    saveDialog.lpstrDefExt = L"bmp";

    if (!GetSaveFileNameW(&saveDialog)) {
        return; // 用户取消保存
    }

    // 2. 获取乐谱显示控件的DC并绘制
    HWND sheetCtrl = GetDlgItem(this->hwnd, ID_SHEET_AREA);
    RECT sheetRect;
    GetClientRect(sheetCtrl, &sheetRect);
    HDC sheetDC = GetDC(sheetCtrl);

    // 3. 调用成员函数保存BMP
    bool saveSuccess = this->SaveDCToBMP(sheetDC, sheetRect, saveDialog.lpstrFile);
    ReleaseDC(sheetCtrl, sheetDC);

    // 4. 显示结果
    if (saveSuccess) {
        std::wstring successTip = L"乐谱已保存到：" + std::wstring(saveDialog.lpstrFile);
        ShowInfo(successTip.c_str());
    }
    else {
        ShowError(L"保存失败，请检查文件路径是否可写");
    }
}

// 显示错误信息的函数
void MainWindow::ShowError(const wchar_t* message) {
    MessageBoxW(hwnd, message, L"错误", MB_ICONERROR | MB_OK);
}

// 显示一般信息的函数
void MainWindow::ShowInfo(const wchar_t* message) {
    MessageBoxW(hwnd, message, L"提示", MB_ICONINFORMATION | MB_OK);
}
