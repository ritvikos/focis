Image Refactor
==============

## The Problem

Consider two images: app-a and app-b, built on same base image. 
Each installs python3 and libraries it depend on, in a single 
RUN command

	# app-a
	FROM debian:bookworm-slim
	RUN apt-get update && apt-get install -y python3 libfoo

	# app-b
	FROM debian:bookworm-slim
	RUN apt-get update && apt-get install -y python3 libbar

Each image therefore consists of two layers:

	     image: app-a               image: app-b
	+-------------------+      +-------------------+ --
	|      python3 *    |      |      python3 *    |  |
	+-------------------+      +-------------------+  | <- layer-1
	|      libfoo       |      |      libbar       |  |
	+-------------------+------+-------------------+ --
	|                debian (shared)               | <- layer-0
	+----------------------------------------------+

	layer 0: sha256:11.. in both images
	layer 1: sha256:22.. in app-a; sha256:33.. in app-b
	*	 byte-identical files in both images (app-a & app-b)

The python3 files are same in both images, but layer-1 holds 'libfoo' 
in one image and 'libbar' in another, so its digest differs.

In this case, the container engine pulls app-a, fetches blobs sha256:11.. 
and sha256:22.. into its content store and unpacks each into a snapshot 
(the FS). Then, pulls app-b. Blob SHA256:11.. (debian) is already in the 
content store, so layer-0 is reused. However, Blob SHA256:33.. isn't, so 
container engine fetches and unpacks all of layer-1, python3 included. 
So, the 'python3' files are downloaded twice and now exist in two blobs 
and two snapshots.

The same happens between two versions of one image. In August 2024, 
[Debian security advisory DSA-5759-1](https://security-tracker.debian.org/tracker/DSA-5759-1) 
moved bookworm's python 3.11 from 3.11.2-6+deb12u2 to 3.11.2-6+deb12u3 
to fix CVE-2024-0397, CVE-2024-4032, and CVE-2024-8088. The fetches 
change those three modules and leave the rest of the standard library 
alone. Now, rebuilding app-a against the new package gives the layer-1 
a new digest, so every host pulls all of it again, including the 
unchanged python3 files.


## How Focis Works

### Finding shared files

For each image, Focis builds the merged view: file tree a container 
sees at runtime ([see merged-view](./merged-view.md)). It hashes 
every regular file in the merged view and, for every hash, records 
which images hold it. A file found in one image is unique to that 
image; a file found in several is shared.

### Rewriting the images

Across the images, the shared files go into the newly created shared 
layer.

	    image: app-a              image: app-b
	+-------------------+     +-------------------+
	|      libfoo       |     |      libbar       | <- layer-2
	+-------------------+-----+-------------------+
	|               python3 (shared)              | <- layer-1 
	+---------------------------------------------+
	|               debian (shared)               | <- layer-0
	+---------------------------------------------+

	layer 0: sha256:11.. in both images
	layer 1: sha256:66.. in both images
	layer 2: sha256:44.. in app-a; sha256:55.. in app-b

Now, when the container engine pulls app-b, the debian & python digests 
are already present in the content store, and only the 'libbar' layer 
is fetched. The output remains a standard OCI image without further 
modifications.

Further image optimizations may be added once it works end to end.


## References

[1] Y. Feng et al., "BREAK: A Holistic Approach for Efficient Container 
    Deployment among Edge Clouds," IEEE INFOCOM 2024 - IEEE Conference on 
    Computer Communications, ancouver, BC, Canada, 2024, pp. 1491-1500, 
    doi: 10.1109/INFOCOM52122.2024.10621084. 
    https://ieeexplore.ieee.org/document/10621084

[2] [My notes](https://any.coop/A5kN6zx2wYDYesyJtq5ZdU47CgeRr2fMgJ8mPCxZ3XGBqXJS/oci-spec)
