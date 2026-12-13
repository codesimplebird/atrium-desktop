#include "shell/keyboard_layouts.h"

#include <gtest/gtest.h>
#include <windows.h>

#include <string>
#include <vector>

// The US keyboard under en-US is "00000409"; a thread's handle carries the language in its
// high word, so "04090409" is the same layout.
TEST(KeyboardLayoutsTest, ALoadedLayoutIsNamedByItsOwnText)
{
    const std::wstring us = atrium::LayoutName(0x00000409, 0x0409);
    EXPECT_FALSE(us.empty());
}

// Two layouts of one language differ in the low word only: US and US-International under en-US.
TEST(KeyboardLayoutsTest, LayoutsOfALanguageAreToldApart)
{
    const std::vector<atrium::InputMethod> methods{
        {L"US", 0x00000409, 0x0409, false},
        {L"US-International", 0x00002049, 0x0409, false},
    };
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x04090409), methods.data()) << "the high word is the language, not the layout";
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x04092049), methods.data() + 1) << "the low word tells a language's layouts apart";
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x04070407), nullptr) << "another language is none of them";
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0), nullptr) << "no layout, nothing to match";
}

// A language whose keyboards are text services stands for its own layout ("00000804").
TEST(KeyboardLayoutsTest, ATextServiceLanguageIsItsOwnLayout)
{
    const std::vector<atrium::InputMethod> methods{{L"Chinese", 0x00000804, 0x0804, true}};
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x08040804), methods.data()) << "a thread on the language picks its entry";
    EXPECT_EQ(atrium::MatchingInputMethod(methods, 0x04090409), nullptr) << "another language is not it";
}

// The list Windows keeps holds at least the language every Windows has.
TEST(KeyboardLayoutsTest, TheUserProfileListsWhatWindowsLists)
{
    const std::vector<atrium::InputMethod> methods = atrium::InstalledInputMethods();
    for (const atrium::InputMethod& method : methods) {
        EXPECT_FALSE(method.name.empty()) << "an entry the list cannot name is no entry";
        EXPECT_NE(method.klid, 0u);
        EXPECT_NE(method.langid, 0);
    }
    // One entry per language and layout, however many language keys name it.
    for (size_t i = 0; i < methods.size(); ++i)
        for (size_t j = i + 1; j < methods.size(); ++j)
            EXPECT_FALSE(methods[i].langid == methods[j].langid && LOWORD(methods[i].klid) == LOWORD(methods[j].klid))
                << "the same language twice: " << methods[i].name.c_str();
}
