# XsfPDF reference

For prerequisites and a first launch, see [Build and run](../README.md#build-and-run).
Commands in this guide are run from the repository root.

## Browsing a folder

Use the **top-left sidebar button** or **F9** to show/hide the file browser.
Its tooltip and accessible name change between "Show file browser" and "Hide
file browser"; it stays available when the pane is hidden. **Drag the divider**
between the browser and document to change the sidebar width; its resize cursor
and hover highlight identify the hit area. Keyboard users can focus the divider
and use Left/Right (Shift for finer steps), Home, or End.
The sun button switches light/dark appearance. Visibility, width, and theme are remembered in
`%LOCALAPPDATA%\XsfPDF\settings.ini`.

The reader fits a **640-DIP** window. Below 900 DIPs the file browser opens over
the document; dismiss it with F9, Escape, a click outside it, or a file click.
Widening the window restores the inline pane's previous visibility and width.
Page navigation, zoom, Open and the browser toggle stay on the toolbar. Page
layout, Find, theme and Close move into **Reading tools** (`…`); shortcuts don't change.

Open a folder with the **folder icon** beside Files, type a folder path and press Enter, or expand
the folder tree. Click a PDF in the file list to view it immediately. Arrow-key
selection also opens files, with a short debounce during rapid navigation.
**Refresh** updates folders/files and reloads the current PDF. The PDF list is
usable as soon as the folder scan returns, while child folders appear in batches.

The **Pages** sidebar updates thumbnails when you rotate or reload a PDF.
If the thumbnail worker stops responding, **Retry thumbnails** restarts just
the sidebar preview without interrupting reading or printing. You can read a
password-protected PDF after unlocking it; the separate thumbnail worker does
not receive the password.

You can also use the **Open PDF icon**, drop a file on the window, or pass a filename:

```powershell
& .\build\winui-bin\XsfPDF.exe 'C:\Documents\example.pdf'
```

## Reading

| Control | Behavior |
|---|---|
| Single page / Ctrl+1 | One page; fitted pages turn with the mouse wheel |
| Continuous / Ctrl+2 | Continuous vertical scrolling |
| Two pages / Ctrl+3 | Facing pairs: 1-2, 3-4, etc.; optional cover-page mode shows page 1 solo then 2-3, 4-5 |
| Page grid / Ctrl+4 | Virtualized thumbnails; double-click or Enter to read a page |
| + / - / Ctrl+wheel | Fast zoom; normal views support 1%-1600% |
| Fit page / F | Fit one page or the current pair |
| Fit width / W | Fit the width; permits vertical scrolling |
| 100% / A / Ctrl+0 | 96 logical pixels per 72 PDF points, adjusted for monitor DPI |
| Ctrl+R / Ctrl+Shift+R | Rotate view 90° clockwise / counterclockwise (view-only; persisted in reading history) |
| Left / Right | Previous / next page or pair |
| Page Up / Down / Space | Scroll, or turn fully fitted pages; Shift+Space goes back |
| Home / End | First / last page |
| Ctrl+G | Focus the page number; enter a number and press Enter |
| Drag page / Shift+wheel | Pan / horizontal scroll (hold Space to force pan on fitted pages) |
| Ctrl+T / Ctrl+Shift+T / Ctrl+W / Ctrl+Tab | New tab / reopen closed tab / close tab / cycle tabs (right-click tab for Close Others / Copy Path) |
| Ctrl+O / Ctrl+Shift+O | Open PDF / choose folder |
| Reading tools > Print / Ctrl+P | Print the active primary PDF using the Windows printer dialog |
| Reading tools > Document properties / Ctrl+D | View PDF metadata, version, page dimensions, file size, and permissions |
| Ctrl+L | Focus the folder path in the Files tab |
| Sidebar button / F9 | Show/hide the 4-tab navigator (Files, Outline, Pages, Search) |
| F11 / Escape | Toggle fullscreen Zen reading mode |
| Drag sidebar divider | Resize the navigator; width is remembered |
| Paper tone icon | Switch Original / Warm Sepia / Dark (hue-preserving) / Midnight OLED paper |
| Sun / Moon button | Switch light/dark chrome theme |
| F5 | Refresh folder and active PDF |
| Find icon / Ctrl+F / F3 / Shift+F3 | Floating Acrylic Find with Match Case, Whole Word, scrollbar hit markers, and text snippets |
| Select text / Shift+drag / Double-click / Triple-click / Ctrl+A | Smart drag-select on fitted pages, Shift+drag anytime, word/line/page selection; copy with Ctrl+C |
| Region snapshot icon | Drag a marquee on any page to copy a crisp 216-DPI PNG snapshot to the clipboard |
| Page text / F7 | Read the current page and follow its internal links with the keyboard or a screen reader |
| Outline tab / Reading tools > Document outline | Collapsible PDF bookmarks/outline tree |
| Alt+Left / Alt+Right / Mouse Back-Forward | Navigate link and outline Back / Forward stacks |
| Space in file browser / Escape | Expand quick look / restore the browser and selection |

### Reading, browsing, and comparison

The file browser explicitly shows **PDF ONLY (.pdf)**. `.PDF` and mixed-case
extensions are accepted; directories stay navigable. Open and comparison pickers
have a strict **PDF documents (*.pdf)** filter. Folder selection remains a folder
picker. The extension filter is not a substitute for MuPDF validating the file.

Find starts on the visible page, wraps to the beginning once, and yields to
visible-page rendering. It does not build an index. Enter / Shift+Enter moves
between hits (for example **3 of 17**). Open **Results** for the page-grouped
list: use arrow keys to browse, Right to expand a page, and Enter to jump.
Cancel clears the results and stops the search. Results are limited to 1,024
highlight segments per page and 5,000 per search; one hit can span several lines.

Selection stays on one page and respects the PDF's copy permission. Closing,
switching, replacing or minimizing clears the selection; Copy with no valid
selection leaves the clipboard unchanged. Internal links and outline destinations
support return navigation. HTTP and HTTPS links ask before opening in your
default browser. The viewer does not run PDF scripts.

**Page text (F7)** opens a keyboard-focusable, read-only view of the current
primary page. Screen readers can read the native Windows UI Automation text
range; Tab to an internal link and press Enter to follow it. Ctrl+Page Up/Down
in the pane changes page; F7 or Escape returns to the PDF. Restricted text is
not exposed. Image-only pages report that they have no text layer (no OCR).
This is the PDF's extracted text order, not a reconstruction of tagged headings,
tables, image descriptions, or a continuous whole-document reading order.

**Printing:** Choose fit to printable area or actual size, then choose a printer and
current page, all pages, or page ranges. Fit centers inside the hardware margins;
actual size centers on the physical sheet and clips at those margins. Pages rotate
to match the selected paper orientation. The existing unlocked worker renders PDF
print appearances in bounded bands at the selected printer's resolution. If the
PDF permits only reduced-quality printing, raster resolution is capped at 150 DPI;
if printing is prohibited, no job is created. The source file is held read-only
while printing; changed or unavailable originals must be reopened. **Cancel print** stops further bands
and asks Windows to abort the job; pages already sent to a device cannot be recalled.

Use the **Reading tools** menu to enable the current folder's **contact sheet**.
It is a virtualized grid of files, distinct from the page-grid layout. Only
realized file cards request thumbnails, using one low-budget worker and a
24-thumbnail cache. Locked/damaged/slow files retain a placeholder with an
explanatory tooltip. Opening a locked file offers password entry, retry and
cancel; passwords are never saved, logged, or passed as process arguments.

Type a filename prefix in the file list/contact sheet to navigate matching PDFs.
Arrow selection is debounced for quick preview. Space expands the document;
Escape restores the browser's prior visibility, focus and selection.

Reading history stores at most **64 entries / 480 KiB**, containing only paths,
file identity, page, zoom, fit/layout, and normalized scroll position. A changed
file's saved identity does not silently apply to its replacement. Concurrent
windows merge updates under a short lock. **Clear reading history** removes the
saved records. The file is local: `%LOCALAPPDATA%\XsfPDF\reading-history.txt`.
It contains no document text or passwords. **Continue Reading** on the empty
reader shows only the last three filenames and page numbers. Choose an entry to
resume; a changed or unavailable file leaves you on the empty reader with an
explanation. The list doesn't probe files until clicked, fetch thumbnails or
build a separate index. **Hide** only hides the list (restore it from **Reading
tools > Show Continue Reading**); **Clear** deletes the saved positions. A
small `.prefs` file beside the history stores only visibility and a clear counter
so another open window cannot restore pre-clear records.

Choose **Compare another PDF...** to open a second read-only document. Enter the
right-side page number and click **Pair** to pair it with the current left page.
Either pane can drive linked navigation. Page numbers keep the chosen offset
and clamp at document ends. Zoom buttons, wheel, scrollbars, and touch share
zoom/fit intent and relative scroll position, even on different-sized pages.
Uncheck **Link zoom / scroll** for independent reading. Changing comparison
views does not re-enable the link.

Choose **Side by side** for separate panes, **Overlay** to blend them with an
opacity slider, **Wipe** to reveal Before on the left and After on the right,
or **Difference** for a GPU-accelerated pixel-diff highlight (Direct2D
Difference blend + amplified crimson-coral delta map over a muted ghost of
Before). Drag the on-page divider with a mouse, pen, or touch, or tab to it and use
Left/Right (5%), Shift+Left/Right (1%), Home (all After), or End (all Before).
Escape cancels an active drag. The percentage slider provides the same reveal.
Moving the divider clips two full-size PDF surfaces; it does not resize,
stretch, or rerender the pages. Fit Page fits each sheet independently;
choose an explicit zoom to compare at the same physical scale. This is visual
comparison, not automatic registration or semantic diff. Closing the comparison
releases its renderer and leaves the primary PDF open.

### Recovery and sandboxing

The parser lives in a separate, restartable **sandboxed** renderer process
(`XsfPDF.Renderer.exe`). It launches with a Low Integrity restricted token
(`S-1-16-4096`), no `user32` / Win32k dependency, an explicit handle list,
read-only PDF handles duplicated from the UI process (never opening arbitrary
paths directly), and Windows process mitigation policies
(`WIN32K_SYSTEM_CALL_DISABLE`, `EXTENSION_POINT_DISABLE`,
`IMAGE_LOAD_NO_REMOTE`, `STRICT_HANDLE_CHECK`, `DYNAMIC_CODE_DISABLE` ACG on
native ARM64 and native x64 builds, plus `CHILD_PROCESS_CREATION_RESTRICTED` on
x64 hosts alongside an unconditional single-process
`JOB_OBJECT_LIMIT_ACTIVE_PROCESS` + `KILL_ON_JOB_CLOSE` job). A
worker crash does not close the shell; **Retry / reload** explicitly creates a
fresh worker. After 10 seconds without results, a busy worker is reported as
still working, not as a corrupt PDF; wait, retry, or cancel. There is no
infinite auto-restart.

Only active files are monitored via event-driven `ReadDirectoryChangesW` on the
parent directory filtered to the watched filename, with handle/identity
verification (rather than 1 Hz polling or library scans). Modification,
replacement, rename, removal, or lost access is reported and stale render
results are cleared. Reload follows a detected rename and preserves the reading
location when possible. Graphics device reset/recreation is bounded to three
automatic retries; further failure is visible and requires explicit retry.
Composition scale changes recreate the pixel mapping even at unchanged pixel
dimensions. Sleep/resume requests device recovery.

The four layout icons form a compact, mutually exclusive toolbar group, with a
visible selected state. They are native WinUI radio buttons using the standard
Page, PageList, TwoPage, and GridView icons; no downloaded icon pack is required.
Grid rows fit their tallest thumbnail plus the caption and gutter, so landscape
documents do not reserve empty portrait-height space. Mixed-size pages retain
their aspect ratios and normal reading order.
The Open PDF actions are icon-only, with accessible names and tooltips. Fit options
and fixed zoom percentages remain in the zoom menu. Normal WinUI keyboard focus
and UI Automation are used for the controls.

### Touch and trackpad

- Swipe left/right on a page that fits horizontally to move forward/backward.
  Two-up mode advances by a whole spread.
- Swipe up/down to scroll continuous and grid views. On a vertically fitted
  single page or spread, up/down turns pages instead.
- When the page extends beyond the viewport, dragging pans the overflowing axis.
  Small movements and diagonal gestures do not accidentally turn pages.
- Pinch on the touchscreen to zoom around the gesture position. Pinches never
  turn pages. Very large documents can zoom below 10% without reversing the
  direction of a zoom-out gesture.
- Trackpad pinch zoom is supported through WinUI scale manipulation and the
  Ctrl-modified wheel events used by touchpad drivers. The event's modifier is
  honored even when the physical Ctrl key is not down.
- Touch inertia is cancelled when the document or layout changes.

Existing PDF text, embedded fonts, images, transparency, annotations, and widget
appearances are rendered by MuPDF. The application never saves modifications or
enables PDF JavaScript. Fidelity depends on the document and renderer; this is
not a claim that every PDF will render perfectly.

## Resource behavior

- A dedicated sandboxed renderer **process** owns its MuPDF context/document.
  Visible tiles of a finalized display list rasterize in parallel across a
  bounded 2–4 thread MuPDF pool (`fz_locks_context` + `fz_clone_context`), and
  tile pixel payloads transfer through a bounded shared-memory ring
  (`CreateFileMappingW`) rather than chunked pipe copies.
- Lightweight internal-link extraction runs on page display, while full-glyph
  `fz_stext_device` extraction runs only on demand (Select text, drag/word/line
  selection, `Ctrl+A`, or Page text F7).
- Continuous pan/zoom frames decouple and throttle WinUI chrome updates
  (`refreshUi` / `updateReader`) onto a coalesced timer so interaction frames
  avoid XAML property churn.
- A reusable LRU retains up to eight parsed display lists, constrained by live
  allocation-tag accounting (normally 16 MiB). Text extraction retains one page,
  normally within a 4 MiB target. Oversize entries are not retained indefinitely.
- Visible page previews are prioritized, followed by visible **512-pixel tiles**
  with one-pixel overlap. Only adjacent small previews are prefetched.
- Zoom reuses the nearest cached sharp tile scale, with a small preview as
  fallback, then refines it. There are no
  zoom-sized full-page bitmaps. A low-resolution preview is only temporary;
  **every visible page, including the page grid, refines to display-resolution
  tiles**. Raster tiles are aligned to physical pixels to avoid filtering text
  between pixels.
- Zoom and pan coalesce on the next UI dispatcher turn rather than always waiting
  for a composition tick. Tile arrivals and busy swap-chain retries are
  refresh-paced. Tile-only frames reuse the visible tile plan and do not update
  the WinUI toolbar and scrollbars. No frame callback runs while idle.
  Only visible tiles and their nearest
  cached fallback are drawn; GPU uploads are limited to roughly 4 MiB per frame. Swap-chain
  presentation is nonblocking and accounts for the monitor's composition scale.
- CPU pixels and Direct2D bitmaps each normally have a **32 MiB reuse allowance**.
  Windows coordinate a shared 64 MiB target for optional cache reuse; comparison
  splits a window's reuse allowance. **Visible native-resolution tiles take
  precedence over that allowance** and cannot be evicted to make room for old
  zoom levels. Thumbnail resources have a
  separate small bound. The MuPDF store targets **48 MiB**, within a dynamically
  divided **192 MiB maximum allocator guard** per renderer. Its
  display list is included in that allocator budget, not an unbounded cache.
- These are component budgets, **not a hard limit on total process memory**.
  Windows graphics allocations, WinUI/runtime overhead, and third-party decoder
  allocations add to the working set. **WinUI 3 has a materially larger memory
  and disk footprint than the previous bare Win32 shell.** The interaction
  tests record process memory separately from the image-cache budget.
- **Rendering resolution is never reduced to meet a cache allowance.** The active
  working set is sized for the actual visible tiles, even with multiple windows
  or a 4K viewport. Optional/offscreen tiles are evicted first. Budget changes
  and memory-pressure trimming do not clear a stationary readable view.
  CPU copies are retained for device-reset recovery and accounted separately
  from GPU allocations. Consequently, large views can use more memory than the
  optional-cache target; a genuine allocation failure is reported rather than
  replaced by a permanently blurry page.
- Indexed row geometry uses prefix sums and point updates. Continuous zoom and
  individual page-size changes do not rebuild all document rectangles; grid row
  indexing changes only when its column count changes.
- Minimized/hidden surfaces and high-memory-pressure situations trim caches and
  parsed resources. Active-file/history maintenance uses a low-frequency timer;
  it does not continually render or index documents.
- Queued rendering is replaced when the view changes. MuPDF's abort cookie
  cancels obsolete runs, and document generations / tile identities reject
  stale results. A cancelled in-flight tile is explicitly requeued when a rapid
  zoom reversal requests it again. Result buffering is bounded.
- Folder enumeration has its own worker. The WinUI file list has a lazy
  `IVectorView` data source, avoiding a UI-thread allocation of a boxed object
  for every filename. Only explicitly browsed folders are enumerated, never a
  recursive library scan. Folder result revisions reject stale refreshes.
- Closing a PDF clears both image caches, the display list, document, and MuPDF
  store. Exiting terminates owned renderer helpers and joins filesystem workers. Nothing continues as an app background
  service.

## Build

See the [build prerequisites](../README.md#build-and-run) for x64 and ARM64.
The build finds Visual Studio with Microsoft's `vswhere`; the .NET targets
are compiler tooling, not the application runtime.

```powershell
.\build.ps1
```

The first build downloads official Artifex sources and their pinned submodules,
then builds the upstream Visual Studio solution's `libmupdf` target using v143.
`dependencies.psd1` pins MuPDF to:

```text
1.28.6 / da5f5eb890d7b3fb76903160b5f7f48ba1301492
https://github.com/ArtifexSoftware/mupdf.git
```

The source revision is checked before building. Compiler PDB access is
synchronized with `/FS`, and build parallelism is limited to two MSBuild nodes.
The app links the resulting static renderer library with link-time optimization
into **XsfPDF.Renderer.exe** and copies the Microsoft runtime beside the executable.
The WinUI executable does not link MuPDF. `winui\XsfPDF.vcxproj`
pins the WinUI 1.8, Windows App SDK runtime 1.8.260921001, and C++/WinRT packages.
`NuGet.Config` uses Microsoft's public package mirror. Only the WinUI and
runtime packages are directly selected, not the SDK's AI/ML feature packages;
the self-contained Microsoft runtime still carries some optional framework DLLs.
No WebView control, browser process, AI model, or ML initialization is used.

After the first successful dependency build, rebuild only the application:

```powershell
.\build.ps1 -SkipDependencies
```

Close the running application before deploying over `bin\XsfPDF.exe`. To build
and test without replacing the running version:

```powershell
.\build.ps1 -SkipDependencies -StageOnly
```

This produces `build\winui-bin\XsfPDF.exe`. The original Win32 UI source is
in `src\main.cpp`; the current WinUI 3 UI lives in `winui`.

The dependency checkout and object files are build-time material, not files the
application reads during normal use. `bin` is the runnable directory.

### Optional local packaging

You do not need a package to run XsfPDF. The public repository distributes
source, not these outputs. Packaging locally does not grant redistribution
rights for third-party binaries; see [third-party notices](../THIRD_PARTY_NOTICES.md).

```powershell
.\build.ps1 -SkipDependencies -StageOnly -Platform Auto   # native ARM64 or x64
.\tests\run-native-tests.ps1 -Platform Auto               # includes the independent MuPDF reference renderer
.\build-installer.ps1 -SkipAppBuild -Platform Auto        # Portable ZIP + Inno Setup installer
.\packaging\build-msix.ps1 -SkipAppBuild -Platform Auto   # MSIX package (pass -CertThumbprint or -CreateSelfSignedCert to sign)
```

**Packaging requires an interactive Windows desktop.** Every installer,
Portable ZIP, and MSIX build runs a fresh strict pixel check against the staged
app and helper. `-SkipAppBuild` only skips compilation. A failed check,
measurement-only run, prior run's report, incomplete case list, or changed
binary cannot authorize packaging. Do not run other desktop tests at the same
time. The compiler verifies the copied payload against the one-use receipt
before compressing it. Success creates
`dist\XsfPDF-<version>-<arch>-Setup.exe`,
`dist\XsfPDF-<version>-<arch>-Portable.zip`, and
`dist\XsfPDF-<version>-<arch>.msix` with matching `.sha256` checksums and
`.fidelity.json` receipts; it does not install or launch any package.
The pinned official Inno Setup compiler is installed per user under `.tools`;
its download checksum and Authenticode signature are verified first.
For Smart App Control compatibility on Windows 11, sign the MSIX or Setup
binary with a trusted code-signing certificate (`-CertThumbprint`), or use
`-CreateSelfSignedCert` for local development testing.

The installer uses only per-user locations/registry keys. Upgrades retain the
appearance preferences. Uninstall removes its own files and registration, not
the user's PDF documents or saved appearance settings.

## Verification

The tests use locally generated PDFs, not personal documents. Run:

```powershell
.\tests\make-fixtures.ps1
powershell.exe -NoProfile -File .\tests\winui-smoke.ps1
```

For broader coverage, build staging first, then run:

```powershell
.\build.ps1 -SkipDependencies -StageOnly
.\tests\run-native-tests.ps1
powershell.exe -NoProfile -File .\tests\reader-uia.ps1
powershell.exe -NoProfile -File .\tests\upgrade-smoke.ps1
powershell.exe -NoProfile -File .\tests\touch-smoke.ps1
.\tests\benchmark.ps1 -Label final -IncludeScans
```

The native suite covers worker protocol bounds, generated encryption/permissions,
scanned text limitations, rotated text geometry, search cancellation, internal
destinations, worker crash/stall recovery and abnormal-owner cleanup, indexed
layouts, gesture rules, and bounded multi-window reading-state persistence.
The native folder test enumerates 10,000 generated subfolders and checks early
PDF availability, stale work rejection and resumption. For the actual WinUI
640-DIP, large-tree and Continue Reading controls, run the focused desktop
test after staging the app and generating the usual fixtures:

```powershell
powershell.exe -NoProfile -File .\tests\winui-smoke.ps1 -SnapBrowserOnly
```

It targets its own diagnostic window and files; results are in
`tests\winui-results\snap-browser-report.json`.

The print tests feed real worker bands to a GDI memory bitmap and a mock spooler,
including rotated/cropped pages, 600-DPI line rules, print-only annotations,
reduced/no-print permissions, invalid ranges, cancellation and printer failures.
They do not open a printer or send physical jobs.

The reader UIA probe reads real TextPattern ranges and invokes internal links in
the staged viewer; it uses separate test settings and does not touch the clipboard.
It does not test Narrator speech or braille output.
The upgrade UI suite adds actual text selection/copy, outline/link navigation,
file replacement/rename/removal, password retries, quick look, contact sheets,
explicit comparison pairing, opacity overlay, and wipe input. For comparison
alone, `powershell.exe -NoProfile -File .\tests\upgrade-smoke.ps1 -ComparisonOnly`
tests both link directions and compares captured wipe pixels at 0/25/50/75/100%
against the unblended pages, using generated PDFs and no global pointer or
keyboard injection. The full suite records when injected shortcut
input cannot be verified instead of counting a different menu action as a
successful shortcut test.

`tests\fidelity.ps1` requires **zero channel error on sampled stationary text
and line edges** (at least 300 edge pixels per comparison), not just an empty
tile queue. An independent MuPDF render uses the scale expected from the
fixture, commanded view, viewport and window DPI. The comparison allows a
small integer capture-origin offset, never image rescaling. Cases include
120% zoom, continuous pan, two-up, enlarged grid, a 3840 x 2160 window with
at least a 3700 x 1800 PDF viewport, two additional live viewers, cache-budget
changes, and minimize/restore. Captures and observations are stored by run ID
under `tests\fidelity-results`. To investigate separately from packaging:

```powershell
powershell.exe -NoProfile -File .\tests\fidelity.ps1
```

Benchmarks report first submitted content, crisp-ready work, and separately
observed DXGI compositor timestamps. Zero presentation timestamps mean no usable
sample was available, not instantaneous presentation. Physical display scanout
is not measured. The `cachedInteractions` sections warm both endpoints of a
zoom or pan, reset input timing, then send 40 alternating inputs per gesture.
The benchmark reports p95 across **all** successful input submissions. A
one-refresh pass requires 40/40 complete native-cache hits and p95 within
the launch monitor's reported nominal interval. Coalescing or a cache miss
prevents that claim. The older `inputP95Ms` from the mixed open/zoom sequence
is a different workload.

The WinUI script uses Windows UI Automation and real pointer input: sidebar
toggle, file selection, exclusive layout buttons, grid double-click, both themes, all four
layouts, screenshots of real PDF pixels, 1600% zoom, rapid switching, a 2,000-page
PDF, complex vector rendering with repeated zoom reversals, explicit errors,
cache bounds, resource release, and clean process exit. It restores the previous
appearance settings and closes its own test process. Do not interact with its
window while it runs. Windows PowerShell is used for its built-in UI Automation
assemblies. Pass `-Executable .\bin\XsfPDF.exe` to test the deployed build.
For a run while another app must keep keyboard/mouse focus, add
`-SkipPointerInput`; that records the physical-pointer checks as skipped rather
than sending mouse input to the wrong application.

`powershell.exe -NoProfile -File .\tests\touch-smoke.ps1` additionally exercises
the production Ctrl-wheel route with no physical Ctrl press and injects native
Windows touch contacts for swipes, scrolling, pinch in/out, and zoomed panning.
It focuses the test reading area through UI Automation and refuses to inject
touch input if another application has focus. Keep its test window unobstructed.
The result is saved in `tests\winui-results\touch-report.json`. The pure gesture
rules are covered by `tests\gesture_tests.cpp`, including flick thresholds,
diagonal rejection, and suppression of page turns during pinch.

Screenshots and measured observations are saved in `tests\winui-results`. Timing and
memory values there are observations of these fixtures on this machine, not
universal performance promises. `inputToFrameP95Ms` measures the first pending
input through `Present1` accepting the updated frame, retaining the original
timestamp across busy retries. It does not measure physical display scanout or the
completion of every high-resolution tile. The legacy Win32 checks and their
output location are `tests\smoke.ps1` and `tests\results`, respectively.
A small layout regression test additionally
covers mixed-size pages, odd spreads, and virtualized selection across 200,000
pages; compile `tests\layout_tests.cpp` with `src\layout.cpp` using MSVC.

The optional `--diagnostics <file.json>` argument enables an explicit diagnostic
snapshot destination for the smoke test and isolates the instance from
single-instance handoff, saved window geometry, and personal settings/history.
Normal operation does not poll or log frames; active-file monitoring is
event-driven (`ReadDirectoryChangesW`) and history/memory maintenance is
low-frequency. A fatal UI startup error, if any, is reported visibly and
recorded in `startup-error.txt` beside that executable.

## Current limits

- Read-only viewing and printing: no editing, OCR, dynamic XFA, document
  scripting, media playback, or semantic diff.
- Text selection is per page; extraction may reflect the PDF's text encoding and
  reading order. Search is bounded to 5,000 highlight segments overall and 1,024
  per page, with a visible limit message; selection is bounded to 50,000 characters
  on a page. An outline is bounded to 4,096 entries / 32 levels.
- Page sizes are resolved on demand. In mixed-size documents, the scroll extent
  may settle as previously unseen pages are measured. Page-grid cells retain
  their actual aspect ratios and refine to their displayed pixel resolution.
  The separate folder contact sheet intentionally uses small file thumbnails.
- No OCR, dynamic XFA engine, document scripting, or media playback. Existing
  static form appearances are rendered.
- Resource guards reject documents over 200,000 pages, implausible page
  dimensions, or excessive MuPDF allocations. Directory listings stop at
  100,000 relevant entries and show an explicit limit message.
- MuPDF cancellation is cooperative during normal rendering. Explicit retry or
  cancel can terminate a stalled parser process without joining that parser on
  the UI thread. Windows process startup/filesystem/graphics APIs still have no
  hard real-time guarantee.

## Source and licensing

See the [project license](../README.md#license) and
[third-party notices](../THIRD_PARTY_NOTICES.md).
