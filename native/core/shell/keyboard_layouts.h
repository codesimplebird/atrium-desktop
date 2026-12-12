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

// The one the foreground window types with, or nullptr when it is not in `methods`.
const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods);

// Switches the foreground window to `method`, as the input switcher does.
void ActivateInputMethod(const InputMethod& method);

} // namespace atrium
