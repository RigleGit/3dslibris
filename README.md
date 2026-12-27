<h1>
  <img src="assets/release/icon-64x64.png" alt="3dslibris icon" width="64" />
  3dslibris
</h1>

[![Release](https://img.shields.io/github/v/release/RigleGit/3dslibris?label=release)](https://github.com/RigleGit/3dslibris/releases)
![Downloads](https://img.shields.io/github/downloads/RigleGit/3dslibris/total)
[![Universal-Updater](https://img.shields.io/badge/Universal--Updater-available-blue)](https://db.universal-team.net/3ds/3dslibris)
[![CI](https://img.shields.io/github/actions/workflow/status/RigleGit/3dslibris/ci.yml?branch=main&label=ci)](https://github.com/RigleGit/3dslibris/actions/workflows/ci.yml)
[![License: AGPL v3+](https://img.shields.io/badge/license-AGPL--3.0--or--later-blue.svg)](#license)
[![Web](https://img.shields.io/badge/web-rigle.dev-2ea44f)](https://rigle.dev)
[![X](https://img.shields.io/badge/X-%40RigleDX-000000?logo=x&logoColor=white)](https://x.com/RigleDX)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-rigle-FF5E5B?logo=kofi&logoColor=white)](https://ko-fi.com/rigle)

An ebook and manga reader for Nintendo 3DS, based on the original Nintendo DS project [`dslibris`](https://github.com/rhaleblian/dslibris). It runs on every model of the family, from the Old 3DS to the New 2DS XL.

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

## Features

- **Many formats:** EPUB, Kindle and MOBI, Word, PDF, CBZ and more. See the [full list](#supported-formats).
- **Comfortable reading:** hold the console vertically or horizontally, with either hand. Six color themes, your own fonts, and hyphenation in seven languages.
- **Finding your way:** chapter index, bookmarks, search inside the book, and footnotes in a popup. `X` takes you back after following a link.
- **Manga, comics and PDF:** zoom, page preview, right-to-left reading and a sharper wide mode on the top screen.
- **Library:** folders, covers, grid or list view, sorting, and search by title or author.
- **Your progress is saved:** position, bookmarks and reading statistics for each book.
- **Many scripts:** Latin, Cyrillic, Greek, Chinese, Japanese, Korean, Arabic, Hebrew, Thai and more.

## Install

1. Install `3dslibris` from [Universal-Updater](https://db.universal-team.net/3ds/3dslibris) and open it once.
2. Copy your books to `sdmc:/3ds/3dslibris/book/`.
3. Open 3dslibris again.

You can also install the `.cia` or `.3dsx` by hand from [Releases](https://github.com/RigleGit/3dslibris/releases): see the [installation guide](https://github.com/RigleGit/3dslibris/wiki/Installation).

## Basic controls

| | Library | Reading | PDF and comics |
| --- | --- | --- | --- |
| `A` | open | next page | zoom in |
| `B` | leave folder | previous page | zoom out |
| `L` / `R` | previous / next page | previous / next page | previous / next page |
| `X` | change colors | change colors, or go back after a jump | |
| `Y` | search | bookmark; hold to select links and images | |
| `SELECT` | settings | book settings | book settings |
| `START` | leave folder | library | library |

The [controls guide](https://github.com/RigleGit/3dslibris/wiki/Controls) covers the D-Pad, touch, the image viewer and the one-handed mode.

## Supported formats

| Format | Files |
| --- | --- |
| EPUB | `.epub` |
| Kindle and MOBI, without DRM | `.mobi` `.prc` `.azw` `.azw3` |
| FictionBook | `.fb2` `.fbz` `.fb2.zip` |
| Word | `.docx` `.docm` `.dotx` `.dotm` |
| Other text | `.odt` `.rtf` `.txt` `.md` `.markdown` |
| PDF and XPS | `.pdf` `.xps` `.oxps` |
| Manga, comics and scans | `.cbz` `.djvu` `.djv` |

EPUB is the best supported. [Formats and limitations](https://github.com/RigleGit/3dslibris/wiki/Formats-and-limitations) explains what to expect from each one.

## Guides

- [Installation](https://github.com/RigleGit/3dslibris/wiki/Installation): every install method, updating, and where files live
- [Controls](https://github.com/RigleGit/3dslibris/wiki/Controls)
- [Settings](https://github.com/RigleGit/3dslibris/wiki/Settings)
- [Library](https://github.com/RigleGit/3dslibris/wiki/Library): folders, covers, search and preloading
- [Formats and limitations](https://github.com/RigleGit/3dslibris/wiki/Formats-and-limitations)
- [Manga and comics](https://github.com/RigleGit/3dslibris/wiki/Manga-and-comics): how to prepare files that turn pages faster
- [Problems and crashes](https://github.com/RigleGit/3dslibris/wiki/Problems-and-crashes)

All of them are in the [wiki](https://github.com/RigleGit/3dslibris/wiki). The [release notes](https://github.com/RigleGit/3dslibris/releases) list what changed in each version. Technical pages are in [`docs/`](docs/README.md).

## Help and ideas

- [Ask a question](https://github.com/RigleGit/3dslibris/discussions/new?category=q-a-support)
- [Report a problem](https://github.com/RigleGit/3dslibris/discussions/new?category=bug-triage) ([what to include](https://github.com/RigleGit/3dslibris/wiki/Problems-and-crashes#reporting-a-crash))
- [Suggest a feature](https://github.com/RigleGit/3dslibris/discussions/new?category=ideas)
- [Talk about development](https://github.com/RigleGit/3dslibris/discussions/new?category=development)

To build the app or send changes, read [CONTRIBUTING.md](CONTRIBUTING.md).

## License

The distributed application is under the **GNU AGPL v3 or later**, because it includes MuPDF. The inherited and base `3dslibris` code remains under the **GNU GPL v2 or later**.

See [LICENSE](LICENSE), the [license texts](LICENSES), the [third-party notices](THIRD_PARTY_NOTICES.md) and the [source release notes](docs/PDF_SOURCE_RELEASE.md).

## Credits

- Original `dslibris`: Ray Haleblian
- 3DS port and maintenance: [Rigle](https://rigle.dev) ([@RigleDX](https://x.com/RigleDX) on X)
