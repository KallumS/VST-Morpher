# 0018. The mix is linear, or equal power if chosen

## Context

Morpher mixes linearly ([0003](0003-the-morph-mixes-sound-not-settings.md)),
which suits corners that sound alike. Sounds that have little in common, such
as four instruments, dip between corners: by 3 dB halfway along a side and 6 dB
in the middle.

## Decision

- The **Mix** menu offers **Linear** and **Equal Power**. Linear stays the
  default, so earlier projects sound the same.
- It's one choice for the whole pad, saved with the project. The host can
  automate it as Mix; changing it fades over 20 ms.
- Equal power follows a quarter of a sine in each direction, so the squares of
  the four levels add up to 1. The usual square root does too, but it's
  infinitely steep at a corner: a quick move away from one would click.
- The percentages still show where you are on the pad, whichever is chosen.

## Consequences

- At a corner the two are the same.
- With equal power, corners that sound alike get louder between: up to 3 dB
  halfway along a side and 6 dB in the middle.
