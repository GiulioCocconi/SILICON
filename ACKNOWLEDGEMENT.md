# Third-Party Licenses and Notices

This software packages and uses third-party libraries and resources.
The original copyrights and licenses are detailed below, their fulltext is in `resources/app/licenses`.

### Icons
Lucide, under ISC, _Copyright (c) 2026 Lucide Icons and Contributors_

### Font Resources
Each font is licensed under `OFL`
- Chango _Copyright (c) 2011 Fontstage (info@fontstage.com)_
- NovaMono _Copyright (c) 2011, wmk69 (wmk69@o2.pl)_
- Quicksand _Copyright 2011 The Quicksand Project Authors (https://github.com/andrew-paglinawan/QuicksandFamily)_

### Libraries
- FastLZ, under MIT, _Copyright (C) 2007 Ariya Hidayat (ariya@kde.org)_
- LibFST, under MIT, _Copyright (c) 2009-2025 Tony Bybell_
- LZ4, under BSD, _Copyright (C) 2011-2023, Yann Collet_
- Qt, under GPL, _Copyright (C) 2018 The Qt Company Ltd. and other contributors_
- Boost Graph, under BSL, _Copyright 2002 Indiana University_
- Boost Log, under BSL, _Copyright 2007-2015 Andrey Semashev_
- libavoid, under LGPL, _Copyright (C) 2004-2013  Monash University_
- libqicad, under GPL, _Copyright (C) 2026 Tom Davie and libqicad contributors_
- OGDF, under GPL, _Copyright (C) 1999–2025_
- Json for Modern C++, under MIT, _Copyright (c) 2013-2026 Niels Lohmann_
- TOML++, under MIT, _Copyright (c) Mark Gillard <mark.gillard@outlook.com.au>_
- JKQTPlotter, under LGPL

### Syntax Specifications

### Notes
We made some modification to libavoid. To display them run from the SILICON root:
```bash
git clone --depth 1 --branch v1.0.6 https://github.com/Aksem/adaptagrams /tmp/adaptagrams_orig
git diff --no-index /tmp/adaptagrams_orig/cola/libavoid ./vendor/libavoid
rm -rf /tmp/adaptagrams_orig
```

We adapted libqicad's worksheet reader. Run these commands from the SILICON root to see the changes against the vendored upstream revision.

```bash
libqicad_orig=$(mktemp -d)
git -C "$libqicad_orig" init --quiet
git -C "$libqicad_orig" fetch --depth 1 https://github.com/beelsebob/libqicad e198acfa3ccb9f6cc5577231454a56a1b2d7c935
git -C "$libqicad_orig" checkout --detach FETCH_HEAD
find vendor/libqicad/include vendor/libqicad/src -type f | while IFS= read -r vendored; do
    upstream="$libqicad_orig/${vendored#vendor/libqicad/}"
    if [ -f "$upstream" ]; then
        git --no-pager diff --no-index -- "$upstream" "$vendored" || test "$?" -eq 1
    fi
done
rm -rf -- "$libqicad_orig"
```

We also use the [`git-clang-format`](ci/git-clang-format) script from the [LLVM project](https://github.com/llvm/llvm-project) (Apache License with LLVM Exceptions) and the [`pmgen`](vendor/yosys/pmgen.py) script from [YOSYS](https://github.com/yosyshq/yosys) (ISC license), their (eventual) modifications are documented within this repository. 

The Verilog syntax definition is adapted from VIM's [Verilog highlighter](https://github.com/vim/vim/blob/master/runtime/syntax/verilog.vim) and [Verilog indenter](https://github.com/vim/vim/blob/master/runtime/indent/verilog.vim).
