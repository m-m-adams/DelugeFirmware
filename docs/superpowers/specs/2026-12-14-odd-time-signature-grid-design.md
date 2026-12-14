# Odd time signature grid — design

## Intent

Programming a clip in an odd meter (7/4, 5/4, 7/8…) on the Deluge today means
counting steps: the grid always shows 16 columns per page, so in 7/4 bar 2
starts 12 steps into page 2, bar 3 starts 8 steps into page 4, and so on. The
goal is for every bar to start at the left edge of a page, so the shape of the
meter is visible on the pads and you can program by eye.

## What the user sees

Each **section** has a time signature (beats / beat unit), and each clip
follows its section's unless it has its own **clip override**. The default is
4/4, and 4/4 looks and behaves exactly as today. Moving a clip to another
section changes its meter to that section's, unless it is overridden.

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
signature sets the repeat length to the layout's period (one bar, or the
whole bars that fit on one page), not to one 16-column page. A note on beat 1
of bar 1 is copied to beat 1 of every bar.

The horizontal encoder scrolls page to page, so a scroll always lands on a
page boundary of this layout (pages are no longer all the same length).
Zooming keeps you on the page that contains where you were.

## Goals

- Bars always begin at the left edge of the grid in instrument clip view and
  in the automation view of instrument clips.
- Setting is per section ("verse in 4/4, bridge in 7/8"), with an optional
  per-clip override, so a 7/8 clip can run against a 4/4 section.
- Extensible: beat grouping (7/4 as 3+4) and a section-level editing gesture
  (layer B, below) can be added later without changing the data model, the
  file format or the grid code.
- Saved with the song; songs without it load as 4/4 and older firmware ignores
  it.

## Non-goals (this version)

- Metronome accents, count-in length, launch quantisation, default length of
  new clips, and the bars:beats readouts still assume 4/4.
- No UI for beat grouping. The data model, file format and grid layout
  support grouping and are tested with it; only the menu to edit it is left
  out. Without grouping, the fill order is: full pages first, remainder last.
- No section menu in session view (layer B); this version edits a section's
  time signature from a clip's menu (layer A).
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
3. **A closed-form layout (bar length only).** Simpler, but grouping would
   need the layout rewritten. Rejected in favour of a layout built from a list
   of page segments, so grouping only changes how segments are derived.

Where the setting lives:

- **Per section, with per-clip override (chosen).** Sections already carry
  per-section state (repeats, colour, MIDI launch) that moves with the section
  when sections are reordered (`ConsequenceSectionReorder::swapSections` swaps
  whole `Section` objects), so a time signature stored on `Section` follows
  reorders and their undo for free.
- Per clip only: what the first draft did; doesn't express song structure.
- Song-wide: can't do a 7/8 bridge in a 4/4 song.

Editing a section's time signature:

- **A. From the clip's menu (chosen, this version).** The clip's Time signature
  menu says whether the clip follows "Section N" or "This clip". Following the
  section, edits change the section (every clip in it follows). Choosing "This
  clip" copies the section's value into a clip override; choosing the section
  again drops the override.
- **B. From the section pad in session view (later layer).** Hold a section pad
  and open a section menu. The menu items edit a *target* time signature that
  layer A points at the clip-or-section and layer B points at the section, so
  B adds only the gesture.

## Time signature value

`beats` (1–32), `unit` (2, 4, 8, 16) and an optional list of beat groups whose
sizes sum to `beats` (empty = no grouping). Bar length in ticks =
`beats × song.getBarLength() / unit`. Saved as one attribute, `"7/4"`, or with
grouping `"7/4:3+4"`, on the section and on a clip with an override. Absent =
4/4 / follow section. Unparseable or invalid values load as absent.

## Layout rule (precise)

Let `z` = ticks per column (current zoom), `W = 16·z` ticks per page, `L` =
bar length in ticks.

The layout repeats with a **period** `P`, split into **segments**. Each segment
is shown as full pages followed by its remainder page (unused columns grey):

- `L ≤ W`: one segment of `floor(W / L) × L` (as many whole bars as fit), and
  `P` is that segment. Grouping doesn't change pages here.
- `L > W`, no grouping: one segment, the whole bar (`P = L`).
- `L > W`, with grouping: `P = L`; consecutive groups are packed greedily into
  segments while their total fits in `W`; a group longer than `W` is its own
  segment. (7/4 as 3+4 → 12 | 16; 4+3 → 16 | 12; 2+2+3 → 16 | 12.)
- The layout is off at this zoom (grid behaves as today) unless every segment
  boundary is a whole number of columns.

Page starts are each segment's start plus multiples of `W` inside it, repeated
every `P`. A page shows `min(W, segmentEnd − pageStart) / z` live columns.

For 4/4 without grouping, pages are exactly today's pages at every zoom.

## Decided

- Per-section setting with per-clip override, default 4/4, saved with the
  song.
- Edited from the clip's menu (layer A) next to "Play direction"; layer B
  (section pad gesture) may be added later.
- Fill order without grouping: full pages first, remainder on the bar's last
  page. Grouping is supported below the UI.
- Triplets view takes precedence.
- Cross-screen edit repeats once per layout period (a bar, or the bars on a page), chosen when it is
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
- **Menu placement:** a "Time signature" submenu (Follows: Section N / This
  clip; Beats; Beat unit) next to "Play direction" in the synth, MIDI/CV and
  kit drum menus, and in the kit's affect-entire menu. A grouping item can be
  added to this submenu later.
- **Arrangement-only clips** have no section. When a session clip is copied or
  moved into the arrangement, it takes its effective time signature as a clip
  override, so it keeps its meter. Their menu offers only "This clip".
- **Grouping limit:** up to 16 groups per bar.
- **Ranges:** beats 1–32; beat unit 2, 4, 8 or 16.
- **Not in undo**, like play direction.
- **Changing the time signature or zoom while cross-screen edit is on** keeps
  the repeat length chosen when it was turned on (as zoom does today); turning
  cross-screen edit off and on picks up the new bar length.

## Left to the builder

- File attribute names.
