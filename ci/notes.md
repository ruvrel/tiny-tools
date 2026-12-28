![tiny: ten small Linux tools, one question each](https://raw.githubusercontent.com/ruvrel/tiny-tools/@TAG@/docs/banner.png)

**Ten very small Linux command-line tools.** Each one answers one question that ps, fuser, du and strace do not answer directly.

### Which file do I need?

| Your computer | File |
|---|---|
| Intel or AMD (`uname -m` says x86_64) | `tiny-@VERSION@-x86_64.tar.gz` |
| ARM (`uname -m` says aarch64) | `tiny-@VERSION@-arm64.tar.gz` |
| Alpine, older systems, or to build it yourself | `tiny-@VERSION@.tar.gz` |

[How to install](https://github.com/ruvrel/tiny-tools/blob/@TAG@/README.md#install-the-ready-made-programs) | [An example of each tool](https://github.com/ruvrel/tiny-tools/blob/@TAG@/README.md#wontrun)

### Good to know

- The ready-made programs need glibc 2.38 or newer: Ubuntu 24.04, Debian 13, Fedora 39.
- nsheld needs Linux 6.19 and exitof needs Linux 6.15. On an older kernel they say so.
- [What was not tested](https://github.com/ruvrel/tiny-tools/blob/@TAG@/README.md#not-tested)

Check your download: `sha256sum --check --ignore-missing SHA256SUMS`
