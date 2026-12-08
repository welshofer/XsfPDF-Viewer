# XsfPDF

XsfPDF is a native, read-only PDF viewer for Windows. Open a folder of papers
without importing them, read a book in facing pages, or line up two revisions
and drag a divider to see what changed. Files stay on your machine; there is
no account, upload, or background index.

![XsfPDF displaying PDF pages 239 and 240 of Calculus Made Easy side by side](docs/screenshots/facing-pages.png)

## Reading and comparing

- **Find your place.** Browse a folder, follow the document outline, or switch
  to a grid of pages. Find starts on the page you're reading and can match
  case or whole words. Reading positions are saved locally and can be cleared.
- **Choose how to read.** Switch between single-page, continuous, and facing-page
  layouts. Pick original, sepia, dark, or midnight paper independently of the
  window theme. Press **F11** to hide the controls.
- **Compare two PDFs.** Pair the pages you want, even if their numbers differ.
  Keep zoom and scrolling linked and choose side by side, overlay, wipe, or a
  pixel difference view. This compares what the pages look like, not their text.
- **Work with what's on the page.** Select and copy text, take a region snapshot,
  print, or press **F7** for a screen-reader-accessible text view. Text search
  and extraction require a PDF text layer; there is no OCR or editing.

| Follow a chapter on sepia paper | Skim the book in the dark page grid |
| --- | --- |
| ![Chapter outline beside the equations on printed page 239](docs/screenshots/outline-and-paper.png) | ![Dark page grid with numbered thumbnails from Calculus Made Easy](docs/screenshots/page-grid.png) |

Screenshots show Silvanus P. Thompson's *Calculus Made Easy*, second edition
(1914), a work in the public domain in the United States. The PDF itself is
not included.

## Build and run

This repository distributes **source only**. No installer is needed. On
Windows 10 (build 19041 or newer) or Windows 11, use Git, PowerShell, and
Visual Studio 2022 or its Build Tools. In **Visual Studio Installer**, select:

- **Desktop development with C++**, including the **MSVC v143 x64/x86** tools.
  On an ARM64 PC, also select the **v143 ARM64/ARM64EC** build tools.
- **Windows 11 SDK (10.0.26100.0)**.
- **C++ Universal Windows Platform tools** and **.NET WinUI app development
  tools** (`Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools` and
  `Microsoft.VisualStudio.ComponentGroup.UWP.BuildTools` in Build Tools).

From PowerShell in a short checkout path (for example, under `C:\src`):

```powershell
git clone https://github.com/welshofer/XsfPDF-Viewer.git
Set-Location XsfPDF-Viewer
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\build.ps1 -StageOnly
.\build\winui-bin\XsfPDF.exe
```

The first build needs internet access to fetch the [pinned MuPDF source and
submodules](dependencies.psd1) and restore the [WinUI packages](winui/XsfPDF.vcxproj).
It builds for the native architecture (x64 or ARM64). Keep the entire
`build\winui-bin` folder together: the viewer needs `XsfPDF.Renderer.exe`,
the runtime DLLs, and the resources alongside it. Subsequent application-only
builds can use `.\build.ps1 -StageOnly -SkipDependencies`.

Press **Ctrl+O** to open a PDF, **Ctrl+G** to jump to a page, **Ctrl+F** to
find text, or **F9** to toggle the navigator. The [reference guide](docs/reference.md)
covers the other shortcuts, rendering architecture, limits, and tests.

## License

XsfPDF's own source code and project assets are licensed under the
[GNU Affero General Public License](LICENSE), version 3 or (at your option)
any later version (`AGPL-3.0-or-later`). Dependencies and the book excerpts
shown above are not relicensed by this grant. See [Third-party notices](THIRD_PARTY_NOTICES.md).
