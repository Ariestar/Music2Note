#pragma once
#include "MidiPlayer.h"
#include <windows.h>  // isProcessing 跨线程安全

// ... (existing code, we need to be careful with replace context)
// Better to just add the include at top and member at bottom separately.
// Let's do include first.
#include <vector>
#include <string>
#include <atomic>

#include "MusicData.h"

struct KeySignature;  // 前向声明

// UI 控件 ID
enum ControlID {
    ID_BTN_SELECT_AUDIO = 1001,
    ID_SHEET_AREA = 1002,
    ID_BTN_SAVE = 1003,
    ID_STATUS_TEXT = 1004,
    ID_STATUSBAR = 1005,
    ID_TITLEBAR = 1006,
    ID_BTN_MINIMIZE = 1007,
    ID_BTN_MAXIMIZE = 1008,
    ID_BTN_CLOSE = 1009,
    ID_BTN_PLAY = 1015,
    ID_BTN_PREV_PAGE = 1010,
    ID_BTN_NEXT_PAGE = 1011,
    ID_PAGE_LABEL = 1012,
    ID_ZOOM_SLIDER = 1013,
    ID_ZOOM_LABEL = 1014,
    ID_PRESET_COMBO = 1016
};

// 按钮状态
enum class ButtonState {
    Normal,
    Hover,
    Pressed,
    Disabled
};

// 导出格式
enum class ImageFormat { BMP, PNG, JPG };

// 自定义窗口消息
enum CustomMessage {
    WM_AUDIO_PARSED = WM_USER + 1,
    WM_SHOW_ERROR = WM_USER + 2,
    WM_PROGRESS = WM_USER + 3
};

class MainWindow {
public:
    MainWindow(HINSTANCE hInstance); // 构造并初始化窗口
    int Run();                       // 进入消息循环

private:
    bool SaveDCToBMP(HDC hdc, const RECT& rect, const std::wstring& filePath);
    bool SaveSheetToImage(const std::wstring& filePath, ImageFormat format);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // 业务逻辑
    void OnPaint();
    void OnSelectAudio();
    void OnSaveSheet();
    void OnDropFiles(HDROP hDrop);
    void ProcessAudioFile(const std::wstring& filePath);
    std::vector<Chords> ParseAudio(const std::wstring& filePath);
    void DetectNoteGroups();
    void ShowError(const wchar_t* message);
    void ShowInfo(const wchar_t* message);

    // 窗口尺寸
    const int WINDOW_WIDTH = 1200;
    const int WINDOW_HEIGHT = 800;
    const int SHEET_WIDTH = 1140;
    const int SHEET_HEIGHT = 620;
    const int TITLEBAR_HEIGHT = 40;
    const int CONTENT_PADDING = 20;

    // 绘制函数
    void DrawRoundedButton(HDC hdc, const RECT& rc, const wchar_t* text, 
                           ButtonState state, bool hasIcon = false);
    void DrawModernStatusBar(HDC hdc, const RECT& rc);
    void DrawSheetArea(HDC hdc, const RECT& rc);

    // 成员变量
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HFONT hFont = nullptr;
    HFONT hIconFont = nullptr;
    std::vector<Chords> chords;
    std::vector<NoteGroup> noteGroups;
    std::wstring currentFilePath;
    std::atomic<bool> isProcessing = false;
    bool hasNotes = false;
    int parseProgress = 0;                   // 解析进度 0-100
    
    // 按钮悬停状态跟踪
    HWND hoveredButton = nullptr;

    // 音频信息（用于状态栏显示）
    std::wstring audioFormat;
    float audioDuration = 0.0f;
    int detectedBPM = 0;
    std::wstring detectedKeyName;
    int detectedKeyFifths = 0;           // 调号升降号数量（-7 到 +7）
    int detectedTimeSigNumerator = 4;
    int detectedTimeSigDenominator = 4;

    // 翻页相关
    int currentPage = 0;             // 当前页码（从0开始）
    int totalPages = 1;              // 总页数
    void UpdatePageControls();       // 更新翻页控件状态
    void OnPageChange(int delta);    // 处理翻页（delta: -1上一页, +1下一页）

    // 缩放相关 (50% - 200%)
    float zoomScale = 1.0f;          // 当前缩放比例
    void OnZoomChanged(int pos);     // 处理缩放滑块变化
    void UpdateZoomLabel();          // 更新缩放标签显示

    MidiPlayer m_player;             // MIDI 播放器
    int selectedPreset = 1;          // 当前选择的预设 (0=单音-稳定, 1=复音-稳定)
};
