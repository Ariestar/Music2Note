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
#include <commctrl.h>      // 现代控件
#include <fstream>
#include <iostream>
static void LogDebug(const std::string& msg) {
    std::string out = "[APP] " + msg + "\n";
    OutputDebugStringA(out.c_str());
    std::cerr << out;
    std::ofstream ofs("d:\\debug_log_absolute.txt", std::ios::app);
    if(ofs) ofs << out;
}

// stb_image_write 用于 PNG/JPEG 导出
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "third_party/stb_image_write.h"

#pragma comment(lib, "comctl32.lib")

// 全局静态变量：窗口类的指针
static MainWindow* g_window = nullptr;

// 静态函数：窗口过程，处理所有窗口消息
LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_AUDIO_PARSED) {
        std::ofstream ofs("debug_log.txt", std::ios::app);
        ofs << "WndProc received WM_AUDIO_PARSED" << std::endl;
    }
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
    // 初始化 Common Controls（启用现代视觉样式）
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    const wchar_t CLASS_NAME[] = L"MusicToSheetClass";

    // 1. 初始化窗口类结构
    WNDCLASSW wc = { 0 };
    wc.lpfnWndProc = MainWindow::WndProc;    // 窗口过程回调函数
    wc.hInstance = hInstance;                // 应用实例
    wc.lpszClassName = CLASS_NAME;           // 窗口类名
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1); // 背景色
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);     // 光标样式
    wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);   // 应用图标

    // 注册窗口类
    ATOM clsAtom = RegisterClassW(&wc);
    if (clsAtom == 0) {
        DWORD err = GetLastError();
        wchar_t errMsg[256];
        swprintf_s(errMsg, L"窗口类注册失败，错误代码：%d", err);
        MessageBoxW(NULL, errMsg, L"初始化错误", MB_ICONERROR | MB_OK);
        return;
    }

    // 2. 创建无边框窗口（自定义标题栏，支持调整大小和最大化）
    hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,            // 任务栏显示图标
        CLASS_NAME,                 // 窗口类名
        L"音频转乐谱工具",           // 窗口标题（任务栏显示）
        WS_POPUP | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN | WS_THICKFRAME, // 支持调整大小
        100, 100,                   // 窗口位置
        WINDOW_WIDTH, WINDOW_HEIGHT,// 窗口尺寸
        NULL, NULL,                 // 父窗口/菜单句柄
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

    // 窗口淡入动画（200ms）
    AnimateWindow(hwnd, 200, AW_BLEND | AW_ACTIVATE);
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
        LogDebug("Handling WM_AUDIO_PARSED in HandleMessage");
        parseProgress = 100;
        
        // 计算总页数并重置到第一页
        RECT sheetRect = { 0, 0, SHEET_WIDTH, SHEET_HEIGHT };
        LogDebug("Calculating total pages...");
        totalPages = SheetRenderer::CalculateTotalPages(sheetRect, chords, zoomScale);
        LogDebug("Total pages: " + std::to_string(totalPages));
        currentPage = 0;
        UpdatePageControls();
        
        // 刷新乐谱区域和状态栏
        InvalidateRect(GetDlgItem(hwnd, ID_SHEET_AREA), NULL, TRUE);
        InvalidateRect(GetDlgItem(hwnd, ID_STATUSBAR), NULL, FALSE);
        UpdateWindow(hwnd);
        LogDebug("WM_AUDIO_PARSED Handled.");
        return 0;
    }

    // 自定义消息：处理错误信息显示
    case WM_SHOW_ERROR: {
        ShowError(reinterpret_cast<const wchar_t*>(lParam));
        return 0;
    }

    // 自定义消息：更新进度显示
    case WM_PROGRESS: {
        parseProgress = static_cast<int>(wParam);
        // 刷新状态栏和乐谱区域
        InvalidateRect(GetDlgItem(hwnd, ID_STATUSBAR), NULL, FALSE);
        InvalidateRect(GetDlgItem(hwnd, ID_SHEET_AREA), NULL, FALSE);
        return 0;
    }

    // 创建窗口时的初始化
    case WM_CREATE: {
        // 创建现代字体
        hFont = CreateFontW(
            -14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            L"Segoe UI"
        );

        // 创建图标字体
        hIconFont = CreateFontW(
            -12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            L"Segoe MDL2 Assets"
        );

        int yOffset = TITLEBAR_HEIGHT + 10;  // 标题栏下方偏移

        // 标题栏按钮 - 最小化
        CreateWindowExW(0, L"BUTTON", L"─",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            WINDOW_WIDTH - 138, 0, 46, TITLEBAR_HEIGHT,
            hwnd, (HMENU)ID_BTN_MINIMIZE, hInst, NULL);

        // 标题栏按钮 - 最大化
        CreateWindowExW(0, L"BUTTON", L"□",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            WINDOW_WIDTH - 92, 0, 46, TITLEBAR_HEIGHT,
            hwnd, (HMENU)ID_BTN_MAXIMIZE, hInst, NULL);

        // 标题栏按钮 - 关闭
        CreateWindowExW(0, L"BUTTON", L"✕",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            WINDOW_WIDTH - 46, 0, 46, TITLEBAR_HEIGHT,
            hwnd, (HMENU)ID_BTN_CLOSE, hInst, NULL);

        // 1. 选择音频文件按钮
        CreateWindowExW(0, L"BUTTON", L"🎵 选择音频",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            CONTENT_PADDING, yOffset, 140, 36,
            hwnd, (HMENU)ID_BTN_SELECT_AUDIO, hInst, NULL);

        // 2. 保存乐谱图片按钮
        CreateWindowExW(0, L"BUTTON", L"💾 保存乐谱",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_DISABLED,
            CONTENT_PADDING + 155, yOffset, 140, 36,
            hwnd, (HMENU)ID_BTN_SAVE, hInst, NULL);

        // 2.5. 播放/停止按钮
        CreateWindowExW(0, L"BUTTON", L"▶ 播放",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_DISABLED,
            CONTENT_PADDING + 310, yOffset, 100, 36,
            hwnd, (HMENU)ID_BTN_PLAY, hInst, NULL);

        // 2.6. 检测预设下拉框
        HWND hPresetCombo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | CBS_HASSTRINGS,
            CONTENT_PADDING + 420, yOffset + 4, 140, 200,
            hwnd, (HMENU)ID_PRESET_COMBO, hInst, NULL);
        SendMessageW(hPresetCombo, CB_ADDSTRING, 0, (LPARAM)L"单音-稳定");
        SendMessageW(hPresetCombo, CB_ADDSTRING, 0, (LPARAM)L"复音-稳定");
        // 限制 selectedPreset 到有效范围 [0, 1]
        int validPreset = std::min(std::max(selectedPreset, 0), 1);
        SendMessageW(hPresetCombo, CB_SETCURSEL, validPreset, 0);
        SendMessageW(hPresetCombo, WM_SETFONT, (WPARAM)hFont, TRUE);

        // 3. 翻页控件（右侧）
        // 上一页按钮
        CreateWindowExW(0, L"BUTTON", L"◀",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_DISABLED,
            CONTENT_PADDING + 580, yOffset + 4, 32, 28,
            hwnd, (HMENU)ID_BTN_PREV_PAGE, hInst, NULL);
        
        // 页码标签
        CreateWindowExW(0, L"STATIC", L"1 / 1",
            WS_CHILD | WS_VISIBLE | SS_CENTER,
            CONTENT_PADDING + 616, yOffset + 8, 60, 20,
            hwnd, (HMENU)ID_PAGE_LABEL, hInst, NULL);
        
        // 下一页按钮
        CreateWindowExW(0, L"BUTTON", L"▶",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | WS_DISABLED,
            CONTENT_PADDING + 680, yOffset + 4, 32, 28,
            hwnd, (HMENU)ID_BTN_NEXT_PAGE, hInst, NULL);

        // 4. 缩放控件
        // 缩放标签
        CreateWindowExW(0, L"STATIC", L"🔍 100%",
            WS_CHILD | WS_VISIBLE | SS_CENTER,
            CONTENT_PADDING + 740, yOffset + 6, 70, 24,
            hwnd, (HMENU)ID_ZOOM_LABEL, hInst, NULL);

        // 缩放滑块 (50% - 200%)
        HWND hSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
            WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
            CONTENT_PADDING + 810, yOffset + 8, 150, 20,
            hwnd, (HMENU)ID_ZOOM_SLIDER, hInst, NULL);
        SendMessageW(hSlider, TBM_SETRANGE, TRUE, MAKELPARAM(50, 200));
        SendMessageW(hSlider, TBM_SETPOS, TRUE, 100);
        SendMessageW(hSlider, TBM_SETPAGESIZE, 0, 10);

        // 5. 乐谱区域
        CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
            CONTENT_PADDING, yOffset + 50, SHEET_WIDTH, SHEET_HEIGHT,
            hwnd, (HMENU)ID_SHEET_AREA, hInst, NULL);

        // 4. 状态栏区域
        CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
            CONTENT_PADDING, yOffset + 50 + SHEET_HEIGHT + 10, SHEET_WIDTH, 28,
            hwnd, (HMENU)ID_STATUSBAR, hInst, NULL);

        // 5. 启用拖拽文件支持
        DragAcceptFiles(hwnd, TRUE);

        // 6. 设置窗口圆角区域
        RECT rc;
        GetClientRect(hwnd, &rc);
        HRGN hRgn = CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, 12, 12);
        SetWindowRgn(hwnd, hRgn, TRUE);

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
            OnSelectAudio();
        }
        else if (ctrlId == ID_BTN_SAVE) {
            OnSaveSheet();
        }
        else if (ctrlId == ID_BTN_PLAY) {
            if (m_player.IsPlaying()) {
                m_player.Stop();
                SetWindowTextW(GetDlgItem(hwnd, ID_BTN_PLAY), L"▶ 播放");
            } else {
                m_player.Play(chords, detectedBPM);
                SetWindowTextW(GetDlgItem(hwnd, ID_BTN_PLAY), L"■ 停止");
            }
            InvalidateRect(GetDlgItem(hwnd, ID_BTN_PLAY), NULL, FALSE);
        }
        else if (ctrlId == ID_BTN_MINIMIZE) {
            ShowWindow(hwnd, SW_MINIMIZE);
        }
        else if (ctrlId == ID_BTN_MAXIMIZE) {
            // 切换最大化/还原状态
            WINDOWPLACEMENT wp = { sizeof(wp) };
            GetWindowPlacement(hwnd, &wp);
            if (wp.showCmd == SW_MAXIMIZE) {
                ShowWindow(hwnd, SW_RESTORE);
                SetWindowTextW(GetDlgItem(hwnd, ID_BTN_MAXIMIZE), L"□");
            } else {
                ShowWindow(hwnd, SW_MAXIMIZE);
                SetWindowTextW(GetDlgItem(hwnd, ID_BTN_MAXIMIZE), L"❐");
            }
        }
        else if (ctrlId == ID_BTN_CLOSE) {
            PostQuitMessage(0);
        }
        else if (ctrlId == ID_BTN_PREV_PAGE) {
            OnPageChange(-1);
        }
        else if (ctrlId == ID_BTN_NEXT_PAGE) {
            OnPageChange(1);
        }
        else if (ctrlId == ID_PRESET_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
            HWND hCombo = GetDlgItem(hwnd, ID_PRESET_COMBO);
            selectedPreset = (int)SendMessageW(hCombo, CB_GETCURSEL, 0, 0);
        }
        return 0;
    }

    // 非客户区点击测试（用于窗口拖拽和边框调整大小）
    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &pt);
        
        RECT rc;
        GetClientRect(hwnd, &rc);
        const int BORDER_WIDTH = 6;  // 边框调整区域宽度
        
        // 边框调整区域检测（优先于标题栏）
        bool onLeft = pt.x < BORDER_WIDTH;
        bool onRight = pt.x >= rc.right - BORDER_WIDTH;
        bool onTop = pt.y < BORDER_WIDTH;
        bool onBottom = pt.y >= rc.bottom - BORDER_WIDTH;
        
        if (onTop && onLeft)     return HTTOPLEFT;
        if (onTop && onRight)    return HTTOPRIGHT;
        if (onBottom && onLeft)  return HTBOTTOMLEFT;
        if (onBottom && onRight) return HTBOTTOMRIGHT;
        if (onLeft)   return HTLEFT;
        if (onRight)  return HTRIGHT;
        if (onTop)    return HTTOP;
        if (onBottom) return HTBOTTOM;
        
        // 标题栏区域（排除按钮区域）
        if (pt.y < TITLEBAR_HEIGHT && pt.x < rc.right - 138) {
            return HTCAPTION;  // 允许拖拽
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    // 自绘控件消息
    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT pDIS = reinterpret_cast<LPDRAWITEMSTRUCT>(lParam);
        
        // 绘制标题栏按钮
        if (pDIS->CtlID == ID_BTN_MINIMIZE || pDIS->CtlID == ID_BTN_MAXIMIZE || pDIS->CtlID == ID_BTN_CLOSE) {
            wchar_t btnText[8] = L"";
            GetWindowTextW(pDIS->hwndItem, btnText, 8);
            
            // 背景颜色
            COLORREF bgColor = RGB(255, 255, 255);  // 标题栏背景
            COLORREF textColor = RGB(80, 80, 80);
            
            bool isHover = (pDIS->hwndItem == hoveredButton);
            bool isPressed = (pDIS->itemState & ODS_SELECTED);
            bool isDisabled = (pDIS->itemState & ODS_DISABLED);
            
            if (pDIS->CtlID == ID_BTN_CLOSE) {
                if (isPressed) {
                    bgColor = RGB(196, 43, 28);
                    textColor = RGB(255, 255, 255);
                } else if (isHover) {
                    bgColor = RGB(232, 17, 35);
                    textColor = RGB(255, 255, 255);
                }
            } else {
                if (isDisabled) {
                    textColor = RGB(180, 180, 180);
                } else if (isPressed) {
                    bgColor = RGB(204, 204, 204);
                } else if (isHover) {
                    bgColor = RGB(229, 229, 229);
                }
            }
            
            HBRUSH hBrush = CreateSolidBrush(bgColor);
            FillRect(pDIS->hDC, &pDIS->rcItem, hBrush);
            DeleteObject(hBrush);
            
            SetBkMode(pDIS->hDC, TRANSPARENT);
            SetTextColor(pDIS->hDC, textColor);
            HFONT oldFont = (HFONT)SelectObject(pDIS->hDC, hFont);
            DrawTextW(pDIS->hDC, btnText, -1, &pDIS->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(pDIS->hDC, oldFont);
            return TRUE;
        }
        
        // 绘制翻页按钮（小型按钮）
        if (pDIS->CtlID == ID_BTN_PREV_PAGE || pDIS->CtlID == ID_BTN_NEXT_PAGE) {
            wchar_t btnText[8] = L"";
            GetWindowTextW(pDIS->hwndItem, btnText, 8);
            
            COLORREF bgColor = RGB(240, 240, 240);
            COLORREF textColor = RGB(80, 80, 80);
            COLORREF borderColor = RGB(210, 210, 210);
            
            bool isHover = (pDIS->hwndItem == hoveredButton);
            bool isPressed = (pDIS->itemState & ODS_SELECTED);
            bool isDisabled = (pDIS->itemState & ODS_DISABLED);
            
            if (isDisabled) {
                textColor = RGB(180, 180, 180);
                bgColor = RGB(245, 245, 245);
            } else if (isPressed) {
                bgColor = RGB(204, 204, 204);
            } else if (isHover) {
                bgColor = RGB(229, 229, 229);
            }
            
            int radius = 4;
            HRGN hRgn = CreateRoundRectRgn(pDIS->rcItem.left, pDIS->rcItem.top, 
                pDIS->rcItem.right + 1, pDIS->rcItem.bottom + 1, radius * 2, radius * 2);
            HBRUSH hBrush = CreateSolidBrush(bgColor);
            FillRgn(pDIS->hDC, hRgn, hBrush);
            DeleteObject(hBrush);
            DeleteObject(hRgn);
            
            HPEN hPen = CreatePen(PS_SOLID, 1, borderColor);
            HPEN oldPen = (HPEN)SelectObject(pDIS->hDC, hPen);
            HBRUSH oldBrush = (HBRUSH)SelectObject(pDIS->hDC, GetStockObject(NULL_BRUSH));
            RoundRect(pDIS->hDC, pDIS->rcItem.left, pDIS->rcItem.top, 
                pDIS->rcItem.right, pDIS->rcItem.bottom, radius * 2, radius * 2);
            SelectObject(pDIS->hDC, oldPen);
            SelectObject(pDIS->hDC, oldBrush);
            DeleteObject(hPen);
            
            SetBkMode(pDIS->hDC, TRANSPARENT);
            SetTextColor(pDIS->hDC, textColor);
            HFONT oldFont = (HFONT)SelectObject(pDIS->hDC, hFont);
            DrawTextW(pDIS->hDC, btnText, -1, &pDIS->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(pDIS->hDC, oldFont);
            return TRUE;
        }
        
        // 绘制圆角按钮
        if (pDIS->CtlID == ID_BTN_SELECT_AUDIO || pDIS->CtlID == ID_BTN_SAVE) {
            wchar_t btnText[64] = L"";
            GetWindowTextW(pDIS->hwndItem, btnText, 64);
            
            ButtonState state = ButtonState::Normal;
            if (pDIS->itemState & ODS_DISABLED) {
                state = ButtonState::Disabled;
            } else if (pDIS->itemState & ODS_SELECTED) {
                state = ButtonState::Pressed;
            } else if (pDIS->hwndItem == hoveredButton) {
                state = ButtonState::Hover;
            }
            
            DrawRoundedButton(pDIS->hDC, pDIS->rcItem, btnText, state, true);
            return TRUE;
        }

        if (pDIS->CtlID == ID_BTN_PLAY) {
             wchar_t btnText[64] = L"";
             GetWindowTextW(pDIS->hwndItem, btnText, 64);
             
             // 如果播放自然结束了，更新文字（简单的检查）
             if (!m_player.IsPlaying() && wcscmp(btnText, L"■ 停止") == 0) {
                 wcscpy_s(btnText, L"▶ 播放");
                 SetWindowTextW(pDIS->hwndItem, btnText);
             }

             ButtonState state = ButtonState::Normal;
             if (pDIS->itemState & ODS_DISABLED) state = ButtonState::Disabled;
             else if (pDIS->itemState & ODS_SELECTED) state = ButtonState::Pressed;
             else if (pDIS->hwndItem == hoveredButton) state = ButtonState::Hover;
             
             // 播放按钮使用不同颜色？暂时保持一致，圆角按钮
             DrawRoundedButton(pDIS->hDC, pDIS->rcItem, btnText, state, true);
             return TRUE;
        }
        
        // 绘制乐谱区域
        if (pDIS->CtlID == ID_SHEET_AREA) {
            DrawSheetArea(pDIS->hDC, pDIS->rcItem);
            return TRUE;
        }
        
        // 绘制状态栏
        if (pDIS->CtlID == ID_STATUSBAR) {
            DrawModernStatusBar(pDIS->hDC, pDIS->rcItem);
            return TRUE;
        }
        break;
    }

    // 鼠标移动 - 检测按钮悬停
    case WM_MOUSEMOVE: {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        HWND hChild = ChildWindowFromPoint(hwnd, pt);
        
        if (hChild != hoveredButton) {
            HWND oldHover = hoveredButton;
            hoveredButton = nullptr;
            
            // 检查是否悬停在按钮上
            if (hChild == GetDlgItem(hwnd, ID_BTN_SELECT_AUDIO) ||
                hChild == GetDlgItem(hwnd, ID_BTN_SAVE) ||
                hChild == GetDlgItem(hwnd, ID_BTN_PLAY) ||
                hChild == GetDlgItem(hwnd, ID_BTN_MINIMIZE) ||
                hChild == GetDlgItem(hwnd, ID_BTN_MAXIMIZE) ||
                hChild == GetDlgItem(hwnd, ID_BTN_CLOSE) ||
                hChild == GetDlgItem(hwnd, ID_BTN_PREV_PAGE) ||
                hChild == GetDlgItem(hwnd, ID_BTN_NEXT_PAGE)) {
                hoveredButton = hChild;
                // 功能按钮使用手型光标
                if (hChild == GetDlgItem(hwnd, ID_BTN_SELECT_AUDIO) ||
                    hChild == GetDlgItem(hwnd, ID_BTN_SAVE) ||
                    hChild == GetDlgItem(hwnd, ID_BTN_PLAY) ||
                    hChild == GetDlgItem(hwnd, ID_BTN_PREV_PAGE) ||
                    hChild == GetDlgItem(hwnd, ID_BTN_NEXT_PAGE)) {
                    SetCursor(LoadCursor(NULL, IDC_HAND));
                }
            }
            
            // 重绘之前和当前悬停的按钮
            if (oldHover) InvalidateRect(oldHover, NULL, FALSE);
            if (hoveredButton) InvalidateRect(hoveredButton, NULL, FALSE);
        }
        
        // 启用鼠标追踪（检测鼠标离开）
        TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }

    // 鼠标离开窗口
    case WM_MOUSELEAVE: {
        if (hoveredButton) {
            HWND oldHover = hoveredButton;
            hoveredButton = nullptr;
            InvalidateRect(oldHover, NULL, FALSE);
        }
        return 0;
    }

    // 擦除背景 - 绘制标题栏和窗口背景
    case WM_ERASEBKGND: {
        HDC hdc = (HDC)wParam;
        RECT clientRect;
        GetClientRect(hwnd, &clientRect);
        
        // 绘制窗口背景
        HBRUSH bgBrush = CreateSolidBrush(RGB(250, 250, 250));
        FillRect(hdc, &clientRect, bgBrush);
        DeleteObject(bgBrush);
        
        // 绘制标题栏背景
        RECT titleRect = { 0, 0, clientRect.right, TITLEBAR_HEIGHT };
        HBRUSH titleBrush = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(hdc, &titleRect, titleBrush);
        DeleteObject(titleBrush);
        
        // 绘制标题栏底部分隔线
        HPEN linePen = CreatePen(PS_SOLID, 1, RGB(230, 230, 230));
        HPEN oldPen = (HPEN)SelectObject(hdc, linePen);
        MoveToEx(hdc, 0, TITLEBAR_HEIGHT - 1, NULL);
        LineTo(hdc, clientRect.right, TITLEBAR_HEIGHT - 1);
        SelectObject(hdc, oldPen);
        DeleteObject(linePen);
        
        // 绘制标题
        SetBkMode(hdc, TRANSPARENT);
        HFONT titleFont = CreateFontW(
            -15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            GB2312_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            L"Microsoft YaHei UI"
        );
        HFONT oldFont = (HFONT)SelectObject(hdc, titleFont);
        
        // 应用图标
        SetTextColor(hdc, RGB(0, 120, 212));
        TextOutW(hdc, 12, (TITLEBAR_HEIGHT - 15) / 2, L"♪", 1);
        
        // 标题文字
        SetTextColor(hdc, RGB(50, 50, 50));
        TextOutW(hdc, 32, (TITLEBAR_HEIGHT - 15) / 2, L"音频转乐谱工具", 7);
        
        SelectObject(hdc, oldFont);
        DeleteObject(titleFont);
        
        return TRUE;  // 已处理背景擦除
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

    // 水平滑块消息（缩放）
    case WM_HSCROLL: {
        HWND slider = GetDlgItem(hwnd, ID_ZOOM_SLIDER);
        if ((HWND)lParam == slider) {
            int pos = (int)SendMessageW(slider, TBM_GETPOS, 0, 0);
            OnZoomChanged(pos);
        }
        return 0;
    }

    // 鼠标滚轮消息（翻页）
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        OnPageChange(delta > 0 ? -1 : 1);
        return 0;
    }

    // 窗口大小变化消息
    case WM_SIZE: {
        if (wParam == SIZE_MINIMIZED) return 0;
        
        int newWidth = LOWORD(lParam);
        int newHeight = HIWORD(lParam);
        
        // 更新标题栏按钮位置
        SetWindowPos(GetDlgItem(hwnd, ID_BTN_MINIMIZE), NULL, 
            newWidth - 138, 0, 46, TITLEBAR_HEIGHT, SWP_NOZORDER);
        SetWindowPos(GetDlgItem(hwnd, ID_BTN_MAXIMIZE), NULL, 
            newWidth - 92, 0, 46, TITLEBAR_HEIGHT, SWP_NOZORDER);
        SetWindowPos(GetDlgItem(hwnd, ID_BTN_CLOSE), NULL, 
            newWidth - 46, 0, 46, TITLEBAR_HEIGHT, SWP_NOZORDER);
        
        // 计算乐谱区域新尺寸
        int sheetWidth = newWidth - 2 * CONTENT_PADDING;
        int sheetHeight = newHeight - TITLEBAR_HEIGHT - 50 - 10 - 28 - CONTENT_PADDING;
        int yOffset = TITLEBAR_HEIGHT + 10;
        
        // 更新乐谱区域
        SetWindowPos(GetDlgItem(hwnd, ID_SHEET_AREA), NULL,
            CONTENT_PADDING, yOffset + 50, sheetWidth, sheetHeight, SWP_NOZORDER);
        
        // 更新状态栏
        SetWindowPos(GetDlgItem(hwnd, ID_STATUSBAR), NULL,
            CONTENT_PADDING, yOffset + 50 + sheetHeight + 10, sheetWidth, 28, SWP_NOZORDER);
        
        // 更新圆角区域（仅非最大化时）
        WINDOWPLACEMENT wp = { sizeof(wp) };
        GetWindowPlacement(hwnd, &wp);
        if (wp.showCmd != SW_MAXIMIZE) {
            HRGN hRgn = CreateRoundRectRgn(0, 0, newWidth + 1, newHeight + 1, 12, 12);
            SetWindowRgn(hwnd, hRgn, TRUE);
        } else {
            SetWindowRgn(hwnd, NULL, TRUE);  // 最大化时取消圆角
        }
        
        // 重新计算页数
        RECT sheetRect = { 0, 0, sheetWidth, sheetHeight };
        totalPages = SheetRenderer::CalculateTotalPages(sheetRect, chords, zoomScale);
        if (currentPage >= totalPages) currentPage = std::max(0, totalPages - 1);
        UpdatePageControls();
        
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;
    }

    // 窗口最小尺寸限制
    case WM_GETMINMAXINFO: {
        LPMINMAXINFO lpMMI = (LPMINMAXINFO)lParam;
        lpMMI->ptMinTrackSize.x = 800;   // 最小宽度
        lpMMI->ptMinTrackSize.y = 500;   // 最小高度
        return 0;
    }

    // 窗口销毁消息
    case WM_DESTROY: {
        // 释放字体资源
        if (hFont) {
            DeleteObject(hFont);
            hFont = nullptr;
        }
        if (hIconFont) {
            DeleteObject(hIconFont);
            hIconFont = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }

    // 默认处理其它消息
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// 绘制主窗口
void MainWindow::OnPaint() {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    
    RECT clientRect;
    GetClientRect(hwnd, &clientRect);
    
    // 绘制窗口背景
    HBRUSH bgBrush = CreateSolidBrush(RGB(250, 250, 250));
    FillRect(hdc, &clientRect, bgBrush);
    DeleteObject(bgBrush);
    
    // 绘制标题栏背景
    RECT titleRect = { 0, 0, clientRect.right, TITLEBAR_HEIGHT };
    HBRUSH titleBrush = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &titleRect, titleBrush);
    DeleteObject(titleBrush);
    
    // 绘制标题栏底部分隔线
    HPEN linePen = CreatePen(PS_SOLID, 1, RGB(230, 230, 230));
    HPEN oldPen = (HPEN)SelectObject(hdc, linePen);
    MoveToEx(hdc, 0, TITLEBAR_HEIGHT - 1, NULL);
    LineTo(hdc, clientRect.right, TITLEBAR_HEIGHT - 1);
    SelectObject(hdc, oldPen);
    DeleteObject(linePen);
    
    // 绘制标题
    SetBkMode(hdc, TRANSPARENT);
    
    // 创建标题字体
    HFONT titleFont = CreateFontW(
        -15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        GB2312_CHARSET,  // 使用中文字符集
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Microsoft YaHei UI"  // 微软雅黑
    );
    HFONT oldFont = (HFONT)SelectObject(hdc, titleFont);
    
    // 应用图标（蓝色音符）
    SetTextColor(hdc, RGB(0, 120, 212));
    TextOutW(hdc, 12, (TITLEBAR_HEIGHT - 15) / 2, L"♪", 1);
    
    // 标题文字
    SetTextColor(hdc, RGB(50, 50, 50));
    TextOutW(hdc, 32, (TITLEBAR_HEIGHT - 15) / 2, L"音频转乐谱工具", 7);
    
    SelectObject(hdc, oldFont);
    DeleteObject(titleFont);
    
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
    ofn.lpstrFilter = L"音频文件 (*.wav;*.mp3;*.flac;*.ogg)\0*.wav;*.mp3;*.flac;*.ogg\0WAV文件 (*.wav)\0*.wav\0MP3文件 (*.mp3)\0*.mp3\0FLAC文件 (*.flac)\0*.flac\0OGG文件 (*.ogg)\0*.ogg\0所有文件 (*.*)\0*.*\0";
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
        if (ext != L".wav" && ext != L".mp3" && ext != L".flac" && ext != L".ogg") {
            ShowError(L"只支持 WAV、MP3、FLAC、OGG 格式的音频文件");
            return;
        }
    }

    ProcessAudioFile(filePath);
}

// 处理音频文件（共用逻辑）
void MainWindow::ProcessAudioFile(const std::wstring& filePath) {
    LogDebug("ProcessAudioFile called");
    currentFilePath = filePath;
    m_player.Stop(); // 停止当前播放
    SetWindowTextW(GetDlgItem(hwnd, ID_BTN_PLAY), L"▶ 播放");
    isProcessing = true;
    parseProgress = 0;
    
    // 刷新界面
    InvalidateRect(GetDlgItem(hwnd, ID_SHEET_AREA), NULL, TRUE);
    InvalidateRect(GetDlgItem(hwnd, ID_STATUSBAR), NULL, FALSE);

    // 启动线程解析音频文件
    std::thread parseThread([this]() {
            LogDebug("Thread started for: " + std::string(currentFilePath.begin(), currentFilePath.end()));
            // 解析音频文件
            auto parsedChords = ParseAudio(currentFilePath);
            LogDebug("ParseAudio returned. Chords count: " + std::to_string(parsedChords.size()));

            // 处理数据：检测音符组
            chords = std::move(parsedChords);
            DetectNoteGroups();
            LogDebug("DetectNoteGroups finished.");
            hasNotes = !chords.empty();
            isProcessing = false;

            // 更新UI：启用保存按钮，并刷新窗口
            if (hasNotes) {
                EnableWindow(GetDlgItem(hwnd, ID_BTN_SAVE), TRUE);
                EnableWindow(GetDlgItem(hwnd, ID_BTN_PLAY), TRUE);
                // 重绘保存按钮
                InvalidateRect(GetDlgItem(hwnd, ID_BTN_SAVE), NULL, FALSE);
                InvalidateRect(GetDlgItem(hwnd, ID_BTN_PLAY), NULL, FALSE);
            }
            LogDebug("Posting WM_AUDIO_PARSED");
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
        PostMessageW(hwnd, WM_SHOW_ERROR, 0,
            (LPARAM)L"无法读取音频文件\n支持格式: WAV / MP3 / FLAC / OGG");
        return {};
    }

    // 2. 保存音频格式信息
    static const wchar_t* FORMAT_NAMES[] = { L"Unknown", L"WAV", L"MP3", L"FLAC", L"OGG" };
    audioFormat = FORMAT_NAMES[static_cast<int>(info.format)];
    audioDuration = info.duration;

    // 3. 检测 BPM 和节拍信息
    BeatInfo beatInfo = NoteDetector::DetectBeats(pcmData, info.sampleRate);
    NoteDetector::DetectTimeSignature(beatInfo, pcmData, info.sampleRate);
    NoteDetector::DetectDownbeats(beatInfo, pcmData, info.sampleRate);

    detectedBPM = static_cast<int>(beatInfo.bpm);
    if (detectedBPM < 40) detectedBPM = NoteDetector::DetectBPM(pcmData, info.sampleRate); // Fallback

    // 4. 检测和弦 - 使用用户选择的预设
    // Note: Only two presets remain after simplification (Stable, PolyphonicStable)
    DetectionPreset preset = DetectionPreset::Stable;
    switch (selectedPreset) {
        case 0: preset = DetectionPreset::Stable; break;          // 单音-稳定
        case 1: preset = DetectionPreset::PolyphonicStable; break;  // 复音-稳定
        default: preset = DetectionPreset::Stable; break;
    }
    auto detectedChords = NoteDetector::DetectChords(pcmData, info.sampleRate, detectedBPM, [this](int progress) {
        PostMessageW(hwnd, WM_PROGRESS, progress, 0);
    }, preset, &beatInfo);

    // 5. 归一化音高范围（整体移动八度使音符更靠近中心）
    detectedChords = SheetRenderer::NormalizePitchRange(detectedChords);

    detectedTimeSigNumerator = beatInfo.beatsPerMeasure;
    detectedTimeSigDenominator = beatInfo.beatUnit;
    
    // 使用 BeatInfo 进行精确量化和小节划分
    SheetRenderer::QuantizeDurations(detectedChords, &beatInfo);

    // 5. 检测调号
    KeySignature key = NoteDetector::DetectKey(detectedChords);
    detectedKeyName = key.name;
    detectedKeyFifths = key.fifths;

    return detectedChords;
}

// 检测音符组的函数：将连续的短音符分组用于符杠连接
void MainWindow::DetectNoteGroups() {
    noteGroups.clear();
    if (chords.empty()) {
        OutputDebugStringW(L"DetectNoteGroups: 和弦列表为空");
        return;
    }

    // 分组规则：
    // 1. 连续的短音符（duration <= 0.5，即八分音符或更短）
    // 2. 在同一小节内
    // 3. 最多 4 个音符一组（一拍）
    
    NoteGroup currentGroup;
    int lastMeasure = -1;
    
    for (size_t i = 0; i < chords.size(); ++i) {
        const Chords& chord = chords[i];
        
        // 跳过空和弦（休止符）
        if (chord.notes.empty()) {
            // 保存当前组
            if (currentGroup.chordIndices.size() >= 2) {
                noteGroups.push_back(currentGroup);
            }
            currentGroup = NoteGroup{};
            lastMeasure = -1;
            continue;
        }
        
        // 判断是否应该开始新组
        bool shouldStartNewGroup = false;
        
        // 条件1：时值太长（四分音符或更长不需要符杠）
        if (chord.duration > 0.5f) {
            shouldStartNewGroup = true;
        }
        // 条件2：小节变化
        else if (lastMeasure >= 0 && chord.measure != lastMeasure) {
            shouldStartNewGroup = true;
        }
        // 条件3：当前组已满（4个音符）
        else if (currentGroup.chordIndices.size() >= 4) {
            shouldStartNewGroup = true;
        }
        // 条件4：当前组为空
        else if (currentGroup.chordIndices.empty()) {
            shouldStartNewGroup = false;  // 开始第一个
        }
        
        // 保存之前的组并开始新组
        if (shouldStartNewGroup && !currentGroup.chordIndices.empty()) {
            if (currentGroup.chordIndices.size() >= 2) {
                // 计算该组的平均音高和音域
                long totalPitch = 0;
                int count = 0;
                int minP = 127, maxP = 0;
                for (size_t idx : currentGroup.chordIndices) {
                    for (const auto& note : chords[idx].notes) {
                        totalPitch += note.pitch;
                        count++;
                        if (note.pitch < minP) minP = note.pitch;
                        if (note.pitch > maxP) maxP = note.pitch;
                    }
                }
                if (count > 0) {
                    float avg = (float)totalPitch / count;
                    // 如果跨度过大（> 1.5 八度），则保持 Auto (0)
                    if (maxP - minP > 18) currentGroup.preferredStaff = 0; 
                    else currentGroup.preferredStaff = (avg >= 58) ? 1 : 2; // 58(Bb3)及以上倾向于高音谱表
                }
                noteGroups.push_back(currentGroup);
            }
            currentGroup = NoteGroup{};
        }
        
        // 只有短音符才加入组
        if (chord.duration <= 0.5f && !chord.notes.empty()) {
            currentGroup.chordIndices.push_back(i);
            currentGroup.duration = chord.duration;
            currentGroup.measure = chord.measure;
            // stemUp direction is just a hint, will be recalculated
        }
        
        lastMeasure = chord.measure;
    }
    
    // 保存最后一组
    if (currentGroup.chordIndices.size() >= 2) {
        long totalPitch = 0;
        int count = 0;
        int minP = 127, maxP = 0;
        for (size_t idx : currentGroup.chordIndices) {
            for (const auto& note : chords[idx].notes) {
                totalPitch += note.pitch;
                count++;
                if (note.pitch < minP) minP = note.pitch;
                if (note.pitch > maxP) maxP = note.pitch;
            }
        }
        if (count > 0) {
            float avg = (float)totalPitch / count;
            if (maxP - minP > 18) currentGroup.preferredStaff = 0; 
            else currentGroup.preferredStaff = (avg >= 58) ? 1 : 2;
        }
        noteGroups.push_back(currentGroup);
    }

    wchar_t debugMsg[256];
    swprintf_s(debugMsg, L"DetectNoteGroups: 检测到 %zu 个符杠组", noteGroups.size());
    OutputDebugStringW(debugMsg);
}

// 将乐谱保存为图片
bool MainWindow::SaveSheetToImage(const std::wstring& filePath, ImageFormat format) {
    HWND sheetCtrl = GetDlgItem(this->hwnd, ID_SHEET_AREA);
    RECT sheetRect;
    GetClientRect(sheetCtrl, &sheetRect);
    
    int width = sheetRect.right - sheetRect.left;
    int height = sheetRect.bottom - sheetRect.top;
    if (width <= 0 || height <= 0) return false;

    // 创建 32-bit BGRA DIB（方便转换为 RGBA）
    BITMAPINFO bmpInfo = { 0 };
    bmpInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmpInfo.bmiHeader.biWidth = width;
    bmpInfo.bmiHeader.biHeight = -height;
    bmpInfo.bmiHeader.biPlanes = 1;
    bmpInfo.bmiHeader.biBitCount = 32;
    bmpInfo.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HDC screenDC = GetDC(sheetCtrl);
    HDC memDC = CreateCompatibleDC(screenDC);
    HBITMAP hBmp = CreateDIBSection(screenDC, &bmpInfo, DIB_RGB_COLORS, &pBits, NULL, 0);
    
    if (!hBmp || !pBits) {
        if (memDC) DeleteDC(memDC);
        if (hBmp) DeleteObject(hBmp);
        ReleaseDC(sheetCtrl, screenDC);
        return false;
    }
    
    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, hBmp);
    
    // 填充白色背景
    RECT drawRect = { 0, 0, width, height };
    HBRUSH whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(memDC, &drawRect, whiteBrush);
    DeleteObject(whiteBrush);
    
    // 绘制乐谱
    SheetRenderer::Draw(memDC, drawRect, this->chords, this->noteGroups, 0, 1.0f, this->detectedKeyFifths, this->detectedTimeSigNumerator, this->detectedTimeSigDenominator);
    GdiFlush();
    
    bool success = false;
    std::string utf8Path = AudioParser::WideToUTF8(filePath);
    
    if (format == ImageFormat::PNG || format == ImageFormat::JPG) {
        // BGRA → RGB 转换
        std::vector<unsigned char> rgb(width * height * 3);
        unsigned char* src = (unsigned char*)pBits;
        for (int i = 0; i < width * height; ++i) {
            rgb[i * 3 + 0] = src[i * 4 + 2]; // R
            rgb[i * 3 + 1] = src[i * 4 + 1]; // G
            rgb[i * 3 + 2] = src[i * 4 + 0]; // B
        }
        
        if (format == ImageFormat::PNG) {
            success = stbi_write_png(utf8Path.c_str(), width, height, 3, rgb.data(), width * 3) != 0;
        } else {
            success = stbi_write_jpg(utf8Path.c_str(), width, height, 3, rgb.data(), 95) != 0;
        }
    } else {
        // BMP 保存（使用原 24-bit 逻辑）
        DWORD rowBytes = ((width * 24 + 31) / 32) * 4;
        DWORD bufferSize = rowBytes * height;
        
        // 转换为 24-bit BGR
        std::vector<unsigned char> bgr24(bufferSize);
        unsigned char* src = (unsigned char*)pBits;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                int srcIdx = (y * width + x) * 4;
                int dstIdx = y * rowBytes + x * 3;
                bgr24[dstIdx + 0] = src[srcIdx + 0]; // B
                bgr24[dstIdx + 1] = src[srcIdx + 1]; // G
                bgr24[dstIdx + 2] = src[srcIdx + 2]; // R
            }
        }
        
        std::ofstream bmpFile(filePath.c_str(), std::ios::binary);
        if (bmpFile.is_open()) {
            BITMAPFILEHEADER fileHeader = { 0 };
            fileHeader.bfType = 0x4D42;
            fileHeader.bfSize = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + bufferSize;
            fileHeader.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
            
            BITMAPINFOHEADER infoHeader = { 0 };
            infoHeader.biSize = sizeof(BITMAPINFOHEADER);
            infoHeader.biWidth = width;
            infoHeader.biHeight = -height;
            infoHeader.biPlanes = 1;
            infoHeader.biBitCount = 24;
            infoHeader.biCompression = BI_RGB;
            
            bmpFile.write((const char*)&fileHeader, sizeof(fileHeader));
            bmpFile.write((const char*)&infoHeader, sizeof(infoHeader));
            bmpFile.write((const char*)bgr24.data(), bufferSize);
            success = bmpFile.good();
        }
    }
    
    SelectObject(memDC, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(memDC);
    ReleaseDC(sheetCtrl, screenDC);
    return success;
}

