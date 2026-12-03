// SPDX-License-Identifier: MIT
#include "passive_monitor.h"
#include "protocol_constants.h"

namespace tech_rs_gateway {
namespace {
// The controller carries its data in the module tag and its acknowledgments in the controller
// tag; the module does the opposite.
uint16_t data_tag(PassiveMonitor::Direction direction) {
    return direction == PassiveMonitor::Direction::Controller ? protocol::MODULE_TAG
                                                              : protocol::CONTROLLER_TAG;
}
} // namespace

void PassiveMonitor::set_callbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void PassiveMonitor::reset() {
    for (auto& stream : streams_) {
        stream.frames.reset();
        stream.open = false;
        stream.payload.clear();
    }
}

PassiveMonitor::Stats PassiveMonitor::stats() const {
    Stats stats = stats_;

    for (size_t i = 0; i < 2; ++i) {
        stats.rejected[i] = streams_[i].frames.rejected();
    }

    return stats;
}

void PassiveMonitor::feed(Direction direction, const Bytes& bytes, uint32_t now) {
    auto& stream = streams_[size_t(direction)];

    for (const auto& decoded : stream.frames.feed(bytes, now)) {
        ++stats_.frames[size_t(direction)];
        stats_.last_frame[size_t(direction)] = now;
        stats_.seen[size_t(direction)] = true;
        frame(direction, decoded, now);
    }
}

void PassiveMonitor::frame(Direction direction, const Frame& frame, uint32_t now) {
    auto& stream = streams_[size_t(direction)];

    if (frame.bootstrap) {
        stream.open = false;

        if (callbacks_.session) {
            callbacks_.session(direction, "bootstrap", now);
        }

        return;
    }

    if (frame.recovery) {
        // The controller is looking for a module that stopped answering, so whatever either side
        // was in the middle of sending is abandoned rather than malformed.
        for (auto& abandoned : streams_) {
            abandoned.open = false;
        }

        if (callbacks_.session) {
            callbacks_.session(direction, "recovery", now);
        }
    }

    const Bytes* data = nullptr;

    for (const auto& field : frame.fields) {
        if (field.tag == data_tag(direction)) {
            data = &field.value;
        }
    }

    if (!data || data->size() < 2) {
        return;
    }

    const auto opcode = word(data->data());

    if (opcode == protocol::IDLE) {
        return;
    }

    if (opcode == protocol::ANNOUNCE) {
        if (data->size() != 8) {
            if (callbacks_.anomaly) {
                callbacks_.anomaly(direction, "Announcement with unexpected length", *data);
            }

            return;
        }

        // A restarting module opens with a startup transfer and drops whatever it was sending.
        if (stream.open && word(&(*data)[4]) != protocol::STARTUP_TRANSFER && callbacks_.anomaly) {
            callbacks_.anomaly(direction, "Transfer announced before the previous one ended",
                               stream.payload);
        }

        stream.open = true;
        stream.type = word(&(*data)[4]);
        stream.expected = word(&(*data)[6]);
        stream.payload.clear();
        return;
    }

    if (opcode != protocol::DATA) {
        if (callbacks_.anomaly) {
            callbacks_.anomaly(direction, "Unknown message opcode", *data);
        }

        return;
    }

    if (data->size() == 2) {
        if (stream.open) {
            close(direction, stream, now);
        }

        return;
    }

    if (!stream.open) {
        if (callbacks_.anomaly) {
            callbacks_.anomaly(direction, "Data without an announced transfer", *data);
        }

        return;
    }

    stream.payload.insert(stream.payload.end(), data->begin() + 2, data->end());

    if (stream.payload.size() > protocol::MAX_TEXT_BYTES) {
        stream.open = false;

        if (callbacks_.anomaly) {
            callbacks_.anomaly(direction, "Transfer exceeds the size limit", Bytes());
        }
    }
}

void PassiveMonitor::close(Direction direction, Stream& stream, uint32_t now) {
    stream.open = false;

    if (stream.payload.size() != stream.expected && callbacks_.anomaly) {
        callbacks_.anomaly(direction,
                           "Transfer length " + std::to_string(stream.payload.size()) +
                               " differs from announced " + std::to_string(stream.expected),
                           stream.payload);
    }

    if (stream.type == protocol::TEXT_TRANSFER) {
        if (!stream.payload.empty() && stream.payload.front() == '<' &&
            stream.payload.back() == '>') {
            if (callbacks_.text) {
                callbacks_.text(direction,
                                std::string(stream.payload.begin(), stream.payload.end()), now);
            }
        } else if (callbacks_.anomaly) {
            callbacks_.anomaly(direction, "Text transfer without angle brackets", stream.payload);
        }

        return;
    }

    if (stream.type == protocol::BINARY_TRANSFER) {
        std::vector<BinaryRecord> records;

        if (!parse_binary_records(stream.payload, records) && callbacks_.anomaly) {
            callbacks_.anomaly(direction, "Binary transfer with a malformed record",
                               stream.payload);
        }

        if (callbacks_.binary) {
            callbacks_.binary(direction, records, stream.payload, now);
        }

        return;
    }

    if (stream.type == protocol::STARTUP_TRANSFER) {
        if (callbacks_.session) {
            callbacks_.session(direction, "startup", now);
        }

        return;
    }

    if (callbacks_.anomaly) {
        callbacks_.anomaly(direction, "Unknown transfer type " + std::to_string(stream.type),
                           stream.payload);
    }
}
} // namespace tech_rs_gateway
