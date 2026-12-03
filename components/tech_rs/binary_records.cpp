// SPDX-License-Identifier: MIT
#include "binary_records.h"
#include "protocol_constants.h"
#include <cstdio>

namespace tech_rs_gateway {
bool parse_binary_records(const Bytes& payload, std::vector<BinaryRecord>& records) {
    records.clear();
    size_t position = 0;

    while (position < payload.size()) {
        const size_t length = payload[position];

        if (length < 2 || position + 1 + length > payload.size()) {
            return false;
        }

        BinaryRecord record;
        record.tag = uint16_t(payload[position + 1] | payload[position + 2] << 8);
        record.value.assign(payload.begin() + position + 3,
                            payload.begin() + position + 1 + length);
        record.query = length == 2;
        records.push_back(std::move(record));
        position += 1 + length;
    }

    return true;
}

Bytes encode_binary_records(const std::vector<BinaryRecord>& records) {
    Bytes payload;

    for (const auto& record : records) {
        if (record.value.size() > 253) {
            continue;
        }

        payload.push_back(uint8_t(record.value.size() + 2));
        payload.push_back(uint8_t(record.tag));
        payload.push_back(uint8_t(record.tag >> 8));
        payload.insert(payload.end(), record.value.begin(), record.value.end());
    }

    return payload;
}

uint32_t little_endian(const Bytes& value) {
    uint32_t result = 0;

    for (size_t i = 0; i < value.size() && i < 4; ++i) {
        result |= uint32_t(value[i]) << (8 * i);
    }

    return result;
}

const char* binary_tag_name(uint16_t tag) {
    switch (tag) {
    case binary_tag::DHCP:
        return "DHCP";
    case binary_tag::IPV4_ADDRESS:
        return "IPv4 address";
    case binary_tag::SUBNET_MASK:
        return "subnet mask";
    case binary_tag::GATEWAY:
        return "gateway";
    case binary_tag::DNS:
        return "DNS";
    case binary_tag::CLOUD_STATE:
        return "cloud state";
    case binary_tag::REGISTRATION_REQUEST:
        return "registration request";
    case binary_tag::REGISTRATION_CODE:
        return "registration code";
    case binary_tag::IDENTITY:
        return "identity";
    case binary_tag::VERSION:
        return "version";
    case binary_tag::CAPABILITIES:
        return "capabilities";
    case binary_tag::POLL:
        return "poll";
    case binary_tag::COMPATIBILITY_0028:
        return "compatibility 0028";
    case binary_tag::MODULE_MODEL:
        return "module model";
    case binary_tag::MAC_SUFFIX:
        return "MAC suffix";
    case binary_tag::NETWORK_SCAN:
        return "network scan";
    default:
        return nullptr;
    }
}

std::string hex(const Bytes& bytes, size_t limit) {
    std::string text;
    char octet[4];

    for (size_t i = 0; i < bytes.size() && i < limit; ++i) {
        snprintf(octet, sizeof(octet), i ? " %02x" : "%02x", bytes[i]);
        text += octet;
    }

    if (bytes.size() > limit) {
        text += " …";
    }

    return text;
}
} // namespace tech_rs_gateway
