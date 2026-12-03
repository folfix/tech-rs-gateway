// SPDX-License-Identifier: MIT
#pragma once
#include "binary_records.h"
#include "wire.h"
#include <functional>
#include <string>

namespace tech_rs_gateway {
/** @brief Listen-only decoder for a controller and another module talking on the RS line.
 * Each direction has its own UART input and frame stream. Transfers are reassembled from
 * announcements, data and end markers exactly as the peers exchange them; nothing is ever sent.
 * Single-threaded; callbacks run synchronously inside feed() and must not re-enter it.
 */
class PassiveMonitor {
  public:
    /// Sender of the observed bytes: the controller's TX line or the other module's TX line.
    enum class Direction { Controller = 0, Module = 1 };

    /**
     * @brief Event sinks; any of them may be empty.
     * @note Text and byte references are valid only during the callback.
     */
    struct Callbacks {
        std::function<void(Direction, const std::string&, uint32_t)>
            text; ///< Complete `0049` text block and its reception time (ms).
        std::function<void(Direction, const std::vector<BinaryRecord>&, const Bytes&, uint32_t)>
            binary; ///< Parsed `0050` records, the raw payload and reception time (ms).
        std::function<void(Direction, const char*, uint32_t)>
            session; ///< Bootstrap, recovery or startup transfer seen, with time (ms).
        std::function<void(Direction, const std::string&, const Bytes&)>
            anomaly; ///< Something the decoder could not place, with the offending bytes.
    };

    /// Owned counters for diagnostics.
    struct Stats {
        uint32_t frames[2] = {0, 0};     ///< Valid frames per direction.
        uint32_t rejected[2] = {0, 0};   ///< Frame candidates dropped per direction.
        uint32_t last_frame[2] = {0, 0}; ///< Time of the last valid frame per direction (ms).
        bool seen[2] = {false, false};   ///< Whether any valid frame arrived per direction.
    };

    /**
     * @brief Installs event sinks.
     * @param callbacks Sinks copied into the monitor.
     */
    void set_callbacks(Callbacks callbacks);
    /**
     * @brief Processes received bytes from one line.
     * @param direction Line the bytes were read from.
     * @param bytes Octets in wire order; partial frames are kept until completed.
     * @param now Current monotonic time in milliseconds.
     */
    void feed(Direction direction, const Bytes& bytes, uint32_t now);
    /**
     * @brief Drops partial frames and open transfers in both directions; counters are kept.
     */
    void reset();
    /**
     * @brief Copies the diagnostic counters.
     * @return Owned counter snapshot.
     */
    Stats stats() const;

  private:
    struct Stream {
        FrameStream frames;
        bool open = false;
        uint16_t type = 0;
        size_t expected = 0;
        Bytes payload;
    };

    Callbacks callbacks_;
    Stream streams_[2];
    Stats stats_;

    void frame(Direction direction, const Frame& frame, uint32_t now);
    void close(Direction direction, Stream& stream, uint32_t now);
};
} // namespace tech_rs_gateway
