// SPDX-License-Identifier: MIT
#include "../components/tech_rs/controller_service.h"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iostream>
using namespace tech_rs_gateway;
using Direction = PassiveMonitor::Direction;

namespace {
std::string fixture(const char* name) {
    const std::string path = __FILE__;
    return path.substr(0, path.find_last_of("/\\") + 1) + "fixtures/l8/" + name;
}

// Feeds an anonymized `time direction hex` frame listing captured on the L-8 RS line.
uint32_t replay(ControllerService& service, const char* name) {
    std::ifstream input(fixture(name));
    assert(input);
    std::string time, direction, text;
    uint32_t now = 0;

    while (input >> time >> direction >> text) {
        now = uint32_t(std::strtod(time.c_str(), nullptr) * 1000) + 1;
        Bytes bytes;

        for (size_t i = 0; i + 1 < text.size(); i += 2) {
            bytes.push_back(uint8_t(std::strtoul(text.substr(i, 2).c_str(), nullptr, 16)));
        }

        service.observe(direction == "C" ? Direction::Controller : Direction::Module, bytes, now);
        service.tick(now);
    }

    return now;
}

struct Recorder {
    std::vector<GatewayEvent> events;

    bool has(const std::string& kind, const std::string& part) const {
        for (const auto& event : events) {
            if (event.kind == kind && event.message.find(part) != std::string::npos) {
                return true;
            }
        }

        return false;
    }

    size_t count(GatewayEvent::Level level) const {
        size_t n = 0;

        for (const auto& event : events) {
            n += event.level == level;
        }

        return n;
    }
};

void listen(ControllerService& service, Recorder& recorder, const char* expected) {
    service.set_event_sink([&recorder](const GatewayEvent& event) {
        recorder.events.push_back(event);
    });
    service.set_expected_controller(expected);
    service.set_mode(ControllerService::Mode::Listen, 0);
}
} // namespace

