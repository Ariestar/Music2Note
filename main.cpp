#include "MainWindow.h"
#include "SheetRenderer.h"
#include <windows.h>

// 应用程序入口点
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow) {
#pragma warning(disable: 4996)

    // 初始化 GDI+（用于抗锯齿绘制）
    SheetRenderer::InitGdiPlus();

    // 创建主窗口并运行
    MainWindow mainWindow(hInstance);
    int result = mainWindow.Run();

    // 清理 GDI+
    SheetRenderer::ShutdownGdiPlus();

    return result;
}