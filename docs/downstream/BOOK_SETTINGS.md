# Per-book reader settings

This stage adds CrossInk-style per-book overrides for the reflowable reader in the personal CrossPoint fork. EPUB, TXT, and Markdown share this reader. Global Settings still sets the defaults for other books.

Changing the font family, font size, line spacing, word spacing, character spacing, horizontal and vertical margins, alignment, paragraph spacing or indentation, hyphenation, embedded styles, antialiasing, image handling, EPUB rendering mode, orientation, focus reading, or chapter indexing while a book is open creates an override for that book. Reset book to global defaults is available in the list menu and More panel. Reset retains the current content position while rebuilding the layout.

Only fields that the reader changes become overrides. Existing overrides stay pinned if a later global default happens to equal their value. Setting an override back to the current global default removes it. Dictionary choice has explicit ownership: selecting a dictionary or None pins
that choice even if it matches today's global value. Use global dictionary
removes only that override. Reset book to global defaults clears it along with
the layout overrides. Hardware controls, status bars, networking, night mode,
and other device preferences remain global.

If an SD-card font is missing or fails to load while a book is open, the reader
uses its built-in fallback without replacing the book's saved font or size. It
can load the selected font again when that font becomes available.

## Storage and ownership

`BookReaderSettingsScope` holds the global layout/dictionary defaults and the last effective book settings as two fixed-size snapshots. `CrossPointSettings` owns this scope and serializes its transitions with the existing store mutex. Global JSON saves project the saved defaults while the reader is open. Global JSON reloads update inherited defaults and reapply only the book's overrides. Normal reader rendering continues to read the effective settings without taking that mutex.

`BookReaderPreferences` owns two paths and the write-permission flag for the reader lifetime. It loads before fonts, orientation, and EPUB parsing. It saves at layout changes, settings-menu return, sleep, and exit. The existing font pickers may still save global settings, whose serializer excludes active book overrides. Exit restores the global layout after the reader session is flushed.

Files use `/.crosspoint/reading_stats/epub_<existing-book-hash>/reader_prefs.json`. This existing durable directory already participates in the finished-book move transaction. The format is version 1 with a sparse `overrides` object. Known keys use CrossPoint's global JSON spelling. Unknown top-level and override keys survive saves. Reset clears supported overrides and preserves unknown keys.

Reading accepts at most 4096 bytes. Invalid, oversized, unreadable, or unsupported versions disable writes for the open book. A recovered temporary file is promoted before its path is reused. A save writes and verifies a temporary file, renames the previous file to a backup, then promotes the temporary file. A failed promotion attempts rollback. On reopen, an existing primary file takes precedence, followed by the backup and then the temporary file. Primary corruption is preserved for review. This protects recoverability without claiming that a FAT rename survives every power-loss scenario.

Cache clearing preserves both the native preference file and CrossInk `reader_settings.bin` files, including their transaction artifacts. A preference file found under a cache or a legacy FNV cache identity is migrated on save. Finished-book moves first preserve a recovery copy in the old cache. An unreadable preference file blocks that automatic move and keeps the book in place.

When no native preferences exist, the reader can load compatible values from a
CrossInk `reader_settings.bin` in the current or legacy FNV cache. Existing
native preferences take precedence. An unchanged import remains read-only; an
edit or reset saves native preferences, while preserving the original binary.
Unreadable records and recovery artifacts block writes. A named SD
font can import with its point size when the book owns both fields. Without a
compatible owned font name, the size stays in the original record. Journaled
Move to Read copies the original settings and dictionary selection. The older
automatic move stops when it cannot preserve legacy settings. Unsupported
values remain in the original settings file. See
[the selected migration inventory](RC2_SETTINGS_INVENTORY.json).

`scripts/preview_crossink_book_settings.py` inspects a local copy of a CrossInk
record without writing settings. It reports directly comparable values as
candidates and lists remaining settings for review. It reads versions 1–17, including CrossInk 2.0.0 stable. An optional local `--current` native preferences copy
identifies conflicts.
An existing native file takes precedence as a whole; the tool does not propose
a patch or apply a migration. Versions 14–16 add text darkness, two-tone
antialiasing, and ruled lines. The preview lists these values when the book
owns them. The reader imports an owned text-darkness level from versions 14–17 and an
owned ruled-line shade from versions 16–17. Native overrides, including
Normal text and Off for ruling, take precedence. Resetting the book to
defaults records inheritance and leaves the legacy file intact. If the card
read fails, saving another setting preserves the chance to retry on reopen.

