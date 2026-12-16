# Keep RC4 for all of a connection's data

On 2026-11-26, the user chose to keep their qBittorrent fork's `allowed_enc_level = pe_rc4` and `prefer_rc4 = true` (in `src/base/bittorrent/sessionimpl.cpp`). So each connection with an encrypted handshake RC4-encrypts all of its data, rather than switching to plaintext after the handshake (`pe_both`, `prefer_rc4 = false`): obfuscating the whole stream matters more to them than what RC4 costs the network thread.

So don't propose dropping RC4 to save CPU; make RC4 itself cheaper instead, as 3063cccd19a3 ("XOR 8 bytes of RC4 keystream into a buffer at a time") did.

See also "The qBittorrent host is a Skylake Xeon.md".
