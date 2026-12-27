/*

Copyright (c) 2008, Arvid Norberg
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

    * Redistributions of source code must retain the above copyright
      notice, this list of conditions and the following disclaimer.
    * Redistributions in binary form must reproduce the above copyright
      notice, this list of conditions and the following disclaimer in
      the documentation and/or other materials provided with the distribution.
    * Neither the name of the author nor the names of its
      contributors may be used to endorse or promote products derived
      from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.

*/

#include "libtorrent/session.hpp"
#include "libtorrent/settings_pack.hpp"
#include "libtorrent/alert_types.hpp"
#include "libtorrent/time.hpp" // for clock_type
#include "libtorrent/aux_/utp_stream.hpp"
#include "libtorrent/session_stats.hpp"

#include "test.hpp"
#include "utils.hpp"
#include "setup_swarm.hpp"
#include "settings.hpp"
#include "create_torrent.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <tuple>
#include <vector>

#include "simulator/packet.hpp"
#include "simulator/utils.hpp" // for timer

using namespace lt;

namespace {

struct pppoe_config final : sim::default_config
{
	int path_mtu(address, address) override
	{
		// this is the size left after IP and UDP headers are deducted
		return 1464;
	}
};

std::int64_t metric(std::vector<std::int64_t> const& counters, char const* key)
{
	auto const idx = lt::find_metric_idx(key);
	return (idx < 0) ? -1 : counters[idx];
}

std::vector<std::int64_t> utp_test(sim::configuration& cfg, int send_buffer_size = 0)
{
	sim::simulation sim{cfg};

	std::vector<std::int64_t> cnt;

	setup_swarm(2, swarm_test::upload | swarm_test::large_torrent | swarm_test::no_auto_stop, sim
		// add session
		, [&](lt::settings_pack& pack) {
		// force uTP connection
			utp_only(pack);
			if (send_buffer_size != 0)
				pack.set_int(settings_pack::send_socket_buffer_size, send_buffer_size);
		}
		// add torrent
		, [](lt::add_torrent_params& params) {
			params.flags |= torrent_flags::seed_mode;
		}
		// on alert
		, [&](lt::alert const* a, lt::session& ses) {
			if (auto ss = alert_cast<session_stats_alert>(a))
				cnt.assign(ss->counters().begin(), ss->counters().end());
		}
		// terminate
		, [&](int const ticks, lt::session& s) -> bool
		{
			if (ticks == 100)
				s.post_session_stats();

			if (ticks > 100)
			{
				if (is_seed(s)) return true;

				TEST_ERROR("timeout");
				return true;
			}
			return false;
		});
	return cnt;
}

// a uTP peer that sends exactly the packets that a test tells it to, to a
// session at 50.0.0.1:6881. It never resends anything. It ACKs the data that
// the session sends, but not its FIN
struct raw_utp_peer
{
	explicit raw_utp_peer(sim::simulation& sim)
		: m_ios(sim, lt::make_address_v4("60.0.0.1"))
		, m_sock(m_ios)
	{
		m_sock.open(sim::asio::ip::udp::v4());
		m_sock.bind(sim::asio::ip::udp::endpoint(sim::asio::ip::address_v4::any(), 4444));
		m_sock.non_blocking(true);
		receive();
	}

	void connect() { send(lt::aux::ST_SYN, connection_id, 1, {}); }

	// seq_nr of the first data packet is 2
	void send_data(int const seq_nr, std::vector<char> const& payload)
	{ send(lt::aux::ST_DATA, connection_id + 1, seq_nr, payload); }

	void close() { m_sock.close(); }

	// the header of the last packet that the session sent
	lt::aux::utp_header last{};
	bool received_fin = false;

private:

	static constexpr int connection_id = 100;

	void send(int const type, int const id, int const seq_nr, std::vector<char> const& payload)
	{
		lt::aux::utp_header h{};
		h.type_ver = std::uint8_t((type << 4) | 1);
		h.connection_id = std::uint16_t(id);
		h.wnd_size = 1024 * 1024;
		h.seq_nr = std::uint16_t(seq_nr);
		h.ack_nr = m_ack_nr;
		std::vector<char> packet(sizeof(h));
		std::memcpy(packet.data(), &h, sizeof(h));
		packet.insert(packet.end(), payload.begin(), payload.end());
		m_sock.send_to(sim::asio::buffer(packet)
			, sim::asio::ip::udp::endpoint(lt::make_address_v4("50.0.0.1"), 6881));
		m_seq_nr = seq_nr;
	}