## Resource budget

On the X4 Pro, each preference snapshot uses 152 bytes. The scope uses 316 bytes, including its two snapshots and Safe Mode state. A complete book setting uses 160 bytes. The reader store adds two path strings and a Boolean. No task, framebuffer, or per-page allocation is added. JSON parsing and serialization allocate only during cold settings/file operations. Input and output use checked fixed-size buffers of at most 4097 bytes. JSON nodes coexist with the input buffer during parsing and with the output buffer during save. Exact allocator overhead and runtime stack/heap headroom still require device measurement. The byte verification uses a 64-byte stack buffer. The menu adds one row to the existing reserved list.

## Hardware checks

1. Open an EPUB at a known passage. Change font size, orientation, and one spacing option through both available reader menus. Exit and reopen. The book should retain those settings and its passage.
2. Open a second book. It should use the global defaults. Open global Settings and change a default. A book without that override should inherit the new default. A book with that override should retain its value.
3. Reset the first book to global defaults. It should retain its passage, rebuild its layout, and inherit the current defaults after another reopen.
4. Repeat with an SD font, missing SD font, TXT, and Markdown. Check portrait, inverted portrait, and both landscape orientations.
5. Open a font picker, change an option, then sleep before closing the picker. Wake and reopen the book. Check that the book preference survived and global settings stayed separate.
6. Clear the book's page cache. Its preferences and reading state should survive. Complete a disposable book with move-to-Read enabled and verify its preferences after the move.
7. With a backup in hand, test a write failure or unsupported preference version. Saving should report failure after the next reader repaint, keep the existing file intact, and leave global defaults intact after exit. Sleep and exit log failures when a dialog cannot be retained.

Software checks, review coverage, and firmware hashes are recorded with the candidate artifact. Hardware validation is pending.

## CrossInk RC records

Versions 11–13 add image grayscale, half-pixel character spacing, and publisher
fonts. The decoder validates the version-specific byte count and override mask.
The preview retains unsupported fields rather than treating them as older data.

Image Display plus an explicit grayscale override maps to the matching native
Display or Display (B&W) choice only when both fields are owned by the book.
Whole-pixel character spacing within the native -2 to +2 range maps exactly;
half-pixel values, wider spacing, built-in fonts, and publisher-font choices remain
unmapped. The original CrossInk file is never rewritten. Existing native book
preferences still take precedence.

An explicit Default, Balanced, or Light rendering-profile flag now imports
independently of the layout mask. The snapshot's incidental profile does not
create an override. Invalid profile values remain unmapped. Reset to global
settings records the reset in native preferences and leaves the CrossInk
source intact. Safe Mode imports separately from the rendering-profile flag.

## Named font migration

The November 12 WIP imports named SD fonts from global CrossInk preferences and
per-book records. Names must be valid UTF-8, fit the native 31-byte limit, and
contain no path separators or control characters. Empty names, built-in font
IDs, and longer names stay unmapped. The version-specific per-book font mask
is honored, including its move from bit 18 to bit 19 in version 11.

Global imports preserve an existing native font and size unless replacement is
requested. A matching font can supply a missing size. Per-book imports preserve
the whole existing native preference file. Importing does not copy or convert
font files: the native loader resolves installed families and uses its existing
fallback if a family is missing. The per-book fallback retains the requested
name and size for a later open. Global fallback follows the existing loader and
can clear an unavailable selection. Original CrossInk records remain intact.

This adds 32 bytes to the temporary binary-decoder result. It adds no resident
reader state, task, scan, or storage format. Global JSON imports add a name of
up to 31 bytes plus its terminator and JSON node overhead through the existing
document allocator. Device validation is pending; this checkpoint is not a
firmware release.

