// SPDX-License-Identifier: MIT
#include "support/controller_peer.h"
#include <fstream>
#include <iostream>
#include <sstream>
using namespace tech_rs_gateway;

/** Feeds a recorded L-8 power-up and expects the first answers of its ST-507, byte for byte. */
static void replay_power_up() {
    std::ifstream file(std::string(__FILE__).substr(0, std::string(__FILE__).find_last_of("/\\")) +
                       "/fixtures/l8/recording-1.frames");
    ControllerService service;
    ControllerPeer peer(service);
    service.configure_network({2, 0, 0, 0, 0, 1}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0},
                              {0, 0, 0, 0});
    service.restart(peer.now);
    // What the end of the controller's start-up leaves on the line (i-3+, 2026-12-22).
    peer.bytes({0, 0});
    std::string line;
    size_t answers = 0;

    while (answers < 6 && std::getline(file, line)) {
        std::istringstream fields(line);
        std::string time, direction, text;
        fields >> time >> direction >> text;
        Bytes packet;

        for (size_t i = 0; i + 1 < text.size(); i += 2) {
            packet.push_back(uint8_t(std::stoi(text.substr(i, 2), nullptr, 16)));
        }

        if (direction == "C") {
            peer.bytes(packet);
        } else if (direction == "M") {
            assert(peer.transmitted.size() == answers + 1);

            if (answers < 5) {
                assert(peer.transmitted.back() == packet);
            } else {
                // The sixth answer is the metadata: same length, own identity.
                assert(peer.transmitted.back().size() == packet.size());
            }

            ++answers;
        }
    }

    assert(answers == 6);
}

/** A controller that waits for a missed answer gets the two startup answers in turn. */
static void late_answers() {
    ControllerService service;
    service.restart(1000);
    assert(!service.reconnect_due(1000 + timing::SESSION_TIMEOUT_MS, 100000));
    assert(!service.controller_silent());
    assert(service.reconnect_due(1001 + timing::SESSION_TIMEOUT_MS, 100000));
    assert(service.controller_silent());
    assert(InternetSession::late_answer(0) == encode_bootstrap(protocol::INTERNET_ADDRESS, 0));
    // The second answer in tests/fixtures/l8/recording-1.frames.
    assert(InternetSession::late_answer(1) ==
           Bytes({0x02, 0x26, 0xff, 0xf4, 0x17, 0x88, 0x00, 0x04, 0x02, 0x01,
                  0xff, 0xff, 0x04, 0x00, 0x00, 0x08, 0x01, 0x01, 0x00, 0x00,
                  0x00, 0x01, 0x00, 0x01, 0x02, 0x18, 0x0a, 0x9c}));
}

int main() {
    replay_power_up();
    late_answers();
    ControllerService cold_service;
    ControllerPeer cold_peer(cold_service);
    cold_peer.initialize(true, true);
    cold_peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(cold_service.request_write("MU:101", "31", "30", cold_peer.now).accepted());
    cold_service.tick(++cold_peer.now);
    cold_peer.idle();
    cold_peer.ready();
    cold_peer.initialize(false, true);
    assert(cold_service.snapshot(cold_peer.now).result.code == ResultCode::Reconnected);
    assert(!cold_service.snapshot(cold_peer.now).busy());
    assert(!cold_service.next_item("", cold_peer.now)->fresh);
    cold_peer.frame({}, {3, 2});
    assert(!cold_service.snapshot(cold_peer.now).online); // Empty routes are not generally ACKs.

    ControllerService service;
    ControllerPeer peer(service);
    peer.initialize();
    const auto last_poll = service.snapshot(peer.now).poll_age_ms;
    peer.idle();
    peer.ack(4);
    assert(*service.snapshot(peer.now).poll_age_ms > *last_poll);
    peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(service.request_write("MU:101", "31", "30", peer.now).accepted());
    service.tick(++peer.now);
    peer.idle();
    peer.ready();
    assert(service.snapshot(peer.now).write_state == WriteState::AwaitingAcknowledgment);
    peer.initialize(false); // Controller reboot, without resetting service internals.
    assert(service.snapshot(peer.now).result.code == ResultCode::Reconnected);
    assert(!service.next_item("", peer.now)->fresh);
    assert(!service.snapshot(peer.now).busy());
    const auto count = peer.transmitted.size();
    peer.idle();
    assert(peer.transmitted.size() == count + 1);
    assert(peer.last_data() == Bytes({3, 2}));
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {1, 1, 0, 0, 0, 0x49, 0, 100});
    peer.now += timing::SESSION_TIMEOUT_MS;
    peer.idle();
    assert(!service.snapshot(peer.now).online);
    assert(service.reconnect_due(peer.now, 100000));
    assert(!service.reconnect_reason().empty());

    // After a recovery exchange the i-3+ may answer an announcement with route 0202 FFFF; the
    // module announces again, as the ST-507 does, instead of waiting for a ready route.
    ControllerService refused;
    ControllerPeer refused_peer(refused);
    refused_peer.initialize();
    const Bytes read_announcement{1, 1, 0, 0, 0, 0x50, 0, 4};

    for (int n = 0; n < 60 && refused_peer.last_data() != read_announcement; ++n) {
        refused_peer.now += 500;
        refused_peer.idle();
    }

    assert(refused_peer.last_data() == read_announcement);
    refused_peer.frame({2, 2, 0xff, 0xff}, {3, 2});
    assert(refused_peer.last_data() == read_announcement);
    refused_peer.ready();
    assert(refused_peer.last_data() == Bytes({3, 1, 3, 0x1e, 0, 1}));
    refused_peer.ack(4);
    assert(refused_peer.last_data() == Bytes({3, 1}));

    // An announcement the controller ignores is repeated after a few seconds instead of ending
    // the session after the full transfer timeout.
    for (int n = 0; n < 60 && refused_peer.last_data() != read_announcement; ++n) {
        refused_peer.now += 500;
        refused_peer.idle();
    }

    assert(refused_peer.last_data() == read_announcement);
    refused_peer.idle();
    assert(refused_peer.last_data() == Bytes({3, 2}));
    bool repeated = false;

    for (int n = 0; n < 8 && !repeated; ++n) {
        refused_peer.now += 1000;
        refused_peer.idle();
        repeated = refused_peer.last_data() == read_announcement;
    }

    assert(repeated);
    assert(refused.snapshot(refused_peer.now).online);
    refused_peer.ready();
    assert(refused_peer.last_data() == Bytes({3, 1, 3, 0x1e, 0, 1}));
    refused_peer.ack(4);
    assert(refused_peer.last_data() == Bytes({3, 1}));

    std::cout << "PASS: complete initialization, poll gating, reconnect cancellation, stalled "
                 "receive, refused and unanswered announcements\n";
}
