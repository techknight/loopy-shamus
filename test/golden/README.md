# The golden baseline

`rooms.txt` is `shamushost hash` for every room: an FNV-1a fingerprint of the
composed frame. It exists to catch a rendering change nobody meant to make,
including one that still looks fine in a screenshot.

It is deliberately awkward to update. Regenerating it is how a real regression
gets buried, so a rewrite should come with a reason recorded here.

## Rewrites

**2026-08-10 — horizontal walls are five cells, not four.** Every room changed.

`sub_A109` writes four cells and then, unless the fourth landed on `$45`,
`$57`, `$87` or `$99`, a fifth. The port drew four for both orientations, which
left a one-cell hole in the middle of every horizontal wall in every room.

This baseline had been encoding that hole since the rooms were first rendered.
It survived every screenshot comparison because a single missing cell in a
fifteen-cell run reads as part of the chevron pattern. What found it was
diffing the port's screen RAM against a dump of the original's live screen RAM
(`tools/vice_gate.mon`), which is now zero-difference for room `$1B`.

The lesson for this file: a golden baseline pins the renderer against *itself*.
It will hold a wrong rendering perfectly stable for as long as you let it, and
only a comparison against the original can say which one it is holding.

**2026-08-10 — per-room wall colours.** Rooms 01-31 changed; room 00 did not.

The port painted every room's horizontals yellow and verticals cyan, measured
off a capture of room 0. `sub_A358` and `sub_A369` pick a pair per room from
the four colours at `$A365`, so only room 0 was ever right — which is exactly
what the diff says, and is the reason to trust it. See `docs/GAMEPLAY.md`.
