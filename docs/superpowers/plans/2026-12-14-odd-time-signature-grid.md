# Odd Time Signature Grid Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give each clip a time signature, and lay its grid out so that every bar starts at the left edge of a page, with leftover columns greyed out.

**Architecture:** A small pure class, `BarPageLayout`, holds the layout rule (page starts, live columns per page). `TimelineView`'s column mapping (`getPosFromSquare` / `getSquareFromPos` / `isSquareDefined`) uses it in the same way it uses triplets view, so drawing, note entry, the playhead and length editing all follow. The mapping reads the stored scroll as "the page containing this position", so code that writes the scroll elsewhere needs no change. The scroll encoder, zoom, scroll-to-end and cross-screen edit compute page starts and group length from the layout explicitly.

**Tech Stack:** C++23 firmware (`src/deluge`). Tests use CppUTest: `tests/unit` (`UnitTests`, pure code) and `tests/unit/instruments` (`InstrumentTests`, the real firmware built for the host).

**Spec:** `docs/superpowers/specs/2026-12-14-odd-time-signature-grid-design.md`

## Global Constraints

- A clip at 4/4 (the default) must look and behave exactly as today. `Clip::getTimeSignatureBarLength()` returns 0 for 4/4, and every new code path is gated on the layout being active.
- The layout is active only in clip navigation (`getNavSysId() == NAVIGATION_CLIP`), in views where `supportsTriplets()` is true, when triplets view is off, and when the bar is a whole number of columns at the current zoom (`barLength % xZoom == 0`).
- Arranger view, session view and audio clip view are unchanged.
- Beats range from 1 to 32. The beat unit is 2, 4, 8 or 16. Bar length in ticks = `beats × song->getBarLength() / unit`.
- The setting is saved per clip and only written when it isn't 4/4. Songs without it load as 4/4.
- Changing the setting is not recorded in undo.
- Don't edit `g_english.cpp` or `g_seven_segment.cpp`: they are generated from the JSON (`src/deluge/gui/l10n/README.md`).

## Build & test commands

- Configure once: `cmake -B build-tests -S tests -G Ninja`. It already exists as `build-tests/`. The 32-bit build needs the `gcc-multilib` package; it's installed in this session.
- Pure tests: `cmake --build build-tests --target UnitTests && ./build-tests/unit/UnitTests -g BarPageLayout`
- Firmware tests: `cmake --build build-tests --target InstrumentTests && ./build-tests/unit/instruments/InstrumentTests -g OddMeterGrid`
- Before the last commit, run the full suite: `cmake --build build-tests && ctest --test-dir build-tests --output-on-failure`

## Review Focus

1. **Switching from a 7/4 clip to a 4/4 clip (or back) with the song-wide scroll left mid-bar.** The grid shows the page that contains that position, with no off-by-one page and no misdrawn grey. Pinned in Task 3.
2. **Changing zoom while on bar 2's remainder page.** You land on a page of the same bar, not on the previous bar's remainder. Pinned in Task 4.
3. **The clip ends partway through a bar's page** (e.g. 7/4 clip, 20 sixteenths long). The columns after the clip end are grey, as today. The columns after the bar remainder are grey too. Extending the clip length with shift+scroll still works. Pinned in Task 3 and Task 4.
4. **A zoom where the bar isn't a whole number of columns** (7/8 at quarter-note zoom). The grid falls back to plain 16-column pages, with nothing greyed by the layout. Pinned in Task 1 and Task 3.
5. **Cross-screen edit in 7/4.** A note added at bar 1 beat 1 appears at beat 1 of every bar, including when the clip's length isn't a whole number of bars. Pinned in Task 5.

---

### Task 1: `BarPageLayout`, the layout rule

**Files:**
- Create: `src/deluge/gui/views/bar_page_layout.h`, `src/deluge/gui/views/bar_page_layout.cpp`
- Modify: `tests/unit/CMakeLists.txt`: add `../../src/deluge/gui/views/bar_page_layout.cpp` to `deluge_SOURCES` and `bar_page_layout_tests.cpp` to `UnitTests`
- Test: `tests/unit/bar_page_layout_tests.cpp`