Validation: 79 focused checks passed in 4.16 seconds, including the decoder's
3,343 reference/malformed records, global import, original-file preservation,
save/reopen, and existing font-fallback tests. The default X4 Pro build passed
in 76.98 seconds, with 113,124 bytes of static RAM and 5,655,726 bytes of flash.
The decoder result is 60 bytes in the X4 Pro ELF. The build retains the existing
local SDK edits in `SDCardManager.h` and `SdmmcBlockDevice.cpp`; this batch does
not change or publish them.

For the next device batch, reopen a backed-up book whose legacy settings name
an installed SD font. Check its family, size, reading position, and the global
font after closing it. A book requesting an unavailable font should still open
through the native fallback without replacing its saved preference.

## Safe Mode migration

CrossInk's per-book Safe Mode flag now imports without discarding the saved
layout. It temporarily disables embedded styles and Focus Reading while
retaining their underlying values. The rendering profile remains the record's
independent choice. CrossInk's guide setting has no active counterpart in this
build and remains unmapped.

Changing an unrelated setting, such as font size, keeps Safe Mode active and
saves the underlying style choices. Changing embedded styles, Focus Reading,
or rendering profile leaves Safe Mode and restores the other underlying
choices. Reset to global defaults clears it. Global settings reloads update
inherited choices without replacing the book's explicit overrides.

Native version-1 preference files gain an optional Boolean `safeMode` field.
Older files default to false; older firmware ignores the field. An unchanged
legacy import stays read-only. Subsequent edits use the existing checked native
writer and preserve the original binary. Invalid Boolean values block writes.
The reader captures settings under RenderLock before saving; lifecycle callers
reuse their existing lock. No worker or per-page allocation is added.

The cumulative host suite passed 2,256 checks in 78.40 seconds. Two further
tests passed for 112 ownership/edit combinations and all three rendering
profiles. The X4 Pro build passed in 141.06 seconds with 113,132 bytes of static
RAM and 5,656,646 bytes of flash. This WIP retains the same uncommitted SDK
changes noted above. Independent storage review and device checks remain for
the cumulative firmware candidate.

The next device check should open a backed-up Safe Mode book, change its font
size, and reopen it. Then change its rendering profile: the underlying style
choices should return. Reset should restore global defaults and the reading
position should remain intact throughout.

## Per-book dictionary

The reader menu and toolbar More open a scrolling dictionary picker. It owns
folder names discovered by the existing registry, plus Use global dictionary
and None. No dictionary data remains open in this picker. Folder names must fit
the existing 31-byte setting; longer names are not selectable.

The existing version-1 JSON stores `dictionaryName` in `overrides`. A string
pins that folder, an empty string pins None, and null records inheritance.
An absent key permits import from CrossInk's `dictionary.bin` in the current
or legacy FNV book cache. Null prevents the old file from reapplying after a
user selects Use global. Layout settings do not need to be discarded to import
an older dictionary choice.

Legacy paths under `/dictionaries` and `/.dictionaries` map from folder/index
stem to the native folder name. Files are read at most 127 bytes and never
rewritten. Unsupported paths, read errors, and a same-named folder in both
roots prevent automatic import and keep the source intact. The native registry
still determines the actual index file. Global legacy dictionary import is
separate from this per-book change.

For the next device check, give two books different dictionaries, reopen both,
then select None and Use global in turn. Confirm that lookup follows each book
and that exiting restores the global choice. Change a global default while a
book has a pinned choice; that book should retain its choice.

The dictionary picker object is 1,228 bytes before its discovered entries and
path strings; each `DictionaryEntry` is 48 bytes before string storage. It uses
the existing registry's directory scan and holds that list only while open.
Rows borrow those owned names, so repainting does not allocate a new list.
The EPUB menu object is 5,204 bytes. Device heap headroom still needs measurement.

Dictionary checkpoint validation: 75 focused settings tests, the picker and
reader handoff test, and the four menu preflight checks passed. After correcting
two source-extraction boundaries, the final full suite passed all 1,827 checks
in 42.07 seconds. The final incremental X4 Pro build passed in 37.16 seconds
(the initial build took 121.66 seconds). Hardware behavior remains unverified.

