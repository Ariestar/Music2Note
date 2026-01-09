#pragma once
#include <windows.h>

// GDI 对象 RAII 包装类，自动管理资源释放

// 画笔 RAII 包装
class ScopedPen {
public:
    ScopedPen(int style, int width, COLORREF color)
        : pen(CreatePen(style, width, color)) {}
    
    ~ScopedPen() {
        if (pen) DeleteObject(pen);
    }
    
    // 禁止拷贝
    ScopedPen(const ScopedPen&) = delete;
    ScopedPen& operator=(const ScopedPen&) = delete;
    
    // 允许移动
    ScopedPen(ScopedPen&& other) noexcept : pen(other.pen) {
        other.pen = nullptr;
    }
    
    operator HPEN() const { return pen; }
    HPEN get() const { return pen; }
    
private:
    HPEN pen;
};

// 画刷 RAII 包装
class ScopedBrush {
public:
    explicit ScopedBrush(COLORREF color)
        : brush(CreateSolidBrush(color)) {}
    
    ~ScopedBrush() {
        if (brush) DeleteObject(brush);
    }
    
    // 禁止拷贝
    ScopedBrush(const ScopedBrush&) = delete;
    ScopedBrush& operator=(const ScopedBrush&) = delete;
    
    // 允许移动
    ScopedBrush(ScopedBrush&& other) noexcept : brush(other.brush) {
        other.brush = nullptr;
    }
    
    operator HBRUSH() const { return brush; }
    HBRUSH get() const { return brush; }
    
private:
    HBRUSH brush;
};

// 字体 RAII 包装
class ScopedFont {
public:
    ScopedFont(int height, int width, int escapement, int orientation,
               int weight, DWORD italic, DWORD underline, DWORD strikeOut,
               DWORD charSet, DWORD outPrecision, DWORD clipPrecision,
               DWORD quality, DWORD pitchAndFamily, LPCWSTR faceName)
        : font(CreateFontW(height, width, escapement, orientation, weight,
                           italic, underline, strikeOut, charSet, outPrecision,
                           clipPrecision, quality, pitchAndFamily, faceName)) {}
    
    ~ScopedFont() {
        if (font) DeleteObject(font);
    }
    
    // 禁止拷贝
    ScopedFont(const ScopedFont&) = delete;
    ScopedFont& operator=(const ScopedFont&) = delete;
    
    operator HFONT() const { return font; }
    HFONT get() const { return font; }
    
private:
    HFONT font;
};

// DC 选择对象保护器（自动恢复旧对象）
class ScopedSelectObject {
public:
    ScopedSelectObject(HDC hdc, HGDIOBJ obj)
        : hdc(hdc), oldObj(SelectObject(hdc, obj)) {}
    
    ~ScopedSelectObject() {
        if (oldObj) SelectObject(hdc, oldObj);
    }
    
    // 禁止拷贝
    ScopedSelectObject(const ScopedSelectObject&) = delete;
    ScopedSelectObject& operator=(const ScopedSelectObject&) = delete;
    
private:
    HDC hdc;
    HGDIOBJ oldObj;
};
