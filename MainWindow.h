#pragma once
#include <windows.h>
#include <vector>
#include <string>
#include <atomic>  // isProcessing 跨线程安全

// 控件ID常量
enum ControlID {
    ID_BTN_SELECT_AUDIO = 1001,  // 选择音频按钮
    ID_SHEET_AREA = 1002,        // 乐谱显示区域
    ID_BTN_SAVE = 1003,          // 保存按钮
    ID_STATUS_TEXT = 1004        // 状态文本
};

// 自定义消息常量
enum CustomMessage {
    WM_AUDIO_PARSED = WM_USER + 1,  // 音频解析完成
    WM_SHOW_ERROR = WM_USER + 2,    // 显示错误信息
    WM_PROGRESS = WM_USER + 3       // 进度更新
};

// 音符结构
struct Note {
    int pitch;       // MIDI 音高，60=C4，69=A4
    float duration;  // 时值，0.25=十六分，0.5=八分，1.0=四分
    int accidental;  // 升降号：0=还原，1=升号，-1=降号
};

// 和弦结构
struct Chords {
    std::vector<Note> notes;  // 和弦中的音
    float duration = 0.0f;    // 持续时值
    int measure = 0;          // 所在小节
};

// 符杠分组（用于连杆绘制）
struct NoteGroup {
    int startX = 0;       // 起始 X
    int endX = 0;         // 结束 X
    int minStemY = 0;     // 最低符干 Y
    int maxStemY = 0;     // 最高符干 Y
    bool isUpward = false;// 符干方向
};

class MainWindow {
public:
    MainWindow(HINSTANCE hInstance); // 构造并初始化窗口
    int Run();                       // 进入消息循环

private:
    bool SaveDCToBMP(HDC hdc, const RECT& rect, const std::wstring& filePath);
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
    const int SHEET_WIDTH = 1000;
    const int SHEET_HEIGHT = 600;

    // 成员变量
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    std::vector<Chords> chords;
    std::vector<NoteGroup> noteGroups;
    std::wstring currentFilePath;
    std::atomic<bool> isProcessing = false;  // 标记是否在处理音频
    bool hasNotes = false;                   // 是否检测到音符
};