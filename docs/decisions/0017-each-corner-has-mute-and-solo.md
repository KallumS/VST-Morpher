# 0017. Each corner has Mute and Solo

## Context

Comparing corners meant dragging the pad away from the mix you were judging,
or removing a plug-in.

## Decision

- Each corner has **M** (Mute) and **S** (Solo). With any corner soloed, only
  soloed ones are heard. Mute silences its corner even if it's soloed.
- A corner soloed alone is heard in full, with its gain, wherever the handle
  is. Several share the level evenly, by weight or by power to match the mix
  ([0018](0018-linear-or-equal-power.md)), so soloing another doesn't jump in
  loudness. The shares shown follow: 100%, or 50% each.
- Mute changes nothing else: the other corners keep their shares.
- They fade over 20 ms, with the gain. The plug-ins keep running
  ([0007](0007-every-corner-always-runs.md)).
- They belong to the corner, like the gain, and work on an empty one too. The
  host can automate them as Mute A to Mute D and Solo A to Solo D, and they're
  saved with the project.
- A silent corner says "Muted" or "Not soloed" in place of its share, in its
  panel and on the pad, so a forgotten one explains itself.
- M and S rather than words: every DAW's mixer uses them, and words would take
  another row in the smallest window. Tooltips and screen readers get the words.

## Alternatives

Solo could keep each corner at the level the pad gives it, as a mixer's solo
sits after the fader. But soloing a corner far from the handle would then be
quiet or silent, and the usual reason to solo is to hear a plug-in properly.

## Consequences

- While anything is soloed, moving the pad isn't heard until Solo is off.
- The window starts 760 wide, so a loaded corner's buttons fit on one row. The
  smallest is still 480x640.
