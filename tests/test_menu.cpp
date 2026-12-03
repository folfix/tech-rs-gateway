// SPDX-License-Identifier: MIT
#include "support/controller_peer.h"
#include <iostream>
using namespace tech_rs_gateway;

int main() {
    int parsed = 0;
    assert(DynamicMenu::integer("2147483647", parsed) && parsed == INT_MAX);
    assert(DynamicMenu::integer("-2147483648", parsed) && parsed == INT_MIN);

    for (const auto* input :
         {"2147483648", "-2147483649", "9999999999", "-9999999999", "", "-", "1x"}) {
        parsed = 123;
        assert(!DynamicMenu::integer(input, parsed) && parsed == 123);
    }

    const std::string menu = "<MU|1.0.0|1|0,0,0,1,388,0,0|101,0,1,1,759,0,0,30,10,50,30,1035|102,0,"
                             "20,1,312,0,0,319,1,-1,0>";
    ControllerService service;
    ControllerPeer peer(service);
    peer.initialize();
    peer.text(menu);
    auto page = service.page("MU", 0, peer.now);
    assert(page.total == 3 && !page.status.overflow);
    assert(!page.rows.back().actionable);
    assert(service.request_write("MU:102", "1", page.rows.back().raw, peer.now, true).code ==
           ResultCode::NotWritable);
    assert(service.request_write("MU:101", "99", "30", peer.now).code == ResultCode::OutOfRange);
    assert(service.request_write("MU:101", "31", "29", peer.now).code == ResultCode::Conflict);
    assert(service.request_write("MU:101", "31", "30", peer.now).accepted());
    assert(peer.dispatch_write() == "<X|0.0.1|101,31>");
    assert(service.snapshot(peer.now).write_state == WriteState::AwaitingReadback);
    peer.idle();
    peer.ready();
    peer.ack(4);
    assert(service.snapshot(peer.now).busy());
    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,31,10,50,30,1035>");
    assert(service.snapshot(peer.now).result.code == ResultCode::Confirmed);
    assert(!service.snapshot(peer.now).busy());
    service.set_experimental_actions(true);
    page = service.page("MU", 0, peer.now);
    assert(page.rows.back().actionable);
    assert(service.request_write("MU:102", "1", page.rows.back().raw, peer.now, true).accepted());
    peer.dispatch_write();
    assert(service.snapshot(peer.now).result.code == ResultCode::ActionDelivered);

    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,0,-10,10,0,1035>");
    assert(service.request_write("MU:101", "-1", "0", peer.now).accepted());
    peer.dispatch_write();
    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,invalid,-10,10,0,1035>");
    assert(service.snapshot(peer.now).write_state == WriteState::AwaitingReadback);
    peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0,-1,-10,10,0,1035>");
    assert(service.snapshot(peer.now).result.code == ResultCode::Confirmed);

    peer.now += 7200000;
    assert(!service.next_item("MU:0", peer.now)->fresh);
    peer.idle();
    peer.ready();
    peer.ack(4);
    assert(service.next_item("MU:0", peer.now)->fresh);
    service.restart(++peer.now);
    assert(!service.next_item("MU:0", peer.now)->fresh);

    peer.initialize();
    peer.text("<MU|1.0.0|1|70000,0,1,1,759,0,0,30,10,50,30,1035|70001,0,20,1,312,0,0,319,1,-1,0>");
    service.set_experimental_actions(true);
    const auto unsupported = service.page("MU", 0, peer.now);
    assert(!unsupported.rows[0].writable && !unsupported.rows[1].actionable);
    assert(service.request_write("MU:70000", "31", "30", peer.now).code == ResultCode::NotWritable);
    assert(service.request_write("MU:70001", "1", unsupported.rows[1].raw, peer.now, true).code ==
           ResultCode::NotWritable);
    assert(!service.snapshot(peer.now).busy());
    peer.text("<MU|1.0.0|1|65535,0,1,1,759,0,0,30,10,50,30,1035>");
    assert(service.request_write("MU:65535", "31", "30", peer.now).accepted());
    assert(peer.dispatch_write() == "<X|0.0.1|65535,31>");

    // Quick changes from Home Assistant end on the last value: a write without an expected
    // value waits for the one in progress, and a newer value for the same item replaces it.
    ControllerService quick;
    ControllerPeer quick_peer(quick);
    quick_peer.initialize();
    quick_peer.text("<MU|1.0.0|1|101,0,1,1,759,0,0,30,10,50,30,1035>");
    // The controller sends the readback after the next poll exchange, as on the line.
    const auto readback = [&](const std::string& value) {
        quick_peer.idle();
        quick_peer.ready();
        quick_peer.ack(4);
        quick_peer.text("<MU|1.0.0|0|101,0,1,1,759,0,0," + value + ",10,50,30,1035>");
    };
    assert(quick.request_write("MU:101", "31", std::nullopt, quick_peer.now).accepted());
    assert(quick.request_write("MU:101", "32", std::nullopt, quick_peer.now).code ==
           ResultCode::Deferred);
    assert(quick.request_write("MU:101", "33", std::nullopt, quick_peer.now).code ==
           ResultCode::Deferred);
    // A caller that names the expected value still gets the compare-and-set refusal.
    assert(quick.request_write("MU:101", "34", "30", quick_peer.now).code == ResultCode::Busy);
    assert(quick_peer.dispatch_write() == "<X|0.0.1|101,31>");
    readback("31");
    // The confirmation of 31 starts the newest waiting value at once; 32 is never sent.
    assert(quick.snapshot(quick_peer.now).busy());
    assert(quick_peer.dispatch_write() == "<X|0.0.1|101,33>");
    readback("33");
    assert(quick.snapshot(quick_peer.now).result.code == ResultCode::Confirmed);
    assert(!quick.snapshot(quick_peer.now).busy());

    // A waiting value the controller already has after the write in progress is not sent.
    assert(quick.request_write("MU:101", "34", std::nullopt, quick_peer.now).accepted());
    assert(quick.request_write("MU:101", "34", std::nullopt, quick_peer.now).code ==
           ResultCode::Deferred);
    assert(quick_peer.dispatch_write() == "<X|0.0.1|101,34>");
    readback("34");
    const auto sent_before = quick_peer.transmitted.size();
    quick.tick(++quick_peer.now);
    quick_peer.idle();
    assert(!quick.snapshot(quick_peer.now).busy());
    assert(quick.snapshot(quick_peer.now).result.code == ResultCode::Confirmed);
    assert(quick_peer.transmitted.size() == sent_before + 1);
    assert(quick_peer.last_data() == Bytes({3, 2}));

    // Type 4 (minutes, the i-3+ circulation pump times) is written as raw minutes like type 1.
    quick_peer.text("<MI|1.0.0|1|10351,0,4,1,161,0,81,20,0,240,5,0>");
    assert(quick.page("MI", 0, quick_peer.now).rows[0].writable);
    assert(quick.request_write("MI:10351", "241", std::nullopt, quick_peer.now).code ==
           ResultCode::OutOfRange);
    assert(quick.request_write("MI:10351", "19", std::nullopt, quick_peer.now).accepted());
    assert(quick_peer.dispatch_write() == "<X|0.0.1|10351,19>");

    size_t heap = 47000;
    ControllerService limited([&] {
        return heap;
    });
    ControllerPeer limited_peer(limited);
    limited_peer.initialize();
    limited_peer.text(menu);
    assert(limited.snapshot(limited_peer.now).missing_items == 3);
    heap = 100000;
    limited_peer.text(menu);
    assert(!limited.snapshot(limited_peer.now).overflow);
    assert(limited.page("MU", 0, limited_peer.now).total == 3);
    std::cout << "PASS: public service validation, write states, fresh readback, actions, "
                 "deferred writes, minutes and memory recovery\n";
}