int main() {
    ControllerService first;
    Recorder first_events;
    listen(first, first_events, "L-8");
    const uint32_t first_end = replay(first, "recording-1.frames");

    assert(first.controller_name() == "L-8");
    assert(!first.controller_mismatch());
    assert(first_events.has("registration", "Controller asked the module for a registration code"));
    assert(first_events.has("registration", "Module answered registration code 12345"));
    assert(first_events.has("description_request", "full description"));
    assert(first_events.has("dhcp", "DHCP off"));
    assert(first_events.has("dhcp", "DHCP on"));
    assert(!first_events.has("write_seen", ""));

    for (const auto& event : first_events.events) {
        if (event.level == GatewayEvent::Level::Unknown) {
            std::cout << "unknown: " << event.message << " | " << event.detail << "\n";
        }
    }

    assert(first_events.count(GatewayEvent::Level::Unknown) == 0);

    const auto zone = first.item("LISTWY:121", first_end);
    assert(zone && zone->record.raw == "121,99,101,1,224,215,0,0,51,100,0,1,0");
    const auto name = first.item("LISTWY:401", first_end);
    assert(name && name->record.raw == "401,121,200,5374726566612032,1");
    const auto constant = first.item("MI:947", first_end);
    assert(constant && DynamicMenu::field(constant->record, menu_field::VALUE) == 215);
    assert(first.records("LISTWY", zone_type::ZONE, first_end).size() == 8);
    assert(first.item("SU:99999", first_end)->record.raw.find("\"L-8\"") != std::string::npos);
    assert(first.request_write("MI:947", "210", std::nullopt, first_end).code ==
           ResultCode::CommandsDisabled);
    assert(first.snapshot(first_end).online);

    ControllerService second;
    Recorder second_events;
    listen(second, second_events, "L-8");
    const uint32_t second_end = replay(second, "recording-2.frames");
    // Changes made on room regulators reach the module as zone and mode records.
    assert(second.item("LISTWY:101", second_end)->record.raw == "101,121,102,4,419,209,0");
    assert(second.item("LISTWY:107", second_end)->record.raw == "107,127,102,4,239,210,0");
    assert(second.item("LISTWY:102", second_end)->record.raw == "102,122,102,3,6100,212,0");
    assert(DynamicMenu::field(second.item("MI:948", second_end)->record, menu_field::VALUE) == 210);
    assert(DynamicMenu::field(second.item("MI:949", second_end)->record, menu_field::VALUE) == 212);
    assert(!second_events.has("write_seen", ""));
    assert(second_events.count(GatewayEvent::Level::Unknown) == 0);

    ControllerService wrong;
    Recorder wrong_events;
    listen(wrong, wrong_events, "i-3");
    const uint32_t wrong_end = replay(wrong, "recording-1.frames");
    assert(wrong.controller_mismatch());
    assert(wrong_events.has("controller_mismatch", "expects i-3"));
    wrong.set_mode(ControllerService::Mode::ModuleReadWrite, wrong_end);
    assert(wrong.request_write("MI:947", "210", std::nullopt, wrong_end).code ==
           ResultCode::CommandsDisabled);

    // A foreign module was heard, which blocks a switch to module role in the adapter.
    ControllerService heard;
    Recorder heard_events;
    listen(heard, heard_events, "L-8");
    const uint32_t heard_end = replay(heard, "recording-2.frames");
    assert(heard.foreign_module_active(heard_end));
    assert(!heard.foreign_module_active(heard_end + timing::FOREIGN_MODULE_MS));

    // eModul writes zone records with <X|1.2.13|...>; the gateway names what changed.
    ControllerService third;
    Recorder third_events;
    listen(third, third_events, "L-8");
    const uint32_t third_end = replay(third, "recording-3.frames");
    assert(third_events.has("write_seen", "zone 1 time limit 120 min, 22.3 C"));
    assert(third_events.has("write_seen", "; zone 1 local schedule"));
    assert(third_events.has("write_seen", "; global schedule 2"));
    assert(third_events.has("write_seen", "zone 1 constant 21.0 C"));
    // A record is named once the gateway has seen it; captures 3 and 4 start mid-session.
    assert(third_events.has("write_seen", "menu item 526 = 2"));
    assert(third_events.has("write_seen", "MI:526 = 0"));
    assert(third_events.has("write_seen", "record 403 = 54657374,3"));
    assert(third_events.has("write_seen", "zone 4 name \"Strefa 4\""));
    assert(third.item("LISTWY:403", third_end)->record.raw == "403,123,200,5374726566612034,3");
    assert(third_events.count(GatewayEvent::Level::Unknown) == 0);

    ControllerService fourth;
    Recorder fourth_events;
    listen(fourth, fourth_events, "L-8");
    const uint32_t fourth_end = replay(fourth, "recording-4.frames");
    assert(fourth_events.has("write_seen", "MI:529 = 0"));
    assert(fourth.item("LISTWY:107", fourth_end)->record.raw == "107,127,102,3,6100,215,0");
    assert(fourth_events.count(GatewayEvent::Level::Unknown) == 0);
    // The module was unplugged twice; the controller resumed without a new INIT.
    assert(!fourth_events.has("init", ""));

    // Zone 8 switched off and on again in eModul.
    ControllerService fifth;
    Recorder fifth_events;
    listen(fifth, fifth_events, "L-8");
    const uint32_t fifth_end = replay(fifth, "recording-5.frames");
    assert(fifth_events.has("write_seen", "record 127 = -1"));
    assert(fifth_events.has("transfer", "Module text"));
    assert(fifth_events.has("write_seen", "zone 8 on"));
    assert(fifth.item("LISTWY:127", fifth_end)->record.raw ==
           "127,99,101,7,221,215,0,0,100,100,0,1,0");
    assert(fifth_events.count(GatewayEvent::Level::Unknown) == 0);

    // A silent module makes the controller repeat a recovery frame every few seconds; the gateway
    // reports the run once and its end when transfers resume.
    ControllerService quiet;
    Recorder quiet_events;
    listen(quiet, quiet_events, "L-8");
    Bytes recovery{2, 0x26, 0xff, 0xf4, 4, 0, 0, 6, 0x17, 0x88, 0, 2, 3, 2, 0, 0};
    const auto recovery_crc = crc16(recovery.data(), recovery.size());
    append_word(recovery, 0x0218);
    append_word(recovery, recovery_crc);

    for (uint32_t n = 0; n < 5; ++n) {
        quiet.observe(Direction::Controller, recovery, 1000 + n * 3000);
    }

    size_t reported = 0;

    for (const auto& event : quiet_events.events) {
        reported += event.level == GatewayEvent::Level::Info &&
                    event.message.find("recovery exchange") != std::string::npos;
    }

    assert(reported == 1);
    replay(quiet, "recording-1.frames");
    assert(quiet_events.has("session", "Session resumed after "));
    size_t started = 0, resumed = 0;

    for (const auto& event : quiet_events.events) {
        if (event.level == GatewayEvent::Level::Info) {
            started += event.message.find("recovery exchange") != std::string::npos;
            resumed += event.message.rfind("Session resumed after ", 0) == 0;
        }
    }

    // The capture has recovery runs of its own; each is reported once and closed once.
    assert(resumed >= 1 && started <= resumed + 1);

    // A module that restarts in the middle of a transfer: the controller sends recovery frames,
    // then the module opens again with a startup transfer. Nothing about it is unknown.
    ControllerService restarted;
    Recorder restarted_events;
    listen(restarted, restarted_events, "L-8");
    const auto module_frame = [](const Bytes& data) {
        return encode(protocol::INTERNET_ADDRESS, {{protocol::CONTROLLER_TAG, data}});
    };
    // Announce a 40-byte text transfer, send one data chunk, then go silent.
    restarted.observe(Direction::Module, module_frame({1, 1, 0, 0, 0, 0x49, 0, 40}), 100);
    restarted.observe(Direction::Module, module_frame({3, 1, '<', 'X', '|'}), 200);
    restarted.observe(Direction::Controller, recovery, 3000);
    restarted.observe(Direction::Module, module_frame({1, 1, 0, 0, 0, 1, 0, 4}), 6000);
    assert(restarted_events.count(GatewayEvent::Level::Unknown) == 0);
    // Without a restart, a text transfer announced in the middle of another is still reported
    // (here twice: the startup transfer above never finished either).
    restarted.observe(Direction::Module, module_frame({1, 1, 0, 0, 0, 0x49, 0, 40}), 7000);
    restarted.observe(Direction::Module, module_frame({1, 1, 0, 0, 0, 0x49, 0, 40}), 7100);
    assert(restarted_events.count(GatewayEvent::Level::Unknown) == 2);

    std::cout << "PASS: L-8 listen replay, zones, registration, description request, DHCP, "
                 "type check, foreign module detection, eModul record writes and recovery runs\n";
}