**Interfaces:**
- Produces, in `namespace deluge::gui`:
  ```cpp
  class BarPageLayout {
  public:
      // barLength 0 = no time signature. Inactive also when barLength % xZoom != 0.
      BarPageLayout(uint32_t barLength, uint32_t xZoom);
      [[nodiscard]] bool active() const;
      [[nodiscard]] int32_t groupLength() const;                 // active only
      [[nodiscard]] int32_t pageStartContaining(int32_t pos) const;
      [[nodiscard]] int32_t pageEnd(int32_t pageStart) const;    // == next page start
      [[nodiscard]] int32_t liveColumns(int32_t pageStart) const;
      [[nodiscard]] int32_t pageStartAfter(int32_t pageStart, int32_t pages) const; // pages may be negative; clamps at 0
  };
  ```
  When the layout is inactive, the class behaves as plain pages of `W = 16 × xZoom`: `pageStartContaining` floors to a multiple of W, `pageEnd = start + W`, and `liveColumns = 16`. Inputs are positions ≥ 0.

- [ ] **Step 1: Write the failing tests.** Use `z = 6` (a sixteenth at tick magnitude 0, where a bar is 96).

```cpp
TEST(BarPageLayout, SevenFourFillsFullPagesFirst) {      // L = 168, z = 6, W = 96
  BarPageLayout l{168, 6};
  CHECK(l.active());  CHECK_EQUAL(168, l.groupLength());
  CHECK_EQUAL(0, l.pageStartContaining(95));  CHECK_EQUAL(96, l.pageStartContaining(100));
  CHECK_EQUAL(96, l.pageStartContaining(167)); CHECK_EQUAL(168, l.pageStartContaining(168));
  CHECK_EQUAL(264, l.pageStartContaining(270));
  CHECK_EQUAL(16, l.liveColumns(0)); CHECK_EQUAL(12, l.liveColumns(96));
  CHECK_EQUAL(16, l.liveColumns(168)); CHECK_EQUAL(12, l.liveColumns(264));
  CHECK_EQUAL(168, l.pageEnd(96));
  CHECK_EQUAL(264, l.pageStartAfter(0, 3)); CHECK_EQUAL(96, l.pageStartAfter(168, -1));
  CHECK_EQUAL(0, l.pageStartAfter(96, -5));
}
TEST(BarPageLayout, FiveFourLeavesFourLiveColumns) {     // L = 120
  BarPageLayout l{120, 6};
  CHECK_EQUAL(4, l.liveColumns(96)); CHECK_EQUAL(120, l.pageEnd(96)); CHECK_EQUAL(216, l.pageStartAfter(120, 1));
}
TEST(BarPageLayout, SevenEightIsOneBarPerPageAtSixteenths) {  // L = 84 < W
  BarPageLayout l{84, 6};
  CHECK_EQUAL(84, l.groupLength()); CHECK_EQUAL(14, l.liveColumns(84)); CHECK_EQUAL(84, l.pageStartContaining(100));
}
TEST(BarPageLayout, SevenEightFitsTwoBarsPerPageAtEighths) {  // z = 12, W = 192
  BarPageLayout l{84, 12};
  CHECK_EQUAL(168, l.groupLength()); CHECK_EQUAL(14, l.liveColumns(0)); CHECK_EQUAL(168, l.pageEnd(0));
}
TEST(BarPageLayout, InactiveWhenBarIsNotWholeColumns) {      // 7/8 at quarter-note zoom
  BarPageLayout l{84, 24};
  CHECK_FALSE(l.active()); CHECK_EQUAL(384, l.pageStartContaining(400)); CHECK_EQUAL(16, l.liveColumns(384));
}
TEST(BarPageLayout, InactiveWithoutTimeSignature) {
  BarPageLayout l{0, 6};
  CHECK_FALSE(l.active()); CHECK_EQUAL(96, l.pageStartContaining(100)); CHECK_EQUAL(192, l.pageEnd(96));
}
TEST(BarPageLayout, FourFourMatchesPlainPagesAtEveryZoom) {
  for (uint32_t z : {3u, 6u, 12u, 24u, 48u}) {
    BarPageLayout l{96, z}; BarPageLayout plain{0, z};
    for (int32_t pos = 0; pos < 96 * 8; pos += 3) {
      int32_t s = l.pageStartContaining(pos);
      CHECK_EQUAL(plain.pageStartContaining(pos), s);
      CHECK_EQUAL(16, l.liveColumns(s));
    }
  }
}
```