// 旧接口保持兼容
bool MainWindow::SaveDCToBMP(HDC hdc, const RECT& rect, const std::wstring& filePath) {
    (void)hdc; (void)rect;
    return SaveSheetToImage(filePath, ImageFormat::BMP);
}

void MainWindow::OnSaveSheet() {
    if (!hasNotes || isProcessing) {
        ShowInfo(L"无可用的乐谱，或正在处理中");
        return;
    }

    // 1. 打开保存对话框（支持 PNG/JPEG/BMP）
    OPENFILENAMEW saveDialog = { sizeof(OPENFILENAMEW) };
    wchar_t savePath[MAX_PATH] = L"";
    saveDialog.hwndOwner = this->hwnd;
    saveDialog.lpstrFile = savePath;
    saveDialog.nMaxFile = MAX_PATH;
    saveDialog.lpstrFilter = L"PNG 图片 (*.png)\0*.png\0JPEG 图片 (*.jpg)\0*.jpg\0位图文件 (*.bmp)\0*.bmp\0";
    saveDialog.nFilterIndex = 1; // 默认 PNG
    saveDialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    saveDialog.lpstrDefExt = L"png";

    if (!GetSaveFileNameW(&saveDialog)) {
        return;
    }

    // 2. 根据选择的过滤器确定格式
    ImageFormat format;
    switch (saveDialog.nFilterIndex) {
    case 1: format = ImageFormat::PNG; break;
    case 2: format = ImageFormat::JPG; break;
    case 3: format = ImageFormat::BMP; break;
    default: format = ImageFormat::PNG; break;
    }

    // 3. 保存图片
    bool saveSuccess = SaveSheetToImage(saveDialog.lpstrFile, format);

    if (saveSuccess) {
        std::wstring successTip = L"乐谱已保存到：" + std::wstring(saveDialog.lpstrFile);
        ShowInfo(successTip.c_str());
    } else {
        ShowError(L"保存失败，请检查文件路径是否可写");
    }
}

