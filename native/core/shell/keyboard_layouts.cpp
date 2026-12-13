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

DWORD LayoutId(HKL hkl) { return DWORD(reinterpret_cast<uintptr_t>(hkl) & 0xffffffff); }

winrt::com_ptr<ITfInputProcessorProfiles> Profiles()
{
    winrt::com_ptr<ITfInputProcessorProfiles> profiles;
    if (FAILED(CoCreateInstance(kInputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(profiles.put()))))
        return nullptr;
    return profiles;
}

// The user's languages, in their own order (User Profile\Languages).
std::vector<std::wstring> UserLanguages()
{
    std::vector<std::wstring> languages;
    HKEY raw = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", 0, KEY_QUERY_VALUE, &raw) != ERROR_SUCCESS)
        return languages;
    winrt::handle key;
    key.attach(raw);
    wchar_t buffer[1024]{};
    DWORD type = 0, bytes = sizeof(buffer);
    if (RegQueryValueExW(reinterpret_cast<HKEY>(key.get()), L"Languages", nullptr, &type, reinterpret_cast<BYTE*>(buffer), &bytes) != ERROR_SUCCESS ||
        type != REG_MULTI_SZ)
        return languages;
    for (const wchar_t* entry = buffer; *entry; entry += wcslen(entry) + 1)
        languages.emplace_back(entry);
    return languages;
}

// A value name under a language's key: "0409:00000409" is a keyboard layout,
// "0804:{CLSID}{GUID}" a text service.
bool ParseProfile(const std::wstring& value, LANGID& langid, HKL& hkl, CLSID& clsid, GUID& profile, bool& tsf)
{
    const size_t colon = value.find(L':');
    if (colon != 4)
        return false;
    langid = LANGID(wcstoul(value.substr(0, colon).c_str(), nullptr, 16));
    const std::wstring rest = value.substr(colon + 1);
    tsf = rest.size() > 2 && rest.front() == L'{';
    if (!tsf) {
        hkl = reinterpret_cast<HKL>(static_cast<uintptr_t>(wcstoul(rest.c_str(), nullptr, 16)));
        return langid != 0 && hkl != nullptr;
    }
    if (rest.size() < 76)
        return false;
    return SUCCEEDED(CLSIDFromString(std::wstring(rest.substr(0, 38)).c_str(), &clsid)) &&
           SUCCEEDED(CLSIDFromString(std::wstring(rest.substr(38, 38)).c_str(), &profile));
}

// The text service's own name, from TSF.
std::wstring TextServiceName(const CLSID& clsid, LANGID langid, const GUID& profile)
{
    winrt::com_ptr<ITfInputProcessorProfiles> profiles = Profiles();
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
    wchar_t buffer[256]{};
    DWORD bytes = sizeof(buffer);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", L"InputMethodOverride", RRF_RT_REG_SZ, nullptr, buffer, &bytes) !=
        ERROR_SUCCESS)
        return false;
    value = buffer;
    return !value.empty();
}

} // namespace