	void receive()
	{
		m_sock.async_receive_from(sim::asio::buffer(m_buffer), m_from
			, [this](boost::system::error_code const& ec, std::size_t const bytes)
		{
			if (ec) return;
			TEST_CHECK(bytes >= sizeof(last));
			std::memcpy(&last, m_buffer.data(), sizeof(last));

			// the ACK of our SYN has the seq_nr of the session's first data packet
			if (!m_connected) m_ack_nr = std::uint16_t(last.seq_nr - 1);
			m_connected = true;

			if (last.get_type() == lt::aux::ST_FIN) received_fin = true;
			if (last.get_type() == lt::aux::ST_DATA)
			{
				if (last.seq_nr == std::uint16_t(m_ack_nr + 1)) ++m_ack_nr;
				send(lt::aux::ST_STATE, connection_id + 1, m_seq_nr, {});
			}
			receive();
		});
	}

	sim::asio::io_context m_ios;
	sim::asio::ip::udp::socket m_sock;
	sim::asio::ip::udp::endpoint m_from;
	std::array<char, 1500> m_buffer;
	bool m_connected = false;
	int m_seq_nr = 0;
	std::uint16_t m_ack_nr = 0;
};

// starts a session at 50.0.0.1:6881 that only speaks uTP and downloads a
// torrent, whose parameters it returns in params
std::shared_ptr<lt::session> utp_session(sim::asio::io_context& ios
	, lt::settings_pack pack, lt::add_torrent_params& params)
{
	pack.set_str(settings_pack::listen_interfaces, "50.0.0.1:6881");
	utp_only(pack);
	auto ses = std::make_shared<lt::session>(pack, ios);

	params = ::create_torrent(0, false);
	params.flags &= ~torrent_flags::auto_managed;
	params.flags &= ~torrent_flags::paused;
	ses->async_add_torrent(params);
	return ses;
}
}

// TODO: 3 simulate non-congestive packet loss
// TODO: 3 simulate unpredictable latencies
// TODO: 3 simulate proper (taildrop) queues (perhaps even RED and BLUE)

// The counters checked by these tests are proxies for the expected behavior. If
// they change, ensure the utp log and graph plot by parse_utp_log.py look good
// still!

