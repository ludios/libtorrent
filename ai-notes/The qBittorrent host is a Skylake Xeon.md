# The qBittorrent host is a Skylake Xeon

The machine that runs the user's qBittorrent (and so this libtorrent) is a Xeon from 2018: Skylake-era, with AVX2 and one store port, and without the SHA extensions. As of 2026-11-26, it wasn't reachable from xclank. xclank (Ryzen 9 9950X3D) and aclank (Ryzen 9 9955HX) are both Zen 5, with SHA-NI.

So benchmarks on xclank or aclank hide costs that the Xeon has: without SHA-NI, SHA-1 costs 2-3x more per byte, and partial-register writes cost more on Skylake. For performance work, ask the user for per-thread profiles from the Xeon (libtorrent's threads are named `lt-net-thread`, `lt-disk-thread` and `lt-hash-thread` since b993fbb8a7bb, "Name libtorrent's threads with at most 15 bytes, which Linux keeps"), and treat `llvm-mca -mcpu=skylake` only as a rough estimate.

See also "Keep RC4 for all of a connection's data.md".
