# Third-party code (core)

Vendored at fixed versions so the build never needs network access. Do not
modify these files; update by replacing the whole directory and this table.

| Library | Version | Source | License | Used by |
|---|---|---|---|---|
| fast_float | v8.3.3 | https://github.com/fastfloat/fast_float/releases/tag/v8.3.3 (`include/` only) | MIT / Apache-2.0 / BSL-1.0 | ASCII PCD parsing (M1) |
| Catch2 | v3.16.1 (amalgamated) | https://github.com/catchorg/Catch2/releases/tag/v3.16.1 | BSL-1.0 | unit tests only |
| liblzf | 3.6 | http://dist.schmorp.de/liblzf/liblzf-3.6.tar.gz (`lzf*.{c,h}`, `LICENSE`, `README`) | BSD-2-Clause (GPLv2 alternative not used) | tests only, as the LZF reference implementation |
| Turbo colormap | gist revision a438da9 (2019-08-15, the only revision) | https://gist.github.com/mikhailov-work/6a308c20e494d9e0ccc29036b28faa7a (`turbo_colormap.c`, unmodified); `LICENSE` is the Apache License 2.0 text from apache.org | Apache-2.0 (Copyright 2019 Google LLC) | Height colour ramp (M3); included by `src/render/ColorTables.cpp` |
