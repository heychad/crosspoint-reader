# CrossInk RC shortcut audit

The November 11, 2026 audit used CrossInk `v2.0.0-rc`, commit
`b8feaec4d10ecb484ed80e326f01f2a3ea949331`. The fork remains based on stable
CrossPoint 2.0.0. This audit covers mapping and trigger support for the X4 Pro;
it does not certify hardware behavior or complete feature parity.

## Catalog coverage

| Catalog | Supported mappings | Handling |
| --- | --- | --- |
| Power tap/hold | 36 direct mappings | Includes separate Sleep Only/Wake Only and RC actions 36–40. Quick Actions uses its ownership check. |
| Side tap/hold | 41 direct mappings | Shared actions plus seven side-only chapter, size, and rotation values 64–70. |
| Power+Up and Up+Down | 33 direct mappings each | Uses the separate chord catalog. Removed values 2–3 are rejected. Quick Actions uses its ownership check. |
| Home tap/hold/double-tap | 38 direct mappings | Preserves Home-specific values 23–25. Quick Actions uses its ownership check. |
| Five Quick Actions slots | 33 accepted source values, including empty | Preserves all five slots together. Unsupported values reject the group; existing slots remain. |
| Edge swipes | All 13 RC values | Converts to native Action IDs; the scrolling picker and reload validation preserve the three RC additions. |
| Two-finger swipes | All 13 RC values | Keeps the RC values. Duplicate actions retain the existing single-direction policy. |

The native import tests check every value from 0 through 255 for power, side,
chord, Home, and Quick Actions slots. Unsupported values leave the destination
unchanged. These tests use the tagged RC's persisted catalogs, not menu order.
They do not prove that every mapped action is available in every context.
Existing hardware, reader-format, and experimental-feature gates still apply.

## Scope decisions

- Guide dots use CrossInk value 5 for a single button or Quick Actions slot and 12 for a chord. The native reader action is 50 and the Home action is 37. Existing action IDs retain their meanings.
- Nearby sync remains Skip.
- Long Back/Menu and front Left/Right hold triggers are not X4 Pro inputs. Its
  pinned SDK profile has physical Up, Down, and Power buttons, plus touchscreen
  Home. Do not add phantom controls to imitate another board.
- Quick Lock stays out of edge and Quick Actions slot pickers because it needs
  an identifiable physical unlock gesture. Quick Actions cannot open itself.
- Power-only modes stay out of non-power pickers. Home's old Sleep Only value
  remains a compatibility alias for Sleep; Home does not control wake policy.

## Quick Actions ownership

Eleven RC physical triggers apply to the X4 Pro: Power tap/hold/Up chord, Home
tap/hold/double-tap, Up+Down, and four side tap/hold bindings. All have migration
paths. Current ownership and conflicting source bindings are preserved.

The source-owner check now inspects all 15 RC fields, including the four
non-X4-Pro inputs. A source containing a conflicting front-button owner no
longer imports a second owner. A source selecting a front-only trigger does
not install a phantom X4 Pro binding. The added fields extend the static
inspection table; they add no input route, task, or allocation.

## Evidence and remaining work

`RcShortcutCatalogTest.cpp` covers the catalog ranges and front-owner conflict.
The 40 focused catalog/import tests pass. Earlier gesture tests cover RC edge
values, sparse picker persistence, cancellation, and allocation failure.
The default X4 Pro build passed in 65.56 seconds. The prior full host suite
passed all 1,781 tests before this bounded ownership-table change.

The catalog audit is complete for the selected X4 Pro scope. Cumulative release
review, enabling unfinished experimental features, and device validation remain.
The audit must be revisited when selecting a different CrossInk tag.

## Native-control reconciliation

The current `SettingsList.cpp` exposes the native Power, side, chord, and Home
controls. `ReaderGestureInput.cpp` dispatches shared reader actions;
`EpubReaderShortcuts.cpp` adds the format-specific actions and availability
gates. Together with the completed catalog audit, this establishes A2's selected
X4 Pro implementation. Migration gaps remain G3 work, and absent controls from
other boards are not X4 Pro gaps. No hardware acceptance is inferred.

A fresh scoped run passed 137 shortcut, ownership, preference, and menu checks
in 1.26 seconds. The original A2 table entry was stale after the later mapping
work; it is now marked Built. No input code was changed by this reconciliation.

## RC2 and menu-navigation boundary

November 13 comparison with `v2.0.0-rc2` (`959e3d1575cf`): the persisted
shortcut catalogs in `CrossPointSettings.h` are unchanged. Its additions are
the fading-fix capability declaration and tilt-sensitivity support. This
catalog comparison does not certify RC2 input routing or adopt its SDK.

RC2 `getSettingsList()` adds `menuNavigation` only when
`deviceHasFrontButtons()` is true; that capability is false for its touch
profile. Directional/Classic changes front-button navigation on supported
boards. The pinned X4 Pro has Up, Down, and Power plus touch, so this fork keeps
native SDK menu navigation. Its profile also has no slide switch or IMU.
These fields are board exclusions in the [settings inventory](RC2_SETTINGS_INVENTORY.json),
not missing X4 Pro controls. The native reader-menu style is a separate choice.
