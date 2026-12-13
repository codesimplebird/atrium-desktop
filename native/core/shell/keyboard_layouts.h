// What the user can type with, as Windows' own keyboard layout panel lists it: one entry per
// input language — its keyboard layout, or its text services (搜狗, 青简) as one language.
//
// What can be switched from here, and what cannot: Windows applies a keyboard layout to
// another process's thread when it is asked to (WM_INPUTLANGCHANGEREQUEST), so a language
// change works; it does not let one process choose the text service inside another's
// language, and InputMethodOverride is the switcher's own record, not a lever — writing it
// changes no thread, it only makes Windows' own switch (Win+Space) disagree with itself.
// So this changes the language and leaves the text service of a language to Windows.
#pragma once

#include <windows.h>

#include <msctf.h>

#include <string>
#include <vector>

namespace atrium {

struct InputMethod {
    std::wstring name;
    DWORD klid = 0; // the layout this entry stands for ("00000804" for a language's text services)
    LANGID langid = 0;
    bool tsf = false; // named by its text services, whose layout is the language's own
};

// What a keyboard layout calls itself, as Windows' own panel writes it ("英语(美国) (美式键盘)"):
// `klid` is the layout's id (the whole "00000409", not just its language) and `langid` its language.
std::wstring LayoutName(DWORD klid, LANGID langid);

// The entry a thread's `layout` (an HKL's id) types with, or nullptr.
const InputMethod* MatchingInputMethod(const std::vector<InputMethod>& methods, DWORD layout);

// Every language the user can type in, in Windows' order, with no duplicates.
std::vector<InputMethod> InstalledInputMethods();

// The one `target` (the window in front; nullptr: the one now) types with, or nullptr.
const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods, HWND target = nullptr);

// Switches `target` (the window that was in front when the list opened; nullptr: the one now)
// to `method`'s language, as Windows' own keyboard layout panel does.
void ActivateInputMethod(const InputMethod& method, HWND target = nullptr);

} // namespace atrium