Rendering-profile import checks: 95 affected host tests passed in 0.91 seconds.
The firmware decoder matched 2,112 reference and malformed-record cases.
The default X4 Pro firmware built in 67.14 seconds.
No additional settings field, allocation, or persistent format was introduced.
The existing native override and reset paths handle the imported profile.
Device verification remains pending: open a book with a legacy Balanced or Light
profile, confirm the selected profile, reset it to global, and check the passage.

## Line spacing

Text Settings and both EPUB controls use the 70–200% range. Touch and the
inline buttons adjust by one percentage point. The physical side buttons
adjust by five. The global and per-book CrossInk importers preserve the
exact saved percentage in that range.

Native settings store `lineHeightPercent`. Old per-book and global
`lineHeight` presets retain the same render multiplier and cache identity.
The oldest global `lineSpacing` presets still load. Saves also write the
closest old preset so an older build can read a familiar value. Non-preset
spacing can render differently on an older build. The per-book writer saves
both fields together. If an older build changes the preset or removes it to
reset the override, this build uses that change when it reopens the book.
A matching pair restores the exact percentage. The current book's override
remains separate from the global default.

The bundled web Settings page shows line spacing as a percentage. Existing
clients can read and write the preset on `/api/settings`. Clients that need
the exact value can read `/api/settings?lineHeight=percent` and post
`lineHeightPercent`.

The layout uses the existing section-cache format. Changing line spacing
repaginates through the existing passage-resume path. The host checks verify
cancellation, saved values, and identical multipliers for all seven old
presets. Screen fit and passage resume still need hardware validation.

## Independent margins

Horizontal and vertical margins now use CrossInk's 5–150-pixel range with
one-pixel steps. Both controls are available in Text Settings and the tabbed
reader menu. They reuse the existing interval slider, including cancellation,
touch dragging, and five-pixel side-button steps. No 146-entry option list is
allocated. The tabbed menu keeps two four-byte labels for its live values.

The reader viewport and shared live preview use the two axes. Oriented panel
insets remain reserved; top/bottom bars reserve the greater of their height
and the vertical margin. Full-width progress bars retain their independent
geometry. A large vertical margin can leave no text in the smaller preview
pane; its caption remains visible. The preview does not simulate publisher
CSS, images, or grayscale.

Global and per-book JSON use `screenMarginHorizontal` and
`screenMarginVertical`. An old `screenMargin` initializes both axes only where
an explicit axis is absent. New native book saves replace the old common key
with the supported sparse axis keys. Horizontal keeps its existing mask bit 5;
vertical uses bit 18, leaving font, dictionary, and indexing bits unchanged.
Global saves retain a horizontal `screenMargin` alias for older clients, and
legacy web writes still set both axes unless explicit axis keys are provided.
A new-format load does not request a rewrite merely because the alias exists.

Each axis has independent override ownership. Reset, book exit, and global
reload use the existing preference scope. CrossInk binary imports now map each
owned margin separately, including unequal values and values above 40. The
explicit global import preserves native choices unless replacement is selected.
Original CrossInk records remain unchanged. Safe Mode and unsupported fields
remain migration work under G3.

No cache structure changes: section cache validation already checks viewport
width and height, so a changed text area rejects its old layout. Existing
content-offset restoration handles layout changes. The old single-margin
viewport overload remains available for unchanged callers.

The X4 Pro ELF measures the preference snapshot at 81 bytes, the scope at 172,
the tabbed menu at 5,272, and the reused interval picker at 1,156. The checked
picker allocation coexists with its retained parent only while the dialog is
open and is released through normal activity ownership. The Text Settings
object is 2,296 bytes before its existing font/row vectors; it gains one margin
row. No new task, network connection, framebuffer, or per-page allocation is
added. Runtime heap and visual/input behavior remain device checks.

For hardware QA, give one book margins of 7 horizontally and 33 vertically,
then another book different margins. Reopen both and rotate the reader. Check
that each retains its own layout and content position. Cancel a slider change,
then reset one book to global defaults and confirm the other stays unchanged.

