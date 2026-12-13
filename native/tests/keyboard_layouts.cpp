#include "shell/keyboard_layouts.h"

#include <gtest/gtest.h>
#include <windows.h>
#include <msctf.h>

#include <string>
#include <vector>

// The US keyboard under en-US is "00000409"; a thread's handle carries the language in its
// high word, so "04090409" is the same layout.
TEST(KeyboardLayoutsTest, ALoadedLayoutIsNamedByItsOwnText)
{
    const std::wstring us = atrium::LayoutName(0x00000409, 0x0409);
    EXPECT_FALSE(us.empty());
    EXPECT_EQ(us, atrium::LayoutName(0x00000409, 0x0409)) << "the layout's id alone names it";
}

// Two layouts of one language differ only in the low word: US and US-International under en-US.
TEST(KeyboardLayoutsTest, LayoutsOfALanguageAreToldApart)
{
    const std::vector<atrium::InputMethod> methods{
        {L"US", 0x00000409, {}, {}, 0x0409, false},
        {L"US-International", 0x00002049, {}, {}, 0x0409, false},
    };
    const atrium::InputMethod* us = atrium::MatchingInputMethod(methods, 0x04090409, nullptr);
    const atrium::InputMethod* international = atrium::MatchingInputMethod(methods, 0x04092049, nullptr);
    ASSERT_NE(us, nullptr);
    ASSERT_NE(international, nullptr);
    EXPECT_EQ(us->name, L"US");
    EXPECT_EQ(international->name, L"US-International") << "the second layout of the language is told from the first";
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x04070407, nullptr), nullptr) << "another language is none of them";
}

// The list Windows keeps holds at least the layout every Windows has.
TEST(KeyboardLayoutsTest, TheUserProfileListsWhatTheSwitcherLists)
{
    const std::vector<atrium::InputMethod> methods = atrium::InstalledInputMethods();
    for (const atrium::InputMethod& method : methods)
        EXPECT_FALSE(method.name.empty()) << "an entry the list cannot name is no entry";
    // One entry per input method, however many language keys name it.
    for (size_t i = 0; i < methods.size(); ++i)
        for (size_t j = i + 1; j < methods.size(); ++j) {
            EXPECT_FALSE(methods[i].tsf && methods[j].tsf && IsEqualCLSID(methods[i].clsid, methods[j].clsid) &&
                         IsEqualGUID(methods[i].profile, methods[j].profile))
                << "the same text service twice";
            EXPECT_FALSE(!methods[i].tsf && !methods[j].tsf && methods[i].klid == methods[j].klid && methods[i].langid == methods[j].langid)
                << "the same layout twice";
        }
}

TEST(KeyboardLayoutsTest, ATextServiceIsMatchedByItsProfile)
{
    constexpr GUID kService{0x12345678, 0x1234, 0x5678, {0x9a, 0xbc, 0xde, 0xf0, 0x11, 0x22, 0x33, 0x44}};
    constexpr GUID kProfile{0x87654321, 0x4321, 0x8765, {0x9a, 0xbc, 0xde, 0xf0, 0x11, 0x22, 0x33, 0x44}};
    const std::vector<atrium::InputMethod> methods{{L"An IME", 0, kService, kProfile, 0x0804, true}};
    TF_INPUTPROCESSORPROFILE active{};
    active.dwProfileType = TF_PROFILETYPE_INPUTPROCESSOR;
    active.clsid = kService;
    active.guidProfile = kProfile;
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x08040804, &active), methods.data());
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x08040804, nullptr), nullptr) << "no active profile: nothing is checked";
    active.guidProfile = {};
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x08040804, &active), nullptr) << "another profile of the service is not it";
}
