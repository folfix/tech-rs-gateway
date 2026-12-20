// SPDX-License-Identifier: MIT
#include "support/controller_peer.h"
#include <algorithm>
#include <fstream>
#include <iostream>
using namespace tech_rs_gateway;

namespace {
Bytes module_route(const Bytes& packet) {
    Frame frame;
    assert(decode(packet, frame));

    for (const auto& field : frame.fields) {
        if (field.tag == 0x1788) {
            return field.value;
        }
    }

    return {};
}

void audit() {
    RecordAudit audit;
    std::vector<GatewayEvent> events;

    const auto name =
        audit.inspect("<SU|1.0.0|1|99999,0,50,1,3.0.17,873,29,6,\"L-8\",00000000>", events);
    assert(name && *name == "L-8");
    assert(events.empty());

    audit.inspect("<LISTWY|1.0.0|0|120,99,101,0,215,215,0,0,65,100,0,1,0|100,120,102,3,6100,215,0>",
                  events);
    assert(events.empty());

    audit.inspect("<LISTWY|1.0.0|0|98,0,108,1,0,0,2^526|100,120,102,1,6100,240,-1>", events);
    assert(events.empty());

    // State -2: no reading from the room regulator (seen with a flat R-8b battery).
    audit.inspect("<LISTWY|1.0.0|1|121,99,101,1,-2000,216,0,-2,65,1,0,1,0>", events);
    assert(events.empty());
    audit.inspect("<LISTWY|1.0.0|1|121,99,101,1,-2000,216,0,-3,65,1,0,1,0>", events);
    assert(events.size() == 1 && events[0].message == "Unknown zone state -3");
    events.clear();
    audit.inspect("<LISTWY|1.0.0|0|97,0,109,0,0,526>", events);
    assert(events.size() == 1 && events[0].level == GatewayEvent::Level::Unknown);
    assert(events[0].message == "Unknown zone record type 109");
    audit.inspect("<LISTWY|1.0.0|0|97,0,109,0,0,526>", events);
    assert(events.size() == 1); // Reported once per signature.

    audit.inspect("<LISTWY|1.0.0|0|100,120,102,7,6100,215,0>", events);
    assert(events.back().message == "Unknown zone mode 7");
    audit.inspect("<LISTWY|1.0.0|0|100,120,102,3,6100>", events);
    assert(events.back().message == "Zone record type 102 has 5 fields");
    audit.inspect("<ZZ|1|2>", events);
    assert(events.back().message == "Unknown text group ZZ");
    audit.inspect("<MI|1.0.0|0|5,0,77,1,0,0,0>", events);
    assert(events.back().message == "Unknown MI menu type 77");
    audit.inspect("<SU|1.0.0|0|5,0,99,1>", events);
    assert(events.back().message == "Unknown overview tile type 99");
    const size_t before = events.size();
    audit.inspect("<INIT|6|1|>", events);
    audit.inspect("<SA|1.0.0|1>", events);
    assert(events.size() == before);
    audit.reset();
    audit.inspect("<ZZ|1|2>", events);
    assert(events.size() == before + 1);
}

// Every i-3+ text block in the anonymized captures must be fully understood.
void i3_captures() {
    const std::string path = __FILE__;
    const auto folder = path.substr(0, path.find_last_of("/\\") + 1) + "fixtures/i3/";
    RecordAudit audit;
    std::vector<GatewayEvent> events;
    size_t blocks = 0;

    for (const char* name :
         {"recording-2.transfers", "recording-3.transfers", "recording-6.transfers"}) {
        std::ifstream input(folder + name);
        assert(input);
        std::string line;

        while (std::getline(input, line)) {
            const auto start = line.find(" C 0049 <");

            if (start == std::string::npos) {
                continue;
            }

            audit.inspect(line.substr(start + 8), events);
            ++blocks;
        }
    }

    for (const auto& event : events) {
        std::cerr << "i-3 unknown: " << event.message << " | " << event.detail << "\n";
    }

    assert(blocks > 50);
    assert(events.empty());
}

void records() {
    std::vector<BinaryRecord> parsed;
    const Bytes payload{3, 0x1e, 0, 1, 6, 0x0c, 0, 0x39, 0x30, 0, 0, 2, 1, 0};
    assert(parse_binary_records(payload, parsed));
    assert(parsed.size() == 3);
    assert(parsed[0].tag == binary_tag::POLL && parsed[0].value == Bytes({1}));
    assert(parsed[1].tag == binary_tag::REGISTRATION_CODE &&
           little_endian(parsed[1].value) == 12345);
    assert(parsed[2].tag == binary_tag::DHCP && parsed[2].query);
    assert(encode_binary_records(parsed) == payload);
    assert(!parse_binary_records({5, 1, 0}, parsed));
    assert(hex({0xc0, 0x01}) == "c0 01");
}

void registration() {
    ControllerService service;
    std::vector<GatewayEvent> events;
    service.set_event_sink([&events](const GatewayEvent& event) {
        events.push_back(event);
    });
    ControllerPeer peer(service);
    peer.initialize();

    // The controller's "Register" button sends record 000B = 1 as a binary transfer.
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {1, 1, 0, 0, 0, 0x50, 0, 4});
    assert(module_route(peer.transmitted.back()) == Bytes({2, 1, 0xff, 0xff}));
    assert(peer.last_data() == Bytes({3, 2}));
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {3, 1, 3, 0x0b, 0, 1});
    assert(module_route(peer.transmitted.back()) == Bytes({4, 0, 4, 3, 0xff, 0xff}));
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {3, 1});
    assert(peer.last_data() == Bytes({1, 1, 0, 0, 0, 0x50, 0, 4}));
    peer.ready();
    assert(peer.last_data() == Bytes({3, 1, 3, 0x0a, 0, 0}));
    peer.ack(4);
    assert(peer.last_data() == Bytes({3, 1}));
    peer.idle();
    assert(peer.last_data() == Bytes({1, 1, 0, 0, 0, 0x50, 0, 11}));
    peer.ready();
    const uint32_t code = service.registration_code();
    assert(code >= 10000 && code < 100000);
    assert(peer.last_data() ==
           Bytes({3, 1, 3, 0x0a, 0, 1, 6, 0x0c, 0, uint8_t(code), uint8_t(code >> 8),
                  uint8_t(code >> 16), uint8_t(code >> 24)}));
    peer.ack(11);
    assert(peer.last_data() == Bytes({3, 1}));

    bool reported = false;

    for (const auto& event : events) {
        reported |= event.kind == "registration" &&
                    event.message.find(std::to_string(code)) != std::string::npos;
    }

    assert(reported);

    // A metadata query (records without values) is answered with the module metadata.
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {1, 1, 0, 0, 0, 0x50, 0, 3});
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {3, 1, 2, 1, 0});
    peer.frame({4, 0, 0, 0, 0xff, 0xff}, {3, 1});
    const auto announce = peer.last_data();
    assert(announce.size() == 8 && word(&announce[4]) == 0x50 && word(&announce[6]) > 40);

    // Read-only mode refuses writes before they reach the session.
    peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    service.set_mode(ControllerService::Mode::ModuleReadOnly, peer.now);
    assert(service.request_write("MU:101", "31", "30", peer.now).code ==
           ResultCode::CommandsDisabled);
    service.set_mode(ControllerService::Mode::ModuleReadWrite, peer.now);
    assert(service.request_write("MU:101", "31", "30", peer.now).accepted());
}

