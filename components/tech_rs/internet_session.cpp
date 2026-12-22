// SPDX-License-Identifier: MIT
#include "internet_session.h"
#include "st505_profile.h"
#include <algorithm>

using namespace tech_rs_gateway;

namespace {
bool ready(const Bytes& route) {
    return route == Bytes({2, 1, 0xff, 0xff});
}

// The i-3+ answers an announcement with this route right after a recovery exchange; the ST-507
// then announces again. Waiting for the ready route instead stalled the session for 30 s.
bool refused(const Bytes& route) {
    return route == Bytes({2, 2, 0xff, 0xff});
}

bool acknowledged(const Bytes& route, size_t length) {
    return route.size() == 6 && route[0] == 4 && word(&route[1]) == length && route[3] == 3 &&
           route[4] == 0xff && route[5] == 0xff;
}

// The module's answer to the controller's bootstrap request: an ST-507 sends the same frame back
// (L-8 power-up in tests/fixtures/l8/recording-1.frames).
Bytes bootstrap_answer() {
    return encode_bootstrap(protocol::INTERNET_ADDRESS, 0);
}

Bytes announcement(uint16_t type, size_t length) {
    Bytes bytes{1, 1, 0, 0};
    append_word(bytes, type);
    append_word(bytes, static_cast<uint16_t>(length));
    return bytes;
}

Bytes little_endian_bytes(uint32_t value) {
    return {uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)};
}
} // namespace

