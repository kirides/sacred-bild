#pragma once
#include <windows.h>

// The Alt labels (item, object and NPC names, dialog texts) are drawn by the game in screen pixels at the size it had
// at 1024x768, so on a 4k screen they are tiny. cWorldView_drawOverheadLabels is bracketed here, and while it runs the
// device proxy scales each label's pretransformed vertices about the label's own anchor (bottom center of its
// background quad), so the label grows upward from where the game put it. [UI] LabelScale: 0 = by screen height
// (1 up to 1080p, then in proportion), else the factor.
namespace WorldLabels
{
    // Queues the hook in the caller's Patch transaction.
    void install();

    // True while the labels of this thread are being drawn and the factor is not 1.
    bool active();

    // The vertices of a pretransformed draw (`stride` bytes each, x and y first) scaled about the label's anchor, in a
    // buffer of this thread that holds until the next call. `textured` is whether a texture is set: an untextured quad is
    // a label's background and sets the anchor, the glyphs after it use it.
    const void* scale(const void* verts, DWORD count, DWORD stride, bool textured);
}