void description_request() {
    ControllerService service;
    ControllerPeer peer(service);
    peer.initialize();
    // No complete description arrived; after the wait the gateway asks for one with <PW>.
    peer.now += timing::DESCRIPTION_WAIT_MS + 1;
    service.tick(peer.now);
    peer.idle();
    const Bytes poll{1, 1, 0, 0, 0, 0x50, 0, 4};

    if (peer.last_data() == poll) {
        peer.ready();
        peer.ack(4);
        peer.idle();
    }

    assert(peer.last_data() == Bytes({1, 1, 0, 0, 0, 0x49, 0, 4}));
    peer.ready();
    assert(peer.last_data() == Bytes({3, 1, '<', 'P', 'W', '>'}));
}

void checkboxes() {
    ControllerService service;
    ControllerPeer peer(service);
    peer.initialize();
    // "Aktywność" of a volt-free contact on the i-3+, as captured with eModul: the value is a bit
    // mask over the listed options ("Tryb letni" in bit 0, "Pozostałe tryby" in bit 1).
    peer.text("<MI|1.0.0|1|30406,0,0,1,3052,0,0|30407,30406,15,1,3053,0,27,3,0,811,3265>");
    assert(service.request_write("MI:30407", "4", "3", peer.now).code == ResultCode::OutOfRange);
    assert(service.request_write("MI:30407", "-1", "3", peer.now).code == ResultCode::OutOfRange);
    assert(service.request_write("MI:30407", "2", "3", peer.now).accepted());
    assert(peer.dispatch_write() == "<X|0.0.1|30407,2>");
    peer.text("<MI|1.0.0|0|30407,30406,15,1,3053,0,27,2,0,811,3265>");
    assert(service.snapshot(peer.now).result.code == ResultCode::Confirmed);
}

