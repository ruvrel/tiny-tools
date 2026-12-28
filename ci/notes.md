Ten very small Linux command-line tools. Each one answers one question that ps,
fuser, du and strace do not answer directly. README.md shows an example of each.

- `tiny-0.1.0.tar.gz`: the source
- `tiny-0.1.0-x86_64.tar.gz`, `tiny-0.1.0-arm64.tar.gz`: the programs and man pages
- `SHA256SUMS`: check the files with `sha256sum -c SHA256SUMS`

The programs need glibc 2.38 or newer (Ubuntu 24.04, Debian 13, Fedora 39). On
Alpine and older systems, build from source.

nsheld needs Linux 6.19 and exitof Linux 6.15. On an older kernel they say so.
README.md also lists what was not tested.
