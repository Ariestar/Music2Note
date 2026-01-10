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

// 前向声明
struct KeySignature;

// 控件ID常量
enum ControlID {
    ID_BTN_SELECT_AUDIO = 1001,  // 选择音频按钮
    ID_SHEET_AREA = 1002,        // 乐谱显示区域
    ID_BTN_SAVE = 1003,          // 保存按钮
    ID_STATUS_TEXT = 1004,       // 状态文本
    ID_STATUSBAR = 1005,         // 状态栏区域
    ID_TITLEBAR = 1006,          // 标题栏区域
    ID_BTN_MINIMIZE = 1007,      // 最小化按钮
    ID_BTN_MAXIMIZE = 1008,      // 最大化按钮
    ID_BTN_CLOSE = 1009,         // 关闭按钮
    ID_BTN_PLAY = 1015,          // 播放/停止按钮
    ID_BTN_PREV_PAGE = 1010,     // 上一页按钮
    ID_BTN_NEXT_PAGE = 1011,     // 下一页按钮
    ID_PAGE_LABEL = 1012,        // 页码标签
    ID_ZOOM_SLIDER = 1013,       // 缩放滑块
    ID_ZOOM_LABEL = 1014,        // 缩放标签
    ID_PRESET_COMBO = 1016       // 检测预设下拉框
};

// 按钮状态
enum class ButtonState {
    Normal,
    Hover,
    Pressed,
    Disabled
};

// 图片导出格式
enum class ImageFormat { BMP, PNG, JPG };

// 自定义消息常量
enum CustomMessage {
    WM_AUDIO_PARSED = WM_USER + 1,  // 音频解析完成
    WM_SHOW_ERROR = WM_USER + 2,    // 显示错误信息
    WM_PROGRESS = WM_USER + 3       // 进度更新
};

class MainWindow {
public:
    MainWindow(HINSTANCE hInstance); // 构造并初始化窗口
    int Run();                       // 进入消息循环

private:
    bool SaveDCToBMP(HDC hdc, const RECT& rect, const std::wstring& filePath);
    bool SaveSheetToImage(const std::wstring& filePath, ImageFormat format);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam); // 静态窗口过程
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);          // 实例消息处理

    // 业务逻辑
    void OnPaint();                          // 绘制
    void OnSelectAudio();                    // 选择 WAV
    void OnSaveSheet();                      // 保存乐谱
    void OnDropFiles(HDROP hDrop);           // 拖拽文件处理
    void ProcessAudioFile(const std::wstring& filePath); // 处理音频文件
    std::vector<Chords> ParseAudio(const std::wstring& filePath); // 解析音频
    void DetectNoteGroups();                 // 生成符杠分组
    void ShowError(const wchar_t* message);  // 显示错误
    void ShowInfo(const wchar_t* message);   // 显示信息

    // 窗口/控件尺寸常量
    const int WINDOW_WIDTH = 1200;
    const int WINDOW_HEIGHT = 800;
    const int SHEET_WIDTH = 1140;
    const int SHEET_HEIGHT = 620;
    const int TITLEBAR_HEIGHT = 40;  // 自定义标题栏高度
    const int CONTENT_PADDING = 20;  // 内容区边距

    // 自定义绘制
    void DrawRoundedButton(HDC hdc, const RECT& rc, const wchar_t* text, 
                           ButtonState state, bool hasIcon = false);
    void DrawModernStatusBar(HDC hdc, const RECT& rc);
    void DrawSheetArea(HDC hdc, const RECT& rc);

    // 成员变量
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HFONT hFont = nullptr;           // 现代字体
    HFONT hIconFont = nullptr;       // 图标字体
    std::vector<Chords> chords;
    std::vector<NoteGroup> noteGroups;
    std::wstring currentFilePath;
    std::atomic<bool> isProcessing = false;  // 标记是否在处理音频
    bool hasNotes = false;                   // 是否检测到音符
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
    int selectedPreset = 3;          // 当前选择的预设 (0=Stable, 1=Sensitive, 2=PolyStable, 3=PolySensitive)
};