void module_writes() {
    ControllerService service;
    // The Home Assistant tech integration sends several menu items in one command.
    assert(*service.describe_module_write("<X|0.0.1|2320,32|2420,30|2401,0>") ==
           "Module wrote menu item 2320 = 32; menu item 2420 = 30; menu item 2401 = 0");
    assert(*service.describe_module_write("<X|0.0.1|2301,0>") == "Module wrote menu item 2301 = 0");
    assert(!service.describe_module_write("<X|0.0.1|2320,32|bad>"));
    assert(!service.describe_module_write("<X|0.0.1>"));
    assert(!service.describe_module_write("<PW>"));
    assert(!service.describe_module_write(""));
}

void zone_writes() {
    ControllerService service;
    std::vector<GatewayEvent> events;
    service.set_event_sink([&events](const GatewayEvent& event) {
        events.push_back(event);
    });
    ControllerPeer peer(service);
    peer.initialize();
    peer.text("<SU|1.0.0|1|99999,0,50,1,3.0.17,873,29,6,\"L-8\",00000000>");
    service.set_expected_controller("L-8");
    peer.text("<LISTWY|1.0.0|1|99,0,100|120,99,101,0,215,215,0,0,65,100,0,1,0|"
              "100,120,102,3,6100,215,0>");
    peer.text("<LISTWY|1.0.0|0|140,120,103,-1,62,260,300,600,240,660,1380,240,6100,6100,200,150,"
              "6100,6100,200,6100,6100,200,6100,6100,200|151,99,103,1,62,260,300,600,240,660,1380,"
              "240,6100,6100,200,260,480,660,240,720,1380,240,6100,6100,200>");

    const auto expect = [&](int mode, int minutes, int target, int schedule, const char* text) {
        assert(service.request_zone_mode(1, mode, minutes, target, schedule, peer.now).accepted());
        assert(peer.dispatch_write() == text);
    };
    const auto confirm = [&](const char* readback) {
        peer.text(readback);
        assert(events.back().kind == "write_confirmed");
    };

    // Exactly the commands captured from eModul.
    expect(zone_type::MODE_TIME_LIMITED, 120, 223, 0, "<X|1.2.13|100,4,120,223,0>");
    confirm("<LISTWY|1.0.0|0|100,120,102,4,119,223,0>");
    expect(zone_type::MODE_LOCAL_SCHEDULE, 0, 0, 0,
           "<X|1.2.13|140,62,260,300,600,240,660,1380,240,6100,6100,200,150,6100,6100,200,6100,"
           "6100,200,6100,6100,200|100,1,0,0,0>");
    confirm("<LISTWY|1.0.0|0|100,120,102,1,6100,240,-1>");
    expect(zone_type::MODE_CONSTANT, 0, 210, 0, "<X|1.2.13|100,3,0,210,-1>");
    confirm("<LISTWY|1.0.0|0|100,120,102,3,6100,210,-1>");
    expect(zone_type::MODE_GLOBAL_SCHEDULE, 0, 0, 1,
           "<X|1.2.13|151,62,260,300,600,240,660,1380,240,6100,6100,200,260,480,660,240,720,1380,"
           "240,6100,6100,200|100,2,0,0,1>");
    confirm("<LISTWY|1.0.0|0|100,120,102,2,6100,240,1>");

    // Switching off and on, as eModul does it.
    assert(service.request_zone_state(1, false, peer.now).accepted());
    assert(peer.dispatch_write() == "<X|1.2.13|120,-1>");
    confirm("<LISTWY|1.0.0|0|120,99,101,0,215,215,0,-1,65,100,0,1,0>");
    assert(service.request_zone_state(1, true, peer.now).accepted());
    assert(peer.dispatch_write() == "<X|1.2.13|120,-2>");
    peer.text("<LISTWY|1.0.0|0|120,99,101,0,215,215,0,-1,65,100,0,1,0>");
    assert(events.back().kind != "write_confirmed"); // Still off: not confirmed.
    confirm("<LISTWY|1.0.0|0|120,99,101,0,215,215,0,0,65,100,0,1,0>");
    assert(service.request_zone_state(9, true, peer.now).code == ResultCode::MissingItem);
    service.set_mode(ControllerService::Mode::ModuleReadOnly, peer.now);
    assert(service.request_zone_mode(1, 3, 0, 210, 0, peer.now).code ==
           ResultCode::CommandsDisabled);
}

