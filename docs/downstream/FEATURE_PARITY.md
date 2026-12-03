# CrossInk feature parity

Target: bring the selected CrossInk features, including reviewed RC updates, into
this CrossPoint-based fork for
the Xteink X4 Pro. Preserve CrossPoint's EPUB engine, plugin/protected-book
interfaces, and current book-cache identities. Neither a source import nor a
successful build alone establishes device-level feature parity.

Source revisions:

- CrossPoint stable base: `42d58daaabcf469a2e5e1ba871714fb9dcf51d29` (2.0.0).
- This candidate excludes CrossPoint development merge `6bea3810`; the original branch preserves it.
- Original CrossInk reference: `9914146eeae7b46b300f475a16c32426fc02ec1f` (v1.6.1).
- CrossInk RC comparison: `0b939f41ec22c0d647a5c65ec5126141cbe7e565` (v2.0.0-rc3). The preceding settings inventory used `959e3d1575cf1cf49475c4c4546e49adadf4d477` (RC2).
- Current CrossInk parity reference: `2cdd6117` (v2.0.0).
- Development SDK: `de19f154ef0963879592f3baf6da68606122797c` (CrossPoint 2.1.0rc). Test86 uses `5e94fe74`. The [page-turn comparison](READING_PERFORMANCE.md#crosspoint-210rc-comparison) records the host results and pending device check.

CrossInk RC2 was released November 12. Selected behavior and the 157-key settings
inventory have been compared and checked; see [the RC2 audit](RC2_AUDIT.md).
The [November 23 release check](UPSTREAM_STRATEGY.md) starts the RC3 comparison
using CrossPoint 2.0.0 and its existing SDK pin.

### Next device candidate

- [x] Build the personal X4 Pro firmware with the 2.1.0rc display SDK and exercise repeat text turns on all three controller families.
- [x] Adapt the catalog transport to preserve authentication challenges and redirect information. Exercise direct and redirected responses through the firmware adapter.
- [x] Reuse a PSRAM plane for text and compatible image pages on the UC controllers. Verify the two-draw and low-memory strip paths.
- [x] Keep the reader awake after two failed SD flushes. Host tests cover retry, the sleep error message, return to Home, and rejected power-button wake.
- [x] Correct exFAT directory checksums at the overflowing seed. Host sanitizer checks compare every 16-bit seed for primary and secondary entries.
- [x] Preserve independent `.bak` siblings. The X4 Pro SDK reads the named file and publishes to the named destination. Host cases cover EPUBs, plugin keys, the outbox, and reading state. Generic replacement retains the 2.0.0 interruption window between removing the destination and renaming the staged file.
- [x] Preserve undelivered plugin events across restart and a new append. FAT and exFAT tests interrupt multi-sector writes, check on-card bytes after remount, and exercise a collision between two plugin paths. Of 130 simulated interruptions, 126 recovered automatically. Four torn exFAT directory entries stopped queue access with the pending bytes intact.
- [x] Rebuild both X4 Pro profiles, run the cumulative checks, close the independent review findings, and verify the test87 image and rollback.
- [x] Package test88 after cumulative reader, dictionary, layout, and input review. Both X4 Pro builds and both host suites passed.
- [x] Buffer EPUB directory scans for stylesheet discovery and large-book indexing in the development branch. A ZIP fixture with 400 chapter files needed 63 reads for chapter sizes, down from 3,600. First-open timing on the X4 Pro is pending. [Measurements](READING_PERFORMANCE.md#reading-the-zip-directory-during-book-opening)
- [ ] Check text settling, illustrated ruling, single-word clipping, percentage jumps, and sleep/wake on the reader. [Test88 device checklist](NEXT_DEVICE_QA.md#test88-on-the-x4-pro)

## Selected first-release scope: current source snapshot

The table records local implementation and feature-specific evidence. Chad
confirmed clipping and Saved Items on clipfix2, and progress, bookmarks, and
clippings across a move on [test62](STATEFUL_BOOK_MOVES.md). Test65 at `2b42d6dd` combines the reviewed
test64 deletion flow with the CrossInk RC3 navigation and WebDAV fixes.
Both X4 Pro builds, all 2,471 host checks, and the targeted reviews passed.
The card copy at `zDev/RC365.BIN`, the navigation test EPUB, and the test62
rollback were verified by SHA-256. The reader later moved directly from test62 to test70. Earlier cumulative reviews are in
[the test59 candidate record](CUMULATIVE_CANDIDATE.md).

Test68 at `0a8a1bb0` packaged the test67 Saved Items startup fix, CrossInk
reading-history imports, image and grayscale rendering, native bookmark
recovery, and individual imported bookmark deletion.

Test69 at `24bdb7d1` combines that package with exact line spacing, RC3 book
settings, render timing, and lower SD read volume for illustrated pages and
EPUB metadata. The two X4 Pro builds, all 2,531 enabled host checks, four
review axes, and firmware and fixture checksums passed. The local
`POLISH69.BIN` packet has two disposable EPUBs and test65 rollback.

Test70 at `8959351d` adds per-book dictionary preservation on completion moves,
read-only Library completion filtering, File Browser statistics, EPUB drop-cap
fixes, and batched image writes. Both X4 Pro profiles and all 2,542 enabled host
checks passed. Four review axes cleared the candidate after correcting a dialog
render race. The local `READER70.BIN` packet includes test65 rollback, two
disposable EPUBs, and a five-minute device check. Version-3 completion moves
must finish or recover before rollback. Chad asked to test the cumulative
test70 build directly from test62. The card image, rollback and four fixture
files match the package hashes. A Wi-Fi snapshot verified 488 readable state
files before staging. It excludes protected credentials, hidden filenames,
and generated per-book caches.

The X4 Pro reported test70 over Wi-Fi. The library completed its reader check
with zero deletion events. The disposable-book deletion and restore remain open.
Test71, its test70 rollback, and the divider and clipping fixture were verified
on the card after a fresh backup of 494 readable state files. The [current device checklist](NEXT_DEVICE_QA.md) covers the latest packaged build.

The latest packaged X4 Pro firmware is [test88](CUMULATIVE_CANDIDATE.md#test88-reading-layout-clipping-and-dictionaries). It includes the test87 display changes, expanded dictionaries, ruled pages, text darkness, and book-percentage navigation. All 28 selected feature cores are built. Hardware
acceptance remains open. A renamed book restored from the library can
still return to a different path on the card, while the saved position
stays under the original reader path.

The test70 release check verified the pins against GitHub Releases and Git tags.
See [CrossPoint 2.0.0](https://github.com/crosspoint-reader/crosspoint-reader/releases/tag/2.0.0)
and [CrossInk RC3](https://github.com/uxjulia/CrossInk/releases/tag/v2.0.0-rc3).

| Choice | Current state |
| --- | --- |
| A1 Custom top and bottom bars | Built, including full-width filled progress bars and book/section time-left. Test2 bars were checked on the reader; later changes need device checks. RC2 centering, separators, hidden-bar state, per-bar battery styles, and chapter percentage are now built, with native controls and compatible imports. Temporary edge-tap hiding/restoration is now implemented for EPUB and native XTC placements; Small/Medium/Large custom-bar text sizes and their imports are built; XTC now supports all four placements and legacy top-layout compatibility in both 1-bit and 2-bit rendering. See [RC2 bars](RC2_READER_BARS.md). |
| A2 Button remapping and shortcuts | Built for the selected X4 Pro inputs: side tap/hold and orientation handling, Power tap/hold, Power+Up, Up+Down, and Home tap/hold/double-tap. The [RC catalog audit](RC_SHORTCUT_AUDIT.md) covers mappings and ownership. Actions retain their hardware, format, and experimental-feature gates. Device acceptance remains. |
| A3 Touch gestures and Quick Lock | Built; hardware and interaction checks remain. |
| A4 Five-slot Quick Actions | Built; the reader menu and toolbar More panel now provide direct access as well as shortcut triggers. Hardware checks remain. |
| A5 Per-book reading layout | Built for native reader layouts, including independent 5–150-pixel horizontal/vertical margins, exact 70–200% line spacing, sliders, preview, persistence, reset, and compatible binary imports. Old common-margin saves initialize both axes. Unsupported migration fields remain under G3; device acceptance remains. |
| A9 Extra actions and legacy mappings | Built for the selected X4 Pro scope. The tagged RC catalog audit covers power, side, chord, Home, Quick Actions slots, and gesture mappings. Includes Home/Reader, chapter selection, rotation, network entry, and distinct power sleep/wake modes. Invoked experimental features keep their own gates; device checks remain. |
| B1 Format and finished-book filters | Built. Search checks completion only for matches. The completion check is read-only and keeps books with unreadable or pending recovery data visible. |
| B2 Compact rows and filenames | Built. |
| B3 Browse by genre and series | Built from EPUB metadata; hardware checks remain. |
| B4 Recent-books cover grid | Built; hardware checks remain. An optional Title shelf grid is also available independently. |
| B5 Mark finished and organize completed books | Core built behind experimental completion/move/automation flags. Manual finished/unfinished controls, Recents policy, journaled closed-book and deferred EPUB moves, Home queue progression, and explicit Retry are implemented. Native FAT/exFAT checks cover transaction recovery and actual progress, bookmark, clipping, Saved Items, and opaque sidecar preservation after remount. Journaled moves preserve per-book dictionary selection. Live ReaderStats and prompt callbacks now execute through the coordinator, including undo, both Recents policies, and exact book/global/daily totals. See [evidence and limits](FINISHED_BOOKS.md). Retained vendor findings are corrected and pass both sanitizers. Runtime measurements and device validation remain. |
| B6 Unified Saved Items | Built with reader-menu, button, and Quick Actions entry. Saved clipping text and navigation passed on clipfix2. Checked source-range fixes preserve skipped text within words and exclude generated list/image labels from portable anchors without changing clipping files. Saved lists open before the first reader frame. Native bookmark saves verify replacements and can reopen a recovery copy after an interruption. Imported CrossInk bookmarks support confirmed individual deletion with original files retained. The reader can clear all verified bookmarks for its open book. The newer changes and first-open timing still need device checks. |
| B7 Full CrossInk menu and navigation parity | Built; the five-tab EPUB menu has 12 inline text/layout controls, font panes, per-book tracking, gated statistics and reading-pace reset, confirmed cache reset that preserves reader state, confirmed bookmark clearing, per-book dictionary selection, and chapter-indexing controls. List and toolbar remain available. Both reader formats share statistics-reset handling. The [RC menu audit](EPUB_MENU_AUDIT.md) records the controls and bounded live text preview. Device validation remains. |
| C1 Reading statistics and time-left | Built for supported tracking data; book, device, and All Devices views show page-turn pace, and reader bars estimate book and current-section time. An experimental table-of-contents chapter estimate is available behind a build flag; ambiguous boundaries show no estimate. Device checks remain. |
| C2 Edit dates and per-book tracking | Reader, Library, and File Browser open book statistics. Library and File Browser can change tracking for the next session and edit dates when a closed book has readable saved statistics. After completion edits, Library refreshes affected filters and Recents. File Browser reloads when a move removes the selected book. Device checks remain. |
| C3 All Devices statistics | Built for compatible files already on the card, including CrossInk RC2/RC3 version-4 peer exports. The view skips this reader's own peer copy and combines valid totals and history. The statistics screen and charts report save and partial-data warnings together. Device validation remains. |
| C4 History charts and trends | Built: time-of-day, weekday, reading-day calendar, and 7/30/365-day counts. The optional daily recorder adds Device rows for recorded Today and a 7-day daily average, preserving unknown data and partial warnings. The standard profile leaves daily recording disabled; test59 enables it. Device validation remains. See [daily statistics](DAILY_READING_STATS.md). |
| C5 Statistics backup, restore, reset | Core built behind backup/restore flags. Manual book/device snapshots, automatic dated/clockless snapshots, independent seven-file retention groups, confirmed closed-book/device restore, device reset, and reader book/pace reset are implemented. Backups require checked sync/close/readback; restore/reset stop before replacement when the pre-operation backup fails. RC2 v4 device backups translate totals/history into the native format while preserving all 175 source bytes and reader identity. 231 focused checks, 65 sanitizer cases, FAT/exFAT faults, and default/ten-flag X4 Pro builds pass. Runtime measurements and device acceptance remain. |
| C6 Near-end completion prompt | Core built behind experimental prompt/completion/automation flags. The near-99% threshold uses optimizer locations, then character or word ranges, then chapter byte sizes. The prompt is offered once per open after crossing and leaving that chapter. Actual confirm/cancel/retry callbacks now join statistics saves, reader destruction, deferred moves, and remount checks on FAT/exFAT. Global and per-book tracking stay off when disabled; retries preserve exact totals. The cumulative host suite and nine-flag X4 Pro build pass. Responsiveness measurements and device acceptance remain. |
| D1 Google Drive to reader sync | The web library uses a Drive Desktop cache, create-only Wi-Fi uploads, card checksum or download verification, and durable receipts. Previous Wi-Fi transfers were verified byte for byte. Test62 added state-preserving moves and passed the on-device resume, bookmark, and clipping checks. Test64 adds recoverable intentional-deletion sync with a 60-day Drive recovery window and local reading-state retention for same-path restores. Its disposable EPUB test is pending. See [the sync contract](FILE_CHECKSUM_API.md). |
| E1 Extra home-screen themes | Core implementation built for Cover grid, Minimal, Dashboard, and gated Carousel. Compact Home gestures, Menu, preview cycling, cover taps, and current-book statistics are implemented. Minimal now adds rounded adaptive artwork, reading time, and progress. Dashboard adds chapter text, clock-based/clockless reading fields, and device footers, with a landscape grid. The read-only summaries and artwork-only cache preserve reading state; native fonts, SDK controls, empty-state copy, and placeholder art remain. See [presentation](HOME_PRESENTATION.md), [controls](COMPACT_HOME_CONTROLS.md), and [Carousel](CAROUSEL_HOME.md). Device acceptance remains. |
| E2 Extra sleep-screen dashboards | Core implementation built for the selected X4 Pro modes, including the gated Page Overlay family. Reading-statistics, Reading summary, cover summary, Minimal book, and Book dashboard sleep screens built. Without a clock, Reading statistics also shows locally available All devices totals, with an explicit partial-data warning. The latter two show progress without requiring statistics and use a title fallback when no cached cover is available. Book dashboard can show the saved EPUB section's chapter title, start date, daily average, and current device streak when their data is available. Experimental Page Overlay uses retained screen content and CrossInk image locations; its favorite and folder controls use a recoverable state writer. Normal state saves now use that same checked writer. Reader and Home show state-save warnings; Home Retry saves current RAM state after recovery and can retry failures with no artifacts. Active or unreadable completion journals and unresolved artifacts block recovery; retired journals no longer block Home Retry. The journal gate, recovery, and resave share one storage lock. The loaded reader now reconstructs EPUB/TXT/Markdown/XTC/XTCH pages before teardown, including materialized pages from unfinished builds. Stale-layout guards protect reading state; unavailable layouts can use the reconstruction path below. When no overlay art is available, the loaded reader now uses its normal grayscale display path before teardown. Sleep now processes its pending transition without replaying reader input. Custom BMPs use runtime fit/crop bounds, retain native gray levels, and refresh their converted cache when content changes, even with unchanged FAT timestamps. Failed bitmap renders propagate to existing fallbacks. Missing or stale EPUB/TXT/Markdown section layouts can now rebuild to the saved passage through the loaded book, with local memory-recovery profiles and unchanged progress/settings. Active section builders keep exclusive ownership; already materialized pages remain available. RC2 Cover + overlay is built in the enabled Page Overlay profile, including import and favorite/folder selection. RC2 Minimal statistics adds its extra overlay only on X3, so the existing Minimal book mapping is correct for X4 Pro; see [sleep-mode mapping](COVER_OVERLAY_SLEEP.md). Visual acceptance and device checks remain. |
| E4 Small/large UI scale | Built; display fit needs hardware checks. |
| G1 Rendering controls and recovery | Manual Default, Balanced, and Light profiles built. Known chapter-build memory failures retry progressively with simpler profiles, then without embedded styling or focus mode, for the current session. Disabling styles can reveal text hidden by the publisher's CSS. The last known text offset is preserved when available. Other failures do not trigger this retry. The fork also adapts the [CrossInk RC3 drop-cap fix](https://github.com/uxjulia/CrossInk/commit/638eeb2acd9bcb8ccd8065411e2caa9a36747670) to preserve explicit first-letter rules and nested weight. Software checks pass. Device behavior remains unverified. |
| G2 Silent next-chapter prefetch | Core built behind the experimental flag. The existing render task prepares the next section after 400 ms idle near a section boundary, with input/radio cancellation, separate internal/default heap guards, task yielding, and a cooperative five-second work budget. Under memory pressure, the background builder can free rebuildable image and font caches once and recheck its limits. The active SD font keeps its caches. Existing partial-cache cleanup preserves useful work without moving the reader or changing settings. Seven focused checks, three sanitizer harnesses, and default/eleven-flag X4 Pro builds pass. See [prefetch](CHAPTER_PREFETCH.md). Runtime resource/latency measurements and device validation remain. |
| G3 Complete old-settings migration | Selected mapping core built. The [157-key RC2 inventory](RC2_SETTINGS_INVENTORY.json) and [three RC3 additions](RC3_SETTINGS_DELTA.json) classify 160 catalog and save keys. The book importer reads versions 1–16, including compatible overrides from RC3. All seven Library sorts, named SD fonts, Safe Mode, margins, clock format, XTC placements, touch enable, and Book/Force paragraph indents have native mappings and checks. Existing native ownership and source files remain protected. Font/spacing limits, Later/Skip choices, retained native service configuration, and inputs absent from X4 Pro remain explicit. The combined profile passes local integration checks; device validation remains. |
| G4 Personal automatic update channel | Core built behind `CROSSPOINT_EXPERIMENTAL_PERSONAL_UPDATES`. Fork release/version rules, checked SDK CA/hostname setup, fixed public roots, clock checks, restricted HTTPS redirects, bounded exact-asset metadata, and streamed length/SHA-256/header/chip/board verification are implemented. A verified 404 means no update. All 43 focused checks and both sanitizers pass; default and twelve-flag X4 Pro builds pass. Host pinned-root connections and rejection checks pass. Real firmware TLS, runtime resources, and physical update/failure tests remain; the standard profile keeps updates disabled. See [personal updates](PERSONAL_UPDATES.md). |
| G5 Optional developer diagnostics | Built for X4 Pro. Device Diagnostics shows RAM and PSRAM and can record bounded EPUB render timing for text, illustrations, and indexing. Recording is off at boot. Display fit and timing need hardware checks. See [device diagnostics](DEVICE_DIAGNOSTICS.md). |

## Full X4 Pro parity after the first release scope

The 28 rows above track the original release. On November 30 Chad prioritized
full X4 Pro parity ahead of further personal features. This list tracks eligible community features for comparison. The previously
deferred items remain choices for Chad to promote into a firmware batch. Nearby device-to-device sync
remains the explicit skip. A checkbox here requires the complete behavior
on this fork; a source or host check alone covers only its stated scope.

The first development batch includes the top-edge clipping toolbar from
CrossPoint 2.1.0rc and the adjacent chapter lookup from CrossInk 2.0.0.
Host checks cover drag ownership and navigation to distinct anchors in a shared
chapter. Neither change has been checked on the physical reader.

- [x] **Hold a word.** Implement global and per-book Lookup, Clip, and Ask, with version-17 settings import. The touch checks cover one-shot release, selection after dragging, and missing dictionaries. [Settings and behavior](BOOK_SETTINGS.md#hold-a-word)
- [x] **Dictionary fallback.** The X4 Pro build searches other installed dictionaries after a miss and restores the original source on Back. Host checks passed. Device timing is pending.
- [x] **F1 history recording.** Initial and nested EPUB lookups record the word, match type, and source in the book’s cache. Back and read failures leave history alone.
- [x] **F1 history screen.** The EPUB menu lists the newest 50 lookups across the current and older CrossInk book caches. Tap to reopen a definition. Hold to delete one occurrence after confirmation. Device validation is pending.
- [x] **F2 spelling suggestions.** After a miss, choose a nearby headword from the preferred dictionary. The same picker works inside a definition. Device response time is pending.
- [x] **F3 global dictionary font.** Choose an installed family and size for definitions. The book resumes with its reading font. Physical font switching is pending.
- [x] **F3 per-book dictionary font.** The EPUB Settings tab saves a family and size for one book, imports older CrossInk choices, and can restore the global choice. Device validation is pending.
- [x] **F3 bitmap-font recovery.** Failed glyph preparation retries once and can reflow the same dictionary entry using the book or built-in font. Hardware validation is pending.
- [x] **F3 vector-font recovery.** FreeType read and glyph-cache allocation failures trigger the same retry and fallback during definition rendering. A missing character uses its replacement glyph. Physical validation is pending.
- [x] **F4 Mac preparation.** Expand compressed StarDict files and build the X4 Pro’s native word and synonym indexes before copying a dictionary to the card. [Command](../dictionary.md#prepare-on-a-mac)
- [x] **F4 desktop lookup and merge.** Search a prepared dictionary on the Mac. Combine dictionaries with separate definitions for shared headwords and preserve synonym targets across sources. Native reader lookup passed on the host. [Commands](../dictionary.md#prepare-on-a-mac)
- [x] **Dictionary search cancellation.** Back stops indexing or fallback search. Canceling a nested lookup restores the current definition and page. On-device gesture timing is pending.
- [x] **A6 EPUB guide dots.** Toggle dots in Text Settings → Style or in the open book’s text menu. Dots affect wrapping and preserve clipping text and source offsets. Per-book settings can import a CrossInk guide-dot override. Section caches rebuild once for v85.
- [x] **A6 guide-dot shortcut.** Bind Guide dots to a button, Home gesture, edge swipe, or Quick Actions slot. The EPUB reader applies the change to the open book. The CrossInk importer recognizes its button and chord IDs and its global reading preference.
- [x] **Per-book automatic page-turn interval (A7).** More → Auto-turn interval (seconds) starts the timer at 5–120 seconds per page. The picker remembers the last interval for each EPUB and defaults to 30 seconds. Opening a book leaves the timer off. The pages-per-minute presets and cycling shortcut remain available. CrossInk binary intervals import without modifying the original. On-device timing and input checks are pending.
- [x] **Publisher page numbers (A8).** The reader draws an EPUB’s print-page labels in the left margin when enabled in Text Settings → Style. Host checks cover mid-word markers, page reflow, caches, clipping, four orientations, and per-book settings migration. Physical appearance is pending.
- [x] **A8 stable book pages.** Choose Stable book pages in either reader bar. Optimized EPUBs show the current reference page and a fixed book total. Changing text size or margins can shift the estimate for the current page. Both CrossInk bar settings formats import this slot.
- [x] **A8 Go to stable page.** The list menu and toolbar’s More panel offer a page picker for optimized EPUBs. A jump rebuilds the destination chapter. Character maps locate the passage across layouts. Older word maps estimate its position. On the X4 Pro, type the page number and tap OK. Delete removes the last digit.
- [x] **Go to percent.** The X4 Pro accepts two decimal places, a slider drag, or one-percent steps. EPUB jumps land on a rendered page. XTC jumps use its fixed page count. On-device testing is pending.
- [x] **Optimized EPUB percentage.** Percentage entry, reader bars, and the toolbar use CrossInk v2.0 location ranges when available. Jumps and readouts fall back to chapter byte sizes. The near-end prompt uses locations first, then the existing reference-unit and byte fallbacks. Bookmarks, sync, plugin events, and stored session statistics keep their original percentage convention. The map retains up to 16 KiB per open book and can use another 8 KiB while parsing character ranges. On-device testing is pending.
- [x] **Ruled-line shades.** Text Settings → Style offers Off, Light, Medium, and Dark. The monochrome renderer leaves two pixels around existing ink.
- [x] **Per-book ruled lines.** The reader menus save the shade for the open EPUB. Import reads the shade from CrossInk v16 and v17 when the book owns it. Native Off and explicit inheritance both take precedence.
- [x] **Ruled-line preview.** The global and in-book text settings center the sample between rules using the font’s glyph metrics. Changing the shade reuses its measured rows.
- [x] **Ruled EPUB pagination.** Chapters use measured row heights. Host tests verify page breaks, table cells, link targets, word offsets, and cache reloads. Turning ruling off retains the ordinary page cache format.
- [x] **Clipping handles and character spacing.** Each visible handle has a 72-pixel touch target. A press in overlapping targets picks the closer handle. Clipping export uses source offsets when available. Older words without offsets use their visual gap and character spacing in either reading direction. [CrossInk stable touch handling](https://github.com/uxjulia/CrossInk/blob/v2.0.0/src/components/TextSelectionOverlay.cpp)
- [x] **Antialiased EPUB text darkness.** Choose Normal, Dark, or Darker in Text Settings → Style or in an open book. The reader imports global and per-book preferences. Host tests check the resulting grayscale pixels. [CrossInk stable shade mapping](https://github.com/uxjulia/CrossInk/blob/v2.0.0/lib/GfxRenderer/TextDarkness.h)
- [ ] **Ruled pages on the X4 Pro.** Enable ruling in an open book, follow a link, save a clipping, and check the passage after sleep and wake.
- [ ] **Reading layout.** Verify Focus Reading and guide dots together on the X4 Pro, and check optimizer-generated stable numbers (A8) alongside publisher labels. Compare Normal and Darker on the same antialiased page on the X4 Pro. On the X4 Pro, check dragging both clipping handles and saving the expected text at +2 character spacing.
- [x] **E6 OpenType CFF fonts.** The personal X4 Pro profile enables CrossInk stable’s FreeType CFF driver. The host renderer opens the OpenDyslexic OTF fixture and renders visible and replacement glyphs. Hardware validation is pending.
- [x] **E8 date format and separator.** Settings → System and Wi-Fi Settings offer all nine CrossInk date formats and three numeric separators. Reader bars and their browser preview use the local date. Existing installs retain year-month-day with hyphens. Host checks cover French month names, unavailable dates, and settings import.
- [ ] **Fonts and device presentation.** Verify custom boot images (E3), the font pack (E5), font-engine parity (E6), the frontlight schedule (E7), date formats and the non-reader status bar (E8), and the device name (E9).
- [x] **D2 reader bars in Wi-Fi Settings.** Edit and preview all seven slots on each bar, including progress, battery, and percentage styles. Both layouts save together. Host checks cover stale edits, SD save failures, and imported XTC layouts. Chrome exercised the editor at phone width.
- [x] **E8 Home and menu bar.** Settings → Display → Home and menu bar controls three slots, battery style, and text size. The Wi-Fi Status bars editor previews the layout and saves it with both reader bars. CrossInk imports translate its date slot. The default keeps the current theme's header.
- [ ] **D2 and E8 on the X4 Pro.** Save a Book title center slot over Wi-Fi and reopen the book. Set the Home bar to clock, date, and battery and check Cover Grid, Library, and Settings, including the Library search and back buttons.
- [x] **D3 stable pages in Wi-Fi uploads.** Optimize & Upload generates CrossInk v1 locations for readable EPUB spines. Advanced Mode sets the characters per stable page (default 1,500). Existing location files are preserved. The browser-to-reader test covers Unicode, split chapter groups, missing chapters, and page jumps. Books beyond the reader's 1,024-entry or 64 KiB limits skip new maps. On the three-chapter progress fixture, every location and stable page matched [CrossInk 2.0.0](https://github.com/uxjulia/CrossInk/blob/2cdd6117/web/pages/files.js). The adapted location code uses the MIT license, copyright 2025 Dave Allie and the CrossPoint Reader organization.
- [x] **D3 prebuilt illustrations in Wi-Fi uploads.** The browser keeps each converted image and packages up to 256 four-tone pixel caches, with a checksummed index. An odd-width illustration crossed two compression blocks and round-tripped through CrossInk 2.0.0’s index and pixel decoder. The encoder also reproduced the released golden file byte for byte.
- [x] **D3 reading prepared illustrations.** The X4 Pro reader checks the COIX index and PXC2 pixels from Wi-Fi uploads and uses them when the layout matches. Protected books, different image sizes, damaged entries, and failed cache writes use the existing image decoder. Host tests compare every pixel from a browser-prepared EPUB.
- [x] **D3 older prepared illustrations.** The reader opens JSON-only optimizer manifests and PXC1 pixel files, including ZIP-compressed entries. A host test reproduced all 4,196 bytes of [CrossInk’s reference illustration](https://github.com/uxjulia/CrossInk/blob/2cdd6117/test/pxc_v2/golden/pixels.pxc). Tests cover 256 images, damaged entries, interrupted writes, and allocation failures. The reader keeps up to 53,280 bytes of legacy index data in external RAM until the book closes.
- [x] **D3 long chapters in Wi-Fi uploads.** Optimize & Upload can split oversized reflowable chapters at paragraph or section boundaries. Splitting is opt-in in Advanced settings. Remember Settings saves the choice. The EPUB keeps each section in reading order and records its original chapter and paragraph ranges. The browser test follows EPUB and NCX contents links, opens a footnote, returns to its callout, and passes the new map to the firmware page-jump parser. Existing location maps, fixed-layout pages, and indivisible tables keep their original sections.
- [x] **D3 KOReader sync across split chapters.** Filename sync translates passage locations between the split EPUB and the original. The browser-to-firmware test round-trips all 61 paragraphs in a split chapter and preserves text offsets. Binary matches use the edition’s own positions. Unusable split maps stop filename sync.
- [x] **D4 USB connection and folders.** Inky’s status request returns the X4 Pro model and firmware version. From Home, the reader can list or create an SD folder. A host test exercises split USB packets, status from a reading page, folder visibility after creation, interrupted listings, and the existing screenshot command. [CrossInk firmware protocol](https://github.com/uxjulia/CrossInk/blob/2cdd6117/src/network/UsbSerialFileTransfer.cpp)
- [x] **D4 USB upload of new EPUBs.** From Home, Inky can send a book to a new path. The reader syncs each chunk, reads back the staged bytes, and checks the browser's CRC before making the book visible. Cancelling before publication discards the staged upload when the card is healthy. See the new-path and replacement checks below for power loss.
- [x] **Preserve EPUB state during Wi-Fi uploads.** HTTP, WebSocket, and WebDAV PUT discard generated page layouts, covers, and images. The upload cleanup leaves positions, return history, settings, and unknown plugin files in the book cache. FAT and exFAT tests reopen the volume and check the saved bytes.
- [x] **D4 USB uploads to new file paths.** Inky can send books, fonts, images, and other files to visible SD folders. The reader checks the staged bytes against the sender’s CRC before publishing. A new book marks the Library for refresh, and uploads under `/fonts` mark the font list for refresh. FAT and exFAT tests reopened all three file types after remount. Across 21 simulated power cuts, four new files finished publishing, 11 transfers stopped before publication, and six blocked further USB writes for recovery. Attempting an unrelated upload preserved every complete file and the saved reading position. Eight additional cuts tested the earlier staging filename, including two cases where it shared an allocation with a published file. A physical Inky transfer is pending.
- [x] **D4 USB file downloads.** From Home, the reader accepts CrossInk’s `CMNDT` request for a visible SD file, including a timing report in `/zDev`. The separate `CMNDR` removal command is unsupported. The reader streams the contents and a CRC-32 using a 1 KiB buffer. Host tests cover empty files, short writes, disconnects, and interrupted reads. A physical Inky download is pending.
- [x] **D4 USB book renames.** From Home, Inky’s `CMNDN` request can rename or move a supported book while keeping its extension. The reader resolves FAT filename casing before moving path-keyed reading state, then reloads Home. FAT and exFAT tests preserved progress, statistics, bookmarks, clippings, and Recents. The physical check is to rename a bookmarked test EPUB in Inky, then reopen it from Recents and follow the bookmark.
- [ ] **D4 USB replacement of an existing EPUB.** The WIP accepts the Inky upload, validates the staged bytes, retains path-keyed reading state, and journals publication. Simulated power loss covered short and fragmented books on FAT and exFAT. All 77 cut points preserved a complete book and the progress fixture. Recovery resumed automatically at 46 cut points and held the files for recovery at 31. Resolving the held cases and running the physical transfer test remain open.
- [x] **CrossInk EPUB resume and Home progress.** Both read native saves and checksummed CrossInk positions. For two CrossInk records, the newer sequence wins. An existing native primary takes precedence over a leftover CrossInk backup. If competing CrossInk records conflict without a clear winner, or the card read fails, opening stops before progress can be overwritten. USB progress sync and physical verification remain open.
- [x] **EPUB progress recovery after an interrupted save.** The reader retains the previous position alongside the native primary and carries the recovery file when moving a book. FAT and exFAT tests recovered a complete position after all 100 injected failures, including eight with the primary missing. Some retries stopped when the card could not prove the remaining files were independent. Device timing and recovery are pending.
- [x] **D4 USB export of one saved EPUB position.** From Home, the X4 Pro answers Inky’s `CMNDP` export request for a visible EPUB. It returns the same position revision as CrossInk, honors the configured document matching and metadata preferences, and uses the Wi-Fi sync mapping for split chapters. Recovery distinguishes a missing save from an unreadable one. Host checks cover the request, chunk acknowledgments, both CRCs, and the JSON reply. USB and Wi-Fi also reject incomplete SD reads while identifying a book. The content-based IDs matched an independent MD5 calculation at eight file sizes.
- [x] **D4 USB book discovery.** Inky can page through visible EPUBs with saved progress. Its separate statistics and clippings query lists visible EPUB and XTC files, including unread books. Both queries walk nested card folders without changing files. A changed card, disconnected reader, or expired cursor requires a fresh scan. On FAT and exFAT test images, discovery listed 778 books, found all 111 saved positions, and stopped on an injected read error with zero card writes.
- [x] **D4 USB position comparison for indexed books.** Inky can ask which saved position to use. Matching, smart, and manual choices follow CrossInk v2.0.0. The reader checks the book, device, and saved revision first. Recovery requires a usable text or rich position. USB and Wi-Fi share the split-chapter mapping.
- [x] **D4 Apply a remote EPUB position over USB.** An indexed book can accept a mapped position from Inky. The reader checks the device, document, revision, card snapshot, and pending book changes before writing. The protected save keeps the previous position available after a failed final rename. The USB host test covered that failure, a successful retry, and refusal of a stale replay.
- [x] **D4 Recover a position for a never-opened EPUB.** An explicit recovery request can build the reader’s metadata index before mapping a passage. It checks that the metadata output paths are free and checks the card again after indexing. Export remains read-only. Host checks covered first-time comparison and application, stale requests, a pending book change, and existing metadata build files. First-time indexing duration on the X4 Pro remains unmeasured.
- [ ] **D4 Inky sync session.** Transferring statistics and clippings, and resuming an open book still need integration. USB status continues to report `progress_sync=0`. Testing against Inky on a physical X4 Pro is pending.
- [ ] **D3/D4 companion tools.** Try filename-matched sync with an original EPUB on KOReader and measure illustration first-draw latency. Replacing existing non-EPUB files, renaming non-book files and folders, removals, progress sync, and testing with Inky on the X4 Pro remain open.
- [x] **Reader plugin open, session, and exit events.** Opening Saved Items can update Recents before a book page appears. The first displayed reading page queues one open event, including when the reader goes straight to sleep or exits. Failed renders and menus break the current dwell and preserve time already earned. The exit payload includes both progress percentages. [CrossInk reference](https://github.com/uxjulia/CrossInk/blob/2cdd6117/src/activities/reader/PluginReaderEvents.cpp)
- [x] **Plugin delivery during an existing Wi-Fi connection.** On an idle connection, the firmware retries one queued event every 30 seconds. Reading, typing, and active file transfers defer the poll. Failed events keep their place within each plugin’s queue, and other plugins get a turn. Live delivery on the X4 Pro still needs a device check.
- [x] **Hyphenation pack format and release archive.** The offline packager builds nine standard and fifteen additional SD dictionaries from the tagged sources, including their notices and checksums. All 24 passed host storage tests. The nine standard packs reproduced the built-in line-break positions across 40,002 words after simulated installation and restart. [Source and packaging command](../../assets/hyphenation-extra/README.md)
- [x] **Reading with installed hyphenation packs.** On the standard X4 Pro partition the reader checks and maps existing CrossInk dictionaries read-only. Built-in languages still work without packs. Host tests open a simulated German and Danish installation, hyphenate words, and reject complete and partial page caches for a different dictionary. The new section header rebuilds older cached chapters on first use.
- [x] **Hyphenation pack controls on the standard X4 Pro partition.** Settings → Reader → Hyphenation packs installs a selected SD pack or removes an installed language after confirmation. Restart applies the change. The mounted dictionary stays readable until then. Host tests cover cancellation, mismatched and truncated packs, interruption during first install, retry after restart, and preservation of UI-language storage.
- [x] **SD dictionary cache for compact X4 Pro layouts.** The reader can use installed dictionaries from compact flash before an SD cache exists. A confirmed edit provisions CrossInk’s 3.375 MiB SD image, preserving both dictionary banks and the UI-language slots. The open reader holds verified patterns in PSRAM. Host tests cover restart, interrupted provisioning, missing PSRAM, card replacement, and damaged images.
- [x] **UI language pack export and slot compatibility.** The template exporter packages the fork’s menu translations. Host tests compile the packs, reopen their 64 KiB CrossInk slots, and compare every stored translation with its source.
- [x] **SD menu language installation and startup.** Settings → General → Language → Install from SD card opens the file picker at `/.crossink/languages`. Select a CrossInk YAML pack there or browse to another folder. Confirmation shows its language name and code. A restart selects its saved generation. Missing keys use English, and an unreadable pack falls back to a built-in language. Host tests cover both partition layouts. Device confirmation and online downloads remain open.
- [x] **Browse SD language packs by name.** Install from SD card lists the languages in `/.crossink/languages`, sorted by display name. It reads the name and code inside each YAML file. Duplicate codes require choosing a file, and Browse Files opens the regular picker. The host checked all 34 exported packs. Hardware validation remains open.
- [x] **Build menu download catalogs.** `python3 scripts/package_language_catalog.py --channel rc --version VERSION --output-dir build/menu-catalog` packages all 34 translations in a new directory. The stable and RC catalogs resolve against the fork’s English source and keyset. Host tests verified every pack, its license notices, and its source files with CrossInk’s readers.
- [x] **Fetch and verify language downloads.** The X4 Pro transport checks HTTPS responses, catalog compatibility, pack size, and SHA-256. It validates source and notice indexes before accepting their files. From the Mac, the stable and RC CrossInk catalogs each listed nine hyphenation dictionaries. The French pack matched both catalogs. All seven distinct French source and notice files matched the stable snapshot. The Finnish supplement returned 404 on both channels.
- [x] **Download packs from Settings.** Language and Hyphenation Packs can fetch a pack and its source and license files, verify the saved bytes, and ask before installing. Host tests with French packs covered cancellation, retry, SD failures, damaged files, and conflicting filenames.
- [x] **Prepare menu packs for hosting.** `python3 scripts/publish_x4pro_menu_packs.py --source COMMIT --channel stable` previews the exact committed files. Add `--publish` to put the catalog and all its files on the fork’s `x4pro-assets` branch in one commit. A repeat with the same inputs preserves the branch tip. Older snapshots and catalogs for other firmware versions stay available.
- [ ] **Host menu translations and test Wi-Fi installation.** Publish the fork’s matching menu catalog under `assets/` on its `x4pro-assets` branch. On the X4 Pro, download a French hyphenation dictionary, cancel before installation, then retry and confirm. Check hyphenation in a French EPUB after restart. Repeat with the hosted menu pack.
- [ ] **Stable-release changes outside the original picker.** Verify dictionary installation and book reflow on the X4 Pro. Check UI language packs, illustrations, and interrupted transfers. Verify which behaviors the base already provides.
- [ ] **Device acceptance.** Verify the cumulative candidate, existing reading state, and plugin access on the X4 Pro. Open physical checks for the original 28 features still count.
- [x] **Release references verified.** Compared the tagged trees for CrossInk RC3 and stable 2.0.0 and identified CrossPoint 2.1.0rc against the stable base. [Release comparison](UPSTREAM_STRATEGY.md#november-30-release-comparison)

[Reading performance](READING_PERFORMANCE.md) records the measured reductions
in file operations and the pending device timings.

## Historical baseline inventory

The following inventory and the remaining sections describe the first integration
stage and are retained for history; their status statements are not current.

| Group | Required behavior | Status |
| --- | --- | --- |
| Status bars | Separate top/bottom slots, progress bars, precision | Implemented; host/build checks passed; device testing pending |
| Status-bar details | Time left, stable page numbers, per-format parity, tap to hide, live editor preview | EPUB bars display optimizer reference pages. Non-EPUB bars leave that slot blank. See the RC2 reader-bar checklist for other controls. |
| Button controls | Independent side tap/hold bindings and side-button chord | Implemented; host/build checks passed; device testing pending |
| Gesture controls | Left/right edge actions | Continuous brightness/warmth and release-triggered edge actions implemented; 989 host tests, static analysis and both builds passed; device checks pending |
| Gesture controls | Pinch font resizing, two-finger rotation and four-direction actions | Implemented in gesture stage; checks/reviews complete, human/device acceptance pending |
| Shortcut catalog | Power/Back/Menu/Home bindings, reader-only front remap, orientation-aware mappings, all CrossInk actions | CrossPoint has a subset; full catalog not yet ported |
| Quick Actions | Configurable menu and trigger ownership | Not yet ported |
| Quick Lock | Lock/unlock gestures and sleep behavior | Not yet ported |
| Typography | Lexend Deca, Bitter, Inter, supplemental/music glyphs, font sizing and TTF options | CrossPoint has fonts/TTF support; semantic comparison pending |
| Reading modes | Focus Reading, guide dots, forced paragraph indents | Focus Reading, guide-dot layout, and guide-dot shortcuts implemented. Device comparison pending. |
| Rendering modes | CrossInk default/balanced/light/safe rendering and indexing controls | Not yet compared/ported; preserve current upstream parser improvements |
| Pagination | Publisher page markers and optimizer-generated stable reference pages | Publisher labels and stable book-page display are built. Stable-page navigation includes direct touch entry and one-page button steps. Physical validation is pending. |
| Reader menus | Five-tab menu, previews, per-book overrides and reset to global | CrossPoint toolbar exists; CrossInk behavior not yet ported |
| Reading progress | Current CrossPoint cache paths and safe progress writes | Protected baseline; no cache-key migration in this patch |
| Book completion | Manual/99% completion, read-folder moves, recents handling | CrossPoint has end-of-book support; stats/folder integration not yet ported |
| Reading statistics | Per-book/global sessions, time/pages/rates, history and editing | Collection, compatible persistence and initial totals screen integrated; charts/editing pending |
| Backup/import | Statistics backup, restore and compatibility with old saved data | Not yet ported |
| Nearby sync | Device-to-device statistics merge and reading-position sync | Not yet ported |
| Home/library | Recent grid, library filters/sorting and CrossInk layouts | CrossPoint cover grid exists; full comparison pending |
| Themes | Minimal and Dashboard themes | Not yet ported |
| Sleep screen | Dashboard/statistics, favorites and cover/custom combinations | CrossPoint sleep options exist; full comparison pending |
| Auto page turn | CrossInk interval range/custom value and control shortcuts | CrossPoint rates exist; parity pending |
| Frontlight | Time-based brightness/warmth, wake restore, continuous gesture control | CrossPoint basic frontlight exists; parity pending |
| Web tools | CrossInk settings/status-bar editor, EPUB optimizer, statistics/sync interfaces | Not yet ported; keep current CrossPoint plugins and protected-content routes |
| Personal maintenance | Fork releases and update channel | Fork API and personal version rules are prepared; CA/hostname setup is hardened. Online updates remain disabled pending verified download and payload integration. |
| Other changes | Remaining settings, utilities and behavior not covered above | See SETTING_GAPS.md; continue source/release audit |

CrossInk's documentation is an entry point, not the complete inventory:
[Reader features](https://github.com/uxjulia/CrossInk/blob/v1.6.1/docs/reader-features.md),
[controls](https://github.com/uxjulia/CrossInk/blob/v1.6.1/docs/controls.md), and
[release history](https://github.com/uxjulia/CrossInk/releases).

## First implementation

The first feature group adds an opt-in **Reader bar layouts** screen under
Settings > Reader. It preserves the legacy footer while disabled. Each bar has
three left slots, a center slot and three right slots. Supported items initially
include titles, clock/date, battery, chapter page count and book percentage.

Settings > Controls gains reader-only side-button tap/hold, side-button chord,
and left/right edge swipe actions. Default leaves the existing controls in
place. This does not yet replicate the complete CrossInk shortcut catalog or
every remaining power/front-button action. The gesture stage adds continuous light control and multi-touch; see [GESTURES.md](GESTURES.md).

Fixed renderer scratch is owned by the serialized render path. The input
tracker stores two small contact states, creates no task, and allocates no
heap. Reading-state paths, plugin routes, partitions and the pinned SDK remain
unchanged. Layout edits change the viewport; the current visible-text position
is retained before the existing section cache rebuild path is used.

## Validation gates

- Clean baseline X4 Pro build: passed; static RAM 111,764 bytes, flash 5,415,026
  bytes. The application slot is 6,553,600 bytes. This is build-time accounting,
  not runtime free heap.
- Final first-group build: passed on X4 Pro with 112,260 bytes static RAM and
  5,440,750 bytes flash (+496 RAM / +25,724 flash vs baseline). Default C3 also
  passed, using 67,208 bytes static RAM and 5,594,465 bytes flash. Runtime heap
  and hardware behavior are unverified.
- Host tests: settings/layout and shortcut state-machine cases in
  `test/reader_personalization`; 902/902 host tests passed serially for the final
  candidate. Parallel ParserStopTest cases share a temporary filename and also
  fail on the untouched baseline. Final X4 Pro cppcheck passed at all severities.
- Independent correctness, architecture, embedded-resource and i18n/docs reviews:
  initial and one targeted follow-up round complete. Two final follow-up
  findings received contained fixes and main-agent regression checks; see
  VALIDATION.md for coverage. Human design acceptance remains pending.
- Physical reading, all four orientations, input remaps, repeated transitions,
  heap behavior, sleep/resume and frontlight checks: pending.

The combined first two groups are preserved as `2.0.0-chad.2`; see
[INTEGRATION.md](INTEGRATION.md). At that stage no custom firmware had been
flashed, and the existing reader backup and CrossPoint firmware were the recovery baseline.

## Next integration pointers

The pinned FreeInk SDK already exposes multi-touch contacts, completed swipes,
rotation and pinch events in `libs/hardware/InputManager/include/InputManager.h`
and implements gesture classification in `src/MultiTouchGestureMath.h`.
The gesture stage exposes those contacts and events through `lib/hal/HalGPIO`
and the mapped-input layer. It retains the pinned SDK and its hardware drivers.

The current updater's release source remains in
`src/network/OtaUpdater.cpp`. Personal release publication and OTA configuration
must be completed before relying on it to maintain this downstream firmware.

The next checkpoint, `2.0.0-chad.3`, integrates gestures on top of that combined
source. See [GESTURES.md](GESTURES.md) for exact behavior, review coverage,
resource accounting and the physical verification pending at that stage.

## RC shortcut update

November 11 follow-up: the power importer now accepts RC actions 37–40
(Home, Select Chapter, Rotate 180°, and Toggle Page Gestures). Its older cutoff
had rejected these values despite their presence in the shared mapper. Unknown
power values and side-only extensions remain rejected; existing native hold
bindings retain precedence. All 34 focused shortcut/import checks pass.

The RC edge follow-up adds Home/Reader, Select Chapter, and Toggle Page Gestures
to all four edge bindings and accepts legacy values 10–12. The picker translates
display indices while settings files retain existing Action IDs. It uses a
scrolling list for all 37 options. Invalid stored IDs reset to Default; existing
Quick Actions ownership is preserved. Device checks remain pending.

Sleep Only and Wake Only now import as distinct power actions. The short-press
wake policy follows the active Power tap binding, while Default preserves the
legacy setting. Wake Only consumes an awake tap; Sleep Only requests sleep.
These modes stay out of side, edge, and Quick Actions pickers. The
[RC shortcut catalog audit](RC_SHORTCUT_AUDIT.md) now covers the selected X4 Pro
scope, including every byte value for the main mapping catalogs and all source
Quick Actions owners. Cumulative review, unfinished experimental actions, and
physical checks remain open.

Select Chapter is available in the reader action catalog, Quick Actions, Home
button mappings, and two-finger swipes. EPUB uses the existing chapter picker;
cancelling a direct shortcut returns to the book, while cancelling a menu entry
returns to the reader menu. XTC offers the action only for books with chapters.
Existing persisted action IDs remain unchanged; new two-finger Home,
Home/Reader, and Select Chapter values match CrossInk's 9, 10, and 11.
CrossInk raw Select Chapter value 38 imports for Home and ordinary side/power
bindings. Legacy edge imports reject actions outside that edge's palette.

Validation: all 1,781 host tests passed; the X4 Pro build passed in 144.32
seconds. The original selected-feature rows remain partial where other actions
or mappings are missing. Device validation and release review remain pending.

## RC mapping follow-up

Home-button bindings now also expose the existing Home/Reader, Rotate 180°,
Cycle Auto Turn, Focus Reading, and Toggle Home Button actions. Native IDs are
appended so older settings keep their meaning. CrossInk imports recognize the
corresponding Home values and the additional side/power and chord values for
Home, Rotate 180°, Select Chapter, and Cycle Auto Turn.

The subsequent batch adds the independent page-gesture toggle and direct
network-mode entry points described below. Later A6 checkpoints add guide-dot layout and shortcuts. Nearby stays skipped. This earlier checkpoint left A2, A9, and G3 open; the later [RC catalog audit](RC_SHORTCUT_AUDIT.md) closes selected X4 Pro mapping coverage. The current G3 row above records the later selected-scope completion.

The mapping follow-up passed 41 focused input, navigation, and migration checks
and the X4 Pro firmware build (120.34 seconds). It has not been tested on the
reader or through the release-review process.

## Page gestures and direct network entry

The independent Disable page-turn gestures setting blocks page-turn taps and
swipes without changing their configured modes or disabling reader menus,
links, selection, or custom gestures. It persists under CrossInk's
`disablePageTurnGestures` key. Its shortcut restores the previous value if
saving fails and consumes the current touch contact.

Join Network, Create Hotspot, and Calibre Wireless shortcuts select the matching
existing File Transfer mode. They retain the normal Wi-Fi selection, startup,
shutdown, and reading-state lifecycle. The general File Transfer shortcut still
opens the mode picker. Quick Actions and Home/side/power mappings expose the new
actions; CrossInk's corresponding raw values import. The page-gesture toggle is
also available as a two-finger action with CrossInk value 12.

No device has been updated with this batch; physical validation remains open.

This batch passed all 1,784 host tests and the X4 Pro firmware build
(143.98 seconds). Release review and hardware validation remain pending.

## Historical Quick Actions trigger audit

This development-only addition is excluded from the release-baseline candidate;
Home double-tap remains supported. The following records its earlier checks.

The power double-click action introduced by the upstream update now participates
in the existing single-trigger rule. Assigning Quick Actions there clears the
previous trigger; assigning it elsewhere restores power double-click to its
normal frontlight action. Ordinary double-click actions do not claim ownership.

The trigger fix passed 24 targeted checks and the X4 Pro build (77.76 seconds).
Hardware and release review remain pending.

## RC per-book decoder

CrossInk per-book settings versions 11–13 are now decoded alongside versions
1–10. Compatible owned fields import when native preferences are absent.
The preview preserves unsupported fields, and the original source remains
unchanged. Exact whole-pixel character spacing is supported. Image grayscale
maps only with a matching explicit image-display override. Named SD font migration
was added in the November 12 WIP. Safe Mode now imports while retaining its
underlying style and Focus Reading choices. Built-in fonts, half-pixel tracking,
and other unsupported per-book fields remain
open at that checkpoint; the current G3 row above records subsequent work.

The RC decoder passed 1,808 reference and malformed-record cases, 43 relevant
host checks, and the X4 Pro build (69.94 seconds). Device validation remains
pending.
