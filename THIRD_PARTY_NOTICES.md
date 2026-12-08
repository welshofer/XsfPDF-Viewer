# Third-party components

XsfPDF's own code is licensed under [AGPL-3.0-or-later](LICENSE).
This source distribution does not include MuPDF, Microsoft runtime binaries,
or an installer. A local build obtains dependencies from their respective
upstreams. Those components keep their own licenses.

## MuPDF 1.28.6

- Copyright Artifex Software, Inc. and contributors.
- Source: https://github.com/ArtifexSoftware/mupdf
- Pinned revision: `da5f5eb890d7b3fb76903160b5f7f48ba1301492`.
- License: GNU Affero General Public License, version 3 or later, or a separate
  commercial license from Artifex.
- [Upstream license grant](https://github.com/ArtifexSoftware/mupdf/blob/da5f5eb890d7b3fb76903160b5f7f48ba1301492/README)
  and [license text](https://github.com/ArtifexSoftware/mupdf/blob/da5f5eb890d7b3fb76903160b5f7f48ba1301492/COPYING).
  The build links MuPDF into `XsfPDF.Renderer.exe`. Its bundled libraries
  and fonts have additional notices in the dependency checkout. The fixture
  generator, for example, embeds Nimbus Roman from `resources\fonts\urw`,
  which includes its own `OFL.txt`. No fixture PDFs or font files are shipped here.
- Upstream third-party notices:
  https://mupdf.readthedocs.io/en/latest/other/third-party.html

## Microsoft Windows App SDK / WinUI and C++ runtime

WinUI, the Windows App SDK runtime, C++/WinRT, and the Microsoft C++ runtime are
used under their respective Microsoft and upstream licenses. The application
uses the pinned NuGet packages declared in `winui\XsfPDF.vcxproj`. Some runtime
DLLs are included by Microsoft's self-contained deployment package even when
the application does not use those optional features.

C++/WinRT is [MIT-licensed](https://github.com/microsoft/cppwinrt/blob/master/LICENSE).
See the [Windows App SDK Runtime package license](https://www.nuget.org/packages/Microsoft.WindowsAppSDK.Runtime/1.8.260921001/License)
and the notices in the restored packages. Windows system fonts and UI symbols
are used through Windows APIs; they are not supplied as font files.

## Inno Setup

Inno Setup is optional tooling for building a local installer, not a dependency
of the viewer or the source-build instructions. See the [upstream license](https://jrsoftware.org/files/is/license.txt).

## Screenshot excerpts

The book pages in the README screenshots are from *Calculus Made Easy* by
Silvanus P. Thompson, second edition, Macmillan, 1914 (public domain in the
United States). Only screenshots, not the book or its embedded fonts, are
distributed here.

## If you redistribute a binary

Review the terms for the actual files you ship, including the Microsoft
redistribution terms and any library and font notices. When distributing
an AGPL build, provide the corresponding source for that build, including the
dependency revisions and build scripts, as required by the license.