- [ ] **Step 2: Run them to see them fail.** `cmake --build build-tests --target UnitTests` should fail to compile: `bar_page_layout.h` not found.

- [ ] **Step 3: Implement `BarPageLayout`.** Rule (from the spec): `W = 16·z`. `G = L` if `L ≥ W`, else `floor(W / L) · L`. Pages start at `g·G + k·W` for `0 ≤ k < ceil(G / W)`. Live columns = `min(W, groupEnd − start) / z`. `pageStartContaining(pos)`: `g = pos / G`, `k = (pos − g·G) / W`. `pageStartAfter` steps with `pageEnd` going forward and `pageStartContaining(start − 1)` going back, stopping at 0.

- [ ] **Step 4: Run the tests to see them pass.** `./build-tests/unit/UnitTests -g BarPageLayout` should report all 7 passing.

- [ ] **Step 5: Commit:** `git add src/deluge/gui/views/bar_page_layout.* tests/unit/bar_page_layout_tests.cpp tests/unit/CMakeLists.txt && git commit -m "Add BarPageLayout: page layout for odd time signatures"`

---

### Task 2: The clip's time signature, saved with the song

**Files:**
- Modify: `src/deluge/model/clip/clip.h`, `src/deluge/model/clip/clip.cpp` (beside `sequenceDirectionMode`: the constructor, `copyBasicsFrom()`, `writeDataToFile()`, `readTagFromFile()`)
- Test: `tests/unit/instruments/song_round_trip_tests.cpp`, which already has `save(Song&)` and `load(std::string&)`

**Interfaces:**
- Produces, on `Clip`:
  ```cpp
  uint8_t timeSignatureBeats = 4;   // 1–32
  uint8_t timeSignatureUnit = 4;    // 2, 4, 8, 16
  [[nodiscard]] uint32_t getTimeSignatureBarLength(Song* song) const; // 0 when 4/4
  ```
- File attributes: `timeSignatureBeats` and `timeSignatureUnit`, written only when the signature isn't 4/4.

- [ ] **Step 1: Write the failing tests** in `song_round_trip_tests.cpp`:
  - `TEST(SongRoundTripTests, AClipsTimeSignatureLoadsBackAsSaved)`: set `synth_clip` to 7/8, save, load. The loaded song's first session clip has `timeSignatureBeats == 7` and `timeSignatureUnit == 8`. The kit clip loads back as 4/4.
  - `TEST(SongRoundTripTests, AFourFourClipWritesNoTimeSignature)`: the saved text doesn't contain `"timeSignature"`.
  - `TEST(SongRoundTripTests, TimeSignatureBarLengthFollowsTheSongsBar)`: with `b = song->getBarLength()`: 4/4 → 0; 7/4 → `7*b/4`; 7/8 → `7*b/8`; 5/16 → `5*b/16`.
- [ ] **Step 2: Run them to see them fail** (compile error: no member `timeSignatureBeats`).
- [ ] **Step 3: Implement.** Add the fields and `getTimeSignatureBarLength`. Copy both fields in `Clip::copyBasicsFrom()`, so clones and auto-overdubs keep the setting. Write and read the attributes next to `sequenceDirection`. On read, values outside the allowed range fall back to 4.
- [ ] **Step 4: Run** `InstrumentTests -g SongRoundTripTests` and check that all pass, including the existing `EveryParameterLoadsBackAsSaved`.
- [ ] **Step 5: Commit:** "Clip: time signature setting, saved with the song"

---

### Task 3: The column mapping uses the layout

**Files:**
- Modify: `src/deluge/gui/views/timeline_view.h/.cpp`, `src/deluge/gui/views/clip_view.h/.cpp`
- Modify: `src/deluge/model/clip/clip.cpp` (`Clip::drawUndefinedArea`, ~line 898) and `src/deluge/gui/views/automation_view.cpp` (`renderUndefinedArea`, ~line 955). Both grey undefined squares only `if (tripletsOnHere && timelineView->supportsTriplets())`; widen to `|| timelineView->getBarPageLayout(xZoom).active()`.
- Test: create `tests/unit/instruments/odd_meter_grid_tests.cpp` and add it to `tests/unit/instruments/CMakeLists.txt`

