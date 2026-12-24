// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// The keys in Aether's questions ("Save changes?"): a stray one must never do any harm.

#include <catch2/catch_test_macros.hpp>

#include "ui/AetherLookAndFeel.h"

using namespace aether;

namespace
{
    /** The text of the button that a key presses ("" if none). */
    juce::String pressedBy (juce::AlertWindow& window, const juce::KeyPress& key)
    {
        juce::StringArray pressed;

        for (int i = 0; i < window.getNumButtons(); ++i)
            if (window.getButton (i)->isRegisteredForShortcut (key))
                pressed.add (window.getButton (i)->getButtonText());

        return pressed.joinIntoString (" and ");
    }
}

TEST_CASE ("In a question, only Return and Escape press a button, and Escape changes nothing", "[ui][messages]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    // A question is a real window.
    if (juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() == nullptr)
        SKIP ("There's no screen here (the tests on Windows have one).");

    ui::AetherLookAndFeel look;
    const juce::KeyPress enter (juce::KeyPress::returnKey), escape (juce::KeyPress::escapeKey);

    const auto window = [&look] (const juce::MessageBoxOptions& options) { return look.createAlertWindowForOptions (options); };
    const auto question = juce::MessageBoxOptions().withTitle ("Question").withMessage ("Which one?");

    SECTION ("Save, don't save or cancel")
    {
        auto w = window (question.withButton ("Save", 1).withButton ("Don't save", 2).withButton ("Cancel", 0));
        CHECK (pressedBy (*w, enter) == "Save");
        CHECK (pressedBy (*w, escape) == "Cancel");

        for (int letter = 'a'; letter <= 'z'; ++letter)
            CHECK (pressedBy (*w, juce::KeyPress (letter)) == "");
    }

    SECTION ("The button that changes nothing can come first")
    {
        auto w = window (question.withButton ("Keep it", 0).withButton ("Delete it", 1));
        CHECK (pressedBy (*w, enter) == "Keep it");
        CHECK (pressedBy (*w, escape) == "Keep it");
        CHECK (pressedBy (*w, juce::KeyPress ('d')) == "");
    }

    SECTION ("Without such a button, Escape does nothing")
    {
        auto w = window (question.withButton ("This", 1).withButton ("That", 2));
        CHECK (pressedBy (*w, escape) == "");
    }

    SECTION ("A message with one button goes away with either")
    {
        auto w = window (question.withButton ("OK", 0));
        CHECK (pressedBy (*w, enter) == "OK");
        CHECK (pressedBy (*w, escape) == "OK");
    }
}
