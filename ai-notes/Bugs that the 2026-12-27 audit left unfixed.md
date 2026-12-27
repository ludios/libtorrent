# Bugs that the 2026-12-27 audit left unfixed

An audit of the fork's commits on 2026-12-27 fixed what those commits had got wrong, and left these. Each is in upstream's `RC_2_0` too, unless it says otherwise. Remove an entry once it's fixed.

Seen in a test:

- Since the user's commit "Forbid Windows-invalid characters in filenames even when running on Linux" (only in the fork), a file named `a:b.txt` can't be downloaded from a web seed: the URL is built from `orig_files()`, which has the sanitized name (`a_b.txt`). A possible fix, not tried: keep the real names in `orig_files()` and rename only in `m_files`, as `resolve_duplicate_filenames()` does. The user has to decide what they want here.
- `utp_socket_impl::remove_sack_header()` moves only the payload, not the close-reason extension before it, so a resent FIN can be malformed. The `memmove` has to move `p->size - sizeof(utp_header) - sack_size - 2` bytes.

Found by reading only:

- With an HTTP proxy on 127.0.0.1, a tracker with a plain `http://` URL whose path doesn't start with `/announce` (such as `/PASSKEY/announce`) fails with `errors::ssrf_mitigation`: `http_tracker_connection::on_filter()` gets the proxy's address, not the tracker's.
- An IPv4 range in the IP filter doesn't match an IPv4-mapped IPv6 address (`::ffff:a.b.c.d`): `ip_filter::access()` looks it up among the IPv6 ranges.
- A web seed that closes its connection in the middle of a block can leave restart data that is then applied to another block. Upstream fixed this only on `RC_2_1` (dbb78ffff1ae); its test needs rewriting for `RC_2_0`.

If a later rebase brings upstream's "tighten uTP receive buffer limit" (15e8d46772a7, so far only on `RC_2_1`), drop it and keep the fork's "Store small uTP payloads together in the receive buffer". In a simulated download over uTP with an MTU of 1030 and a download limit of 512 KiB/s, 25 seconds got 11.36 MiB with the fork's change alone, but 3.06 MiB with upstream's (with or without the fork's), and the seed timed out.