**Interfaces:**
- Consumes: `BarPageLayout` (Task 1) and `Clip::getTimeSignatureBarLength(Song*)` (Task 2)
- Produces:
  ```cpp
  // TimelineView
  [[nodiscard]] virtual uint32_t getTimeSignatureBarLength() const { return 0; }
  [[nodiscard]] BarPageLayout getBarPageLayout(uint32_t xZoom) const; // inactive when triplets view is on
  // ClipView override: current clip's bar length if getNavSysId()==NAVIGATION_CLIP && supportsTriplets(), else 0
  [[nodiscard]] uint32_t getTimeSignatureBarLength() const override;
  ```
- Mapping when the layout is active. Let `s = pageStartContaining(xScroll)`, `c = liveColumns(s)`, `e = pageEnd(s)`.
  - `getPosFromSquare(sq)`: `s + sq·z` for `sq < c` (negative squares included); `e` for `c ≤ sq < 16`; `e + (sq − 16)·z` for `sq ≥ 16`.
  - `getSquareFromPos(pos)` is its inverse. A position at or past `e` returns `16 + (pos − e)/z`. `rightOnSquare` is true when the position falls exactly on a column start, or exactly on `e`.
  - `isSquareDefined(sq)`: `sq < c || sq >= 16`. Squares ≥ 16 must count as defined, or the loops in `ClipView::getLengthExtendAmount` would never end.
  - Triplets view keeps its existing branch and takes precedence.

- [ ] **Step 1: Write the failing tests** in `TEST_GROUP(OddMeterGrid)`. Each test builds `Instruments world`, calls `setRootUILowLevel(&instrumentClipView)` and `world.song->setCurrentClip(world.synth_clip)`, and sets `z = song->getBarLength()/16` as `xZoom[NAVIGATION_CLIP]`. It ends with `setCurrentClip(nullptr); showNoUI();`.
  - `SevenFourRemainderPageGreysItsLastFourColumns`: 7/4 with `xScroll = 16z`. `isSquareDefined(11)` is true, `isSquareDefined(12)` is false, `isSquareDefined(16)` is true. `getPosFromSquare(12) == 28z`, `getPosFromSquare(16) == 28z`, `getSquareFromPos(28z) == 16`.
  - `AMisalignedScrollShowsThePageContainingIt`: 7/4 with `xScroll = 20z`. `getPosFromSquare(0) == 16z`. (Review Focus 1)
  - `FourFourIsUnchanged`: 4/4 with `xScroll = 16z`. Squares 0..16 map to `16z + sq·z`, and every square is defined.
  - `TripletsViewTakesPrecedence`: 7/4 with `song->tripletsOn = true` and `tripletsLevel = z * 4 / 3`. The results equal those with the clip at 4/4.
  - `WholeColumnsOnlyAtThisZoom`: 7/8 at `xZoom = 4z`. Every square is defined, and `getPosFromSquare(16) == 64z`. (Review Focus 4)
  - `ClipEndAndBarRemainderBothGrey`: 7/4 with `loopLength = 20z` and `xScroll = 16z`. Render the clip's row image through `Clip::drawUndefinedArea(...)` with `&instrumentClipView`. Columns 4..15 are `colours::grey`. With `loopLength = 56z`, columns 0..11 are not forced grey and 12..15 are. (Review Focus 3)
  - `AutomationViewGreysTheRemainderToo`: same setup with `setRootUILowLevel(&automationView)`, and `automationView.renderUndefinedArea(...)` for one column greys 12..15.
  - `PressingAGreyColumnAddsNoNote`: 7/4 with `xScroll = 16z`. `instrumentClipView.editPadAction(...)` on column 13 of a row leaves the row's notes empty. Existing `isSquareDefined` check at instrument_clip_view.cpp:2345.
