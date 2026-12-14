# Odd time signature grid — design

## Intent

Programming a clip in an odd meter (7/4, 5/4, 7/8…) on the Deluge today means
counting steps: the grid always shows 16 columns per page, so in 7/4 bar 2
starts 12 steps into page 2, bar 3 starts 8 steps into page 4, and so on. The
goal is for every bar to start at the left edge of a page, so the shape of the
meter is visible on the pads and you can program by eye.

## What the user sees

Each clip gets a **time signature** setting (numerator / denominator). The
default is 4/4, and 4/4 looks and behaves exactly as today.

With a time signature set, the clip's grid is laid out bar by bar:

- **A bar longer than a page** fills full 16-column pages first; the bar's
  last page shows the remainder, with the unused columns greyed out (the same
  grey used past the end of a clip and in triplets view).
- **A bar that fits on a page** is shown as many whole bars per page as fit;
  the remaining columns are greyed.
- The next bar (or group of bars) always starts on a new page.

```
7/4 @16ths  page 1: ████████████████   page 2: ████████████░░░░   (repeats per bar)
5/4 @16ths  page 1: ████████████████   page 2: ████░░░░░░░░░░░░
7/8 @16ths  page 1: ██████████████░░
7/8 @8ths   page 1: ██████████████░░   (2 bars of 7)
```

Greyed columns can't hold notes and pressing them does nothing, as with the
undefined columns of triplets view.

**Cross-screen edit** repeats once per bar: turning it on in a clip with a time
signature sets the repeat length to the layout's group length (one bar, or the
whole bars that fit on one page), not to one 16-column page. A note on beat 1
of bar 1 is copied to beat 1 of every bar.

The horizontal encoder scrolls page to page, so a scroll always lands on a
page boundary of this layout (pages are no longer all the same length).
Zooming keeps you on the page that contains where you were.

## Goals

- Bars always begin at the left edge of the grid in instrument clip view and
  in the automation view of instrument clips.
- Setting is per clip, so a 7/8 clip can run against a 4/4 clip.
- Saved with the song; songs without it load as 4/4 and older firmware ignores
  it.

## Non-goals (this version)

- Metronome accents, count-in length, launch quantisation, default length of
  new clips, and the bars:beats readouts still assume 4/4.
- No user-chosen beat grouping (e.g. 7/4 as 3+4). Fill order is fixed: full
  pages first, remainder last.
- Audio clips, arranger view and session view are unchanged.
- Triplets view and the time signature layout are not combined: when triplets
  view is on, it wins and the grid behaves as today.

## Anti-goals

- Any change to how a 4/4 clip looks or behaves.
- Changing note timing or playback: this is a view of the same timeline, not a
  change to the clip's contents or length.

## Constraints and what exists

- "Bar" is hardwired as four quarter notes (`Song::getBarLength()`); there is
  no time signature anywhere today.
- Triplets view is the precedent: it remaps grid columns to positions and greys
  undefined ones through three `TimelineView` functions
  (`getPosFromSquare`, `getSquareFromPos`, `isSquareDefined`). Rendering
  (`Clip::drawUndefinedArea`, note row rendering), pad presses, the playhead
  square and clip-length editing all go through them.
- Scroll and zoom are stored song-wide (`Song::xScroll/xZoom[NAVIGATION_CLIP]`)
  and assume pages of `16 × xZoom` ticks: page scrolling, zoom snapping, and
  "scroll to end of clip" all compute in those multiples.
- `tests/unit/instruments` builds the real firmware (song, clips, views) on the
  host, so view behaviour can be tested directly.

## Approaches considered

1. **A layout mode in the existing column mapping (chosen).** Add the bar-page
   rule beside triplets in `getPosFromSquare` / `getSquareFromPos` /
   `isSquareDefined`, and make scrolling and zoom snap to this layout's page
   starts. Everything that draws or edits the grid already goes through those
   functions, so greying, note entry, the playhead and length editing follow
   without separate changes. Cost: the scroll/zoom code that assumes fixed
   16-column pages has to learn variable page starts.
2. **Grey overlay only.** Keep fixed 16-column pages and just draw bar lines or
   grey columns. Cheap, but bars wouldn't start at the left edge, which is the
   whole point.
3. **User-chosen beat grouping (3+4 vs 4+3).** Matches how some people count,
   but needs a grouping editor and more UI. The user said full-pages-first is
   fine; grouping can come later on top of approach 1.

## Layout rule (precise)

Let `z` = ticks per column (current zoom), `W = 16·z` ticks per page, and
`L` = bar length in ticks = `numerator × (4 / denominator) × quarterNote`.

- If `L` is not a whole number of columns (`L % z ≠ 0`), the layout is off at
  this zoom and the grid behaves as today.
- Group length `G` = `L` if `L ≥ W`, else `floor(W / L) × L`.
- Page starts are `g·G + k·W` for every group `g ≥ 0` and `0 ≤ k < ceil(G / W)`.
- A page starting at `s` shows `min(W, groupEnd − s) / z` live columns; the
  rest are greyed.

For 4/4, `G` is always a multiple of `W` or equal to it, so pages are exactly
today's pages.

## Decided

- Per-clip setting, default 4/4, saved with the song.
- Numerator and denominator chosen from a menu entry next to "Play direction"
  in the clip's sound/MIDI/CV menus.
- Fill order: full pages first, remainder on the bar's last page.
- Triplets view takes precedence.
- Cross-screen edit repeats once per bar (per layout group), chosen when it is
  turned on, as today's repeat length is chosen from the zoom when it is turned
  on. The note-row copying (`NoteRow::addCorrespondingNotes` etc.) already works
  in plain modulo arithmetic, so only the choice of `wrapEditLevel` changes.

## Builder's calls (made during design review)

- **Scroll is snapped on read.** The song-wide clip scroll is shared by every
  clip and written in many places. Rather than chase each writer, the column
  mapping treats the stored scroll as "the page containing this position", so a
  stale or misaligned scroll (switching clips, undo, linear-record follow,
  session-to-clip transitions) still shows a bar-aligned page. Only the scroll
  encoder, zoom, and "scroll to end of clip" compute page starts explicitly.
- **Menu placement:** a "Time signature" submenu (Beats, Beat unit) next to
  "Play direction" in the synth, MIDI/CV and kit drum menus, and in the kit's
  affect-entire menu. It sets the clip's value in every case.
- **Ranges:** beats 1–32; beat unit 2, 4, 8 or 16.
- **Not in undo**, like play direction.
- **Changing the time signature or zoom while cross-screen edit is on** keeps
  the repeat length chosen when it was turned on (as zoom does today); turning
  cross-screen edit off and on picks up the new bar length.

## Left to the builder

- File attribute names.
