#pragma once
#include "bindings.h"

#include <array>

// The controller layout overlay: a drawing of the pad with a callout at every button saying what it does, from the
// current bindings (one layer for the plain buttons, one for each modifier in use). Drawn with ImGui shapes only, in
// the pad's own labels (Xbox, PlayStation, Switch). The presenting thread's.
namespace LayoutScreen
{
    using BindingList = std::array<Bindings::Binding, Bindings::actionCount>;

    // Starts a showing: the plain layer, and the press that opened it is ignored.
    void reset();
    // One ImGui frame showing `bindings`; `radial`: holding LT alone opens the radial menu. False once the player
    // closed it (B, Escape or the Back button).
    bool draw(const BindingList& bindings, bool radial);
    // The overlay as a screen of its own, with the bindings in effect (Direct3D 9 and NVRHI backends).
    void open();
}