void zone_write_queue() {
    ControllerService service;
    std::vector<GatewayEvent> events;
    service.set_event_sink([&events](const GatewayEvent& event) {
        events.push_back(event);
    });
    ControllerPeer peer(service);
    peer.initialize();
    peer.text("<SU|1.0.0|1|99999,0,50,1,3.0.17,873,29,6,\"L-8\",00000000>");
    service.set_expected_controller("L-8");
    // Two zones, both constant: 21.5 C and 21.0 C.
    peer.text("<LISTWY|1.0.0|1|99,0,100|120,99,101,0,215,215,0,0,65,100,0,1,0|"
              "121,99,101,1,200,210,0,0,65,100,0,1,0|100,120,102,3,6100,215,0|"
              "101,121,102,3,6100,210,0>");

    const auto seen = [&](const std::string& kind, const std::string& text) {
        return std::any_of(events.begin(), events.end(), [&](const GatewayEvent& event) {
            return event.kind == kind && event.message.find(text) != std::string::npos;
        });
    };
    const auto constant = [&](int zone, int target) {
        return service.request_zone_mode(zone, zone_type::MODE_CONSTANT, 0, target, 0, peer.now)
            .code;
    };

    // Several zones changed at once, as from a dashboard: the first is written, the rest wait,
    // and a newer change of a waiting zone replaces the older one.
    assert(constant(1, 210) == ResultCode::Queued);
    assert(constant(2, 205) == ResultCode::Deferred);
    assert(constant(2, 215) == ResultCode::Deferred);
    assert(seen("write_deferred", "Write zone 2 constant 21.5 C waits for the zone write in "
                                  "progress and replaces zone 2 constant 20.5 C"));
    assert(constant(1, 220) == ResultCode::Deferred);
    assert(service.request_zone_state(2, false, peer.now).code == ResultCode::Deferred);
    assert(!seen("write_rejected", "Zone"));

    // Each waiting change follows once the previous one is confirmed, oldest first.
    assert(peer.dispatch_write() == "<X|1.2.13|100,3,0,210,0>");
    peer.text("<LISTWY|1.0.0|0|100,120,102,3,6100,210,0>");
    assert(seen("write_confirmed", "Controller confirmed zone 1 constant 21.0 C"));
    assert(peer.dispatch_write() == "<X|1.2.13|101,3,0,215,0>");
    peer.text("<LISTWY|1.0.0|0|101,121,102,3,6100,215,0>");
    assert(peer.dispatch_write() == "<X|1.2.13|100,3,0,220,0>");
    peer.text("<LISTWY|1.0.0|0|100,120,102,3,6100,220,0>");
    assert(peer.dispatch_write() == "<X|1.2.13|121,-1>");
    peer.text("<LISTWY|1.0.0|0|121,99,101,1,200,215,0,-1,65,100,0,1,0>");
    assert(seen("write_confirmed", "Controller confirmed zone 2 off"));

    // A waiting change the controller already has is skipped.
    assert(constant(1, 225) == ResultCode::Queued);
    assert(constant(2, 215) == ResultCode::Deferred);
    assert(peer.dispatch_write() == "<X|1.2.13|100,3,0,225,0>");
    peer.text("<LISTWY|1.0.0|0|100,120,102,3,6100,225,0>");
    assert(seen("write_skipped", "Write zone 2 constant 21.5 C skipped"));

    // One that waits too long, here behind a write without readback, is dropped.
    assert(constant(1, 230) == ResultCode::Queued);
    assert(peer.dispatch_write() == "<X|1.2.13|100,3,0,230,0>");
    assert(constant(2, 200) == ResultCode::Deferred);
    peer.now += timing::DEFERRED_WRITE_MAX_AGE_MS + 1;
    service.tick(peer.now);
    service.tick(++peer.now);
    assert(seen("write_timeout", "No readback for zone 1 constant 23.0 C"));
    assert(seen("write_dropped", "Write zone 2 constant 20.0 C dropped"));
}
} // namespace

int main() {
    audit();
    i3_captures();
    records();
    registration();
    description_request();
    checkboxes();
    module_writes();
    zone_writes();
    zone_write_queue();
    std::cout << "PASS: record audit, binary records, registration answer, metadata query, "
                 "read-only mode, description request, eModul-style zone writes and the zone "
                 "write queue\n";
}
