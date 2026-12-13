#include "shell/keyboard_layouts.h"

#include "log.h"

#include <shlwapi.h>
#include <winrt/base.h>

#include <algorithm>

namespace atrium {

namespace {

// {33C53A50-F456-4884-B049-85FD643ECFED}: the TSF input processor profiles service. The
// SDK declares CLSID_TF_InputProcessorProfiles but ships no msctf.lib to link it from.
constexpr CLSID kInputProcessorProfiles{0x33c53a50, 0xf456, 0x4884, {0xb0, 0x49, 0x85, 0xfd, 0x64, 0x3e, 0xcf, 0xed}};

constexpr wchar_t kProfileKey[] = L"Control Panel\\International\\User Profile";

DWORD LayoutId(HKL hkl) { return DWORD(reinterpret_cast<uintptr_t>(hkl) & 0xffffffff); }

// The language an HKL names: its high word when it carries one ("04090409"), else its low word.
LANGID LayoutLanguage(DWORD layout) { return HIWORD(layout) ? LANGID(HIWORD(layout)) : LANGID(LOWORD(layout)); }

bool IsHex(wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); }

winrt::com_ptr<ITfInputProcessorProfiles> Profiles()
{
    winrt::com_ptr<ITfInputProcessorProfiles> profiles;
    if (FAILED(CoCreateInstance(kInputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(profiles.put()))))
        return nullptr;
    return profiles;
}

// Every language the user has a profile for: the ones Windows lists, in its order, then any
// other key still under User Profile (a language dropped from the list keeps its layouts).
std::vector<std::wstring> UserLanguages()
{
    std::vector<std::wstring> languages;
    HKEY raw = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kProfileKey, 0, KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS, &raw) != ERROR_SUCCESS)
        return languages;
    winrt::handle key;
    key.attach(raw);
    const HKEY handle = reinterpret_cast<HKEY>(key.get());

    wchar_t buffer[4096]{};
    DWORD type = 0, bytes = sizeof(buffer);
    if (RegQueryValueExW(handle, L"Languages", nullptr, &type, reinterpret_cast<BYTE*>(buffer), &bytes) == ERROR_SUCCESS && type == REG_MULTI_SZ)
        for (const wchar_t* entry = buffer; *entry; entry += wcslen(entry) + 1)
            languages.emplace_back(entry);

    for (DWORD index = 0;; ++index) {
        wchar_t name[128]{};
        DWORD length = DWORD(std::size(name));
        if (RegEnumKeyExW(handle, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        const std::wstring language(name, length);
        if (std::find(languages.begin(), languages.end(), language) == languages.end())
            languages.push_back(language);
    }
    return languages;
}

// A profile as the registry spells it: a language id, an optional colon, then either a
// keyboard layout's id ("0409:00000409") or a text service ("0804:{CLSID}{GUID}"). The colon
// is absent in InputMethodOverride, which is the same profile written by the switcher.
bool ParseProfile(const std::wstring& value, LANGID& langid, DWORD& klid, CLSID& clsid, GUID& profile, bool& tsf)
{
    if (value.size() < 5 || !IsHex(value[0]) || !IsHex(value[1]) || !IsHex(value[2]) || !IsHex(value[3]))
        return false;
    langid = LANGID(wcstoul(value.substr(0, 4).c_str(), nullptr, 16));
    const std::wstring rest = value.substr(value[4] == L':' ? 5 : 4);
    if (rest.empty())
        return false;
    tsf = rest.front() == L'{';
    if (!tsf) {
        if (!std::all_of(rest.begin(), rest.end(), IsHex))
            return false;
        klid = DWORD(wcstoul(rest.c_str(), nullptr, 16));
        return langid != 0 && klid != 0;
    }
    if (rest.size() < 76)
        return false;
    return SUCCEEDED(CLSIDFromString(std::wstring(rest.substr(0, 38)).c_str(), &clsid)) &&
           SUCCEEDED(CLSIDFromString(std::wstring(rest.substr(38, 38)).c_str(), &profile));
}

// The text service's own name: what the shell registered for its profile, else what TSF says.
std::wstring TextServiceName(const CLSID& clsid, LANGID langid, const GUID& profile)
{
    wchar_t service[64]{}, id[64]{}, language[16]{};
    StringFromGUID2(clsid, service, int(std::size(service)));
    StringFromGUID2(profile, id, int(std::size(id)));
    swprintf_s(language, L"0x%08X", unsigned(langid));
    const std::wstring path = std::wstring(L"SOFTWARE\\Microsoft\\CTF\\TIP\\") + service + L"\\LanguageProfile\\" + language + L"\\" + id;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        wchar_t text[512]{};
        DWORD bytes = sizeof(text);
        if (RegGetValueW(root, path.c_str(), L"Description", RRF_RT_REG_SZ, nullptr, text, &bytes) != ERROR_SUCCESS || !text[0])
            continue;
        if (text[0] != L'@')
            return text;
        wchar_t resolved[512]{};
        if (SUCCEEDED(SHLoadIndirectString(text, resolved, int(std::size(resolved)), nullptr)) && resolved[0])
            return resolved;
    }
    const winrt::com_ptr<ITfInputProcessorProfiles> profiles = Profiles();
    if (!profiles)
        return {};
    BSTR description = nullptr;
    std::wstring name;
    if (SUCCEEDED(profiles->GetLanguageProfileDescription(clsid, langid, profile, &description)) && description) {
        name = description;
        SysFreeString(description);
    }
    return name;
}

