// SPDX-License-Identifier: MIT
#pragma once
#include <functional>
#include <string>

namespace tech_rs_gateway {
/** @brief Something the gateway saw or did that the user may want to follow outside the logs.
 * @note Events are owned copies. Producers fill them synchronously on the main loop.
 */
struct GatewayEvent {
    /// Importance used for log level and filtering; Unknown marks data the decoder cannot read.
    enum class Level { Debug, Info, Warning, Unknown };

    Level level = Level::Info;
    std::string kind;    ///< Stable machine-readable name, for example `write_seen`.
    std::string message; ///< Short English description for logs and Home Assistant.
    std::string detail;  ///< Raw excerpt or extra data; may be empty.
};

/// Synchronous event sink; must not re-enter the producer.
using EventSink = std::function<void(const GatewayEvent&)>;

/**
 * @brief Names an event level for logs and Home Assistant event data.
 * @param level Level to name.
 * @return Static lowercase string with process lifetime.
 */
inline const char* level_name(GatewayEvent::Level level) {
    switch (level) {
    case GatewayEvent::Level::Debug:
        return "debug";
    case GatewayEvent::Level::Info:
        return "info";
    case GatewayEvent::Level::Warning:
        return "warning";
    case GatewayEvent::Level::Unknown:
        return "unknown";
    }

    return "info";
}
} // namespace tech_rs_gateway
