// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>

namespace tech_rs_gateway {
/**
 * @brief Checks the item-ID range supported by command transmission.
 * @param id Controller menu item ID; zero is reserved for menu roots.
 * @return true for IDs 1–65535. Use for both UI capabilities and transport validation.
 */
inline bool valid_menu_id(int id) {
    return id > 0 && id <= 65535;
}

namespace protocol {
constexpr uint16_t INTERNET_ADDRESS = 0xfff4;
constexpr uint16_t CONTROLLER_TAG = 0x0400;
constexpr uint16_t MODULE_TAG = 0x1788;
constexpr uint16_t ANNOUNCE = 0x0101;
constexpr uint16_t DATA = 0x0301;
constexpr uint16_t IDLE = 0x0302;
constexpr uint16_t STARTUP_TRANSFER = 0x0001;
constexpr uint16_t TEXT_TRANSFER = 0x0049;
constexpr uint16_t BINARY_TRANSFER = 0x0050;
constexpr size_t MAX_FRAME_BYTES = 4096;
constexpr size_t MAX_TEXT_BYTES = 16384;
} // namespace protocol

/// Text-block group names sent by controllers; each block is `<GROUP|version|full|records…>`.
namespace text_group {
constexpr const char* USER_MENU = "MU";
constexpr const char* INSTALLER_MENU = "MI";
constexpr const char* SERVICE_MENU = "MS";
constexpr const char* OVERVIEW = "SU";
constexpr const char* ZONES = "LISTWY";
constexpr const char* INITIALIZE = "INIT";
constexpr const char* STATUS = "SA";
} // namespace text_group

/// Module-to-controller text commands observed from ST-50x modules.
namespace module_text {
constexpr const char* WRITE_PREFIX = "<X|";
/// Version field of a menu write: `<X|0.0.1|ID,value>`.
constexpr const char* MENU_WRITE_VERSION = "0.0.1";
/// Version field of a record write: `<X|1.2.13|ID,fields…|ID,fields…>`, fields after the type.
constexpr const char* RECORD_WRITE_VERSION = "1.2.13";
/// Asks the controller to resend its complete description (observed on the L-8).
constexpr const char* FULL_DESCRIPTION = "<PW>";
} // namespace module_text

/// Binary `0050` record tags exchanged between controller and module.
namespace binary_tag {
constexpr uint16_t DHCP = 0x0001;
constexpr uint16_t IPV4_ADDRESS = 0x0002;
constexpr uint16_t SUBNET_MASK = 0x0003;
constexpr uint16_t GATEWAY = 0x0004;
constexpr uint16_t DNS = 0x0005;
constexpr uint16_t CLOUD_STATE = 0x000a;
constexpr uint16_t REGISTRATION_REQUEST = 0x000b;
constexpr uint16_t REGISTRATION_CODE = 0x000c;
constexpr uint16_t IDENTITY = 0x0014;
constexpr uint16_t VERSION = 0x0015;
constexpr uint16_t CAPABILITIES = 0x0016;
constexpr uint16_t POLL = 0x001e;
constexpr uint16_t COMPATIBILITY_0028 = 0x0028;
constexpr uint16_t MODULE_MODEL = 0x002a;
constexpr uint16_t MAC_SUFFIX = 0x002b;
constexpr uint16_t NETWORK_SCAN = 0x0033;
} // namespace binary_tag

/// Field positions in L-8 `LISTWY` records; positions 0–2 are ID, parent and record type.
namespace zone_field {
constexpr size_t INDEX = 3;
constexpr size_t CURRENT = 4;
constexpr size_t TARGET = 5;
constexpr size_t RELAY = 6;
constexpr size_t STATE = 7;
constexpr size_t SIGNAL = 8;
constexpr size_t BATTERY = 9;
constexpr size_t MODE = 3;
constexpr size_t MODE_MINUTES = 4;
constexpr size_t MODE_TARGET = 5;
constexpr size_t MODE_SCHEDULE = 6;
constexpr size_t NAME = 3;
constexpr size_t SCHEDULE_INDEX = 3;
} // namespace zone_field

/// L-8 `LISTWY` record types and the values that mark missing readings.
namespace zone_type {
constexpr int ROOT = 100;
constexpr int ZONE = 101;
constexpr int MODE = 102;
constexpr int SCHEDULE = 103;
constexpr int ACTUATOR = 104;
constexpr int FLOOR_SENSOR = 105;
constexpr int WINDOW_SENSOR = 106;
constexpr int DESCRIPTION = 200;
constexpr int CONTROLLER_MODE = 108;
constexpr int MODE_OFF = 0;
constexpr int MODE_LOCAL_SCHEDULE = 1;
constexpr int MODE_GLOBAL_SCHEDULE = 2;
constexpr int MODE_CONSTANT = 3;
constexpr int MODE_TIME_LIMITED = 4;
constexpr int NO_TIME_LIMIT = 6100;
constexpr int NO_SENSOR = -2000;
/// Zone states in field `STATE` of a zone record (type 101).
constexpr int STATE_NO_ALARM = 0;
constexpr int STATE_OFF = -1;
/// Seen on a zone whose R-8b reported 1 % battery and no temperature; the zone kept its mode.
constexpr int STATE_NO_READING = -2;
} // namespace zone_type

namespace timing {
constexpr uint32_t FRAME_GAP_MS = 300;
constexpr uint32_t SESSION_TIMEOUT_MS = 15000;
/// Mark level before the first byte after a released line, as the ST-507 does (us).
constexpr uint32_t LINE_LEAD_US = 1500;
/// Quiet time after which an offline gateway releases the line again (ms).
constexpr uint32_t LINE_RELEASE_AFTER_MS = 400;
constexpr uint32_t INITIALIZATION_TIMEOUT_MS = 90000;
constexpr uint32_t POLL_INTERVAL_MS = 10000;
constexpr uint32_t POLL_FRESH_MS = 30000;
constexpr uint32_t RECORD_FRESH_MS = 60000;
constexpr uint32_t WRITE_METADATA_FRESH_MS = 600000;
constexpr uint32_t TRANSFER_TIMEOUT_MS = 30000;
/// An announcement without a ready route is sent again after this, as the ST-507 does.
constexpr uint32_t ANNOUNCE_RETRY_MS = 5000;
constexpr uint32_t READBACK_TIMEOUT_MS = 120000;
/// A write waiting for the current one is dropped if it could not start within this time.
/// Longer than the readback timeout: an i-3+ confirms a menu change only after a description
/// in progress ends, minutes later, and the waiting writes must outlast that.
constexpr uint32_t DEFERRED_WRITE_MAX_AGE_MS = READBACK_TIMEOUT_MS + 30000;
constexpr uint32_t SERVICE_INTERVAL_MS = 250;
constexpr uint32_t RECONNECT_INTERVAL_MS = 5000;
constexpr uint32_t RECOVERY_INTERVAL_MS = 60000;
/// Poll period of the original ST-507; each poll lets the controller send one text record.
constexpr uint32_t MODULE_POLL_INTERVAL_MS = 4500;
/// Wait for a complete description before asking for it with `<PW>`.
constexpr uint32_t DESCRIPTION_WAIT_MS = 30000;
/// Line activity that proves another module is attached; blocks switching to module role.
constexpr uint32_t FOREIGN_MODULE_MS = 60000;
} // namespace timing

namespace menu_field {
constexpr size_t ID = 0;
constexpr size_t PARENT = 1;
constexpr size_t TYPE = 2;
constexpr size_t VISIBLE = 3;
constexpr size_t DESCRIPTION = 4;
constexpr size_t VALUE = 7;
constexpr size_t MINIMUM = 8;
constexpr size_t MAXIMUM = 9;
constexpr size_t UNIT = 11;
constexpr size_t ACTION_SUBTYPE = 8;
constexpr size_t OPTION_LABEL = 9;
constexpr size_t OPTION_VALUE = 10;
/// Checkbox lists (type 15): value, default, then one text ID per option; the value is a bit
/// mask with the first option in bit 0.
constexpr size_t CHECKBOX_FIRST_OPTION = 9;
} // namespace menu_field

namespace limits {
constexpr size_t MAX_MENU_ITEMS = 1024; // The i-3+ alone sends about 580 records.
constexpr size_t MAX_RECORD_BYTES = 2048;
constexpr size_t MIN_MENU_HEAP_BYTES = 48000;
constexpr size_t RECOVERY_HEAP_BYTES = 80000;
constexpr size_t MENU_PAGE_SIZE = 24;
constexpr unsigned MAX_PARENT_DEPTH = 32;
constexpr unsigned MAX_RELOAD_ATTEMPTS = 2;
/// Items with a write waiting for the current one; the newest value per item is kept. The same
/// bound applies to waiting L-8 zone changes, one per zone and kind (mode, on/off).
constexpr size_t MAX_DEFERRED_WRITES = 16;
} // namespace limits

namespace menu_type {
constexpr int GROUP = 0;
constexpr int NUMBER = 1;
constexpr int RAW_NUMBER = 2;
constexpr int OTHER_NUMBER = 3;
/// Minutes, shown as hh:mm or a time of day; written as raw minutes like type 1.
constexpr int MINUTES = 4;
constexpr int BOOLEAN = 10;
constexpr int CHOICE = 11;
constexpr int SCHEDULE = 12;
constexpr int CHECKBOXES = 15;
constexpr int ACTION = 20;
constexpr int CURVE = 30;
/// Controller-wide choice on the L-8 (operating mode); encoded like CHOICE.
constexpr int CONTROLLER_CHOICE = 111;

/**
 * @brief Tells the numeric menu types, written as an integer within `min, max`.
 * @param type Menu record type, field 2.
 * @return true for types 1–3 and minutes (4).
 */
constexpr bool numeric(int type) {
    return (type >= NUMBER && type <= OTHER_NUMBER) || type == MINUTES;
}
} // namespace menu_type

namespace overview_type {
constexpr int TEMPERATURE = 1;
constexpr int VALVE = 23;
constexpr int STATE = 40;
constexpr int VERSION = 50;
/// Field holding the quoted controller name in a VERSION tile, e.g. `"L-8"` or `"i-3+ PL"`.
constexpr size_t VERSION_NAME_FIELD = 8;
} // namespace overview_type

namespace overview_field {
constexpr size_t STATE_OR_VERSION = 4;
constexpr size_t DESCRIPTION = 5;
constexpr size_t TEMPERATURE = 6;
constexpr size_t OPENING = 9;
constexpr size_t PUMP = 10;
constexpr size_t TARGET = 13;
} // namespace overview_field
/**
 * @brief Application write lifecycle; Idle covers both no request and terminal outcomes recorded
 * separately.
 */
enum class WriteState { Idle, Pending, AwaitingReady, AwaitingAcknowledgment, AwaitingReadback };
} // namespace tech_rs_gateway
