#include "shell/keyboard_layouts.h"

#include "log.h"

#include <winrt/base.h>

#include <algorithm>

namespace atrium {

namespace {

// {33C53A50-F456-4884-B049-85FD643ECFED}: the TSF input processor profiles service. The
// SDK declares CLSID_TF_InputProcessorProfiles but ships no msctf.lib to link it from.
constexpr CLSID kInputProcessorProfiles{0x33c53a50, 0xf456, 0x4884, {0xb0, 0x49, 0x85, 0xfd, 0x64, 0x3e, 0xcf, 0xed}};

std::vector<HKL> LoadedLayouts()
{
    const int count = GetKeyboardLayoutList(0, nullptr);
    if (count <= 0)
        return {};
    std::vector<HKL> layouts(size_t(count), nullptr);
    const int got = GetKeyboardLayoutList(count, layouts.data());
    layouts.resize(size_t(got > 0 ? got : 0));
    return layouts;
}

DWORD LayoutId(HKL hkl) { return DWORD(reinterpret_cast<uintptr_t>(hkl) & 0xffffffff); }

// What a keyboard layout calls itself: its own text, else its language.
std::wstring LayoutName(HKL hkl)
{
    const DWORD klid = LayoutId(hkl);
    wchar_t id[16]{};
    swprintf_s(id, L"%08X", unsigned(klid));
    const std::wstring key = L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts\\" + std::wstring(id);
    wchar_t text[128]{};
    DWORD bytes = sizeof(text);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Text", RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS && text[0])
        return text;
    wchar_t language[96]{};
    if (GetLocaleInfoW(MAKELCID(LOWORD(klid), SORT_DEFAULT), LOCALE_SLOCALIZEDDISPLAYNAME, language, int(std::size(language))) > 0 && language[0])
        return language;
    return std::wstring(id);
}

winrt::com_ptr<ITfInputProcessorProfiles> Profiles()
{
    winrt::com_ptr<ITfInputProcessorProfiles> profiles;
    if (FAILED(CoCreateInstance(kInputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(profiles.put()))))
        return nullptr;
    return profiles;
}

winrt::com_ptr<ITfInputProcessorProfileMgr> ProfileManager()
{
    winrt::com_ptr<ITfInputProcessorProfiles> profiles = Profiles();
    winrt::com_ptr<ITfInputProcessorProfileMgr> manager;
    if (!profiles || FAILED(profiles->QueryInterface(IID_PPV_ARGS(manager.put()))))
        return nullptr;
    return manager;
}

// The languages whose text services are worth asking for: those the session has layouts
// for, and the user's and the system's own.
std::vector<LANGID> CandidateLanguages(const std::vector<HKL>& layouts)
{
    std::vector<LANGID> languages;
    const auto add = [&](LANGID id) {
        if (id && std::ranges::find(languages, id) == languages.end())
            languages.push_back(id);
    };
    for (HKL hkl : layouts)
        add(LOWORD(LayoutId(hkl)));
    add(GetUserDefaultUILanguage());
    add(GetSystemDefaultUILanguage());
    return languages;
}

} // namespace

std::vector<InputMethod> InstalledInputMethods()
{
    const std::vector<HKL> layouts = LoadedLayouts();
    std::vector<InputMethod> methods;
    std::vector<LANGID> textServiceLanguages;
    winrt::com_ptr<ITfInputProcessorProfiles> profiles = Profiles();
    if (winrt::com_ptr<ITfInputProcessorProfileMgr> manager = ProfileManager(); manager && profiles) {
        for (LANGID langid : CandidateLanguages(layouts)) {
            winrt::com_ptr<IEnumTfInputProcessorProfiles> list;
            if (FAILED(manager->EnumProfiles(langid, list.put())) || !list)
                continue;
            TF_INPUTPROCESSORPROFILE entry{};
            ULONG fetched = 0;
            bool any = false;
            while (list->Next(1, &entry, &fetched) == S_OK && fetched == 1) {
                if (entry.dwProfileType != TF_PROFILETYPE_INPUTPROCESSOR || (entry.dwFlags & TF_IPP_FLAG_ENABLED) == 0)
                    continue;
                BSTR description = nullptr;
                std::wstring name;
                if (SUCCEEDED(profiles->GetLanguageProfileDescription(entry.clsid, entry.langid, entry.guidProfile, &description)) && description) {
                    name = description;
                    SysFreeString(description);
                }
                if (name.empty())
                    continue;
                methods.push_back(InputMethod{name, nullptr, entry.clsid, entry.guidProfile, entry.langid, true});
                any = true;
            }
            if (any)
                textServiceLanguages.push_back(langid);
        }
    }
    // A language whose input methods are text services lists those, not its plain layout
    // (Windows' own switcher does the same): 简体中文 shows 青简 and 搜狗, not "简体中文".
    for (HKL hkl : layouts) {
        const LANGID langid = LOWORD(LayoutId(hkl));
        if (std::ranges::find(textServiceLanguages, langid) != textServiceLanguages.end())
            continue;
        methods.push_back(InputMethod{LayoutName(hkl), hkl, {}, {}, langid, false});
    }
    return methods;
}

const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods)
{
    const HWND foreground = GetForegroundWindow();
    if (!foreground)
        return nullptr;
    const DWORD layout = LayoutId(GetKeyboardLayout(GetWindowThreadProcessId(foreground, nullptr)));
    CLSID clsid{};
    GUID profile{};
    bool hasProfile = false;
    if (winrt::com_ptr<ITfInputProcessorProfileMgr> manager = ProfileManager()) {
        TF_INPUTPROCESSORPROFILE active{};
        if (SUCCEEDED(manager->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &active)) && active.dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR) {
            clsid = active.clsid;
            profile = active.guidProfile;
            hasProfile = true;
        }
    }
    for (const InputMethod& method : methods) {
        if (method.tsf) {
            if (hasProfile && IsEqualCLSID(method.clsid, clsid) && IsEqualGUID(method.profile, profile))
                return &method;
        } else if (method.hkl && LOWORD(LayoutId(method.hkl)) == LOWORD(layout)) {
            return &method;
        }
    }
    return nullptr;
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
    // A text service has no keyboard layout to ask for: the profile is the switch, made
    // for the session so the window in front, on another thread, picks it up.
    if (winrt::com_ptr<ITfInputProcessorProfileMgr> manager = ProfileManager()) {
        const HRESULT hr = manager->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, method.langid, method.clsid, method.profile, nullptr,
                                                    TF_IPPMF_FORSESSION | TF_IPPMF_ENABLEPROFILE);
        if (SUCCEEDED(hr))
            return;
        Log(L"layouts: activating a text service failed (0x%08X)", unsigned(hr));
    }
    PostMessageW(foreground, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(HKL_NEXT));
}

} // namespace atrium