TORRENT_TEST(utp_pmtud)
{
#if TORRENT_UTP_LOG
	lt::aux::set_utp_stream_logging(true);
#endif

	pppoe_config cfg;

	std::vector<std::int64_t> cnt = utp_test(cfg);

	// This is the one MTU probe that's lost. Note that fast-retransmit packets
	// (nor MTU-probes) are treated as congestion. Only packets treated as
	// congestion count as utp_packet_loss.
	TEST_EQUAL(metric(cnt, "utp.utp_fast_retransmit"), 2);
	TEST_EQUAL(metric(cnt, "utp.utp_packet_resend"), 2);

	TEST_EQUAL(metric(cnt, "utp.utp_packet_loss"), 0);

	TEST_EQUAL(metric(cnt, "utp.utp_timeout"), 0);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_in"), 613);
	TEST_EQUAL(metric(cnt, "utp.utp_payload_pkts_in"), 23);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_out"), 613);

	// we don't expect any invalid packets, since we're talking to ourself
	TEST_EQUAL(metric(cnt, "utp.utp_invalid_pkts_in"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_redundant_pkts_in"), 0);
}

TORRENT_TEST(utp_plain)
{
#if TORRENT_UTP_LOG
	lt::aux::set_utp_stream_logging(true);
#endif

	// the available bandwidth is so high the test never bumps up against it
	sim::default_config cfg;

	std::vector<std::int64_t> cnt = utp_test(cfg);

	TEST_EQUAL(metric(cnt, "utp.utp_packet_loss"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_timeout"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_fast_retransmit"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_packet_resend"), 0);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_in"), 611);
	TEST_EQUAL(metric(cnt, "utp.utp_payload_pkts_in"), 23);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_out"), 609);

	// we don't expect any invalid packets, since we're talking to ourself
	TEST_EQUAL(metric(cnt, "utp.utp_invalid_pkts_in"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_redundant_pkts_in"), 0);
}

TORRENT_TEST(utp_buffer_bloat)
{
#if TORRENT_UTP_LOG
	lt::aux::set_utp_stream_logging(true);
#endif

	// 50 kB/s, 500 kB send buffer size. That's 10 seconds
	dsl_config cfg(50, 500000);

	std::vector<std::int64_t> cnt = utp_test(cfg);

	TEST_EQUAL(metric(cnt, "utp.utp_packet_loss"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_timeout"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_fast_retransmit"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_packet_resend"), 0);

	TEST_EQUAL(metric(cnt, "utp.utp_samples_above_target"), 426);
	TEST_EQUAL(metric(cnt, "utp.utp_samples_below_target"), 155);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_in"), 646);
	TEST_EQUAL(metric(cnt, "utp.utp_payload_pkts_in"), 62);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_out"), 645);

	// we don't expect any invalid packets, since we're talking to ourself
	TEST_EQUAL(metric(cnt, "utp.utp_invalid_pkts_in"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_redundant_pkts_in"), 0);
}

// low bandwidth limit, but virtually no buffer
TORRENT_TEST(utp_straw)
{
#if TORRENT_UTP_LOG
	lt::aux::set_utp_stream_logging(true);
#endif

	// 50 kB/s, 500 kB send buffer size. That's 10 seconds
	dsl_config cfg(50, 1500);

	std::vector<std::int64_t> cnt = utp_test(cfg);

	TEST_EQUAL(metric(cnt, "utp.utp_packet_loss"), 37);
	TEST_EQUAL(metric(cnt, "utp.utp_timeout"), 15);
	TEST_EQUAL(metric(cnt, "utp.utp_fast_retransmit"), 51);
	TEST_EQUAL(metric(cnt, "utp.utp_packet_resend"), 100);

	TEST_EQUAL(metric(cnt, "utp.utp_samples_above_target"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_samples_below_target"), 188);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_in"), 213);
	TEST_EQUAL(metric(cnt, "utp.utp_payload_pkts_in"), 24);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_out"), 317);

	// we don't expect any invalid packets, since we're talking to ourself
	TEST_EQUAL(metric(cnt, "utp.utp_invalid_pkts_in"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_redundant_pkts_in"), 0);
}

TORRENT_TEST(utp_small_kernel_send_buf)
{
#if TORRENT_UTP_LOG
	lt::aux::set_utp_stream_logging(true);
#endif

	dsl_config cfg(50000, 1000000, lt::milliseconds(10));

	std::vector<std::int64_t> cnt = utp_test(cfg, 5000);

	TEST_EQUAL(metric(cnt, "utp.utp_packet_loss"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_timeout"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_fast_retransmit"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_packet_resend"), 163);

	TEST_EQUAL(metric(cnt, "utp.utp_samples_above_target"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_samples_below_target"), 640);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_in"), 660);
	TEST_EQUAL(metric(cnt, "utp.utp_payload_pkts_in"), 16);

	TEST_EQUAL(metric(cnt, "utp.utp_packets_out"), 658);

	// we don't expect any invalid packets, since we're talking to ourself
	TEST_EQUAL(metric(cnt, "utp.utp_invalid_pkts_in"), 0);
	TEST_EQUAL(metric(cnt, "utp.utp_redundant_pkts_in"), 0);
}


// a peer frees the packets that we SACK, so it can't resend them. If we close the
// connection while there is a gap before them, we must still ACK them once the
// gap is filled. Otherwise the peer ignores our FIN
TORRENT_TEST(utp_close_with_reordered_packets)
{
	sim::default_config cfg;
	sim::simulation sim{cfg};
	sim::asio::io_context ios(sim, lt::make_address_v4("50.0.0.1"));
	lt::session_proxy zombie;
	lt::add_torrent_params params;
	std::shared_ptr<lt::session> ses = utp_session(ios, settings(), params);
	print_alerts(*ses);
	raw_utp_peer peer(sim);
	std::vector<char> const payload(500, 'x');

	sim::timer t1(sim, lt::seconds(1), [&](boost::system::error_code const&)
	{ peer.connect(); });

	sim::timer t2(sim, lt::seconds(2), [&](boost::system::error_code const&)
	{
		TEST_EQUAL(int(peer.last.ack_nr), 1);
		for (int i = 4; i <= 12; ++i) peer.send_data(i, payload);
	});

	sim::timer t3(sim, lt::seconds(3), [&](boost::system::error_code const&)
	{
		// the session holds, and has SACKed, packets 4 to 12
		TEST_EQUAL(int(peer.last.ack_nr), 1);
		TEST_EQUAL(int(peer.last.extension), int(lt::aux::utp_sack));
		TEST_CHECK(!peer.received_fin);

		// this isn't a valid handshake, so it makes the session disconnect
		peer.send_data(2, payload);
	});

	sim::timer t4(sim, lt::milliseconds(3500), [&](boost::system::error_code const&)
	{
		TEST_EQUAL(int(peer.last.ack_nr), 2);
		TEST_CHECK(peer.received_fin);
		peer.send_data(3, payload);
	});

	sim::timer t5(sim, lt::seconds(4), [&](boost::system::error_code const&)
	{
		TEST_EQUAL(int(peer.last.ack_nr), 12);
		zombie = ses->abort();
		ses.reset();
		peer.close();
	});

	sim.run();
}

// while a download limit keeps the session from reading, the payload of small
// packets shares buffers. The session must not drop any of it (this peer doesn't
// resend) and must read it back in order
TORRENT_TEST(utp_small_packets_slow_reader)
{
	sim::default_config cfg;
	sim::simulation sim{cfg};
	sim::asio::io_context ios(sim, lt::make_address_v4("50.0.0.1"));
	lt::session_proxy zombie;
	lt::add_torrent_params params;
	lt::settings_pack pack = settings();
	pack.set_int(settings_pack::download_rate_limit, 5000);
	std::shared_ptr<lt::session> ses = utp_session(ios, pack, params);
	raw_utp_peer peer(sim);

	// a handshake, then HAVE messages. If one byte is lost or moved, the session
	// can't parse the messages after it
	int const num_have = 6000;
	int const num_pieces = params.ti->num_pieces();
	std::string stream = "\x13" "BitTorrent protocol";
	stream.append(8, '\0');
	stream += params.ti->info_hashes().v1.to_string();
	stream.append(20, 'p');
	for (int i = 0; i < num_have; ++i)
	{
		stream.append("\0\0\0\x05\x04\0\0\0", 8);
		stream += char(i % num_pieces);
	}

	// 1 to 30 bytes per packet. Each group of 7 packets is sent in reverse, so 6
	// of them wait in the reorder buffer before their payload is stored
	std::vector<std::pair<int, std::vector<char>>> packets;
	int seq_nr = 1;
	for (std::size_t pos = 0; pos < stream.size();)
	{
		std::size_t const size = std::min(std::size_t(seq_nr % 30 + 1), stream.size() - pos);
		packets.emplace_back(++seq_nr
			, std::vector<char>(stream.data() + pos, stream.data() + pos + size));
		pos += size;
	}
	for (auto i = packets.begin(); i != packets.end();)
	{
		auto const group_end = i + std::min(std::ptrdiff_t(7), packets.end() - i);
		std::reverse(i, group_end);
		i = group_end;
	}

	sim::timer t1(sim, lt::seconds(1), [&](boost::system::error_code const&)
	{ peer.connect(); });

	// send one packet per millisecond
	std::size_t sent = 0;
	sim::asio::high_resolution_timer send_timer(ios);
	std::function<void(boost::system::error_code const&)> send_next
		= [&](boost::system::error_code const& ec)
	{
		if (ec || sent == packets.size()) return;
		peer.send_data(packets[sent].first, packets[sent].second);
		++sent;
		send_timer.expires_after(lt::milliseconds(1));
		send_timer.async_wait(send_next);
	};
	send_timer.expires_after(lt::seconds(2));
	send_timer.async_wait(send_next);

	std::int64_t received = 0;
	auto on_alert = [&](lt::session&, lt::alert const* a)
	{
		if (auto const* ss = alert_cast<session_stats_alert>(a))
			received = ss->counters()[lt::find_metric_idx("ses.num_incoming_have")];
	};
	print_alerts(*ses, on_alert);

	sim::timer t2(sim, lt::seconds(6), [&](boost::system::error_code const&)
	{
		// everything is ACKed, although the session has read only some of it
		TEST_EQUAL(sent, packets.size());
		TEST_EQUAL(int(peer.last.ack_nr), seq_nr);
		ses->post_session_stats();
	});
	sim::timer t3(sim, lt::seconds(7), [&](boost::system::error_code const&)
	{ TEST_CHECK(received < num_have / 2); });

	sim::timer t4(sim, lt::seconds(60), [&](boost::system::error_code const&)
	{ ses->post_session_stats(); });
	sim::timer t5(sim, lt::seconds(61), [&](boost::system::error_code const&)
	{
		TEST_EQUAL(received, num_have);
		TEST_CHECK(!peer.received_fin);
		zombie = ses->abort();
		ses.reset();
		peer.close();
	});

	sim.run();
}
