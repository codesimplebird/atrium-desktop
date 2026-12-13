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

void ActivateInputMethod(const InputMethod& method)
{
    const HWND foreground = GetForegroundWindow();
    if (!foreground)
        return;
    if (!method.tsf) {
        PostMessageW(foreground, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(method.hkl));
        return;
    }
    winrt::com_ptr<ITfInputProcessorProfiles> profiles = Profiles();
    if (!profiles)
        return;
    // A text service has no keyboard layout to ask for: its profile is the switch. Made as
    // the switcher makes it, so the window in front, on another thread, takes it up.
    const HRESULT hr = profiles->ActivateLanguageProfile(method.clsid, method.langid, method.profile);
    if (FAILED(hr))
        Log(L"layouts: activating a text service failed (0x%08X)", unsigned(hr));
}

} // namespace atrium