// What a keyboard layout calls itself, as Windows' own switcher writes it: the language,
// with the keyboard's name in brackets when it is more than the language ("英语(美国) (美式键盘)").
std::wstring LayoutName(HKL hkl)
{
    // An HKL carries the layout's id in its high word; "04090409" and "00000409" are one layout.
    DWORD klid = LayoutId(hkl);
    if (HIWORD(klid) != 0)
        klid = HIWORD(klid);
    wchar_t id[16]{};
    swprintf_s(id, L"%08X", unsigned(klid));
    const std::wstring key = std::wstring(L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts\\") + id;
    std::wstring keyboard;
    wchar_t spec[256]{};
    DWORD bytes = sizeof(spec);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Display Name", RRF_RT_REG_SZ, nullptr, spec, &bytes) == ERROR_SUCCESS && spec[0]) {
        wchar_t resolved[256]{};
        if (SUCCEEDED(SHLoadIndirectString(spec, resolved, int(std::size(resolved)), nullptr)))
            keyboard = resolved;
    }
    if (keyboard.empty()) {
        wchar_t text[128]{};
        bytes = sizeof(text);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Text", RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS && text[0])
            keyboard = text;
    }
    wchar_t language[96]{};
    if (GetLocaleInfoW(MAKELCID(LOWORD(klid), SORT_DEFAULT), LOCALE_SLOCALIZEDDISPLAYNAME, language, int(std::size(language))) <= 0 || !language[0])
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
        const std::wstring path = L"Control Panel\\International\\User Profile\\" + language;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, KEY_QUERY_VALUE, &raw) != ERROR_SUCCESS)
            continue;
        winrt::handle key;
        key.attach(raw);
        for (DWORD index = 0;; ++index) {
            wchar_t name[128]{};
            DWORD length = DWORD(std::size(name));
            BYTE data[256]{};
            DWORD dataSize = sizeof(data);
            // A value too long for `data` still names itself (ERROR_MORE_DATA): only the name matters.
            if (RegEnumValueW(reinterpret_cast<HKEY>(key.get()), index, name, &length, nullptr, nullptr, data, &dataSize) == ERROR_NO_MORE_ITEMS)
                break;
            LANGID langid = 0;
            HKL hkl = nullptr;
            CLSID clsid{};
            GUID profile{};
            bool tsf = false;
            if (!ParseProfile(name, langid, hkl, clsid, profile, tsf))
                continue;
            std::wstring display = tsf ? TextServiceName(clsid, langid, profile) : LayoutName(hkl);
            if (display.empty())
                continue;
            methods.push_back(InputMethod{std::move(display), tsf ? nullptr : hkl, clsid, profile, langid, tsf});
        }
    }
    return methods;
}

const InputMethod* MatchingInputMethod(const std::vector<InputMethod>& methods, DWORD layout, const TF_INPUTPROCESSORPROFILE* active)
{
    for (const InputMethod& method : methods) {
        if (method.tsf) {
            if (active && active->dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR && IsEqualCLSID(method.clsid, active->clsid) &&
                IsEqualGUID(method.profile, active->guidProfile))
                return &method;
            continue;
        }
        // The low word is the layout's own id; the high word only repeats its language.
        if (method.hkl && LOWORD(LayoutId(method.hkl)) == LOWORD(layout))
            return &method;
    }
    return nullptr;
}

const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods)
{
    std::wstring value;
    if (!Override(value))
        return nullptr;
    LANGID langid = 0;
    HKL hkl = nullptr;
    CLSID clsid{};
    GUID profile{};
    bool tsf = false;
    if (!ParseProfile(value, langid, hkl, clsid, profile, tsf))
        return nullptr;
    const DWORD layout = (DWORD(langid) << 16) | (tsf ? 0 : (LayoutId(hkl) & 0xffff));
    if (!tsf)
        return MatchingInputMethod(methods, layout, nullptr);
    TF_INPUTPROCESSORPROFILE active{};
    active.dwProfileType = TF_PROFILETYPE_INPUTPROCESSOR;
    active.langid = langid;
    active.clsid = clsid;
    active.guidProfile = profile;
    return MatchingInputMethod(methods, layout, &active);
}

namespace {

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

// The language's input method as the switcher records it: "0804:{CLSID}{GUID}". A text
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
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, L"InputMethodOverride", 0, REG_SZ, reinterpret_cast<const BYTE*>(value), DWORD((wcslen(value) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

} // namespace

void ActivateInputMethod(const InputMethod& method, HWND target)
{
    const HWND window = TargetWindow(target);
    if (!window)
        return;
    // Ask for the language's layout: Windows takes the language's chosen input method with it.
    const DWORD language = (DWORD(method.langid) << 16) | DWORD(method.langid);
    if (!method.tsf) {
        // A real handle, not the id the registry names: Windows ignores a layout it never loaded.
        wchar_t id[16]{};
        swprintf_s(id, L"%08X", unsigned(LayoutId(method.hkl) & 0xffff));
        const HKL loaded = LoadKeyboardLayoutW(id, 0);
        PostMessageW(window, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(loaded ? loaded : method.hkl));
        return;
    }
    RecordChoice(method);
    PostMessageW(window, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(language));
}

void ActivateInputMethod(const InputMethod& method) { ActivateInputMethod(method, nullptr); }

} // namespace atrium
