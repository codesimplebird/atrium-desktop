// What the user can type with, as Windows' own input switcher lists it: the keyboard
// layouts under the user's language profile, and the text services (Sogou, Qingjian,
// Microsoft Pinyin) that are not keyboard layouts at all and never appear in
// GetKeyboardLayoutList.
#pragma once

#include <windows.h>

#include <msctf.h>

#include <string>
#include <vector>

namespace atrium {

struct InputMethod {
    std::wstring name;
    DWORD klid = 0;   // a keyboard layout, as the registry spells it ("00000409"); 0 for a text service
    CLSID clsid{};    // a text service, with its profile
    GUID profile{};
    LANGID langid = 0;
    bool tsf = false;
};

// What a keyboard layout calls itself, as Windows' own switcher writes it ("英语(美国) (美式键盘)"):
// `klid` is the layout's id (the whole "00000409", not just its language) and `langid` its language.
std::wstring LayoutName(DWORD klid, LANGID langid);

// The input method a thread's `layout` (an HKL's id) or `active` profile picks out of
// `methods`: a keyboard layout by its own id, a text service by its exact profile.
const InputMethod* MatchingInputMethod(const std::vector<InputMethod>& methods, DWORD layout, const TF_INPUTPROCESSORPROFILE* active);

// Every input method the user has a profile for, language by language, with no duplicates.
std::vector<InputMethod> InstalledInputMethods();

// The one `target` (the window in front; nullptr: the one now) types with, or nullptr when
// it is not in `methods`.
const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods, HWND target = nullptr);

// Switches `target` (the window that was in front when the list opened; nullptr: the one
// now) to `method`, as the input switcher does.
void ActivateInputMethod(const InputMethod& method, HWND target = nullptr);

} // namespace atrium
