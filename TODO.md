TODO
====

Walk
----
- [x] FS walk
- [x] tar walk (tar, gzip, zstd)

Tree/Index
----------
- [x] In-memory FS-tree
- [x] `index_insert_*` for dirs/files/symlinks
- [ ] index_remove(), index_readlink()
- [ ] index_free(); index_print()

Hash
----
- [ ] SHA-256 hashing (streaming API)
- [ ] Concrete `vfswalk_cb` impl

Image rewrite
-------------
- [ ] write dockerfile(s) to build a test-image that cover both general 
      (whiteouts, opaques, symlinks) & edge cases (multiple filetypes)
      to run the toy tests on; instead of `tests/assets/nginx-oci`

Misc
----
- [ ] CLI
