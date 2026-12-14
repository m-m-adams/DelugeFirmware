# Odd Time Signature Grid Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give each section a time signature, with an optional per-clip override, and lay the clip grid out so every bar starts at the left edge of a page, with leftover columns greyed out.

**Architecture:** A value type, `TimeSignature` (beats, unit, optional beat groups), lives on `Section`. A clip can also hold an optional override. `Clip::getEffectiveTimeSignature()` resolves the override first, then the section. A pure function turns a time signature and a zoom level into page *segments*. `BarPageLayout` answers page questions from those segments. `TimelineView`'s column mapping uses the layout the way it already uses triplets view, and it treats the stored scroll as "the page containing it". Grouping is supported everywhere below the menu, so adding it later is a menu item. The menu edits a *target* time signature, so a later section-pad gesture (layer B) only adds the gesture.

**Tech Stack:** C++23 firmware (`src/deluge`). CppUTest in `tests/unit` (`UnitTests`, pure code) and `tests/unit/instruments` (`InstrumentTests`, the real firmware built for the host).

**Spec:** `docs/superpowers/specs/2026-12-14-odd-time-signature-grid-design.md`

## Global Constraints

- 4/4 without grouping (the default) must look and behave exactly as today. Every new path is gated on the layout being active, and the default value is never written to file.
- The layout is active only in clip navigation (`getNavSysId() == NAVIGATION_CLIP`), in views where `supportsTriplets()` is true, when triplets view is off, and when every segment boundary is a whole number of columns.
- Arranger view, session view and audio clip view are unchanged.
- Beats range from 1 to 32. The unit is 2, 4, 8 or 16. There are up to 16 groups, and they must sum to the beats. Bar length in ticks = `beats × song.getBarLength() / unit`.
- The file form is one attribute, `timeSignature="7/4"`, or `"7/4:3+4"` with grouping. It appears on a section (when not default) and on a clip (only when it has an override). If it's missing or invalid, the section is 4/4 or the clip follows its section.
- Changes to the setting are not recorded in undo. A section's time signature moves with the section when sections are reordered.
- Don't edit `g_english.cpp` or `g_seven_segment.cpp`: they're generated (`src/deluge/gui/l10n/README.md`).

## Build & test commands

- `build-tests/` is already configured (`cmake -B build-tests -S tests -G Ninja`). The 32-bit build needs `gcc-multilib`, which is installed in this session.
- Pure tests: `cmake --build build-tests --target UnitTests && ./build-tests/unit/UnitTests -g TimeSignature -g BarPageLayout`
- Firmware tests: `cmake --build build-tests --target InstrumentTests && ./build-tests/unit/instruments/InstrumentTests -g OddMeterGrid`. The baseline is 21 tests, all passing.
- Before the last commit, run everything: `cmake --build build-tests && ctest --test-dir build-tests --output-on-failure`

## Review Focus

1. **Switching between clips in different meters** with the song-wide scroll left mid-bar. The grid shows the page that contains that scroll, aligned to the bar. Pinned in Task 4.
2. **Zooming on bar 2's remainder page.** You stay in the same bar. Pinned in Task 5.
3. **A clip that ends mid-page, or a zoom where the bar isn't whole columns.** Columns past the clip end are grey as today. At an incompatible zoom, the layout falls back to plain pages. Pinned in Tasks 2 and 4.
4. **A clip moved to another section, or into the arrangement.** It follows the new section, unless it has an override. A clip copied into the arrangement keeps its meter. Pinned in Task 3.
5. **Editing the section from one clip's menu.** Every clip in that section changes; a clip with an override doesn't. Pinned in Task 7.

---

### Task 1: `TimeSignature` value type

**Files:**
- Create: `src/deluge/model/time_signature.h`, `src/deluge/model/time_signature.cpp`
- Modify: `tests/unit/CMakeLists.txt`: add the `.cpp` to `deluge_SOURCES` and `time_signature_tests.cpp` to `UnitTests`
- Test: `tests/unit/time_signature_tests.cpp`