Verification for this margin batch: 91 focused checks passed in 12.24 seconds.
The cumulative 2,240-case run passed 2,239 cases in 242.39 seconds; its only
failure was a web fixture missing the new settings fields. After updating that
fixture, it and the two additional global/native migration checks passed in
1.49 seconds. The binary decoder agrees with its reference on 3,192 records.
The final default X4 Pro build passed in 65.85 seconds, with 113,124 bytes of
static RAM and 5,654,298 bytes of flash. These are host/build results; no new
firmware has been installed and no device acceptance is claimed.

## Paragraph-indent policy

Indent style has three choices: Fixed spaces, Book's Style, and Force indent.
Existing native settings stay in Fixed spaces and retain their saved width.
Book uses CSS indents when extra paragraph spacing is off. Force keeps nonzero
publisher/inherited indents and adds a one-em fallback to paragraphs with zero
or missing indents. Both book policies preserve hanging indents. The text
preview has no publisher CSS, so Book shows no indent and Force shows its
fallback. Embedded-style and render-mode controls retain their existing role.

The policy is a separate optional per-book field, `paragraphIndentMode` (0–2).
Its mask is bit 19; existing field/font/dictionary/indexing/margin bits do not
move. The scope captures, projects, saves, resets, and restores it alongside
other native book choices. Global saves during a book override retain the
global policy. CrossInk formats 2–13 import only a valid owned Force field;
source binaries and existing native preference priority remain intact.

The compiled X4 Pro snapshot is 82 bytes; the scope is still 176 bytes and the
complete book setting is still 92 bytes. `ReaderRenderSpec` is 24 bytes,
`ParsedText` 440, and the parser 1,668. These are object sizes, not runtime heap
or stack peaks. The mode adds no task, framebuffer, or retained dynamic buffer.
The reader menu reserves one more existing row; its object is 5,332 bytes.
Section headers grow by one byte. Native settings retain their layout, while
version 81 invalidates derived completed and partial section caches.

Clipping signature version 2 now covers indent width and mode. Source-offset
clippings retain their text anchors. Older page-only highlights require a
matching layout signature; the saved clipping text and navigation entry are
preserved. No reading-progress or clipping file is rewritten by migration.

## Inspecting a backed-up reading position

From the fork checkout, run this against one extracted EPUB cache directory.

```sh
python3 scripts/preview_crossink_progress.py /path/to/backup/.crosspoint/epub_123
```

The preview reads the primary and backup, checks RC3 records with their CRC,
and prints the saved chapter, page, page count, and text offset when present.
`native_hex` is the exact byte representation of that position for the
CrossPoint reader. By default the command reads these two files.

A native primary and a different RC3 backup can come from either an upgrade
or a rollback. The preview shows both and leaves the choice open. Exit status
2 means the choice is open or both records are unusable. Status 1 means
the input could not be inspected.

After an interrupted native save, add `--inspect-staged` to inspect
`progress.bin.tmp`. The preview labels a decodable native record
`uncommitted`. It can be left over from an earlier save. Only the primary
and backup determine the selected position and exit status.

## Hold a word

Reader settings offer Look Up, Clip, or Ask Every Time. An existing native settings file
without this preference keeps the action menu. A fresh profile defaults to Look Up.
In the book menu’s Settings tab, **Hold a word** can pin any of the three choices to
that book or restore **Use global setting**. A pinned choice survives a later change
to the global default, even when the two originally matched.

Lift your finger on one word to use the chosen action. Drag to select a passage and
choose the action after releasing. When lookup is unavailable, the selection offers
Clip and Bookmark. Version-17 CrossInk records store the choice separately from
layout overrides. The Mac preview and the reader import that field even for a book
with the global layout. When a book already has native preferences, its hold action
and guide dots follow the native choices or global defaults. The old CrossInk
file stays intact.

The personal X4 Pro development build produced a 5,864,112-byte image and used
113,764 bytes of static RAM. Test87 was 1,328 bytes smaller with the same static
RAM usage. Runtime heap and touch response still need an on-device check.

## Dictionary fallback

A lookup starts with the dictionary selected for the book. When it has no
entry, the reader tries the other installed dictionaries in folder-name order.
If both dictionary roots contain the same folder name, the visible root comes
first. A match shows its folder name in the definition header. Back reopens
the definition from the same dictionary. The book’s preferred dictionary stays
selected for the next lookup.