// The input method in use: the user's override, as the switcher records it.
bool Override(std::wstring& value)
{
    wchar_t buffer[512]{};
    DWORD bytes = sizeof(buffer);
    if (RegGetValueW(HKEY_CURRENT_USER, kProfileKey, L"InputMethodOverride", RRF_RT_REG_SZ, nullptr, buffer, &bytes) != ERROR_SUCCESS)
        return false;
    value = buffer;
    return !value.empty();
}

// The window a switch applies to: the one in front, by its focus window as the shell posts
// to it. Our own surfaces are never it.
HWND TargetWindow(HWND given)
{
    HWND foreground = given && IsWindow(given) ? given : GetForegroundWindow();
    if (foreground && GetWindowThreadProcessId(foreground, nullptr) == GetCurrentProcessId())
        foreground = nullptr;
    if (!foreground)
        return nullptr;
    const DWORD thread = GetWindowThreadProcessId(foreground, nullptr);
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    if (GetGUIThreadInfo(thread, &info) && info.hwndFocus)
        return info.hwndFocus;
    return foreground;
}

// The language's input method as the switcher records it: "0804{CLSID}{GUID}". A text
// service is chosen by this value; activating its profile in our process changes nothing,
// as the profile is per thread.
void RecordChoice(const InputMethod& method)
{
    wchar_t value[128]{};
    swprintf_s(value, L"%04X{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", unsigned(method.langid),
               method.clsid.Data1, method.clsid.Data2, method.clsid.Data3, method.clsid.Data4[0], method.clsid.Data4[1], method.clsid.Data4[2],
               method.clsid.Data4[3], method.clsid.Data4[4], method.clsid.Data4[5], method.clsid.Data4[6], method.clsid.Data4[7], method.profile.Data1,
               method.profile.Data2, method.profile.Data3, method.profile.Data4[0], method.profile.Data4[1], method.profile.Data4[2], method.profile.Data4[3],
               method.profile.Data4[4], method.profile.Data4[5], method.profile.Data4[6], method.profile.Data4[7]);
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kProfileKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, L"InputMethodOverride", 0, REG_SZ, reinterpret_cast<const BYTE*>(value), DWORD((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    Log(L"layout: recorded %s", value);
}

// What tells two entries of the list apart: the same text service, or the same layout of
// the same language, is one entry however many language keys name it.
std::wstring Identity(const InputMethod& method)
{
    wchar_t text[160]{};
    if (method.tsf)
        swprintf_s(text, L"T%04X{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", unsigned(method.langid),
                   method.clsid.Data1, method.clsid.Data2, method.clsid.Data3, method.clsid.Data4[0], method.clsid.Data4[1], method.clsid.Data4[2],
                   method.clsid.Data4[3], method.clsid.Data4[4], method.clsid.Data4[5], method.clsid.Data4[6], method.clsid.Data4[7], method.profile.Data1,
                   method.profile.Data2, method.profile.Data3, method.profile.Data4[0], method.profile.Data4[1], method.profile.Data4[2],
                   method.profile.Data4[3], method.profile.Data4[4], method.profile.Data4[5], method.profile.Data4[6], method.profile.Data4[7]);
    else
        swprintf_s(text, L"K%04X%08X", unsigned(method.langid), unsigned(method.klid));
    return text;
}

} // namespace

// What a keyboard layout calls itself, as Windows' own switcher writes it: the language,
// with the keyboard's name in brackets when it is more than the language ("英语(美国) (美式键盘)").
std::wstring LayoutName(DWORD klid, LANGID langid)
{
    wchar_t id[16]{};
    swprintf_s(id, L"%08X", unsigned(klid));
    const std::wstring key = std::wstring(L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts\\") + id;
    std::wstring keyboard;
    wchar_t spec[512]{};
    DWORD bytes = sizeof(spec);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Display Name", RRF_RT_REG_SZ, nullptr, spec, &bytes) == ERROR_SUCCESS && spec[0]) {
        wchar_t resolved[512]{};
        if (SUCCEEDED(SHLoadIndirectString(spec, resolved, int(std::size(resolved)), nullptr)))
            keyboard = resolved;
    }
    if (keyboard.empty()) {
        wchar_t text[256]{};
        bytes = sizeof(text);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Text", RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS && text[0])
            keyboard = text;
    }
    wchar_t language[96]{};
    if (GetLocaleInfoW(MAKELCID(langid, SORT_DEFAULT), LOCALE_SLOCALIZEDDISPLAYNAME, language, int(std::size(language))) <= 0 || !language[0])
        return keyboard.empty() ? std::wstring(id) : keyboard;
    if (keyboard.empty() || keyboard == language)
        return language;
    return std::wstring(language) + L" (" + keyboard + L")";
}

std::vector<InputMethod> InstalledInputMethods()
{
    std::vector<InputMethod> methods;
    for (const std::wstring& language : UserLanguages()) {
        HKEY raw = nullptr;
        const std::wstring path = std::wstring(kProfileKey) + L"\\" + language;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_QUERY_VALUE, &raw) != ERROR_SUCCESS)
            continue;
        winrt::handle key;
        key.attach(raw);
        const HKEY handle = reinterpret_cast<HKEY>(key.get());
        for (DWORD index = 0;; ++index) {
            wchar_t name[256]{};
            DWORD length = DWORD(std::size(name));
            // A value too long for the data buffer still names itself (ERROR_MORE_DATA): only the name matters.
            if (RegEnumValueW(handle, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            LANGID langid = 0;
            DWORD klid = 0;
            CLSID clsid{};
            GUID profile{};
            bool tsf = false;
            if (!ParseProfile(std::wstring(name, length), langid, klid, clsid, profile, tsf))
                continue;
            std::wstring display = tsf ? TextServiceName(clsid, langid, profile) : LayoutName(klid, langid);
            if (display.empty())
                continue;
            InputMethod method{std::move(display), tsf ? 0 : klid, clsid, profile, langid, tsf};
            const std::wstring identity = Identity(method);
            if (std::any_of(methods.begin(), methods.end(), [&](const InputMethod& seen) { return Identity(seen) == identity; }))
                continue;
            methods.push_back(std::move(method));
        }
    }
    return methods;
}

const InputMethod* MatchingInputMethod(const std::vector<InputMethod>& methods, DWORD layout, const TF_INPUTPROCESSORPROFILE* active)
{
    if (active && active->dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR) {
        for (const InputMethod& method : methods)
            if (method.tsf && IsEqualCLSID(method.clsid, active->clsid) && IsEqualGUID(method.profile, active->guidProfile))
                return &method;
    }
    if (!layout)
        return nullptr;
    // A handle carries its language in the high word ("04090409"), the registry only the id.
    for (const InputMethod& method : methods)
        if (!method.tsf && method.klid == layout)
            return &method;
    for (const InputMethod& method : methods)
        if (!method.tsf && LOWORD(method.klid) == LOWORD(layout))
            return &method;
    return nullptr;
}

const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods, HWND target)
{
    // What the window in front types with: its thread's layout is the truth for a keyboard
    // layout, and says which language the override's text service belongs to.
    DWORD layout = 0;
    if (const HWND window = TargetWindow(target)) {
        const DWORD thread = GetWindowThreadProcessId(window, nullptr);
        if (thread)
            layout = LayoutId(GetKeyboardLayout(thread));
    }
    std::wstring value;
    if (Override(value)) {
        LANGID langid = 0;
        DWORD klid = 0;
        CLSID clsid{};
        GUID profile{};
        bool tsf = false;
        if (ParseProfile(value, langid, klid, clsid, profile, tsf) && (!layout || LayoutLanguage(layout) == langid)) {
            if (tsf) {
                TF_INPUTPROCESSORPROFILE active{};
                active.dwProfileType = TF_PROFILETYPE_INPUTPROCESSOR;
                active.langid = langid;
                active.clsid = clsid;
                active.guidProfile = profile;
                if (const InputMethod* method = MatchingInputMethod(methods, layout, &active))
                    return method;
            } else if (const InputMethod* method = MatchingInputMethod(methods, klid, nullptr)) {
                return method;
            }
        }
    }
    return MatchingInputMethod(methods, layout, nullptr);
}

