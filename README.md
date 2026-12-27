<h1>
  <img src="assets/release/icon-64x64.png" alt="3dslibris icon" width="64" />
  3dslibris
</h1>

[![Release](https://img.shields.io/github/v/release/RigleGit/3dslibris?label=release)](https://github.com/RigleGit/3dslibris/releases)
[![CI](https://img.shields.io/github/actions/workflow/status/RigleGit/3dslibris/ci.yml?branch=main&label=ci)](https://github.com/RigleGit/3dslibris/actions/workflows/ci.yml)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-rigle-FF5E5B?logo=kofi&logoColor=white)](https://ko-fi.com/rigle)
[![License: AGPL v3+](https://img.shields.io/badge/license-AGPL--3.0--or--later-blue.svg)](#license)

[![Platform: 3DS](https://img.shields.io/badge/Platform-3DS-informational.svg)](https://en.wikipedia.org/wiki/Nintendo_3DS)
[![Universal-Updater](https://img.shields.io/badge/Universal--Updater-available-blue)](https://db.universal-team.net/3ds/3dslibris)
![Language: C/C++](https://img.shields.io/badge/Language-C%20%2F%20C%2B%2B-orange.svg)

![GitHub stars](https://img.shields.io/github/stars/RigleGit/3dslibris?style=social)
![GitHub issues](https://img.shields.io/github/issues/RigleGit/3dslibris)
![Last commit](https://img.shields.io/github/last-commit/RigleGit/3dslibris)
![Download](https://img.shields.io/github/downloads/RigleGit/3dslibris/total)

Nintendo 3DS homebrew ebook and manga reader based on the original Nintendo DS project [`dslibris`](https://github.com/rhaleblian/dslibris).

## Features

- Reads ebooks and manga on Nintendo 3DS hardware and Azahar.
- Library browser with folders, grid and list views, sorting options, custom covers, and touch navigation.
- Six reading themes with matching splash screens and reader gradients.
- Supported formats: `EPUB`, `FB2` (also zipped as `.fbz` / `.fb2.zip`), `TXT`, `Markdown`, `RTF`, `ODT`, `DOCX` (also `.docm`, `.dotx`, `.dotm`), `MOBI` (`.mobi`, `.prc`, `.azw`, `.azw3`), `PDF`, `CBZ`, `XPS` and `DjVu` (`.djvu`, `.djv`; single-file documents).
- `EPUB` reflow with TOC support, bookmarks, `go to page`, cached pagination, and broad inline/block formatting support.
- Hyphenation of justified text in English (US and UK), Spanish, French, German, Italian, Portuguese and Catalan. It follows the book language, respects soft hyphens, and can be turned off in `GENERAL` settings (last page). If a book declares no language or the wrong one, choose it in that book's settings (last page). Paragraphs keep at least two lines together at the top or bottom of a screen.
- Light text on dark themes is blended to look fuller.
- Footnotes open in a popup on the other screen. After following a link or jumping to a chapter, `X` returns to where you were (the status bar shows `X:back`).
- Reading statistics: the library shows progress and a check on finished books, `X` in book information toggles finished, and the statistics screen is on the last `GENERAL` settings page.
- Faster page turns: the next page is prepared while you read.
- Saves battery when left alone: both screens dim after 3 minutes without input and turn off after 10. If the brightness is already at its lowest, the picture is darkened instead. The first press only wakes them. Change or disable both on the last `GENERAL` settings page.
- After an update, a short summary of what changed appears once in the library.
- Word and phrase search in reflowable books, with whole-word matching and next/previous results.
- Zoom and pan illustrations in EPUB, MOBI and FB2, with pad and touch controls.
- Portrait and landscape reading, with separate handedness and PDF/CBZ reading direction settings.
- Global and per-book controls for font size, spacing, and EPUB publisher layout.
- Reading progress and bookmarks saved across library folders, with an option to reopen the last book on startup.
- Fixed-layout viewer for manga and document formats (`CBZ`, `PDF` and `XPS`) with zoom, pan, chapter navigation, and full-page preview.
- Optional 800×240 top-screen rendering for PDF, CBZ and XPS on Old/New 3DS (including XL) and New 2DS XL. Enable `wide top screen` in BOOK settings; the original 2DS uses 400×240.
- Bundled fallback fonts for broader language coverage (Latin, Cyrillic, Greek, CJK, Arabic, Hebrew, Thai, and more).


## Screenshots

<table>
  <tr>
    <td width="50%"><img width="640" alt="3dslibris dark sepia theme" src="https://github.com/user-attachments/assets/6de341bf-7811-4e70-be73-6e0aa4ca62ac" /></td>
    <td width="50%"><img width="640" alt="3dslibris light theme" src="https://github.com/user-attachments/assets/9874a40f-47d7-4c07-9f35-a90dd63edc9c" /></td>
  </tr>
  <tr>
    <td colspan="2" align="center">
      <img width="50%" src="assets/readme/screenshot2.jpeg" alt="Reading view screenshot" />
    </td>
  </tr>
</table>

## Installation

Recommended install (`.cia` via Universal-Updater):

1. Install `3dslibris` from [Universal-Updater](https://db.universal-team.net/3ds/3dslibris).
2. Launch it once so `sdmc:/3ds/3dslibris/` is created if needed.
3. Copy your books to `sdmc:/3ds/3dslibris/book/`.
4. Launch the installed title.
5. **New user?** Read the bundled `QuickStart.txt` inside your book library to learn about menus, settings, and navigation.

Manual install (`.3dsx`):

1. Download `3dslibris-sdmc.zip` and `3dslibris.3dsx` from [GitHub Releases](https://github.com/RigleGit/3dslibris/releases).
2. Extract it to the root of the SD card so it expands into `sdmc:/`.
3. Copy `3dslibris.3dsx` to `sdmc:/3ds/3dslibris/3dslibris.3dsx`.
4. Copy your books to `sdmc:/3ds/3dslibris/book/`.
5. Launch `sdmc:/3ds/3dslibris/3dslibris.3dsx` from Homebrew Launcher.

Manual install (`.cia`):

1. Install `3dslibris.cia`.
2. Launch it once so `sdmc:/3ds/3dslibris/` is created if needed.
3. Copy your books to `sdmc:/3ds/3dslibris/book/`.
4. Launch the installed title.

Notes:

- The `.cia` includes default `font/` and `resources/` assets in `RomFS`.
- Books are read from the configured SD library (normally `sdmc:/3ds/3dslibris/book/`). Bundled books in `romfs:/3ds/3dslibris/book/` are used only if that directory is missing.
- Runtime data can also be installed under `sdmc:/config/3dslibris/` (for example `book/`, `font/`, `resources/`, cache, prefs, and log files).
- An existing SD books directory, even when empty, is authoritative. Delete `README.md` and `QuickStart.txt` from that directory and restart the app to remove them from the library; their internal copies will not reappear. An empty library shows the existing `No books found` notice.
- Releases also provide `3dslibris-debug.3dsx` and `3dslibris-debug.cia`, which enable verbose logging to `sdmc:/3ds/3dslibris/3dslibris.log`.

## Controls

Library:

- `D-Pad`: move selection
- `A`: open selected book
- `L` / `R`: previous or next library page
- `Touch`: tap a book or folder to open it; touch and hold to select it and see its full title without opening
- `Y`: search the library by filename, title or author
- `SELECT`: open `GENERAL` settings (includes library search and [preload book data](docs/LIBRARY_PRELOAD.md))

Standard reading:

- `A` / `B` / `L` / `R`: turn pages
- `ZL` / `ZR` (New 3DS): previous or next page
- `D-Pad Left` / `D-Pad Right`: jump between bookmarks
- `Y`: toggle bookmark; hold `Y` to select links and images, then D-Pad to move and `A` to open. For linked images, `X` follows the link; `B` / `Y` exits selection.
- `X`: change background color; after following a link or chapter jump (status bar shows `X:back`), go back to the previous place
- `SELECT`: open `BOOK` settings
- `START`: return to library
- Settings > `GENERAL` page 3 > `controls (vertical)` / `controls (horizontal)`: choose `Default` or `One-handed` per orientation. `One-handed` adds `D-Pad Left` (vertical) or `D-Pad Up` (horizontal) to the bookmark/link-selection key, moves link selection to the D-Pad and Circle Pad bookmark jumps, and lets `L` / `R` and that same D-Pad key leave link selection. That D-Pad key also closes the image viewer; panning in that direction stays on the Circle Pad.

Book images (`EPUB` / `MOBI` / `FB2`):

- Select an image with hold `Y`, then `A` to enlarge it.
- `A` / `B`: zoom in / out; `X`: fit and center, keeping rotation
- Physical `L` / `R`: rotate the illustration 90° left / right
- `D-Pad` / `Circle Pad` / stylus on the overview: move the viewport
- `Y` or touch `back`: return to the same page and selection
- `SELECT`: book settings; `START`: library

Text search (`BOOK` settings → `search`):

- Enter a word or phrase with the system keyboard, then select `find`.
- `L` / `R`: previous or next match
- `X`: edit the query or `whole words`
- `A` / `B`: return to reading at the found page; `B` cancels a pending search
- Search ignores case and preserves accents. PDF/CBZ/XPS and RTL search are not supported.

Fixed-layout documents (`PDF` / `CBZ` / `XPS`):

- `A`: zoom in
- `B`: zoom out
- `Left`, `L`, `ZR` / `Right`, `R`, `ZL`: previous or next page
- `Down` / `Up`: next or previous chapter when available, otherwise page navigation
- `Touch` / `Circle Pad` / `C-Stick`: move the viewport on the page preview
- `SELECT`: open `BOOK` settings
- `START`: return to library

## Folder Covers

A library folder can show an icon. The first match in this order is used, for a folder called `Foo`:

1. `Foo.*` next to the folder (`book/Foo.png`).
2. `Foo.*` inside it (`book/Foo/Foo.png`).
3. `folder.*`, `cover.*` or `icon.*` inside it, in that order.
4. Any other `.ico` file inside it.

Supported types are `jpg`, `jpeg`, `png`, `gif` and `ico`, with any capitalisation inside the folder (next to it the name must match the folder and the extension must be all lowercase or all uppercase). When several types share a name, the order is the one just listed. An image named after a book (`Novel.jpg` next to `Novel.epub`) is that book's cover and never becomes a folder icon. `.ico` files may hold a PNG or an uncompressed bitmap up to 256x256; an icon that cannot be read is skipped and the usual folder icon stays.

## Supported Formats

Strong support:

- `EPUB`: EPUB2 and EPUB3 reflow, NAV and NCX TOC support, cached pagination, bookmarks, configurable fonts, and broad inline/block formatting support.

Good support:

- `FB2`, including zipped FictionBook files (`.fbz` and `.fb2.zip`).
- `TXT`
- `Markdown` (`.md` and `.markdown`): headings, emphasis, lists, blockquotes, and code spans in the reflowable reader.
- `RTF`
- `ODT`
- `DOCX`: text, headings as chapters, lists and tables, bold/italic/underline/strike, footnotes and endnotes as followable links, JPEG/PNG pictures.

Experimental or best-effort:

- `MOBI` (`.mobi`, `.prc`, `.azw`) and Kindle KF8 (`.azw3`): can be slow on first open, TOC quality depends on file structure, and some files may fall back to safer but more limited parsing.
- `PDF`: viewer mode with zoomed reading area and full-page preview.
- `CBZ`: viewer mode for manga and image-based books, with natural page ordering and chapter navigation from `ComicInfo.xml` when available.
- `XPS`: viewer mode with the same fixed-layout reader controls.
- `DjVu` (`.djvu`, `.djv`): scanned books in the CBZ viewer with zoom, pan and page navigation. Only single-file (bundled) documents open; multi-file DjVu is not supported.

## Reading Manga and Comics

`CBZ` is the recommended format for manga and comics. Each page is a JPEG or PNG image that the 3DS decodes when you turn to it, and on a New 3DS most of a page turn is spent decoding the image, so the way the images are encoded matters.

- **Prefer baseline JPEG over progressive JPEG.** Many digital releases use progressive JPEG. Progressive pages take longer to decode on the 3DS, and that time is spent on every page turn. To check a page, run `file page.jpg`: it reports `progressive` or `baseline`.
- **Convert without losing quality.** `jpegtran` (part of libjpeg-turbo) rewrites progressive JPEGs as baseline without re-compressing them, so the pixels stay exactly the same. The files grow slightly, typically by a few percent. On macOS or Linux:

  ```sh
  book="My Manga 01.cbz"
  mkdir pages && unzip -q "$book" -d pages
  find pages -type f \( -iname '*.jpg' -o -iname '*.jpeg' \) | while IFS= read -r f; do
    jpegtran -copy none -optimize -outfile "$f.tmp" "$f" && mv "$f.tmp" "$f"
  done
  (cd pages && zip -q -0 -r "../${book%.cbz}-baseline.cbz" .)
  ```

  This keeps every file in the archive, including `ComicInfo.xml`, and stores the pages uncompressed (`zip -0`): JPEG images do not get smaller in a ZIP, so compressing them only adds work when a page is read.

## Limitations

- No DRM support. DRM-protected Kindle books show an error instead of opening.
- EPUB is a reflow renderer, not a full browser engine. Complex CSS, JavaScript, multi-column layouts, and wide tables are simplified.
- EPUB tables are converted into text-oriented blocks for readability on 3DS screens.
- SVG support in EPUB is limited to common wrappers that reference supported raster images.
- Some malformed EPUB anchors and MOBI tables of contents can produce approximate navigation.
- Large or malformed MOBI files may open slowly or lose some rich formatting in safer fallback paths.
- Some layout changes require reopening the current book; the book settings screen shows a notice when this is needed.

## Reporting crashes

If 3dslibris crashes, include as much of the following as possible when opening a [bug triage discussion](https://github.com/RigleGit/3dslibris/discussions/new?category=bug-triage):

- **3dslibris version**
- **Install type:** `.3dsx` or `.cia`
- **Console model:** Old 3DS, New 3DS, 2DS, New 2DS XL, etc.
- **Luma3DS version** and system version/region if relevant
- **Book format:** EPUB, PDF, CBZ, MOBI, AZW3, FB2, TXT, Markdown, RTF, ODT, DOCX, XPS
- **Steps to reproduce**
- **Crash dump, log file, or screenshots** if available

This makes debugging much easier, especially because some problems only occur on specific hardware or Luma/firmware combinations.

## Community

Questions, ideas, and development discussion happen in [GitHub Discussions](https://github.com/RigleGit/3dslibris/discussions):

- **[Q&A / Support](https://github.com/RigleGit/3dslibris/discussions/new?category=q-a-support)** — installation help, usage questions
- **[Bug triage](https://github.com/RigleGit/3dslibris/discussions/new?category=bug-triage)** — crashes or unexpected behavior not yet confirmed as a reproducible issue
- **[Ideas](https://github.com/RigleGit/3dslibris/discussions/new?category=ideas)** — feature suggestions
- **[Development](https://github.com/RigleGit/3dslibris/discussions/new?category=development)** — implementation questions, architecture discussion

## Star History

[![Star History Chart](https://api.star-history.com/svg?repos=RigleGit/3dslibris&type=Date)](https://star-history.com/#RigleGit/3dslibris&Date)

## Build

Docker build flow:

```bash
docker build -f docker/Dockerfile.cia -t 3dslibris-build .

docker run --rm \
  -v "$(pwd):/project" -w /project \
  -e DEVKITPRO=/opt/devkitpro \
  -e DEVKITARM=/opt/devkitpro/devkitARM \
  3dslibris-build \
  sh -lc 'make clean && make -j2 && make zip-sdmc && make debug-3dsx && make cia && make debug-cia && make source-release'
```

Expected outputs:

- `3dslibris.cia`
- `3dslibris-debug.cia`
- `3dslibris.3dsx`
- `3dslibris-debug.3dsx`
- `dist/3dslibris-source.tar.gz`

## Documentation

- [sdmc/3ds/3dslibris/book/QuickStart.txt](sdmc/3ds/3dslibris/book/QuickStart.txt) - Quickstart guide explaining menus, options, and controls
- [docs/IMAGE_VIEWER.md](docs/IMAGE_VIEWER.md) - image selection, zoom and touch controls
- [docs/BOOK_SEARCH.md](docs/BOOK_SEARCH.md) - search within book text
- [docs/LIBRARY_SEARCH.md](docs/LIBRARY_SEARCH.md) - filename, title and author search
- [CONTRIBUTING.md](CONTRIBUTING.md)
- [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
- [docs/PDF_SOURCE_RELEASE.md](docs/PDF_SOURCE_RELEASE.md) - source release and rebuild notes for distributed binaries

## License

This repository contains code under multiple licenses, but the distributed application is effectively governed by **GNU AGPL v3 or later** because it links against MuPDF.

- The inherited and base `3dslibris` code remains under **GNU GPL v2 or later**.
- MuPDF is included under **GNU AGPL v3 or later**.
- When distributed together as the `3dslibris` application, the combined work must be treated as **AGPL v3 or later**.

See:

- [LICENSE](LICENSE)
- [LICENSES/GPL-2.0-or-later.txt](LICENSES/GPL-2.0-or-later.txt)
- [LICENSES/AGPL-3.0-or-later.txt](LICENSES/AGPL-3.0-or-later.txt)
- [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
- [docs/PDF_SOURCE_RELEASE.md](docs/PDF_SOURCE_RELEASE.md)

## Credits

- Original `dslibris`: Ray Haleblian
- 3DS port and maintenance: [Rigle](https://rigle.dev)
