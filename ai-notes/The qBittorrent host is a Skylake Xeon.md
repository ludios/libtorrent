# The qBittorrent host is a Skylake Xeon

The machine that runs the user's qBittorrent (and so this libtorrent) is a Xeon from 2018: Skylake-era, with AVX-512 and without the SHA extensions. Its exact model isn't recorded here, but its perf top shows both: glibc uses `__memmove_evex_unaligned_erms` only with AVX512VL, and OpenSSL uses `sha1_block_data_order_avx2` only without SHA-NI. As of 2026-11-26, it wasn't reachable from xclank. xclank (Ryzen 9 9950X3D) and aclank (Ryzen 9 9955HX) are both Zen 5, with SHA-NI.

So benchmarks on xclank or aclank can hide costs that the Xeon has, such as SHA-1 and SHA-256 without SHA-NI. For performance work, ask the user for per-thread profiles from the Xeon, and treat `llvm-mca -mcpu=skylake-avx512` only as a rough estimate.

Since the fork's commit "Name libtorrent's threads with at most 15 bytes, which Linux keeps", libtorrent's threads have these names:

- `lt-net-thread`: the network thread, and each thread that it starts, such as asio's thread that resolves host names.
- `lt-disk-thread`: mmap_disk_io's disk threads, which also hash each piece as it downloads.
- `lt-hash-thread`: mmap_disk_io's hashing pool, which only checks a torrent's files and runs `set_piece_hashes()`.

qBittorrent's disk I/O types "Default" (on a 64-bit system), "Memory mapped files" and "Simple pread/pwrite" use mmap_disk_io. With "POSIX-compliant" (posix_disk_io), the network thread does the disk I/O and the hashing itself.

See also "Keep RC4 for all of an encrypted connection's data.md".