// 更新翻页控件状态
void MainWindow::UpdatePageControls() {
    // 更新页码标签
    wchar_t label[32];
    swprintf_s(label, L"%d / %d", currentPage + 1, totalPages);
    SetWindowTextW(GetDlgItem(hwnd, ID_PAGE_LABEL), label);
    
    // 更新按钮启用状态
    EnableWindow(GetDlgItem(hwnd, ID_BTN_PREV_PAGE), currentPage > 0);
    EnableWindow(GetDlgItem(hwnd, ID_BTN_NEXT_PAGE), currentPage < totalPages - 1);
    
    // 重绘翻页按钮
    InvalidateRect(GetDlgItem(hwnd, ID_BTN_PREV_PAGE), NULL, FALSE);
    InvalidateRect(GetDlgItem(hwnd, ID_BTN_NEXT_PAGE), NULL, FALSE);
}

// 处理翻页
void MainWindow::OnPageChange(int delta) {
    if (!hasNotes || isProcessing) return;
    
    int newPage = currentPage + delta;
    if (newPage < 0 || newPage >= totalPages) return;
    
    currentPage = newPage;
    UpdatePageControls();
    InvalidateRect(GetDlgItem(hwnd, ID_SHEET_AREA), NULL, TRUE);
}

// 处理缩放滑块变化
void MainWindow::OnZoomChanged(int pos) {
    zoomScale = pos / 100.0f;
    UpdateZoomLabel();
    
    // 重新计算页数
    RECT sheetRect = { 0, 0, SHEET_WIDTH, SHEET_HEIGHT };
    totalPages = SheetRenderer::CalculateTotalPages(sheetRect, chords, zoomScale);
    
    // 确保当前页有效
    if (currentPage >= totalPages) {
        currentPage = totalPages - 1;
    }
    UpdatePageControls();
    
    // 刷新乐谱区域
    InvalidateRect(GetDlgItem(hwnd, ID_SHEET_AREA), NULL, TRUE);
}