An error reading the preferred dictionary is reported immediately. A damaged
secondary dictionary can be skipped when a later one has the entry. A search
that encounters an error and finds no match reports the error. Searching is
synchronous and may take longer while building indexes for new dictionaries.
First-lookup delay and header legibility still need an X4 Pro check.

## Per-book dictionary history

A word lookup appends one line to `dictionary_history.txt` in the open EPUB’s
cache. Direct matches, stems, alternate forms, and misses use CrossInk’s
status letters. After a match, a tab and the installed dictionary’s path
follow the status. CrossInk’s stable reader reads the word and status within
its existing 255-byte line limit. Earlier records have no source path.

Looking up a word within a definition adds another entry. Back, a failed
dictionary read, and a definition that cannot be laid out add none. Saving
the history is best effort. If the SD write fails, the definition stays
available. The next append discards any unfinished tail after the last line
ending. Cache cleanup keeps the history and its recovery files.

Open **More → Lookup History** in the EPUB menu. It shows up to 50 words, newest
first, with older CrossInk records after the current book’s records. The symbols
show an exact match (√), stem or alternate form (~), suggestion (?), or miss (×).
Tap a word to reopen its definition. A saved source identifies one installed
dictionary. If that dictionary is missing, the reader says so. Earlier records
without a source use the book’s selected dictionary and normal fallback.

Hold a row, or hold and release Confirm, to delete that occurrence. Cancel keeps
the entry. The replacement preserves the other records, including duplicates
and any incomplete tail. A changed file must be reloaded before deletion.
If old transaction files have overlapping or unverifiable FAT chains, cleanup
stops and leaves them in place.

The history screen retains 50 short labels and file offsets. It reads the full
word and source on selection. Host tests cover the newest-50 limit, UTF-8,
old cache files, duplicate removal, missing sources, failed writes and renames,
and Back navigation. Touch handling and SD latency still need a device check.

### Spelling suggestions

After the installed dictionaries have been searched, **Did you mean?** offers
up to six nearby headwords from the preferred dictionary. Choose a word to
open its definition and record it as a suggestion in Lookup History. Back
dismisses the choices. Inside a definition, Back keeps the original passage.
Reopening a history entry with a recorded source looks up that exact entry.

The reader checks at most three index samples (768 entries), ranks by byte
edit distance, and shows repeated headwords once. Device timing is pending.
[CrossInk stable dictionary lookup](https://github.com/uxjulia/CrossInk/blob/v2.0.0/src/util/Dictionary.cpp)

### Dictionary font

With a dictionary and an SD font installed, open **Settings → Reader →
Dictionary font** to choose a family for definitions. **Dictionary font size**
sets its point size. **Use reading font** follows the open book’s family.
If the book uses an SD font, its definitions can use that family at a different
size. **Use reading size** follows the book’s point size.

The definition viewer applies the same font to styled entries, plain text,
and word selection. Closing the viewer reloads the book font. In the EPUB menu’s **Settings** tab, choose **Dictionary font** or
**Dictionary font size** to override the global choice for that book. Choose
**Use global setting** in the family list to clear both overrides. When a book’s
family is missing, the viewer tries the global choice, then the reading font.

The reader imports an explicitly selected family from CrossInk book settings
version 5 onward and its point size from version 7 onward. An explicit native
choice or reset wins. If an old file is unreadable alongside valid native
settings, the other native settings remain editable and import retries on reopen.

When a bitmap or vector font cannot draw a definition page, the viewer frees
its font caches and retries once. With a vector font it discards any partial
frame before refreshing the panel. A second failure
switches a dictionary lookup to the book font, then the built-in font if
needed. The viewer rewraps plain text or retrieves the styled entry from the
same dictionary using the original lookup word. Page numbers are clamped to
the new layout and word selection resets. This recovery does not write book
settings or lookup history. An individual unsupported character uses the
font’s usual replacement glyph.

The personal X4 Pro build also reads OpenType fonts with CFF outlines, including
OpenDyslexic. These fonts use the existing SD font picker for books and
definitions. [CrossInk stable X4 Pro configuration](https://github.com/uxjulia/CrossInk/blob/v2.0.0/platformio.ini#L495)
