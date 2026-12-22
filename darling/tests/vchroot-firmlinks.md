# Guest paths across the system and data roots

`vchroot-firmlinks.c` tests `vchroot_userspace.c`, which maps guest paths to host paths and back. Like the sealed system
volume and data volume of macOS 11 and later, `/System`, `/usr` (except `/usr/local`), `/bin` and `/sbin` live in the
system root, Darling's read-only install tree; everything else lives in the prefix (see
`darlingserver/include/darlingserver/firmlinks.h`). The test builds both roots in a temporary directory and builds on
the host:

    cc -Wall -Wextra -Werror -I../darlingserver/include darling/tests/vchroot-firmlinks.c -o vchroot-firmlinks
    ./vchroot-firmlinks

It covers:
- paths in each root, with names matched without regard to case;
- `..` across the boundary between the roots (`/usr/local/..`, `/Users/u/../../usr/bin`);
- symbolic links from the data root into the system root and back, absolute and relative;
- `/Volumes/SystemRoot` and `..` from the host's root back to `/Volumes`;
- relative paths from a working directory in either root and outside both;
- host paths back to guest paths, including paths no guest path leads to (the prefix's own `/usr/bin`, the system
  root's `/usr/local`), which are named through `/Volumes/SystemRoot`;
- the read-only flag for paths in the system root.

Expected output: `PASS vchroot firmlinks`.