// 更新缩放标签
void MainWindow::UpdateZoomLabel() {
    wchar_t label[32];
    swprintf_s(label, L"🔍 %d%%", (int)(zoomScale * 100));
    SetWindowTextW(GetDlgItem(hwnd, ID_ZOOM_LABEL), label);
}

// 显示错误信息的函数
void MainWindow::ShowError(const wchar_t* message) {
    MessageBoxW(hwnd, message, L"错误", MB_ICONERROR | MB_OK);
}

// 显示一般信息的函数
void MainWindow::ShowInfo(const wchar_t* message) {
    MessageBoxW(hwnd, message, L"提示", MB_ICONINFORMATION | MB_OK);
}

// 绘制圆角按钮
void MainWindow::DrawRoundedButton(HDC hdc, const RECT& rc, const wchar_t* text,
                                    ButtonState state, bool hasIcon) {
    // 颜色配置（极简风格）
    COLORREF bgColor, textColor, borderColor;
    switch (state) {
    case ButtonState::Hover:
        bgColor = RGB(229, 229, 229);    // #E5E5E5
        textColor = RGB(32, 32, 32);
        borderColor = RGB(200, 200, 200);
        break;
    case ButtonState::Pressed:
        bgColor = RGB(204, 204, 204);    // #CCCCCC
        textColor = RGB(32, 32, 32);
        borderColor = RGB(180, 180, 180);
        break;
    case ButtonState::Disabled:
        bgColor = RGB(245, 245, 245);    // #F5F5F5
        textColor = RGB(160, 160, 160);
        borderColor = RGB(220, 220, 220);
        break;
    default: // Normal
        bgColor = RGB(240, 240, 240);    // #F0F0F0
        textColor = RGB(48, 48, 48);
        borderColor = RGB(210, 210, 210);
        break;
    }

    // 创建圆角区域
    int radius = 6;
    HRGN hRgn = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, radius * 2, radius * 2);
    
    // 填充背景
    HBRUSH hBrush = CreateSolidBrush(bgColor);
    FillRgn(hdc, hRgn, hBrush);
    DeleteObject(hBrush);
    
    // 绘制边框
    HPEN hPen = CreatePen(PS_SOLID, 1, borderColor);
    HPEN oldPen = (HPEN)SelectObject(hdc, hPen);
    HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(hPen);
    DeleteObject(hRgn);

    // 绘制文本
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, textColor);
    HFONT oldFont = (HFONT)SelectObject(hdc, hFont);
    
    RECT textRect = rc;
    DrawTextW(hdc, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    
    SelectObject(hdc, oldFont);
}