- [ ] **Step 2: Run them to see them fail.** The time signature has no effect yet, so the 7/4 assertions fail.
- [ ] **Step 3: Implement** the overrides and the mapping branches as specified above.
- [ ] **Step 4: Run** `InstrumentTests -g OddMeterGrid` (all pass), then the whole `InstrumentTests` (no regressions).
- [ ] **Step 5: Commit:** "Grid: lay out odd time signatures bar by bar"

---

### Task 4: Scrolling, zoom and scroll-to-end land on page starts

**Files:**
- Modify: `src/deluge/gui/views/timeline_view.cpp`: the scroll branch of `horizontalEncoderAction`, the zoom branch (the `newScroll` rounding), `zoomToMax()`, `scrollRightToEndOfLengthIfNecessary()` and `scrollLeftIfTooFarRight()`
- Modify: `src/deluge/gui/views/instrument_clip_view.cpp`, `commandTransposeScreen()`: take the screen bounds from `getPosFromSquare(0)` and `getPosFromSquare(kDisplayWidth)` instead of `xScroll + xZoom·16`
- Test: `tests/unit/instruments/odd_meter_grid_tests.cpp`

**Interfaces:**
- Consumes: `getBarPageLayout(xZoom)` and `BarPageLayout::pageStartAfter / pageStartContaining` (Tasks 1 and 3)
- Rule: each site keeps its current code when the layout at the relevant zoom is inactive. When active:
  - The scroll encoder moves to `pageStartAfter(pageStartContaining(xScroll), offset)`, within the existing `getMaxLength()` limit.
  - Zoom: `s = oldLayout.active() ? oldLayout.pageStartContaining(xScroll) : xScroll`, then `newScroll = newLayout.pageStartContaining(s)`.
  - Scroll-to-end: `pageStartContaining(maxLength − 1)`.
  - Scroll-left-if-too-far-right: `pageStartAfter(pageStartContaining(xScroll), −1)`.

- [ ] **Step 1: Write the failing tests** (same setup as Task 3, with 7/4 and `loopLength = 56z`, two bars):
  - `ScrollingStepsThroughBarPages`: starting from `xScroll = 0`, calling `instrumentClipView.horizontalEncoderAction(1)` three times leaves `xScroll` at 16z, 28z and 44z. Calling `-1` returns it to 28z. A fourth `+1` from 44z doesn't move it, because 56z is the clip end. If the runner stops with `Unbuilt firmware function called` (the scroll animation), set `currentUIMode` so `initiateXScroll` isn't reached, or assert on `getBarPageLayout(z).pageStartAfter(...)` together with a test of the encoder's target-calculation helper, if you extract one.
  - `ZoomingInKeepsTheBar`: with `xScroll = 28z`, zoom in to `z/2` through the zoom path (or `zoomToMax` with `loopLength` chosen so the max zoom is `z/2`). `xScroll == 28z`. (Review Focus 2)
  - `ScrollToEndLandsOnTheLastBarsPage`: `scrollRightToEndOfLengthIfNecessary(56z)` from 0 leaves `xScroll == 44z`.
  - `ExtendingLengthFromTheRemainderPageMovesPastTheGrey`: 7/4, `loopLength = 28z`, `xScroll = 16z`. Make one extend step through `ClipView::changeClipLength(1, 28z, action)`. The new length is `29z`. (Review Focus 3)
  - `FourFourScrollIsUnchanged`: 4/4. `+1` from 0 gives `16z`.
- [ ] **Step 2: Run them to see them fail.**
- [ ] **Step 3: Implement** the rule at each site.
- [ ] **Step 4: Run** `InstrumentTests -g OddMeterGrid` and check they all pass.
- [ ] **Step 5: Commit:** "Grid: scroll and zoom by bar pages in odd time signatures"

---

### Task 5: Cross-screen edit repeats once per bar

**Files:**
- Modify: `src/deluge/gui/views/timeline_view.h/.cpp` (new helper), `src/deluge/gui/views/instrument_clip_view.cpp:347`, `src/deluge/gui/views/automation_view.cpp:1461`
- Test: `tests/unit/instruments/odd_meter_grid_tests.cpp`