**Interfaces (produces):**
```cpp
constexpr int32_t kMaxTimeSignatureGroups = 16;
struct TimeSignature {
    uint8_t beats = 4;
    uint8_t unit = 4;
    uint8_t numGroups = 0;                                  // 0 = no grouping
    std::array<uint8_t, kMaxTimeSignatureGroups> groups{};  // beats per group
    [[nodiscard]] bool isDefault() const;                   // 4/4, no groups
    [[nodiscard]] bool isValid() const;                     // ranges; groups sum to beats
    [[nodiscard]] uint32_t barLength(uint32_t fourFourBarLength) const;
    [[nodiscard]] uint32_t groupLength(int32_t i, uint32_t fourFourBarLength) const;
    // Writes "7/4" or "7/4:3+4"; returns chars written (excl. NUL)
    size_t toString(char* buffer, size_t size) const;
    static std::optional<TimeSignature> parse(std::string_view text); // nullopt if invalid
    bool operator==(const TimeSignature&) const = default;
};
```

- [ ] **Step 1: Write the failing tests** (`TEST_GROUP(TimeSignature)`):
  - `DefaultIsFourFour`: `TimeSignature{}.isDefault()` and `barLength(96) == 96`.
  - `BarLengthScalesWithUnit`: 7/4 → 168, 7/8 → 84, 5/16 → 30, 3/2 → 144 (with `fourFourBarLength` 96).
  - `RoundTripsThroughText`: "7/4", "7/8:2+2+3" and "13/16:3+3+3+4" each `parse` then `toString` back to the same text.
  - `RejectsInvalidText`: `parse` returns nullopt for "0/4", "33/4", "7/3", "7/4:3+3", "7/4:", "x" and "7/4:1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1+1" (17 groups).
  - `GroupLengths`: in 7/4:3+4, `groupLength(0, 96) == 72` and `groupLength(1, 96) == 96`.
- [ ] **Step 2: Run them to see them fail** (header not found).
- [ ] **Step 3: Implement** in `namespace deluge::model` (or wherever `model/` headers put free types; follow the neighbours). Parse without exceptions or heap use.
- [ ] **Step 4: Run** `UnitTests -g TimeSignature` and check all pass.
- [ ] **Step 5: Commit:** "Add TimeSignature value type with beat grouping"

---

### Task 2: Page segments and `BarPageLayout`

**Files:**
- Create: `src/deluge/gui/views/bar_page_layout.h`, `src/deluge/gui/views/bar_page_layout.cpp`
- Modify: `tests/unit/CMakeLists.txt` (source and `bar_page_layout_tests.cpp`)
- Test: `tests/unit/bar_page_layout_tests.cpp`

**Interfaces:**
- Consumes: `TimeSignature` (Task 1)
- Produces, in `namespace deluge::gui`:
```cpp
struct PageSegments {             // one period of the layout
    int32_t count = 0;            // 0 = layout inactive
    std::array<int32_t, kMaxTimeSignatureGroups> lengths{};  // ticks
};
// The rule in the spec's "Layout rule": packing whole bars if L <= W, otherwise
// greedy packing of groups (or one segment when ungrouped). count = 0 when
// signature.isDefault() or when any boundary isn't a multiple of xZoom.
PageSegments pageSegmentsFor(const TimeSignature& signature, uint32_t fourFourBarLength, uint32_t xZoom);

class BarPageLayout {
public:
    BarPageLayout(const PageSegments& segments, uint32_t xZoom);
    [[nodiscard]] bool active() const;
    [[nodiscard]] int32_t period() const;                     // active only
    [[nodiscard]] int32_t pageStartContaining(int32_t pos) const;
    [[nodiscard]] int32_t pageEnd(int32_t pageStart) const;   // == next page start
    [[nodiscard]] int32_t liveColumns(int32_t pageStart) const;
    [[nodiscard]] int32_t pageStartAfter(int32_t pageStart, int32_t pages) const; // clamps at 0
};
```
  When inactive, the layout behaves as plain pages of `W = 16·xZoom`. Inputs are positions ≥ 0.

