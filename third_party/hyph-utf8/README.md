# hyph-utf8 hyphenation patterns

Source: the hyph-utf8 package of the TeX hyphenation project
(https://github.com/hyphenation/tex-hyphen, directory
`hyph-utf8/tex/generic/hyph-utf8/patterns`), fetched 2026-12-05.

Files kept here per language:

- `hyph-<tag>.pat.txt` - patterns, one per line (plain text export).
- `hyph-<tag>.hyp.txt` - exception words, where upstream provides them.
- `hyph-<tag>.header.txt` - the licence/copyright header of the upstream
  `hyph-<tag>.tex` file, which the plain text exports omit. It is the
  authoritative licence statement for the matching patterns.

`tools/hyph/build_patterns.py` compiles them into
`sdmc/3ds/3dslibris/hyph/<lang>.hyb` (runtime format documented in that
script, read by `source/shared/hyphenation.cpp`).

| Runtime name | Upstream tag | Licence | Authors |
|--------------|--------------|---------|---------|
| en-us | en-us | Permissive notice (copy and distribute with copyright notice preserved) | Gerard D.C. Kuiken |
| en-gb | en-gb | MIT | Dominik Wujastyk, Graham Toal |
| es | es | MIT/X11 | Javier Bezos |
| fr | fr | MIT | Daniel Flipo, Bernard Gaulle, Arthur Reutenauer |
| de | de-1996 | MIT | Deutschsprachige Trennmustermannschaft |
| it | it | LPPL 1.3+ or MIT (either) | Claudio Beccari |
| pt | pt | BSD 3-clause | Pedro J. de Rezende, J. Joao Dias Almeida, Leonardo Araujo, Aline Benevides |
| ca | ca | LPPL 1+ | Gonçal Badenes, Francina Turon |

All of these allow redistribution of the unmodified pattern data alongside
this project. The original copyright notices and licence texts must travel with
the data; they are in the `*.header.txt` files. The compiled `.hyb` files are a
re-encoding of the same patterns and carry the same licences.