// 绘制乐谱区域
void MainWindow::DrawSheetArea(HDC hdc, const RECT& rc) {
    // 填充白色背景
    HBRUSH whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(hdc, &rc, whiteBrush);
    DeleteObject(whiteBrush);
    
    // 绘制柔和边框（圆角效果通过绘制来模拟）
    HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(220, 220, 220));
    HPEN oldPen = (HPEN)SelectObject(hdc, borderPen);
    HBRUSH oldBrush = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    RoundRect(hdc, rc.left, rc.top, rc.right - 1, rc.bottom - 1, 8, 8);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(borderPen);
    
    // 绘制轻微内阴影（顶部和左侧）
    HPEN shadowPen = CreatePen(PS_SOLID, 1, RGB(240, 240, 240));
    oldPen = (HPEN)SelectObject(hdc, shadowPen);
    MoveToEx(hdc, rc.left + 4, rc.top + 1, NULL);
    LineTo(hdc, rc.right - 4, rc.top + 1);
    MoveToEx(hdc, rc.left + 1, rc.top + 4, NULL);
    LineTo(hdc, rc.left + 1, rc.bottom - 4);
    SelectObject(hdc, oldPen);
    DeleteObject(shadowPen);

    // 内容区域（缩进以避免绘制到边框上）
    RECT contentRect = { rc.left + 4, rc.top + 4, rc.right - 4, rc.bottom - 4 };

    if (hasNotes && !isProcessing) {
        // 绘制乐谱（按页绘制，带缩放，带调号）
        SheetRenderer::Draw(hdc, contentRect, chords, noteGroups, currentPage, zoomScale, detectedKeyFifths, detectedTimeSigNumerator, detectedTimeSigDenominator);
    }
    else if (!hasNotes && !isProcessing) {
        // 显示提示文字
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(160, 160, 160));
        HFONT oldFont = (HFONT)SelectObject(hdc, hFont);
        DrawTextW(hdc, L"请选择或拖拽音频文件（WAV / MP3 / FLAC / OGG）", -1, &contentRect,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldFont);
    }
    else if (isProcessing) {
        // 显示处理中提示
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(100, 100, 100));
        HFONT oldFont = (HFONT)SelectObject(hdc, hFont);
        
        wchar_t progressText[64];
        swprintf_s(progressText, L"正在解析音频... %d%%", parseProgress);
        DrawTextW(hdc, progressText, -1, &contentRect,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, oldFont);
    }
}

