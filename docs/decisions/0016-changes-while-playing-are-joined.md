# 0016. Changes while playing are joined smoothly

## Context

Bypass, a new plug-in or a change of latency each replace one sound with
another. Done at once they click. Bypass used to stop the plug-ins and fill
its delay only while on, so with a slow plug-in it left a gap, and replayed
old sound both ways. Changing a plug-in emptied its corner's delay: another gap.

## Decision

- The plug-ins and the delayed dry sound both always run. Bypass fades between
  them over 20 ms.
- When a corner's plug-in or delay changes, the step between the last sample
  and the next is added back and faded out over 20 ms. The delay keeps
  running, so the old plug-in's sound plays out and the new one's follows it.
- If the audio thread meets a swap at the very instant it happens, the corner
  dips toward silence for that block. It never lets the unprocessed sound out,
  which could be far louder. Rendering offline, it waits instead.
- A project the host reopens off the message thread can't load at once. Until
  it has, Morpher is silent when playing, and an offline render waits up to
  10 seconds for it.

## Alternatives

Running the old and new plug-ins side by side and crossfading would also cover
a new plug-in's own latency, but it means two plug-ins at once in a corner,
and holding on to one the user has let go of.

## Consequences

- Bypass doesn't save processor time.
- Notes that end while bypassed do end: instruments hear them.
- A new plug-in with latency of its own is still silent for that long if the
  corner had no delay to cover it.
