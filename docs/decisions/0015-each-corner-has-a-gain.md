# 0015. Each corner has a gain

## Context

Plug-ins put out different levels, so moving between two of them could jump
in loudness, with no way to even them out inside Morpher.

## Decision

- Each corner has a **Gain**, -24 to +24 dB, 0 dB to start with. The host can
  automate them as Gain A to Gain D.
- It's applied to the corner's sound before the mix, smoothed over 20 ms like
  the pad.
- It belongs to the corner, not the plug-in: Replace, Remove and Undo leave it
  alone, and an empty corner's works on the sound passing through.
- The percentages still show where you are on the pad, not the gain.

## Consequences

- Projects saved before this open with every gain at 0 dB, sounding the same.
- Each panel is 40 points taller, so the window starts at 600x700 and its
  smallest is 480x640. (It now starts at 760x700:
  [0017](0017-each-corner-has-mute-and-solo.md).)
