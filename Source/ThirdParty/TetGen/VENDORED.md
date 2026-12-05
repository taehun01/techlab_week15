# Bundled TetGen

This directory is tracked as ordinary source files, not a Git submodule.
Project generation and builds do not download dependencies.

- Upstream: https://github.com/ufz/tetgen
- Branch at import: master
- Version: 1.5 (August 18, 2018)
- License: AGPLv3 (dual commercial license option), retained in LICENSE

The engine builds `tetgen.cxx` and `predicates.cxx` into `KurisuEngine` with
`TETLIBRARY` defined. `tetgen.h` is isolated to `MeshCutCDT.cpp`.
To update, replace the source files together and update this provenance record.