- [ ] **Step 1: Write the failing tests** (with `z = 6`, a sixteenth when a 4/4 bar is 96; a helper `layout(text, z)` parses and builds):
  - `SevenFourFillsFullPagesFirst`: 7/4 gives page starts 0, 96, 168, 264. Live columns are 16, 12, 16, 12. `pageStartContaining(167) == 96` and `(168) == 168`. `pageStartAfter(0, 3) == 264`, `pageStartAfter(168, -1) == 96`, `pageStartAfter(96, -5) == 0`. `period() == 168`.
  - `FiveFourLeavesFourLiveColumns`: 5/4 gives `liveColumns(96) == 4` and `pageEnd(96) == 120`.
  - `SevenEightPacksWholeBars`: at z=6, 7/8 gives 14 live columns with `period == 84`. At z=12, `period == 168`, with 14 live columns (2 bars).
  - `GroupingSetsPageBreaks`: 7/4:3+4 gives pages 0 (12 live) and 72 (16 live). 7/4:4+3 gives 0 (16) and 96 (12). 7/4:2+2+3 gives 0 (16) and 96 (12). 9/4:3+3+3 gives 0 (12), 72 (12), 144 (12). 7/8:2+2+3 at z=6 behaves the same as ungrouped 7/8.
  - `InactiveWhenNotWholeColumns`: 7/8 at z=24 is inactive and `pageStartContaining(400) == 384`. 7/4:3+4 at z=48 is inactive (the bar, 168, isn't a multiple of 48).
  - `FourFourIsPlainPagesAtEveryZoom`: for z in {3, 6, 12, 24, 48}, the default is inactive, and 4/4:2+2 has `pageStartContaining` equal to plain pages at every position.
- [ ] **Step 2: Run them to see them fail.**
- [ ] **Step 3: Implement.** `pageStartContaining`: `g = pos / P`, walk the segments to the one containing `pos − g·P`, then step by `W` inside it.
- [ ] **Step 4: Run** `UnitTests -g BarPageLayout` and check all pass.
- [ ] **Step 5: Commit:** "Add BarPageLayout: bar-aligned pages built from segments"

---

### Task 3: Section and clip storage, resolution, save and load

**Files:**
- Modify: `src/deluge/model/song/song.h` (`Section`) and `song.cpp` (sections write/read, ~lines 1329 and 1960)
- Modify: `src/deluge/model/clip/clip.h/.cpp` (field, `copyBasicsFrom()`, `writeDataToFile()`, `readTagFromFile()`, new helpers)
- Modify the arrangement copy sites to use `detachFromSection`: `model/song/song.cpp:~5601`, `model/output.cpp:~470`, `model/clip/audio_clip.cpp:~978`, `model/clip/clip.cpp:~1133` and `playback/mode/arrangement.cpp:~528`. Leave `song.cpp:~2184` (a fix-up after load), `session_view.cpp:~1180` (temporary, restored at ~1205) and `arranger_view.cpp:~1697` (a brand-new clip) as plain assignments.
- Test: `tests/unit/instruments/song_round_trip_tests.cpp` and new `tests/unit/instruments/odd_meter_grid_tests.cpp` (add to the instruments `CMakeLists.txt`)

**Interfaces:**
- Consumes: `TimeSignature` (Task 1)
- Produces:
```cpp
// Section
TimeSignature timeSignature;                       // default 4/4
// Clip
std::optional<TimeSignature> timeSignatureOverride;
[[nodiscard]] const TimeSignature& getEffectiveTimeSignature(const Song& song) const;
// override, else song.sections[section] when section < kMaxNumSections, else the default
void detachFromSection(Song& song);  // copies the effective signature into the override if none is set, then section = 255
```

- [ ] **Step 1: Write the failing tests:**
  - `SongRoundTripTests.TimeSignaturesLoadBackAsSaved`: section 1 is `7/8:2+2+3`, the kit clip is in section 1, and the synth clip has a `5/4` override. Save, then load. Section 1, the synth's override and the kit clip's effective signature all match. Section 0 is the default, and the kit clip has no override.
  - `SongRoundTripTests.DefaultsWriteNoTimeSignature`: in a fresh `Instruments` world, the saved text contains no `"timeSignature"`.
  - `OddMeterGrid.AClipFollowsItsSection`: section 2 is 7/4. Moving the synth clip into section 2 makes its effective signature 7/4. Setting a 5/4 override makes it 5/4. Moving it back to section 0 leaves it 5/4.
  - `OddMeterGrid.SectionReorderCarriesTheSignature`: after `ConsequenceSectionReorder::swapSections(song, 0, 1)`, the clips formerly in section 0 still resolve to the time signature section 0 had.
  - `OddMeterGrid.ACopyIntoTheArrangementKeepsItsMeter`: in section 1 (7/4), `detachFromSection` gives the clip a 7/4 override and section 255. A clip that already had an override keeps it.
- [ ] **Step 2: Run them to see them fail.**
- [ ] **Step 3: Implement.** Write `timeSignature` on a section only when it isn't the default, and on a clip only when it has an override, using `toString` into a small stack buffer. Read with `parse`. Copy the override in `Clip::copyBasicsFrom()`.
- [ ] **Step 4: Run** `InstrumentTests` and check all pass, including the existing round-trip test.
- [ ] **Step 5: Commit:** "Time signature per section with per-clip override, saved with the song"

---

### Task 4: The column mapping uses the layout

**Files:**
- Modify: `src/deluge/gui/views/timeline_view.h/.cpp`, `src/deluge/gui/views/clip_view.h/.cpp`
- Modify: `src/deluge/model/clip/clip.cpp` (`drawUndefinedArea`, ~line 898) and `src/deluge/gui/views/automation_view.cpp` (`renderUndefinedArea`, ~line 955). Both grey undefined squares only `if (tripletsOnHere && supportsTriplets())`; widen to `|| timelineView->getBarPageLayout(xZoom).active()`.
- Test: `tests/unit/instruments/odd_meter_grid_tests.cpp`

**Interfaces:**
- Consumes: `pageSegmentsFor` and `BarPageLayout` (Task 2), and `getEffectiveTimeSignature` (Task 3)
- Produces:
```cpp
// TimelineView
[[nodiscard]] virtual const TimeSignature* getLayoutTimeSignature() const { return nullptr; }
[[nodiscard]] BarPageLayout getBarPageLayout(uint32_t xZoom) const; // inactive if nullptr or in triplets view
// ClipView override: &getCurrentClip()->getEffectiveTimeSignature(*currentSong)
//   when getNavSysId()==NAVIGATION_CLIP && supportsTriplets(), else nullptr
```
- Mapping when the layout is active. Let `s = pageStartContaining(xScroll)`, `c = liveColumns(s)`, `e = pageEnd(s)`.
  - `getPosFromSquare(sq)` is `s + sq·z` for `sq < c` (negative squares included), `e` for `c ≤ sq < 16`, and `e + (sq − 16)·z` for `sq ≥ 16`.
  - `getSquareFromPos(pos)` is its inverse: a position at or past `e` returns `16 + (pos − e)/z`. `rightOnSquare` is true on a column start or exactly on `e`.
  - `isSquareDefined(sq)` is `sq < c || sq >= 16`. Squares ≥ 16 must count as defined, or the loops in `ClipView::getLengthExtendAmount` would never end.
  - The triplets branch stays first and takes precedence.

- [ ] **Step 1: Write the failing tests.** Setup for each: an `Instruments world`, `setRootUILowLevel(&instrumentClipView)`, `setCurrentClip(synth_clip)`, and `z = song->getBarLength()/16` as `xZoom[NAVIGATION_CLIP]`. The time signature is set through section 0 unless the test says otherwise. Each test ends with `setCurrentClip(nullptr); showNoUI();`.
  - `SevenFourRemainderPageGreysItsLastFourColumns`: with `xScroll = 16z`, `isSquareDefined` is true at 11, false at 12 and true at 16. `getPosFromSquare(12) == getPosFromSquare(16) == 28z`, and `getSquareFromPos(28z) == 16`.
  - `GroupingDrivesTheGrid`: 7/4:3+4 with `xScroll = 0` has 12 live columns, and `getPosFromSquare(16) == 12z`.
  - `AMisalignedScrollShowsThePageContainingIt`: 7/4 with `xScroll = 20z` gives `getPosFromSquare(0) == 16z`. Switching `currentClip` to a 4/4 kit clip with the same scroll gives `getPosFromSquare(0) == 16z` and every square defined. (Review Focus 1)
  - `TripletsViewTakesPrecedence`: 7/4 with `tripletsOn` and `tripletsLevel = z*4/3` gives the same results as 4/4.
  - `WholeColumnsOnlyAtThisZoom`: 7/8 at `xZoom = 4z` has every square defined and `getPosFromSquare(16) == 64z`. (Review Focus 3)
  - `ClipEndAndBarRemainderBothGrey`: 7/4, `xScroll = 16z`. With `loopLength = 20z`, `Clip::drawUndefinedArea` greys columns 4–15. With `loopLength = 56z`, it greys only 12–15. (Review Focus 3)
  - `AutomationViewGreysTheRemainderToo`: the same, through `automationView.renderUndefinedArea`, with `setRootUILowLevel(&automationView)`.
  - `PressingAGreyColumnAddsNoNote`: `instrumentClipView.editPadAction` on column 13 with `xScroll = 16z` adds no note (the existing check at instrument_clip_view.cpp:~2345).
- [ ] **Step 2: Run them to see them fail.**
- [ ] **Step 3: Implement** the overrides, the mapping branches and the two undefined-area conditions.
- [ ] **Step 4: Run** `InstrumentTests` and check all pass.
- [ ] **Step 5: Commit:** "Grid: lay out odd time signatures bar by bar"

---

### Task 5: Scrolling, zoom and scroll-to-end land on page starts

**Files:**
- Modify: `src/deluge/gui/views/timeline_view.cpp`: the scroll branch of `horizontalEncoderAction`, the zoom branch's `newScroll`, `zoomToMax()`, `scrollRightToEndOfLengthIfNecessary()` and `scrollLeftIfTooFarRight()`
- Modify: `src/deluge/gui/views/instrument_clip_view.cpp`, `commandTransposeScreen()` (~6770): take the screen bounds from `getPosFromSquare(0)` and `getPosFromSquare(kDisplayWidth)`
- Test: `tests/unit/instruments/odd_meter_grid_tests.cpp`

**Interfaces:**
- Consumes: `getBarPageLayout(xZoom)`, `pageStartAfter` and `pageStartContaining` (Tasks 2 and 4)
- Rule: when the relevant layout is inactive, each site keeps its current code unchanged. When it's active:
  - The scroll encoder moves to `pageStartAfter(pageStartContaining(xScroll), offset)`, within the existing `getMaxLength()` limit.
  - Zoom: `s = oldLayout.active() ? oldLayout.pageStartContaining(xScroll) : xScroll`, then `newScroll = newLayout.pageStartContaining(s)`.
  - Scroll-to-end goes to `pageStartContaining(maxLength − 1)`.
  - Scroll-left-if-too-far-right goes to `pageStartAfter(pageStartContaining(xScroll), −1)`.

- [ ] **Step 1: Write the failing tests** (Task 4's setup, 7/4, `loopLength = 56z`):
  - `ScrollingStepsThroughBarPages`: `horizontalEncoderAction(1)` ×3 from 0 gives `xScroll` 16z, 28z, 44z. Then `-1` gives 28z. A `+1` from 44z stays at 44z. If the runner stops with `Unbuilt firmware function called` in the scroll animation, extract the target computation into `int32_t TimelineView::getScrollTargetForPages(int32_t offset)` and test that instead, leaving the encoder calling it.
  - `ZoomingInKeepsTheBar`: from `xScroll = 28z`, zooming to `z/2` (via `zoomToMax` with a `loopLength` whose max zoom is `z/2`, or the zoom branch) leaves `xScroll == 28z`. (Review Focus 2)
  - `ScrollToEndLandsOnTheLastBarsPage`: `scrollRightToEndOfLengthIfNecessary(56z)` from 0 leaves `xScroll == 44z`.
  - `ExtendingLengthFromTheRemainderPage`: with `loopLength = 28z` and `xScroll = 16z`, one `changeClipLength(1, 28z, action)` gives `29z`.
  - `FourFourScrollIsUnchanged`: `+1` from 0 gives 16z.
- [ ] **Step 2: Run them to see them fail.**
- [ ] **Step 3: Implement** the rule at each site.
- [ ] **Step 4: Run** `InstrumentTests` and check all pass.
- [ ] **Step 5: Commit:** "Grid: scroll and zoom by bar pages"

---

### Task 6: Cross-screen edit repeats once per bar

**Files:**
- Modify: `src/deluge/gui/views/timeline_view.h/.cpp`, `instrument_clip_view.cpp:~347` and `automation_view.cpp:~1461`
- Test: `tests/unit/instruments/odd_meter_grid_tests.cpp`

**Interfaces:**
- Produces: `[[nodiscard]] uint32_t TimelineView::getCrossScreenEditLevel() const`. It returns `getBarPageLayout(xZoom).period()` when the layout is active, else `xZoom × kDisplayWidth`. Both sites assign it to `wrapEditLevel`.

- [ ] **Step 1: Write the failing tests:**
  - `CrossScreenRepeatsPerBar`: 7/4 at 16ths gives 28z. 7/4:3+4 gives 28z. 7/8 at eighths gives 28z (two bars on a page). 4/4 gives 16z.
  - `ANoteOnBeatOneRepeatsOnEveryBar`: 7/4 with `loopLength = 70z`, `wrapEditing = true` and `wrapEditLevel = getCrossScreenEditLevel()`. `NoteRow::addCorrespondingNotes(0, z, 100, rowStack, false, nullptr)` leaves notes at exactly 0, 28z and 56z.
- [ ] **Step 2: Run them to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `InstrumentTests` and check all pass.
- [ ] **Step 5: Commit:** "Cross-screen edit repeats once per bar"

---

### Task 7: The menu (layer A), built for layer B

**Files:**
- Create: `src/deluge/gui/menu_item/time_signature.h/.cpp` in `namespace deluge::gui::menu_item::time_signature`
- Modify: `src/deluge/gui/ui/menus.cpp`, and `src/deluge/gui/l10n/strings.h`, `english.json` and `seven_segment.json`
- Test: `tests/unit/instruments/odd_meter_grid_tests.cpp`

**Interfaces:**
- Consumes: `Section::timeSignature`, `Clip::timeSignatureOverride` and `getEffectiveTimeSignature` (Task 3)
- Produces:
```cpp
// What the Beats / Unit items edit. Layer A: the current clip's override if set, else its section's.
// Layer B (later) sets a section target before opening the menu.
class EditTarget {
public:
    static TimeSignature* get();            // nullptr only with no current clip; an arrangement-only
                                            // clip without an override gets a default one first
    static void setSection(int32_t section); // layer B hook; -1 = follow the current clip (default)
};
class Follows final : public Selection;  // options: "Section N" (N = clip->section + 1), "This clip";
                                         // not relevant for arrangement-only clips (always "This clip")
                                         // → "This clip" copies the effective signature into the override;
                                         //   "Section" clears the override
class Beats final : public Integer;      // 1–32. Writing clears groups whose sum no longer matches.
class Unit final : public Selection;     // "2", "4", "8", "16"
```
  Menu tree: `Submenu timeSignatureMenu{STRING_FOR_TIME_SIGNATURE, {&timeSignatureFollowsMenu, &timeSignatureBeatsMenu, &timeSignatureUnitMenu}}`. Insert it right after `&sequenceDirectionMenu` in `soundEditorRootMenu`, `soundEditorRootMenuDrum`, `soundEditorRootMenuMIDIOrCV`, `soundEditorRootMenuMidiDrum` and `soundEditorRootMenuGateDrum`, and append it to `soundEditorRootMenuKitGlobalFX`. Leave out `noteRowEditorRootMenu` and the fixed grid at menus.cpp:~2020. Strings: "Time signature" / "TIME SIG", "Follows" / "FOLLOWS", "This clip" / "CLIP", "Section" / "SECT", "Beats" / "BEATS", "Beat unit" / "UNIT".

- [ ] **Step 1: Write the failing tests**, following `APatchCableRecreatedFromItsMenuHasThePolarityItShows` (in `instrument_input_tests.cpp`):
  - `EditingFollowsSectionChangesEveryClipInIt`: the synth and kit clips are both in section 0. On the synth, `Beats` is set to 7 and `Unit` to index 2 ("8"). Section 0 becomes 7/8, the kit clip resolves to 7/8, and the synth has no override. (Review Focus 5)
  - `ThisClipCopiesThenDiverges`: section 0 is 7/4. Setting `Follows` to "This clip" gives the synth a 7/4 override. Setting Beats to 5 makes the synth 5/4, while section 0 stays 7/4. Setting `Follows` back to "Section" clears the override.
  - `BeatsDropsGroupingThatNoLongerFits`: section 0 is 7/4:3+4. Setting Beats to 5 gives 5/4 with no grouping.
  - `TheLayerBTargetEditsTheSection`: `EditTarget::setSection(3)`, then Beats is set to 9. Section 3 is 9/4 and the current clip is unchanged. Afterwards `setSection(-1)`.
- [ ] **Step 2: Run them to see them fail** (compile error).
- [ ] **Step 3: Implement.** After a write, request a re-render of the root UI the way other clip-level items do.
- [ ] **Step 4: Run the full suite:** `cmake --build build-tests && ctest --test-dir build-tests --output-on-failure`. Everything should pass.
- [ ] **Step 5: Build the firmware once** (per `docs/dev/getting_started.md`, e.g. `./dbt build release`) to catch ARM-only errors. If the toolchain can't be fetched here, say so in the hand-off.
- [ ] **Step 6: Commit:** "Menu: time signature per section, with per-clip override"
