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

bool IsHex(wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); }

winrt::com_ptr<ITfInputProcessorProfiles> Profiles()
{
    winrt::com_ptr<ITfInputProcessorProfiles> profiles;
    if (FAILED(CoCreateInstance(kInputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(profiles.put()))))
        return nullptr;
    return profiles;
}

// What the language calls itself ("中文(中华人民共和国)", "英语(美国)").
std::wstring LanguageName(LANGID langid)
{
    wchar_t name[128]{};
    if (GetLocaleInfoW(MAKELCID(langid, SORT_DEFAULT), LOCALE_SLOCALIZEDDISPLAYNAME, name, int(std::size(name))) > 0 && name[0])
        return name;
    wchar_t id[16]{};
    swprintf_s(id, L"%04X", unsigned(langid));
    return id;
}

// What the layout adds to its language ("美式键盘"), empty when it has no name of its own.
std::wstring KeyboardName(DWORD klid)
{
    wchar_t id[16]{};
    swprintf_s(id, L"%08X", unsigned(klid));
    const std::wstring key = std::wstring(L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts\\") + id;
    wchar_t spec[512]{};
    DWORD bytes = sizeof(spec);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Display Name", RRF_RT_REG_SZ, nullptr, spec, &bytes) == ERROR_SUCCESS && spec[0]) {
        wchar_t resolved[512]{};
        if (SUCCEEDED(SHLoadIndirectString(spec, resolved, int(std::size(resolved)), nullptr)) && resolved[0])
            return resolved;
    }
    wchar_t text[256]{};
    bytes = sizeof(text);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Text", RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS && text[0])
        return text;
    return {};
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
// keyboard layout's id ("0409:00000409") or a text service ("0804:{CLSID}{GUID}").
bool ParseProfile(const std::wstring& value, LANGID& langid, DWORD& klid, bool& tsf)
{
    if (value.size() < 5 || !IsHex(value[0]) || !IsHex(value[1]) || !IsHex(value[2]) || !IsHex(value[3]))
        return false;
    langid = LANGID(wcstoul(value.substr(0, 4).c_str(), nullptr, 16));
    if (langid == 0)
        return false;
    const std::wstring rest = value.substr(value[4] == L':' ? 5 : 4);
    if (rest.empty())
        return false;
    // A text service is named by a pair of GUIDs, not by a layout id.
    if (rest.front() == L'{') {
        tsf = true;
        return true;
    }
    if (!std::all_of(rest.begin(), rest.end(), IsHex))
        return false;
    klid = DWORD(wcstoul(rest.c_str(), nullptr, 16));
    tsf = false;
    return klid != 0;
}

// A text service's own name, from what it registered for its profile.
std::wstring TextServiceName(const std::wstring& service)
{
    const std::wstring rest = service.substr(service.find(L':') == std::wstring::npos ? 4 : 5);
    if (rest.size() < 76)
        return {};
    CLSID clsid{};
    GUID profile{};
    if (FAILED(CLSIDFromString(std::wstring(rest.substr(0, 38)).c_str(), &clsid)) ||
        FAILED(CLSIDFromString(std::wstring(rest.substr(38, 38)).c_str(), &profile)))
        return {};
    const LANGID langid = LANGID(wcstoul(service.substr(0, 4).c_str(), nullptr, 16));
    wchar_t serviceText[64]{}, profileText[64]{}, language[16]{};
    StringFromGUID2(clsid, serviceText, int(std::size(serviceText)));
    StringFromGUID2(profile, profileText, int(std::size(profileText)));
    swprintf_s(language, L"0x%08X", unsigned(langid));
    const std::wstring path = std::wstring(L"SOFTWARE\\Microsoft\\CTF\\TIP\\") + serviceText + L"\\LanguageProfile\\" + language + L"\\" + profileText;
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
    return {};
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

} // namespace

// What a keyboard layout calls itself, as Windows' own panel writes it: the language, with the
// keyboard's name in brackets when it is more than the language ("英语(美国) (美式键盘)").
std::wstring LayoutName(DWORD klid, LANGID langid)
{
    const std::wstring language = LanguageName(langid);
    const std::wstring keyboard = KeyboardName(klid);
    if (keyboard.empty() || keyboard == language)
        return language;
    return language + L" (" + keyboard + L")";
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

        std::vector<DWORD> layouts;
        std::vector<std::wstring> services;
        LANGID langid = 0;
        for (DWORD index = 0;; ++index) {
            wchar_t name[256]{};
            DWORD length = DWORD(std::size(name));
            // A value too long for the data buffer still names itself (ERROR_MORE_DATA): only the name matters.
            if (RegEnumValueW(handle, index, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            const std::wstring profile(name, length);
            LANGID profileLangid = 0;
            DWORD klid = 0;
            bool tsf = false;
            if (!ParseProfile(profile, profileLangid, klid, tsf))
                continue;
            if (!langid)
                langid = profileLangid;
            if (tsf) {
                if (std::wstring service = TextServiceName(profile); !service.empty())
                    services.push_back(std::move(service));
            } else {
                layouts.push_back(klid);
            }
        }
        if (!langid)
            continue;

        // One entry per layout the language has...
        for (const DWORD klid : layouts) {
            InputMethod method{LayoutName(klid, langid), klid, langid, false};
            const bool seen = std::any_of(methods.begin(), methods.end(), [&](const InputMethod& other) {
                return other.langid == langid && LOWORD(other.klid) == LOWORD(klid);
            });
            if (!seen)
                methods.push_back(std::move(method));
        }
        // ...and one for the language itself when its keyboards are text services: they share
        // the language's layout, so the layout is what a switch can ask Windows for.
        if (!services.empty()) {
            std::wstring detail;
            for (const std::wstring& service : services)
                detail += (detail.empty() ? L"" : L" / ") + service;
            InputMethod method{LanguageName(langid) + L" (" + detail + L")", DWORD(langid), langid, true};
            const bool seen = std::any_of(methods.begin(), methods.end(), [&](const InputMethod& other) {
                return other.langid == langid && LOWORD(other.klid) == LOWORD(method.klid);
            });
            if (!seen)
                methods.push_back(std::move(method));
        }
    }
    return methods;
}

const InputMethod* MatchingInputMethod(const std::vector<InputMethod>& methods, DWORD layout)
{
    if (!layout)
        return nullptr;
    // A handle carries its language in the high word ("04090409"); the registry only the id.
    for (const InputMethod& method : methods)
        if (LOWORD(method.klid) == LOWORD(layout))
            return &method;
    return nullptr;
}

const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods, HWND target)
{
    const HWND window = TargetWindow(target);
    if (!window)
        return nullptr;
    const DWORD thread = GetWindowThreadProcessId(window, nullptr);
    if (!thread)
        return nullptr;
    return MatchingInputMethod(methods, LayoutId(GetKeyboardLayout(thread)));
}

void ActivateInputMethod(const InputMethod& method, HWND target)
{
    const HWND window = TargetWindow(target);
    if (!window) {
        Log(L"layout: no window in front to switch");
        return;
    }
    // A real handle, not the id the registry names: Windows ignores a layout it never loaded.
    wchar_t id[16]{};
    swprintf_s(id, L"%08X", unsigned(method.klid));
    const HKL loaded = LoadKeyboardLayoutW(id, 0);
    if (!loaded) {
        Log(L"layout: Windows refused layout %s (%lu)", id, GetLastError());
        return;
    }
    PostMessageW(window, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(loaded));
    // Hosts that keep the keyboard in their top-level window (Electron, WebView2, WinUI3) answer there.
    if (const HWND top = GetAncestor(window, GA_ROOT); top && top != window)
        PostMessageW(top, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(loaded));
    Log(L"layout: asked %s for %s", method.name.c_str(), id);
}

} // namespace atrium
