// What the user can type with, as Windows' own input switcher lists it: the keyboard
// layouts loaded for the session, and the text services (Sogou, Microsoft Pinyin) that
// are not keyboard layouts at all and never appear in GetKeyboardLayoutList.
#pragma once

#include <windows.h>

#include <msctf.h>

#include <string>
#include <vector>

namespace atrium {

struct InputMethod {
    std::wstring name;
    HKL hkl = nullptr; // a keyboard layout
    CLSID clsid{};     // a text service, with its profile
    GUID profile{};
    LANGID langid = 0;
    bool tsf = false;
};

// TSF profiles wherever a language has them, its plain layout elsewhere, in Windows'
// order: 简体中文 lists 青简 and 搜狗, not "简体中文(中国大陆)".
std::vector<InputMethod> InstalledInputMethods();

// The one `window` types with, or nullptr when it is not in `methods`.
const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods, HWND window);

// What a loaded keyboard layout calls itself: its own text from the registry, else its language.
std::wstring LayoutName(HKL hkl);

// The entry a window types with, given the keyboard layout of its thread and the text service profile active
// on it (nullptr when none): a text service by its profile, a keyboard layout by its whole handle.
const InputMethod* MatchingInputMethod(const std::vector<InputMethod>& methods, DWORD layout, const TF_INPUTPROCESSORPROFILE* activeProfile);

// Switches `target` to `method`, as the input switcher does. The window, not the caller's foreground
// at the time: the menu that picked the entry was in front then.
void ActivateInputMethod(const InputMethod& method, HWND target);

} // namespace atrium
