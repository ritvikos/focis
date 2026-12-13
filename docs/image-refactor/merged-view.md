The merged view
===============

The merged view is the file-tree that a container sees at runtime.

Merge rules
-----------

Take an image whose second build step installs `libfoo`, deletes a
file and empties a directory:

```
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y libfoo && \
    rm /etc/motd && \
    rm -rf /usr/share/doc && mkdir /usr/share/doc
```

Here is what each layer holds at those paths, and what the container sees
(merged-view):

```
path		    layer-0	layer-1		merged-view	    rule
		    (debian)	(RUN cmd)

/bin/sh		    file	-		debian's copy	    (i)
/etc/ld.so.cache    file	file		RUN cmd's copy	    (ii)
/usr/lib/	    dir		dir		entries of both	    (ii)
/etc/motd	    file	.wh.motd	absent		    (iii)
/usr/share/doc/	    dir		.wh..wh..opq	empty dir	    (iii)
```

(i) **Different path** 
- the lower-layer entry is retained.

(ii) **Same path and name**
- the upper entry replaces the lower one, whatever its content. 
- Two directories at the same path merge their content.

(iii) **Whiteout** 
- a tar archive cannot record a deletion, so a layer marks one with an empty file. 
- `.wh.<name>` deletes `<name>`, file or directory, from the layers below. 
- `.wh..wh..opq` hides everything the layers hold in its directory, 
    entries from its own layer stay.

References
----------

[1] [OCI layer spec](https://specs.opencontainers.org/image-spec/layer/)