void ActivateInputMethod(const InputMethod& method, HWND target)
{
    const HWND window = TargetWindow(target);
    if (!window) {
        Log(L"layout: no window in front to switch");
        return;
    }
    if (method.tsf)
        RecordChoice(method);
    // Ask for the language's layout: Windows takes the language's chosen input method with it.
    // A real handle, not the id the registry names: Windows ignores a layout it never loaded.
    wchar_t id[16]{};
    swprintf_s(id, L"%08X", unsigned(method.tsf ? method.langid : method.klid));
    const HKL loaded = LoadKeyboardLayoutW(id, 0);
    const DWORD wanted = loaded ? LayoutId(loaded) : (method.tsf ? (DWORD(method.langid) << 16) | method.langid : method.klid);
    const LPARAM hkl = LPARAM(reinterpret_cast<HKL>(uintptr_t(wanted)));
    // A window already on this language takes the request as a no-op and keeps its old text
    // service: step away to another language first, so the one asked for is entered afresh.
    const DWORD thread = GetWindowThreadProcessId(window, nullptr);
    if (method.tsf && thread && LayoutLanguage(LayoutId(GetKeyboardLayout(thread))) == method.langid) {
        const HKL away = LoadKeyboardLayoutW(L"00000409", 0);
        if (away && LayoutLanguage(LayoutId(away)) != method.langid)
            PostMessageW(window, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(away));
    }
    PostMessageW(window, WM_INPUTLANGCHANGEREQUEST, 0, hkl);
    // Hosts that keep the keyboard in their top-level window (Electron, WebView2, WinUI3) answer there.
    if (const HWND top = GetAncestor(window, GA_ROOT); top && top != window)
        PostMessageW(top, WM_INPUTLANGCHANGEREQUEST, 0, hkl);
    Log(L"layout: asked %s for %s (%08X)", method.name.c_str(), id, unsigned(wanted));
}

} // namespace atrium
