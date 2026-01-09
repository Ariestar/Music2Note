#include "MainWindow.h"
#include <windows.h>

// Ӧ�ó�����ڵ�
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR pCmdLine, int nCmdShow) {
#pragma warning(disable: 4996)

    // ���������ڲ�����
    MainWindow mainWindow(hInstance);
    return mainWindow.Run();
}