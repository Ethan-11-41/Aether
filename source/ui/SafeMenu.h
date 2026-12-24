// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace aether::ui
{

/** The same menu, but its choices do nothing once `owner` is gone. A menu can still be open when its
    song closes, and JUCE carries out a choice a moment after the click: by then, what it would change
    may not exist any more. */
inline juce::PopupMenu whileExists (juce::Component& owner, juce::PopupMenu menu)
{
    for (juce::PopupMenu::MenuItemIterator it (menu, true); it.next();)
        if (auto& item = it.getItem(); item.action != nullptr)
            item.action = [safe = juce::Component::SafePointer<juce::Component> (&owner), action = std::move (item.action)]
            {
                if (safe != nullptr)
                    action();
            };

    return menu;
}

/** Shows a menu that belongs to `owner` (see whileExists). `owner` should live as long as the song's
    window does: not a row or strip that's made anew after an edit. */
inline void showMenuFor (juce::Component& owner, juce::PopupMenu menu, const juce::PopupMenu::Options& options)
{
    whileExists (owner, std::move (menu)).showMenuAsync (options.withDeletionCheck (owner));
}

} // namespace aether::ui
