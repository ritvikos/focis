TODO
====

[Unpack](https://specs.opencontainers.org/image-spec/media-types/?v=v1.1.1)
------
- Full Pull
  - [x] Layer format detection (gzip, tar)
  - [x] Gzip decompression
  - [ ] Tar extraction
  - [ ] Zstd decompression

- Lazy Pull / Streaming
  - [ ] Not started

Walk
----
- [x] FS walk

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
- [ ] Not started

Misc
----
- [ ] CLI
