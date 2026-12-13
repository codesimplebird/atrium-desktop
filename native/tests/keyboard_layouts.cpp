#include "shell/keyboard_layouts.h"

#include <gtest/gtest.h>
#include <windows.h>
#include <msctf.h>

#include <string>
#include <vector>

namespace {

HKL LayoutHandle(DWORD value) { return reinterpret_cast<HKL>(uintptr_t(value)); }

} // namespace

// 0x04090409 is the US keyboard under en-US; an old-style handle carries the language alone.
TEST(KeyboardLayoutsTest, ALoadedLayoutIsNamedByItsOwnText)
{
    const std::wstring loaded = atrium::LayoutName(LayoutHandle(0x04090409));
    EXPECT_EQ(loaded, atrium::LayoutName(LayoutHandle(0x00000409))) << "the layout's id is in the high word of its handle";
    EXPECT_FALSE(loaded.empty());
}

// Two layouts of one language differ only in the high word: US and US-International under en-US.
TEST(KeyboardLayoutsTest, LayoutsOfALanguageAreToldApart)
{
    const std::vector<atrium::InputMethod> methods{
        {L"US", LayoutHandle(0x04090409), {}, {}, 0x0409, false},
        {L"US-International", LayoutHandle(0x04092049), {}, {}, 0x0409, false},
    };
    const atrium::InputMethod* us = atrium::MatchingInputMethod(methods, 0x04090409, nullptr);
    const atrium::InputMethod* international = atrium::MatchingInputMethod(methods, 0x04092049, nullptr);
    ASSERT_NE(us, nullptr);
    ASSERT_NE(international, nullptr);
    EXPECT_EQ(us->name, L"US");
    EXPECT_EQ(international->name, L"US-International") << "the second layout of the language is told from the first";
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x04070407, nullptr), nullptr) << "another language is none of them";
}

TEST(KeyboardLayoutsTest, ATextServiceIsMatchedByItsProfile)
{
    constexpr GUID kService{0x12345678, 0x1234, 0x5678, {0x9a, 0xbc, 0xde, 0xf0, 0x11, 0x22, 0x33, 0x44}};
    constexpr GUID kProfile{0x87654321, 0x4321, 0x8765, {0x9a, 0xbc, 0xde, 0xf0, 0x11, 0x22, 0x33, 0x44}};
    const std::vector<atrium::InputMethod> methods{{L"An IME", nullptr, kService, kProfile, 0x0804, true}};
    TF_INPUTPROCESSORPROFILE active{};
    active.dwProfileType = TF_PROFILETYPE_INPUTPROCESSOR;
    active.clsid = kService;
    active.guidProfile = kProfile;
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x08040804, &active), methods.data());
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x08040804, nullptr), nullptr) << "no active profile: nothing is checked";
    active.guidProfile = {};
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x08040804, &active), nullptr) << "another profile of the service is not it";
}
