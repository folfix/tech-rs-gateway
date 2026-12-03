// SPDX-License-Identifier: MIT
#pragma once
#include "gateway_event.h"
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace tech_rs_gateway {
/** @brief Checks controller text blocks against the record layouts the gateway understands.
 * Anything unexpected (unknown group, record type, field count or value) becomes an Unknown
 * event, once per distinct signature, so that new controller behaviour shows up in Home Assistant
 * without flooding it. Not thread-safe; use from the main loop.
 */
class RecordAudit {
  public:
    /**
     * @brief Inspects one complete controller text block.
     * @param text Block including angle brackets, for example `<LISTWY|1.0.0|0|…>`.
     * @param[out] events Findings appended in order; nothing is appended for a fully known block.
     * @return Controller name from a version tile in this block, if one was present.
     */
    std::optional<std::string> inspect(const std::string& text, std::vector<GatewayEvent>& events);
    /**
     * @brief Forgets reported signatures so that a new session reports them again.
     */
    void reset();
    /**
     * @brief Reports whether a block name is a group the gateway stores or knowingly ignores.
     * @param group Text before the first `|`, without `<`.
     * @return true for MU, MI, MS, SU, LISTWY, INIT and SA.
     */
    static bool known_group(const std::string& group);

  private:
    std::set<std::string> reported_;

    void report(std::vector<GatewayEvent>& events, const std::string& signature,
                const std::string& message, const std::string& detail);
    void check_menu(const std::vector<std::string>& fields, const std::string& group,
                    const std::string& record, std::vector<GatewayEvent>& events);
    void check_overview(const std::vector<std::string>& fields, const std::string& record,
                        std::vector<GatewayEvent>& events);
    void check_zone(const std::vector<std::string>& fields, const std::string& record,
                    std::vector<GatewayEvent>& events);
};
} // namespace tech_rs_gateway
