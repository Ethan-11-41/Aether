// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// The on-screen keyboard.

#include <set>

#include <catch2/catch_test_macros.hpp>

#include "ui/KeyboardPanel.h"

using namespace aether;

namespace
{
    /** A window that isn't on any screen, so that clicks can be tried anywhere the tests run
        (JUCE ignores clicks on anything that isn't in a window). */
    class OffscreenWindow final : public juce::Component
    {
    public:
        explicit OffscreenWindow (juce::Component& content)
        {
            setSize (content.getWidth(), content.getHeight());
            addAndMakeVisible (content);
            setVisible (true);
            addToDesktop (0);
        }

    private:
        struct Peer final : juce::ComponentPeer
        {
            using ComponentPeer::ComponentPeer;
            using ComponentPeer::globalToLocal;
            using ComponentPeer::localToGlobal;

            void* getNativeHandle() const override                              { return nullptr; }
            void setVisible (bool) override                                     {}
            void setTitle (const juce::String&) override                        {}
            void setBounds (const juce::Rectangle<int>&, bool) override         {}
            juce::Rectangle<int> getBounds() const override                     { return component.getBounds(); }
            juce::Point<float> localToGlobal (juce::Point<float> p) override    { return p; }
            juce::Point<float> globalToLocal (juce::Point<float> p) override    { return p; }
            void setMinimised (bool) override                                   {}
            bool isMinimised() const override                                   { return false; }
            bool isShowing() const override                                     { return true; }
            void setFullScreen (bool) override                                  {}
            bool isFullScreen() const override                                  { return false; }
            void setIcon (const juce::Image&) override                          {}
            bool contains (juce::Point<int> p, bool) const override             { return getBounds().withZeroOrigin().contains (p); }
            OptionalBorderSize getFrameSizeIfPresent() const override           { return {}; }
            juce::BorderSize<int> getFrameSize() const override                 { return {}; }
            bool setAlwaysOnTop (bool) override                                 { return true; }
            void toFront (bool) override                                        {}
            void toBehind (ComponentPeer*) override                             {}
            bool isFocused() const override                                     { return false; }
            void grabFocus() override                                           {}
            void repaint (const juce::Rectangle<int>&) override                 {}
            void performAnyPendingRepaintsNow() override                        {}
            void setAlpha (float) override                                      {}
            juce::StringArray getAvailableRenderingEngines() override           { return {}; }
            void textInputRequired (juce::Point<int>, juce::TextInputTarget&) override {}
        };

        juce::ComponentPeer* createNewPeer (const juce::DesktopWindowOptions&) override   { return new Peer (*this, 0); }
    };
}

TEST_CASE ("The on-screen keys keep their size when the window gets wider", "[ui][keyboard]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const auto theme = ui::Theme::dark();
    ui::KeyboardPanel panel (theme, {});
    auto& keys = panel.getKeys();

    panel.setSize (800, ui::KeyboardPanel::idealHeight);
    CHECK (keys.getKeyWidth() == ui::KeyboardPanel::keyWidth);
    CHECK (keys.getWidth() == 800 - 20);   // fills the panel, scrolling to reach the rest

    // Full screen: same key size, all 88 keys, centred.
    panel.setSize (2560, ui::KeyboardPanel::idealHeight);
    CHECK (keys.getKeyWidth() == ui::KeyboardPanel::keyWidth);
    CHECK (keys.getWidth() < 2560 - 20);
    CHECK (keys.getWidth() >= (int) (52 * ui::KeyboardPanel::keyWidth));
    CHECK (std::abs (keys.getX() - (2560 - keys.getRight())) <= 1);
}

TEST_CASE ("Keys held on the on-screen keyboard are let go when it loses the focus, changes octave or closes", "[ui][keyboard]")
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const auto theme = ui::Theme::dark();
    std::set<int> sounding;

    auto panel = std::make_unique<ui::KeyboardPanel> (theme, [&sounding] (const juce::MidiMessage& m)
    {
        if (m.isNoteOn())        sounding.insert (m.getNoteNumber());
        else if (m.isNoteOff())  sounding.erase (m.getNoteNumber());
    });
    panel->setSize (800, ui::KeyboardPanel::idealHeight);
    OffscreenWindow window (*panel);

    auto pressMiddleC = [&panel]
    {
        auto& keys = panel->getKeys();
        const auto where = keys.getRectangleForKey (60).getCentre();
        const auto now = juce::Time::getCurrentTime();
        keys.mouseDown ({ juce::Desktop::getInstance().getMainMouseSource(), where, juce::ModifierKeys::leftButtonModifier,
                          juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f, &keys, &keys, now, where, now, 1, false });
    };

    pressMiddleC();
    REQUIRE (sounding == std::set<int> { 60 });
    panel->getKeys().focusLost (juce::Component::focusChangedByMouseClick);   // e.g. a click elsewhere, or another window
    CHECK (sounding.empty());

    panel->setOctave (4);
    pressMiddleC();
    REQUIRE (sounding == std::set<int> { 60 });
    panel->setOctave (5);
    CHECK (sounding.empty());

    panel->setOctave (4);
    pressMiddleC();
    REQUIRE (sounding == std::set<int> { 60 });
    panel = nullptr;
    CHECK (sounding.empty());
}
