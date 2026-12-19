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

// A handle whose high word is 0xF0xx is the input system's stand-in for a language's default layout,
// not a layout of its own: Windows lists it beside the real handle (en-US: 0xF0010409 beside
// 0x04090409, both named "US").
bool IsDefaultLayoutPlaceholder(DWORD layout) { return (HIWORD(layout) & 0xFF00) == 0xF000; }

// The "Layout Text" Windows lists the keyboard layout `id` under, or nothing when it lists none.
std::wstring LayoutText(WORD id)
{
    wchar_t key[96]{}, text[128]{};
    swprintf_s(key, L"SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts\\%08X", unsigned(id));
    DWORD bytes = sizeof(text);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"Layout Text", RRF_RT_REG_SZ, nullptr, text, &bytes) == ERROR_SUCCESS && text[0])
        return text;
    return {};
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
// for. A language the user has not added is not offered, whatever its registered profiles are.
std::vector<LANGID> CandidateLanguages(const std::vector<HKL>& layouts)
{
    std::vector<LANGID> languages;
    for (HKL hkl : layouts) {
        const LANGID id = LOWORD(LayoutId(hkl));
        if (id && std::ranges::find(languages, id) == languages.end())
            languages.push_back(id);
    }
    return languages;
}

bool IsOwnWindow(HWND window)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    return pid == GetCurrentProcessId();
}

} // namespace

// What a keyboard layout calls itself: its own text, else its language.
std::wstring LayoutName(HKL hkl)
{
    // A loaded layout names itself in the high word of its handle (0x04090409 is the US keyboard under
    // en-US); only an old-style handle has nothing but the language.
    const DWORD handle = LayoutId(hkl);
    const WORD language = LOWORD(handle);
    std::wstring name = HIWORD(handle) ? LayoutText(HIWORD(handle)) : std::wstring();
    if (name.empty())
        name = LayoutText(language);
    if (!name.empty())
        return name;
    wchar_t text[96]{};
    if (GetLocaleInfoW(MAKELCID(language, SORT_DEFAULT), LOCALE_SLOCALIZEDDISPLAYNAME, text, int(std::size(text))) > 0 && text[0])
        return text;
    wchar_t id[16]{};
    swprintf_s(id, L"%08X", unsigned(language));
    return id;
}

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
    // A placeholder stands for its language's default layout, so it is listed only when the
    // language has no real layout of its own loaded.
    std::vector<LANGID> realLayoutLanguages;
    for (HKL hkl : layouts)
        if (!IsDefaultLayoutPlaceholder(LayoutId(hkl)))
            realLayoutLanguages.push_back(LOWORD(LayoutId(hkl)));
    for (HKL hkl : layouts) {
        const DWORD layout = LayoutId(hkl);
        const LANGID langid = LOWORD(layout);
        if (std::ranges::find(textServiceLanguages, langid) != textServiceLanguages.end())
            continue;
        if (IsDefaultLayoutPlaceholder(layout) && std::ranges::find(realLayoutLanguages, langid) != realLayoutLanguages.end())
            continue;
        methods.push_back(InputMethod{LayoutName(hkl), hkl, {}, {}, langid, false});
    }
    return methods;
}

// Two layouts of one language differ only in the high word of their handles: a layout is matched whole.
const InputMethod* MatchingInputMethod(const std::vector<InputMethod>& methods, DWORD layout, const TF_INPUTPROCESSORPROFILE* activeProfile)
{
    for (const InputMethod& method : methods) {
        if (method.tsf) {
            // A profile of another language than the window's layout is not the one it types with:
            // the caller's active profile may be its own thread's, not the window's.
            if (activeProfile && activeProfile->langid == LOWORD(layout) && IsEqualCLSID(method.clsid, activeProfile->clsid) &&
                IsEqualGUID(method.profile, activeProfile->guidProfile))
                return &method;
        } else if (method.hkl && LayoutId(method.hkl) == layout) {
            return &method;
        }
    }
    // A window typing through the default-layout placeholder is typing with its language's layout:
    // the entry listed for that language is the one in use.
    if (IsDefaultLayoutPlaceholder(layout)) {
        const LANGID langid = LOWORD(layout);
        for (const InputMethod& method : methods)
            if (!method.tsf && method.hkl && LOWORD(LayoutId(method.hkl)) == langid)
                return &method;
    }
    return nullptr;
}

const InputMethod* ActiveInputMethod(const std::vector<InputMethod>& methods, HWND window)
{
    if (!window || !IsWindow(window))
        return nullptr;
    const DWORD layout = LayoutId(GetKeyboardLayout(GetWindowThreadProcessId(window, nullptr)));
    TF_INPUTPROCESSORPROFILE active{};
    const TF_INPUTPROCESSORPROFILE* activeProfile = nullptr;
    if (winrt::com_ptr<ITfInputProcessorProfileMgr> manager = ProfileManager()) {
        if (SUCCEEDED(manager->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &active)) && active.dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR)
            activeProfile = &active;
    }
    return MatchingInputMethod(methods, layout, activeProfile);
}

void ActivateInputMethod(const InputMethod& method, HWND target)
{
    // Only another process's window is a place to switch: a window of our own is the bar or the menu.
    const HWND window = target && IsWindow(target) && !IsOwnWindow(target) ? target : nullptr;
    if (!method.tsf) {
        if (window)
            PostMessageW(window, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(method.hkl));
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
    if (window)
        PostMessageW(window, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(HKL_NEXT));
}

} // namespace atrium