void InternetSession::set_callbacks(Callbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void InternetSession::configure(const Bytes& mac, const Bytes& ip, const Bytes& mask,
                                const Bytes& gateway, const Bytes& dns) {
    metadata_ = {3, 1};
    auto add_field = [&](uint16_t tag, const Bytes& value) {
        metadata_.insert(metadata_.end(),
                         {uint8_t(value.size() + 2), uint8_t(tag), uint8_t(tag >> 8)});
        metadata_.insert(metadata_.end(), value.begin(), value.end());
    };
    auto add_fixed_field = [&](uint16_t tag, const auto& value) {
        add_field(tag, Bytes(value.begin(), value.end()));
    };
    namespace profile = st505_profile;
    add_fixed_field(profile::tag::VERSION, profile::VERSION_BYTES);
    Bytes identity = mac;
    identity.resize(profile::IDENTITY_BYTES, 0);
    add_field(profile::tag::IDENTITY, identity);
    add_fixed_field(profile::tag::COMPATIBILITY_0028, profile::COMPATIBILITY_0028_BYTES);
    add_fixed_field(profile::tag::MODULE_MODEL, profile::MODULE_MODEL_BYTES);
    add_fixed_field(profile::tag::COMPATIBILITY_001E, profile::COMPATIBILITY_001E_BYTES);
    add_field(profile::tag::MAC_SUFFIX,
              mac.size() == profile::MAC_BYTES
                  ? Bytes(mac.begin() + profile::MAC_SUFFIX_OFFSET, mac.end())
                  : Bytes(profile::MAC_SUFFIX_BYTES, 0));
    add_fixed_field(profile::tag::DHCP_RELATED, profile::DHCP_RELATED_BYTES);
    add_field(profile::tag::IPV4_ADDRESS, ip);
    add_field(profile::tag::SUBNET_MASK, mask);
    add_field(profile::tag::GATEWAY, gateway);
    add_field(profile::tag::DNS, dns);
    add_fixed_field(profile::tag::COMPATIBILITY_000A, profile::COMPATIBILITY_000A_BYTES);

    if (mac.size() == profile::MAC_BYTES) {
        const uint32_t tail = uint32_t(mac[3]) << 16 | uint32_t(mac[4]) << 8 | mac[5];
        registration_code_ = 10000 + tail % 90000;
    }
}

void InternetSession::set_poll_interval(uint32_t interval_ms) {
    poll_interval_ = interval_ms;
}

void InternetSession::start(uint32_t now) {
    active_ = true;
    initialized_ = receiving_ = text_open_ = read_ready_ = incoming_open_ = false;
    transfer_ = TransferState::Idle;
    read_step_ = ReadStep::Idle;
    init_step_ = InitStep::Preamble;
    started_ = last_frame_ = receive_progress_ = now;
    last_read_ = now - poll_interval_;
    text_count_ = 0;
    text_.clear();
    incoming_.clear();
    pending_.clear();
    current_ = Outgoing();
    stream_.reset();
}

void InternetSession::stop(const char* reason) {
    stop_reason_ = reason;
    active_ = false;
    transfer_ = TransferState::Idle;
    pending_.clear();
}

InternetSession::Bytes InternetSession::late_answer(unsigned attempt) {
    if (attempt % 2 == 0) {
        return bootstrap_answer();
    }

    return encode(protocol::INTERNET_ADDRESS,
                  {{protocol::MODULE_TAG, {2, 1, 0xff, 0xff}},
                   {protocol::CONTROLLER_TAG, announcement(protocol::STARTUP_TRANSFER, 1)}});
}

InternetSession::Snapshot InternetSession::snapshot() const {
    return {active_, initialized_, receiving_, transfer_, started_, last_frame_};
}

bool InternetSession::queue_menu(int item, int value, uint32_t now) {
    if (!active_ || !initialized_ || transfer_ != TransferState::Idle || !pending_.empty() ||
        !valid_menu_id(item)) {
        return false;
    }

    const std::string text = "<X|0.0.1|" + std::to_string(item) + "," + std::to_string(value) + ">";
    current_ = {protocol::TEXT_TRANSFER, Bytes(text.begin(), text.end()), true, item, value};
    write_at_ = now;
    transfer_ = TransferState::Pending;
    return true;
}

bool InternetSession::queue_text(const std::string& text) {
    if (!active_ || !initialized_) {
        return false;
    }

    return queue_internal(protocol::TEXT_TRANSFER, Bytes(text.begin(), text.end()));
}

bool InternetSession::request_full_description() {
    return queue_text(module_text::FULL_DESCRIPTION);
}

bool InternetSession::queue_internal(uint16_t type, Bytes payload) {
    if (!active_ || pending_.size() >= MAX_PENDING) {
        return false;
    }

    Outgoing outgoing;
    outgoing.type = type;
    outgoing.payload = std::move(payload);
    pending_.push_back(std::move(outgoing));
    return true;
}

void InternetSession::emit(GatewayEvent::Level level, const char* kind, const std::string& message,
                           const std::string& detail) {
    if (callbacks_.event) {
        callbacks_.event({level, kind, message, detail});
    }
}

void InternetSession::feed(const Bytes& bytes, uint32_t now, const Sender& send,
                           const Logger& log) {
    if (!active_) {
        return;
    }

    if ((receiving_ && now - receive_progress_ >= timing::SESSION_TIMEOUT_MS) ||
        (transfer_ != TransferState::Idle && now - write_at_ > timing::TRANSFER_TIMEOUT_MS)) {
        stop("Transfer timed out");
        log("Transfer timed out; reconnecting");
        return;
    }

    for (const auto& frame : stream_.feed(bytes, now)) {
        last_frame_ = now;
        respond(frame, now, send, log);

        if (!active_) {
            break;
        }
    }
}

void InternetSession::handle_binary(const Bytes& payload, uint32_t now) {
    std::vector<BinaryRecord> records;

    if (!parse_binary_records(payload, records)) {
        emit(GatewayEvent::Level::Unknown, "unknown_binary",
             "Controller sent a malformed binary transfer", hex(payload));
    }

    if (callbacks_.binary) {
        callbacks_.binary(records, now);
    }

    bool query = false;

    for (const auto& record : records) {
        query |= record.query;

        if (record.query) {
            continue;
        }

        const uint32_t value = little_endian(record.value);

        switch (record.tag) {
        case binary_tag::REGISTRATION_REQUEST:
            if (value == 1) {
                const bool queued =
                    queue_internal(protocol::BINARY_TRANSFER,
                                   encode_binary_records({{binary_tag::CLOUD_STATE, {0}}})) &&
                    queue_internal(
                        protocol::BINARY_TRANSFER,
                        encode_binary_records({{binary_tag::CLOUD_STATE, {1}},
                                               {binary_tag::REGISTRATION_CODE,
                                                little_endian_bytes(registration_code_)}}));
                emit(GatewayEvent::Level::Info, "registration",
                     queued ? "Controller asked for a registration code; answered " +
                                  std::to_string(registration_code_) + " locally (no cloud)"
                            : "Controller asked for a registration code; answer queue is full");
            }

            break;
        case binary_tag::NETWORK_SCAN:
            emit(GatewayEvent::Level::Info, "network_scan",
                 "Controller asked for a Wi-Fi network scan; the gateway has nothing to list");
            break;
        case binary_tag::DHCP:
            emit(GatewayEvent::Level::Info, "dhcp",
                 "Controller set DHCP " + std::string(value ? "on" : "off"));
            break;
        default:
            if (!binary_tag_name(record.tag)) {
                emit(GatewayEvent::Level::Unknown, "unknown_binary",
                     "Controller sent unknown binary record " + std::to_string(record.tag),
                     hex(record.value));
            }

            break;
        }
    }

    if (query && metadata_.size() > 2 &&
        queue_internal(protocol::BINARY_TRANSFER, Bytes(metadata_.begin() + 2, metadata_.end()))) {
        emit(GatewayEvent::Level::Debug, "metadata_request",
             "Controller asked for module metadata; answering", hex(payload));
    }
}

InternetSession::ReceiveResult InternetSession::receive(uint16_t opcode, const Bytes& data,
                                                        uint32_t now, const Logger& log) {
    ReceiveResult result;

    if (opcode == protocol::ANNOUNCE && data.size() == 8) {
        const auto type = word(&data[4]);
        incoming_open_ = true;
        incoming_type_ = type;
        incoming_expected_ = word(&data[6]);
        incoming_.clear();

        if (type == protocol::TEXT_TRANSFER) {
            receiving_ = true;
            receive_progress_ = now;
            text_open_ = false;
            text_count_ = 0;
            text_.clear();
        }
    } else if (opcode == protocol::DATA && data.size() > 2) {
        receive_progress_ = now;

        // Binary and startup transfers are acknowledged byte by byte like the ST-507 does.
        if (incoming_open_ && incoming_type_ != protocol::TEXT_TRANSFER) {
            if (incoming_.size() + data.size() - 2 > protocol::MAX_TEXT_BYTES) {
                stop("Binary transfer exceeds size limit");
                log("Binary transfer exceeds size limit");
                return result;
            }

            incoming_.insert(incoming_.end(), data.begin() + 2, data.end());
            result.acknowledged = true;
            result.count = incoming_.size();
            result.complete = incoming_.size() >= incoming_expected_;
            return result;
        }

        const auto first = data.begin() + 2;

        if (!text_open_ && first != data.end() && *first == '<') {
            text_open_ = true;
            text_.clear();
            text_count_ = 0;
        }

        if (text_open_) {
            result.acknowledged = true;
            text_count_ += data.size() - 2;
            result.count = text_count_;
            text_.append(first, data.end());

            if (text_.size() > protocol::MAX_TEXT_BYTES) {
                stop("Text exceeds size limit");
                log("Text exceeds size limit");
                return result;
            }

            if (!text_.empty() && text_.back() == '>') {
                text_open_ = false;
                result.complete = true;
                result.initialized = text_.rfind("<INIT|", 0) == 0;

                if (result.initialized) {
                    initialized_ = true;
                }

                read_step_ = ReadStep::Idle;

                if (callbacks_.text) {
                    callbacks_.text(text_, now);
                }
            }
        }
    } else if (opcode == protocol::DATA && data.size() == 2) {
        if (incoming_open_ && incoming_type_ == protocol::BINARY_TRANSFER) {
            incoming_open_ = false;
            handle_binary(incoming_, now);
        } else if (incoming_open_ && incoming_type_ != protocol::TEXT_TRANSFER) {
            incoming_open_ = false;
        }

        if (receiving_) {
            receiving_ = false;
            incoming_open_ = false;

            if (text_open_) {
                stop("Premature text transfer end");
                log("Premature text transfer end");
            }
        }
    }

    return result;
}

InternetSession::Bytes InternetSession::initialization_message() {
    switch (init_step_) {
    case InitStep::Startup:
        init_step_ = InitStep::Preamble;
        return announcement(protocol::STARTUP_TRANSFER, 1);
    case InitStep::Preamble:
        init_step_ = InitStep::EndPreamble;
        return {3, 1, 0};
    case InitStep::EndPreamble:
        init_step_ = InitStep::Announce;
        return {3, 1};
    case InitStep::Announce:
        if (metadata_.size() < 2) {
            stop("No metadata to announce");
            return {};
        }

        init_step_ = InitStep::Metadata;
        return announcement(protocol::BINARY_TRANSFER, metadata_.size() - 2);
    case InitStep::Metadata:
        init_step_ = InitStep::EndMetadata;
        return metadata_;
    case InitStep::EndMetadata:
        init_step_ = InitStep::Idle;
        return {3, 1};
    case InitStep::Idle:
        return {3, 2};
    }

    return {3, 2};
}

InternetSession::Bytes InternetSession::read_message(const Bytes& route, uint32_t now) {
    if (read_step_ == ReadStep::Idle && now - last_read_ >= poll_interval_) {
        last_read_ = announced_at_ = now;
        read_ready_ = false;
        read_step_ = ReadStep::AwaitingReady;
        return announcement(protocol::BINARY_TRANSFER, 4);
    }

    if (read_step_ == ReadStep::AwaitingReady && refused(route)) {
        announced_at_ = now;
        return announcement(protocol::BINARY_TRANSFER, 4);
    }

    if (read_step_ == ReadStep::AwaitingReady && ready(route)) {
        read_ready_ = true;
        read_step_ = ReadStep::AwaitingAcknowledgment;
        return {3, 1, 3, 0x1e, 0, 1};
    }

    if (read_step_ == ReadStep::AwaitingAcknowledgment && read_ready_ && acknowledged(route, 4)) {
        read_ready_ = false;
        read_step_ = ReadStep::Idle;

        if (callbacks_.poll_ack) {
            callbacks_.poll_ack(now);
        }

        return {3, 1};
    }

    // A lost announcement or ready route is announced again instead of waited out, and a poll
    // whose acknowledgment was lost is dropped; the next one follows at the usual interval.
    if (read_step_ == ReadStep::AwaitingReady && now - announced_at_ > timing::ANNOUNCE_RETRY_MS) {
        announced_at_ = now;
        return announcement(protocol::BINARY_TRANSFER, 4);
    }

    if (read_step_ == ReadStep::AwaitingAcknowledgment &&
        now - announced_at_ > timing::ANNOUNCE_RETRY_MS) {
        read_step_ = ReadStep::Idle;
        read_ready_ = false;
        return {3, 2};
    }

    // Only a controller that keeps refusing for this long ends the session.
    if (read_step_ != ReadStep::Idle && now - last_read_ > timing::TRANSFER_TIMEOUT_MS) {
        stop("Unanswered read request");
    }

    return {3, 2};
}

InternetSession::Bytes InternetSession::write_message(const Bytes& route, uint32_t now) {
    if (transfer_ == TransferState::Pending) {
        transfer_ = TransferState::AwaitingReady;
        announced_at_ = now;
        return announcement(current_.type, current_.payload.size());
    }

    // Refused or unanswered announcements are repeated; the data has not been sent yet, so
    // repeating cannot write twice.
    if (transfer_ == TransferState::AwaitingReady &&
        (refused(route) || now - announced_at_ > timing::ANNOUNCE_RETRY_MS)) {
        announced_at_ = now;
        return announcement(current_.type, current_.payload.size());
    }

    if (transfer_ == TransferState::AwaitingReady && ready(route)) {
        transfer_ = TransferState::AwaitingAcknowledgment;

        if (current_.menu_write && callbacks_.sent) {
            callbacks_.sent(current_.item, current_.value, now);
        }

        Bytes data{3, 1};
        data.insert(data.end(), current_.payload.begin(), current_.payload.end());
        return data;
    }

    if (transfer_ == TransferState::AwaitingAcknowledgment &&
        acknowledged(route, current_.payload.size())) {
        transfer_ = TransferState::Idle;
        last_read_ = now - poll_interval_;

        if (current_.menu_write && callbacks_.acknowledged) {
            callbacks_.acknowledged(current_.item, current_.value);
        }

        return {3, 1};
    }

    return {3, 2};
}

InternetSession::Bytes InternetSession::next_message(const Bytes& route,
                                                     const ReceiveResult& received, uint32_t now) {
    const bool binary_incoming = incoming_open_ && incoming_type_ == protocol::BINARY_TRANSFER;

    // During the initialization an ST-507 goes on with its own transfer in the same frame that
    // acknowledges the end of the controller's.
    if (receiving_ || text_open_ || binary_incoming || (received.complete && initialized_)) {
        return {3, 2};
    }

    if (!initialized_) {
        return initialization_message();
    }

    if (transfer_ == TransferState::Idle && !pending_.empty() && read_step_ == ReadStep::Idle) {
        current_ = std::move(pending_.front());
        pending_.pop_front();
        write_at_ = now;
        transfer_ = TransferState::Pending;
    }

    if (transfer_ != TransferState::Idle &&
        (transfer_ != TransferState::Pending || read_step_ == ReadStep::Idle)) {
        return write_message(route, now);
    }

    return read_message(route, now);
}

void InternetSession::respond(const Frame& frame, uint32_t now, const Sender& send,
                              const Logger& log) {
    if (frame.bootstrap) {
        if (initialized_ || !waiting_for_controller()) {
            // The controller restarted without a local UART disconnect.
            start(now);

            if (callbacks_.restarted) {
                callbacks_.restarted();
            }
        }

        init_step_ = InitStep::Startup;
        send(bootstrap_answer());
        return;
    }

    const Bytes* route = nullptr;
    const Bytes* data = nullptr;

    for (const auto& field : frame.fields) {
        if (field.tag == protocol::MODULE_TAG) {
            data = &field.value;
        } else if (field.tag == protocol::CONTROLLER_TAG) {
            route = &field.value;
        }
    }

    if (!data) {
        stop("Missing data field");
        log("Missing data field");
        return;
    }

    if (!route) {
        send(frame.recovery ? encode(protocol::INTERNET_ADDRESS,
                                     {{protocol::CONTROLLER_TAG, {1, 1, 0, 0, 0, 1, 0, 1}}})
                            : encode_bootstrap(protocol::INTERNET_ADDRESS, protocol::ANNOUNCE));
        return;
    }

    const bool short_route =
        route->size() == 4 && (*route)[0] == 2 && (*route)[2] == 0xff && (*route)[3] == 0xff;
    const bool long_route =
        route->size() == 6 && (*route)[0] == 4 && (*route)[4] == 0xff && (*route)[5] == 0xff;
    // A cold controller can announce its initial transfer before there is anything to ACK.
    const bool cold_start = route->empty() && data->size() == 8 &&
                            word(data->data()) == protocol::ANNOUNCE &&
                            word(&(*data)[4]) == protocol::STARTUP_TRANSFER;

    if (!short_route && !long_route && !cold_start) {
        stop("Invalid route acknowledgment");
        log("Invalid route acknowledgment");
        return;
    }

    if (cold_start && (initialized_ || !waiting_for_controller())) {
        start(now);

        if (callbacks_.restarted) {
            callbacks_.restarted();
        }
    }

    if (cold_start) {
        // The answer to a recovery frame already announces the module's startup transfer. After a
        // power-up nothing has, and the controller falls silent when the data comes unannounced.
        init_step_ = InitStep::Startup;
    }

    if (data->size() < 2) {
        stop("Data field too short");
        return;
    }

    const auto opcode = word(data->data());

    if (opcode != protocol::ANNOUNCE && opcode != protocol::DATA && opcode != protocol::IDLE) {
        stop("Unsupported message opcode");
        log("Unsupported message opcode");
        return;
    }

    const auto received = receive(opcode, *data, now, log);
    Bytes reply_route =
        opcode == protocol::ANNOUNCE ? Bytes{2, 1, 0xff, 0xff} : Bytes{4, 0, 0, 0, 0xff, 0xff};

    if (received.acknowledged) {
        reply_route = {4,
                       uint8_t(received.count >> 8),
                       uint8_t(received.count),
                       uint8_t(received.complete ? 3 : 1),
                       0xff,
                       0xff};
    }

    const auto message = next_message(*route, received, now);

    if (active_) {
        send(encode(protocol::INTERNET_ADDRESS,
                    {{protocol::MODULE_TAG, reply_route}, {protocol::CONTROLLER_TAG, message}}));
    }
}
