#include "window_chrome.h"

#include <QtWidgets/QWidget>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#endif

void applyDarkRedWindowChrome(QWidget *widget) {
#ifdef Q_OS_WIN
  if (widget == nullptr) {
    return;
  }

  constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
  constexpr DWORD kDwmwaWindowCornerPreference = 33;
  constexpr DWORD kDwmwaCaptionColor = 35;
  constexpr DWORD kDwmwaTextColor = 36;
  constexpr DWORD kDwmWindowCornerDoNotRound = 1;

  const HWND windowHandle = reinterpret_cast<HWND>(widget->winId());
  const BOOL useDarkMode = TRUE;
  const COLORREF captionColor = RGB(16, 16, 16);
  const COLORREF textColor = RGB(242, 242, 242);

  DwmSetWindowAttribute(windowHandle, static_cast<DWMWINDOWATTRIBUTE>(kDwmwaUseImmersiveDarkMode),
                        &useDarkMode, sizeof(useDarkMode));
  DwmSetWindowAttribute(windowHandle,
                        static_cast<DWMWINDOWATTRIBUTE>(kDwmwaWindowCornerPreference),
                        &kDwmWindowCornerDoNotRound,
                        sizeof(kDwmWindowCornerDoNotRound));
  DwmSetWindowAttribute(windowHandle, static_cast<DWMWINDOWATTRIBUTE>(kDwmwaCaptionColor),
                        &captionColor, sizeof(captionColor));
  DwmSetWindowAttribute(windowHandle, static_cast<DWMWINDOWATTRIBUTE>(kDwmwaTextColor),
                        &textColor, sizeof(textColor));
#else
  (void)widget;
#endif
}
