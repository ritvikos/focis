FOCIS
=====

Framework for optimizing container image storage and distribution.

Status
------

Early development. Progress is tracked in [TODO.md](TODO.md).

Optimizations
-------------

**[Image refactoring](docs/image-refactor/)** (in progress):
moves files that several images share into one common layer, so
each file is pulled & stored once. Output is a standard OCI image.

Requirements
------------

* Linux
* C compiler
* Meson >= 0.56, ninja
  * sets up these deps: zlib, microtar, cwalk, criterion (tests only);
    uses system copies when installed and falls back to third_party/*.wrap

Build and Test
--------------
      # on nix; `nix-shell -A gcc` for gcc; defaults to 'clang`
      nix-shell

      git lfs pull
      meson setup -Dtests=true build/
      meson compile -C build/
      meson test -C build/

Leave out -Dtests=true to skip the tests.

License
-------

None yet.
