// SPDX-License-Identifier: MIT
#pragma once
#include "wire.h"
#include <cstdint>
#include <string>
#include <vector>

namespace tech_rs_gateway {
/** @brief One record of a `0050` binary transfer: length octet, little-endian tag, value.
 * @note A record whose length octet is 2 carries no value; controllers use it as a query.
 */
struct BinaryRecord {
    uint16_t tag = 0;
    Bytes value;
    bool query = false; ///< true when the record had no value octets.
};

/**
 * @brief Splits a binary transfer payload into records.
 * @param payload Transfer bytes after the `03 01` data opcode, concatenated across frames.
 * @param[out] records Parsed records in order; cleared first.
 * @return true when every byte belonged to a well-formed record; false when trailing bytes or a
 * length below 2 were found (records parsed before the fault are kept).
 */
bool parse_binary_records(const Bytes& payload, std::vector<BinaryRecord>& records);

/**
 * @brief Encodes records into a binary transfer payload (without the `03 01` opcode).
 * @param records Records to encode; values longer than 253 octets are not representable.
 * @return Owned payload bytes; a record that does not fit is skipped.
 */
Bytes encode_binary_records(const std::vector<BinaryRecord>& records);

/**
 * @brief Reads a little-endian unsigned value of up to four octets.
 * @param value Record value; extra octets beyond four are ignored.
 * @return Decoded value, zero for an empty value.
 */
uint32_t little_endian(const Bytes& value);

/**
 * @brief Names a known binary record tag for logs.
 * @param tag Record tag.
 * @return Static English name, or nullptr for a tag the gateway does not know.
 */
const char* binary_tag_name(uint16_t tag);

/**
 * @brief Formats bytes as lowercase hexadecimal octets separated by spaces.
 * @param bytes Data to format.
 * @param limit Maximum number of octets to print; longer data ends with `…`.
 * @return Owned text.
 */
std::string hex(const Bytes& bytes, size_t limit = 64);
} // namespace tech_rs_gateway