**Interfaces:**
- Produces: `[[nodiscard]] uint32_t TimelineView::getCrossScreenEditLevel() const`. It returns `getBarPageLayout(xZoom).groupLength()` when the layout is active, else `xZoom × kDisplayWidth`. Both call sites assign it to `wrapEditLevel`.

- [ ] **Step 1: Write the failing tests:**
  - `CrossScreenRepeatsPerBar`: 7/4 at 16ths gives `getCrossScreenEditLevel() == 28z`. 7/8 at eighths gives `28z`, two bars per page. 4/4 gives `16z`.
  - `ANoteOnBeatOneRepeatsOnEveryBar`: 7/4 with `loopLength = 70z` (2.5 bars). Set `wrapEditing = true` and `wrapEditLevel = getCrossScreenEditLevel()`. Call `NoteRow::addCorrespondingNotes(0, z, 100, modelStackWithNoteRow, false, nullptr)` on a synth note row. Notes are at `0, 28z, 56z` and nowhere else. (Review Focus 5)
- [ ] **Step 2: Run them to see them fail.**
- [ ] **Step 3: Implement** the helper and use it at both call sites.
- [ ] **Step 4: Run** `InstrumentTests -g OddMeterGrid` and check they all pass.
- [ ] **Step 5: Commit:** "Cross-screen edit repeats once per bar in odd time signatures"

---

### Task 6: The menu

**Files:**
- Create: `src/deluge/gui/menu_item/time_signature.h` with `class Beats final : public Integer` (range 1–32) and `class BeatUnit final : public Selection` (options "2", "4", "8", "16"), in `namespace deluge::gui::menu_item::time_signature`. Both read and write `getCurrentClip()`.
- Modify: `src/deluge/gui/ui/menus.cpp`. Define `time_signature::Beats timeSignatureBeatsMenu{STRING_FOR_BEATS}`, `time_signature::BeatUnit timeSignatureUnitMenu{STRING_FOR_BEAT_UNIT}`, and `Submenu timeSignatureMenu{STRING_FOR_TIME_SIGNATURE, {&timeSignatureBeatsMenu, &timeSignatureUnitMenu}}`. Insert `&timeSignatureMenu` right after `&sequenceDirectionMenu` in `soundEditorRootMenu`, `soundEditorRootMenuDrum`, `soundEditorRootMenuMIDIOrCV`, `soundEditorRootMenuMidiDrum` and `soundEditorRootMenuGateDrum`, and append it to `soundEditorRootMenuKitGlobalFX`. Leave out `noteRowEditorRootMenu` (a per-row editor) and the fixed-size horizontal grid at menus.cpp:2020.
- Modify: `src/deluge/gui/l10n/strings.h`, `english.json` ("Time signature", "Beats", "Beat unit"), `seven_segment.json` ("TIME SIG", "BEATS", "UNIT")
- Test: `tests/unit/instruments/odd_meter_grid_tests.cpp`

**Interfaces:**
- Consumes: `Clip::timeSignatureBeats` and `Clip::timeSignatureUnit` (Task 2)

- [ ] **Step 1: Write the failing test** `TheMenuSetsTheClipsTimeSignature`. Use the pattern from `APatchCableRecreatedFromItsMenuHasThePolarityItShows`: on the synth clip, `beginSession`, then `setValue(7)` and `writeCurrentValue()` on Beats. On BeatUnit, `setValue(2)` (index of "8") and `writeCurrentValue()`. The clip is then 7/8, and `readCurrentValue()` shows 7 and index 2. Also check that `getMaxValue() == 32` and `getMinValue() == 1`.
- [ ] **Step 2: Run it to see it fail** (compile error).
- [ ] **Step 3: Implement** the menu items, the strings and the menu wiring. After writing, call `uiNeedsRendering(getRootUI()...)` the way other clip-level items do, so the grid redraws on exit.
- [ ] **Step 4: Run the full suite:** `cmake --build build-tests && ctest --test-dir build-tests --output-on-failure`. Everything should pass.
- [ ] **Step 5: Build the firmware once** (`./dbt build release`, or whatever `docs/dev/getting_started.md` says) to catch ARM-only compile errors. If the toolchain can't be fetched here, say so in the hand-off rather than skipping it silently.
- [ ] **Step 6: Commit:** "Menu: per-clip time signature"
