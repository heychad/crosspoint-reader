# Upstream maintenance strategy

Checked November 30, 2026.

## November 30 release comparison

| Source | Tagged release | How the fork uses it |
| --- | --- | --- |
| CrossPoint stable | [2.0.0](https://github.com/crosspoint-reader/crosspoint-reader/releases/tag/2.0.0), `42d58daa` | Supported base for the X4 Pro and its plugins. |
| CrossPoint candidate | [2.1.0rc](https://github.com/crosspoint-reader/crosspoint-reader/releases/tag/2.1.0rc), `d2270389` | 107 upstream commits since the base. The fork uses its first-line clipping fix and its SDK for EPUB text antialiasing. Other PSRAM rendering changes remain under comparison. |
| CrossInk stable | [v2.0.0](https://github.com/uxjulia/CrossInk/releases/tag/v2.0.0), `2cdd6117` | Current parity target. Its SDK pin is `f7fa9b68`. The fork uses the CrossPoint RC’s `de19f154` with the X4 Pro storage and TLS patches. |

CrossInk stable and RC3 share v1.6.1 as their common ancestor. Stable was
published on a separate line of history. Comparing the two tagged trees
directly gives 359 changed paths. Use that comparison and the release notes
to identify behavior. The two commits on the stable line do not measure the
size of the change. [RC3 to stable source comparison](https://github.com/uxjulia/CrossInk/compare/v2.0.0-rc3..v2.0.0)

The stable settings catalog adds `wordHoldAction` with Lookup, Clip, and Ask.
The per-book binary format adds a version-17 override and still writes
version 16 for books that inherit the global choice. The reader and Mac preview now understand the version-17 choice. The first EPUB port
reuses stable’s exact-path lookup for adjacent contents entries during the
linear chapter scan. Other improvements to out-of-order entries and metadata
I/O require separate comparison.

### Community shortlist

Refresh this list when checking the upstream tags before a firmware batch.
Open issues and pull requests inform the choice. Integration starts from a
tagged release unless Chad picks an exception.

| Pick | What matters on Chad’s reader |
| --- | --- |
| Built | CrossInk stable’s word-hold choices and dictionary fallback are in the personal build. A missing word can open a definition from another installed dictionary. [Release notes](https://github.com/uxjulia/CrossInk/releases/tag/v2.0.0) |
| Compare on hardware | CrossPoint 2.1.0rc applies antialiasing as the X4 Pro text page draws, removing the later text pass. Images retain grayscale. Compare tap-to-settled-text time and ghosting on the same pages with matching antialiasing settings. [Release notes](https://github.com/crosspoint-reader/crosspoint-reader/releases/tag/2.1.0rc) |
| Watch | The proposal to prepare upcoming EPUB text pages in PSRAM targets repeated forward page turns. Track its review and eventual release. [PR 4645](https://github.com/crosspoint-reader/crosspoint-reader/pull/4645) |
| Watch | An X4 Pro owner reported slow or inconsistent clipping selection on stock 2.0.0. Compare the reported interaction with the fork during the next clipping check. [Issue 4660](https://github.com/crosspoint-reader/crosspoint-reader/issues/4660) |
| Research only | InkPaper is an experimental Rust reader for this exact board with a desktop simulator. A useful comparison would measure the same EPUB and typography on both readers. [InkPaper](https://github.com/OueslatiGhaith/inkpaper) |

### What would justify a lean Rust reader?

InkPaper already lists EPUB pagination, images, saved progress, frontlight, and
USB transfer for the X4 Pro. Compatibility with Chad’s clips, bookmarks, stats,
plugins, and Wi-Fi library sync still needs separate verification.
[InkPaper feature list](https://github.com/OueslatiGhaith/inkpaper/blob/main/TODO.md)

The X4 Pro test87 image built from `bf29d9c6` is 5,861,856 bytes. Its linked
ELF contains 1,096,829 bytes of Noto Sans and Ubuntu glyph and bitmap tables,
plus 351,458 bytes of hyphenation tries for eleven languages. Together these
account for roughly a quarter of the image. These counts use unique symbol
addresses and sizes from the Xtensa toolchain’s `nm -C -S --size-sort --radix=d`.
A lean build still needs a UI font, the chosen reading face, and any desired
hyphenation. Actual savings require linking that configuration.

Compare three builds on the same X4 Pro: the full fork, a C++ build with the
selected daily-reading features, and an InkPaper build with comparable settings.
Use the same EPUB, passages, font, size, orientation, antialiasing, and SD card.
Record flashed image bytes, free internal RAM while reading, and the median and
slowest tap-to-settled-page times over 20 text turns. Time a chapter boundary
and an illustrated page separately. A phone video can capture visible refreshes
and ghosting that a simulator misses. Keep the comparison on a spare card.

A Rust migration is worth considering if it improves the reading experience
beyond the lean C++ build and can reopen a copied book at its saved passage,
including links from an existing bookmark and clipping. CrossPoint fixes would
then need to be evaluated and translated across languages. This comparison
remains a research idea.

## Release channels

Chad selected stable releases and tagged release candidates on November 11,
2026. Do not track or automatically import either project's moving development
branch. Stable CrossPoint is the supported firmware base. CrossInk supplies
selected features from stable or RC tags, never a wholesale tree merge.

Stable is the default, not a requirement to lag behind useful fixes. Review
tagged RCs for relevant fixes and selected features, but do not adopt every RC
automatically. Keep the current pins through a coherent development batch.
At its integration checkpoint, compare new releases once and decide whether
their benefits justify an update. An RC tag identifies a review candidate;
it does not establish device readiness.

November 23 comparison references:

- CrossPoint stable: `2.0.0`, `42d58daaabcf469a2e5e1ba871714fb9dcf51d29`.
- CrossInk stable reference: `v1.6.1`, `9914146eeae7b46b300f475a16c32426fc02ec1f`.
- New CrossInk RC comparison: `v2.0.0-rc3`, `0b939f41ec22c0d647a5c65ec5126141cbe7e565`.
- Latest settings audit: RC3, including the [three added settings](RC3_SETTINGS_DELTA.json).
- CrossPoint `2.0.0rc` is older than stable `2.0.0`; it is not an upgrade target.

The November 12 release check found CrossInk `v2.0.0-rc2`,
`959e3d1575cf1cf49475c4c4546e49adadf4d477`. It is a new review reference;
the fork has not adopted its SDK or full change set. See the
[RC2 review](RC2_AUDIT.md) for the integration order. CrossPoint stable remains
2.0.0.

The November 23 release and Git tag check confirmed CrossPoint 2.0.0 remains
the stable base. [CrossInk RC3](https://github.com/uxjulia/CrossInk/releases/tag/v2.0.0-rc3)
adds 65 commits after RC2, with 51 paths also changed in the fork. The two EPUB
navigation fixes from [`8e809653`](https://github.com/uxjulia/CrossInk/commit/8e80965331011d871f72856259e1dc850846fe51)
are adapted to the fork's current reader and use the current chapter for
relative links. The WebDAV copy fix rejects active writers during staging
and checks the completed file before retiring the old destination. The
targeted reviews and FAT/exFAT fault checks passed for test65. Device checks
remain. The source check flagged five changed settings files.
RC3 adds the catalog keys `ruledLines`, `textDarkness`, and
`twoToneTextAA`. The fork supports centered ruled rows, ruled-line shades, and antialiased
EPUB text darkness, including per-book shade and darkness imports. Hardware
checks for pagination and the three text-darkness levels remain open. Two-tone antialiasing belongs to RC3's
EEGO display work. The 157-key settings inventory still covers RC2.

The fork adapts [RC3's XTC bit-depth fix](https://github.com/uxjulia/CrossInk/commit/810cf78437995967f16b7895c382b16322b5d7bb).
When a converter labels the container differently from its pages, the
reader follows the first page's recognized format if its header, encoded
bitmap size, and page bounds agree. A malformed page leaves the container's
depth in place so valid later pages can still open. Buffered and streaming
reads check the header magic and bitmap size of each page they load. The probe
reads one 22-byte header without a heap allocation.

[RC3 excludes blocking activity time from inactivity](https://github.com/uxjulia/CrossInk/commit/0c866e7b5ddd7ae021303b41d586402ff83b75ae).
The fork applies the same adjustment to its auto-sleep and CPU idle timers.
Time already spent idle still counts. Host checks cover long dispatches, an
ordinary idle tick, and timer rollover.

The fork also adapts [RC3's divider fallback](https://github.com/uxjulia/CrossInk/commit/1b16a1819b28446379cd8e9c7038abf5fcc6480a).
Publisher CSS can suppress a divider's line and keep its spacing. If the CSS
uses a background image, the reader draws a fallback line. The rule parser
stores the presence of an image for this decision. On the X4 Pro, the flag
fits in the existing 128-byte style record in memory. Each cached rule grows
by one byte on disk.

Review new releases at integration milestones. Pin the selected tag and SDK,
review its changes, and test on a development branch. Promote an RC only after
our relevant checks and device smoke test; installing on the reader remains a
separate handoff. An unreleased fix needs a specific defect and explicit scope
decision, not a general invitation to follow development.

The preserved development-based branch contains 45 CrossPoint development
commits merged at `6bea3810`, plus selected work compared with CrossInk
development. The current release-baseline branch excludes that development
series and replays our later work. Passing build and test coverage is recorded
in RELEASE_BASELINE.md. Keep the preserved branch as historical evidence.

## Repositories and baseline

- Personal fork: https://github.com/heychad/crosspoint-reader
- Upstream: https://github.com/crosspoint-reader/crosspoint-reader
- Feature reference: https://github.com/uxjulia/CrossInk
- Pushed feature checkpoint: `codex/x4pro-completion-integration`, `9c98e395`.
- Preserved development-based branch: `codex/x4pro-upstream-20261111`.
- Current working branch: `codex/x4pro-release-baseline-20261111`; see [reconciliation](RELEASE_BASELINE.md).
- Stable baseline: CrossPoint 2.0.0, `42d58daaabcf469a2e5e1ba871714fb9dcf51d29`.
- Previously integrated upstream development tip: `0333cbbe4`, 45 commits beyond the stable baseline.
- Original CrossInk reference: v1.6.1, `9914146ee`.
- New CrossInk feature comparison: v2.0.0-rc3, `0b939f41`.
- Previous CrossInk audit: v2.0.0-rc2, `959e3d157`.
- Earlier RC comparison: v2.0.0-rc, `b8feaec4d`. Historical development audit: `1990a78f2`.

These are dated observations, not moving version pins. Refresh before integration.

## Integration policy

Keep CrossPoint as the upstream code base. Import selected CrossInk behavior in
small commits; do not merge the whole CrossInk tree. Preserve the X4 Pro-only
release target while retaining upstream source layout where practical.

The historical 45-commit development merge is not the current baseline or a
pending integration task. Evaluate future updates against the pinned release.

At the next integration milestone, run:

```sh
python3 scripts/upstream_snapshot.py --fetch --crossink refs/tags/v2.0.0-rc3 --crossink-base refs/tags/v2.0.0-rc2
```

With `--fetch`, the report lists the latest stable and RC tags advertised by
each remote and any newer tags to review. It checks the selected tag against
the remote commit, including annotated tags. CrossPoint and CrossInk give
`v1.5.0` to different commits. A refresh fetches each selected release tag
and the CrossInk comparison base into separate audit refs. The fork's tags
stay in place. Offline comparisons use the previous remote-specific refs,
falling back to local tags only before the first refresh. Review a new tag before changing the
comparison baseline.

The default snapshot compares stable v2.0.0 with v1.6.1 and checks 161 catalog/save keys for drift, including the mapped word-hold setting. The
[RC2 inventory](RC2_SETTINGS_INVENTORY.json) covers 157 keys and the
[RC3 delta](RC3_SETTINGS_DELTA.json) classifies the three additions. Explicit
RC2 comparisons use the original inventory. RC3 also moves focus and guide
controls into the Font submenu, factors out the quick-resume sleep predicate,
and simplifies centered status-bar width arithmetic. Those changes preserve
the existing saved values.
Changed reviewed source files require a new semantic audit, including changes
to defaults, enum values, nested codecs, or behavior with the same key names.
Matching hashes mean the reviewed sources are unchanged, not that every
preference migrates or that device validation is complete. The [stable delta](STABLE_2_0_SETTINGS_DELTA.json) records the open
`wordHoldAction` key. The stable audit still flags `lib/Epub/Epub/ParsedText.cpp`
for a semantic review of layout behavior.
Use the [development process](DEVELOPMENT_PROCESS.md) for verification depth.
Keep the known device-tested revision available for rollback.

## Ongoing maintenance

- Check both CrossPoint and CrossInk at each integration milestone and before a
  firmware release. Compare stable releases and tagged release candidates; record
  the exact commits reviewed.
- For each CrossInk change, check whether CrossPoint already includes it, whether
  our port still needs it, and whether it belongs to the agreed Now or Later
  scope. Fixes to already-ported features take priority over new features.
- Prefer upstream fixes over maintaining equivalent custom patches.
- Keep reader-specific policy and plugins separate where the existing APIs fit.
- Preserve the SDK submodule pin; store necessary local SDK changes as reproducible
  patches in this repository. Review those patches when updating the SDK.
- Keep experiments disabled for release until reviewed and tested.
- Use WIP checkpoint commits for backup. Releases and supported-branch merges
  require risk-based review and device handoff as defined in the handoff skill.

## Historical checkpoint limitations

The earlier feature checkpoint was committed and pushed. Its upstream merge passed the
X4 Pro build; 1,774 of 1,779 host tests passed initially, and focused reruns passed
after correcting five stale fixtures. A later full suite passed all 1,784 tests.
This is not a firmware release. Experimental features in the checkpoint remain
incomplete or unverified. The feature checklist is not proof
of full CrossInk parity or release readiness. CrossInk's new release-candidate SDK submodule could not be fetched
from its referenced upstream object during this check; the top-level source was
fetched successfully. Do not substitute another SDK revision without review.
The current test59 checks and remaining device gates are recorded in
[the handoff](TEST59_HANDOFF.md).

## CrossInk follow-up audit

Compare stable `v1.6.1` with `v2.0.0-rc` (`b8feaec4d`). The previous
development audit at `1990a78f2` remains provenance, not an ongoing target. Do not assume the old v1.6.1 parity inventory covers them.

Priorities from the current source comparison:

- IPC task stacks: no extra wrapper needed for the current X4 Pro build. Its
  linked `esp32s3/dio_opi` SDK already sets `CONFIG_ESP_IPC_TASK_STACK_SIZE=2048`;
  `esp_ipc_init` in its `libesp_system.a` passes 2048 to task creation. The 1024
  setting in `platformio.ini` applies only to the unused C3 profile. Recheck the
  linked SDK when upgrading dependencies.
- Compare sync error handling and position recovery before extending sync.
- Compare fixes to dashboard covers, Carousel placement, and grouped EPUB
  headings against equivalent CrossPoint changes to avoid duplicate patches.
- Reconcile RC status-bar sizing, battery modes, screen calibration, and
  chapter shortcuts with the selected feature inventory.
- Keep later-scope fonts, dictionary additions, and nearby sync out of the next
  release batch unless the human changes scope.

## Per-book settings format audit

CrossInk release candidate `v2.0.0-rc` (`b8feaec4d`) writes per-book reader-settings version 13.
The decoder accepts versions 1–16. Versions 11–13 add image
grayscale, character spacing, and publisher-font fields after the override mask;
the SD font mask bit also moves from 18 to 19 in version 11. The update follows
the actual writer and reader, preserves unsupported fields in the preview, and
checks each version's size and override-mask boundaries.

CrossInk `v2.0.0-rc3` (`0b939f41ec22`) writes version 16. Versions 14–16
append text darkness, two-tone antialiasing, and ruled lines in order. The
reader validates their ranges and reads the compatible owned settings from
the same record. The preview maps owned ruled-line shades and text darkness. It lists
two-tone antialiasing as unmapped. Existing native preferences
take precedence, and the CrossInk file stays intact.
