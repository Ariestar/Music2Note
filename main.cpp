#include "MainWindow.h"
#include "SheetRenderer.h"
#include <windows.h>

// 程序主入口
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow) {
#pragma warning(disable: 4996)

    SheetRenderer::InitGdiPlus();    // 初始化图形库

    MainWindow mainWindow(hInstance);// 创建主窗口
    int result = mainWindow.Run();   // 运行窗口程序

    SheetRenderer::ShutdownGdiPlus(); // 清理资源

    return result;
}