// 绘制现代状态栏
void MainWindow::DrawModernStatusBar(HDC hdc, const RECT& rc) {
    // 背景
    HBRUSH bgBrush = CreateSolidBrush(RGB(248, 248, 248));
    FillRect(hdc, &rc, bgBrush);
    DeleteObject(bgBrush);
    
    // 顶部分隔线
    HPEN linePen = CreatePen(PS_SOLID, 1, RGB(230, 230, 230));
    HPEN oldPen = (HPEN)SelectObject(hdc, linePen);
    MoveToEx(hdc, rc.left, rc.top, NULL);
    LineTo(hdc, rc.right, rc.top);
    SelectObject(hdc, oldPen);
    DeleteObject(linePen);

    SetBkMode(hdc, TRANSPARENT);
    HFONT oldFont = (HFONT)SelectObject(hdc, hFont);
    
    int x = rc.left + 10;
    int centerY = (rc.top + rc.bottom) / 2;
    
    // 状态图标和文字
    if (isProcessing) {
        SetTextColor(hdc, RGB(0, 120, 212));  // 蓝色
        TextOutW(hdc, x, centerY - 8, L"⏳ 解析中...", 7);
        x += 90;
    } else if (hasNotes) {
        SetTextColor(hdc, RGB(16, 124, 16));  // 绿色
        TextOutW(hdc, x, centerY - 8, L"✓ 就绪", 4);
        x += 60;
    } else {
        SetTextColor(hdc, RGB(100, 100, 100));
        TextOutW(hdc, x, centerY - 8, L"○ 等待", 4);
        x += 60;
    }
    
    // 分隔符
    SetTextColor(hdc, RGB(200, 200, 200));
    TextOutW(hdc, x, centerY - 8, L"|", 1);
    x += 15;
    
    // 格式信息
    SetTextColor(hdc, RGB(100, 100, 100));
    if (!audioFormat.empty()) {
        TextOutW(hdc, x, centerY - 8, audioFormat.c_str(), (int)audioFormat.length());
        x += 60;
    } else {
        TextOutW(hdc, x, centerY - 8, L"WAV / MP3 / FLAC / OGG", 21);
        x += 80;
    }
    
    // 分隔符
    SetTextColor(hdc, RGB(200, 200, 200));
    TextOutW(hdc, x, centerY - 8, L"|", 1);
    x += 15;

    // 和弦/音符组统计 + BPM + 调号
    SetTextColor(hdc, RGB(100, 100, 100));
    if (hasNotes) {
        wchar_t stats[128];
        if (detectedBPM > 0 && !detectedKeyName.empty()) {
            swprintf_s(stats, L"和弦: %zu | BPM: %d | %d/%d | %s", 
                chords.size(), detectedBPM, detectedTimeSigNumerator, detectedTimeSigDenominator, detectedKeyName.c_str());
        } else {
            swprintf_s(stats, L"和弦: %zu  音符组: %zu", chords.size(), noteGroups.size());
        }
        TextOutW(hdc, x, centerY - 8, stats, (int)wcslen(stats));
        x += 280;
    }
    
    // 进度条（如果正在处理）
    if (isProcessing && parseProgress > 0) {
        // 分隔符
        SetTextColor(hdc, RGB(200, 200, 200));
        TextOutW(hdc, x, centerY - 8, L"|", 1);
        x += 15;
        
        // 进度条背景
        const int progressBarWidth = 100;
        RECT progressBg = { x, centerY - 4, x + progressBarWidth, centerY + 4 };
        HBRUSH pbgBrush = CreateSolidBrush(RGB(230, 230, 230));
        FillRect(hdc, &progressBg, pbgBrush);
        DeleteObject(pbgBrush);
        
        // 进度条前景（按比例计算宽度）
        int fgWidth = parseProgress * progressBarWidth / 100;
        RECT progressFg = { x, centerY - 4, x + fgWidth, centerY + 4 };
        HBRUSH pfgBrush = CreateSolidBrush(RGB(0, 120, 212));
        FillRect(hdc, &progressFg, pfgBrush);
        DeleteObject(pfgBrush);
    }
    
    SelectObject(hdc, oldFont);
}
