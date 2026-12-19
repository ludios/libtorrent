# Keep RC4 for all of an encrypted connection's data

qBittorrent (upstream's, not only the user's fork) sets `allowed_enc_level = pe_rc4` and `prefer_rc4 = true`, in `~/code/system/qbittorrent/src/base/bittorrent/sessionimpl.cpp`. So each connection that negotiates encryption RC4-encrypts all of its data after the key exchange (`prefer_rc4` matters only with `pe_both`). Whether a connection negotiates encryption at all depends on qBittorrent's encryption mode (`out_enc_policy` and `in_enc_policy`).

On 2026-11-26, the user chose to keep this rather than allow `pe_both`, under which an encrypted connection may continue in plaintext after its handshake: obfuscating the whole stream matters more to them than what RC4 costs the network thread. In a perf top of the Xeon downloading many torrents at once (see "The qBittorrent host is a Skylake Xeon.md"), `rc4_handler::decrypt()` had 4.3% of the cycle samples.

So don't propose dropping RC4 to save CPU; make RC4 itself cheaper instead, as the fork's commit "XOR 8 bytes of RC4 keystream into a buffer at a time" did after that perf top.
