/**
 * @file tuya_app_main.c
 * @brief T5 BLE central app that displays CH32V208 telemetry on an LCD.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_com_api.h"
#include "lv_vendor.h"
#include "lvgl.h"
#include "tal_api.h"
#include "tal_bluetooth.h"
#include "tkl_output.h"

#define PET_TARGET_DEVICE_NAME       "CityU_49C3"
#define PET_ADV_UART_SERVICE_UUID    (0xFFE0)
#define PET_CH32_UART_SERVICE_UUID   (0xFFF0)
#define RX_LINE_BUF_SIZE             512
#define UI_TEXT_BUF_SIZE             768

typedef enum {
    BLE_STATE_IDLE = 0,
    BLE_STATE_SCANNING,
    BLE_STATE_CONNECTING,
    BLE_STATE_CONNECTED,
} BLE_STATE_E;

typedef struct {
    char mac[13];
    char gps_time[16];
    char lon_hem;
    char lat_hem;
    double lon;
    double lat;
    double acc[3];
    double gyro[3];
    double eul[3];
    double voltage[3];
    uint32_t frame_count;
    uint32_t parse_errors;
} PET_TELEMETRY_T;

typedef struct {
    uint32_t scan_reports;
    uint32_t named_reports;
    uint32_t uuid_reports;
    int last_rssi;
    char last_name[32];
    char last_status[64];
} PET_SCAN_DIAG_T;

static BLE_STATE_E s_ble_state = BLE_STATE_IDLE;
static TAL_BLE_PEER_INFO_T s_peer;
static char s_peer_name[16] = PET_TARGET_DEVICE_NAME;
static char s_rx_line[RX_LINE_BUF_SIZE];
static uint16_t s_rx_line_len = 0;
static PET_TELEMETRY_T s_telemetry = {0};
static PET_SCAN_DIAG_T s_scan_diag = {0};

static lv_obj_t *s_status_label = NULL;
static lv_obj_t *s_data_label = NULL;
static lv_obj_t *s_diag_label = NULL;

static const char *ble_state_name(BLE_STATE_E state)
{
    switch (state) {
    case BLE_STATE_IDLE:
        return "idle";
    case BLE_STATE_SCANNING:
        return "scanning";
    case BLE_STATE_CONNECTING:
        return "connecting";
    case BLE_STATE_CONNECTED:
        return "connected";
    default:
        return "unknown";
    }
}

static void ui_set_status(const char *status)
{
    if (s_status_label == NULL) {
        return;
    }

    lv_vendor_disp_lock();
    lv_label_set_text(s_status_label, status);
    lv_vendor_disp_unlock();
}

static void ui_show_diag(void)
{
    char text[UI_TEXT_BUF_SIZE];

    if (s_diag_label == NULL) {
        return;
    }

    snprintf(text, sizeof(text),
             "State:%s\n"
             "Scan:%lu Named:%lu UUID:%lu\n"
             "Last:%s RSSI:%d\n"
             "%s",
             ble_state_name(s_ble_state), (unsigned long)s_scan_diag.scan_reports,
             (unsigned long)s_scan_diag.named_reports, (unsigned long)s_scan_diag.uuid_reports,
             s_scan_diag.last_name[0] ? s_scan_diag.last_name : "-", s_scan_diag.last_rssi,
             s_scan_diag.last_status);

    lv_vendor_disp_lock();
    lv_label_set_text(s_diag_label, text);
    lv_vendor_disp_unlock();
}

static void ui_show_telemetry(const PET_TELEMETRY_T *data)
{
    char text[UI_TEXT_BUF_SIZE];

    snprintf(text, sizeof(text),
             "Frame:%lu Err:%lu\n"
             "MAC:%s\n"
             "GPS:%s\n"
             "Lon:%c%.7f Lat:%c%.7f\n"
             "ACC:%.2f %.2f %.2f\n"
             "GYRO:%.2f %.2f %.2f\n"
             "EUL:%.2f %.2f %.2f\n"
             "V:%.3f %.4f %.4f",
             (unsigned long)data->frame_count, (unsigned long)data->parse_errors, data->mac, data->gps_time,
             data->lon_hem, data->lon, data->lat_hem, data->lat, data->acc[0], data->acc[1], data->acc[2],
             data->gyro[0], data->gyro[1], data->gyro[2], data->eul[0], data->eul[1], data->eul[2],
             data->voltage[0], data->voltage[1], data->voltage[2]);

    if (s_data_label == NULL) {
        return;
    }

    lv_vendor_disp_lock();
    lv_label_set_text(s_data_label, text);
    lv_vendor_disp_unlock();
}

static void ui_init(void)
{
    board_register_hardware();
    lv_vendor_init(DISPLAY_NAME);

    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_color(screen, lv_color_black(), LV_PART_MAIN);

    s_status_label = lv_label_create(screen);
    lv_label_set_text(s_status_label, "BLE: initializing...");
    lv_obj_align(s_status_label, LV_ALIGN_TOP_LEFT, 10, 8);

    s_data_label = lv_label_create(screen);
    lv_label_set_long_mode(s_data_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_data_label, 300);
    lv_label_set_text(s_data_label, "Target: CityU_49C3\nTelemetry will appear after BLE notify.");
    lv_obj_align(s_data_label, LV_ALIGN_TOP_LEFT, 10, 40);

    s_diag_label = lv_label_create(screen);
    lv_label_set_long_mode(s_diag_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_diag_label, 300);
    lv_label_set_text(s_diag_label, "Scan diagnostics pending...");
    lv_obj_align(s_diag_label, LV_ALIGN_BOTTOM_LEFT, 10, -10);

    lv_vendor_start(5, 1024 * 8);
}

static int adv_extract_name(const uint8_t *adv, uint8_t len, char *name, size_t name_size)
{
    uint8_t i = 0;

    if (name_size > 0) {
        name[0] = '\0';
    }

    while (i < len) {
        uint8_t field_len = adv[i];
        if (field_len == 0 || (uint16_t)i + field_len >= len) {
            break;
        }

        uint8_t field_type = adv[i + 1];
        if (field_type == 0x08 || field_type == 0x09) {
            uint8_t adv_name_len = field_len - 1;
            const uint8_t *adv_name = &adv[i + 2];
            size_t copy_len = adv_name_len;

            if (name_size == 0) {
                return 1;
            }
            if (copy_len >= name_size) {
                copy_len = name_size - 1;
            }
            memcpy(name, adv_name, copy_len);
            name[copy_len] = '\0';
            return 1;
        }

        i += field_len + 1;
    }

    return 0;
}

static int adv_has_uuid16(const uint8_t *adv, uint8_t len, uint16_t uuid)
{
    uint8_t i = 0;

    while (i < len) {
        uint8_t field_len = adv[i];
        if (field_len == 0 || (uint16_t)i + field_len >= len) {
            break;
        }

        uint8_t field_type = adv[i + 1];
        if (field_type == 0x02 || field_type == 0x03) {
            uint8_t payload_len = field_len - 1;
            const uint8_t *payload = &adv[i + 2];

            for (uint8_t j = 0; j + 1 < payload_len; j += 2) {
                uint16_t found_uuid = (uint16_t)payload[j] | ((uint16_t)payload[j + 1] << 8);
                if (found_uuid == uuid) {
                    return 1;
                }
            }
        }

        i += field_len + 1;
    }

    return 0;
}

static int adv_name_matches(const uint8_t *adv, uint8_t len, const char *target_name, char *name, size_t name_size)
{
    if (!adv_extract_name(adv, len, name, name_size)) {
        return 0;
    }

    return strcmp(name, target_name) == 0;
}

static char *next_csv_field(char **cursor)
{
    char *field = *cursor;
    char *comma = NULL;

    if (field == NULL) {
        return NULL;
    }

    comma = strchr(field, ',');
    if (comma != NULL) {
        *comma = '\0';
        *cursor = comma + 1;
    } else {
        *cursor = NULL;
    }

    return field;
}

static int parse_prefixed_double(const char *field, char *prefix, double *value)
{
    if (field == NULL || field[0] == '\0' || field[1] == '\0') {
        return 0;
    }

    *prefix = field[0];
    *value = strtod(&field[1], NULL);
    return 1;
}

static int parse_telemetry_line(const char *line, PET_TELEMETRY_T *out)
{
    char frame[RX_LINE_BUF_SIZE];
    char *cursor = NULL;
    char *field = NULL;
    char *end_mark = NULL;
    size_t len = 0;

    strncpy(frame, line, sizeof(frame) - 1);
    frame[sizeof(frame) - 1] = '\0';

    len = strlen(frame);
    while (len > 0 && (frame[len - 1] == '\n' || frame[len - 1] == '\r')) {
        frame[--len] = '\0';
    }

    if (frame[0] != '$') {
        return 0;
    }

    end_mark = strrchr(frame, '*');
    if (end_mark == NULL) {
        return 0;
    }
    *end_mark = '\0';

    cursor = &frame[1];

    field = next_csv_field(&cursor);
    if (field == NULL || strlen(field) != 12) {
        return 0;
    }
    strncpy(out->mac, field, sizeof(out->mac) - 1);
    out->mac[sizeof(out->mac) - 1] = '\0';

    field = next_csv_field(&cursor);
    if (field == NULL || strlen(field) < 15) {
        return 0;
    }
    strncpy(out->gps_time, field, sizeof(out->gps_time) - 1);
    out->gps_time[sizeof(out->gps_time) - 1] = '\0';

    if (!parse_prefixed_double(next_csv_field(&cursor), &out->lon_hem, &out->lon)) {
        return 0;
    }
    if (!parse_prefixed_double(next_csv_field(&cursor), &out->lat_hem, &out->lat)) {
        return 0;
    }

    for (uint8_t i = 0; i < 3; i++) {
        field = next_csv_field(&cursor);
        if (field == NULL) {
            return 0;
        }
        out->acc[i] = strtod(field, NULL);
    }

    for (uint8_t i = 0; i < 3; i++) {
        field = next_csv_field(&cursor);
        if (field == NULL) {
            return 0;
        }
        out->gyro[i] = strtod(field, NULL);
    }

    for (uint8_t i = 0; i < 3; i++) {
        field = next_csv_field(&cursor);
        if (field == NULL) {
            return 0;
        }
        out->eul[i] = strtod(field, NULL);
    }

    for (uint8_t i = 0; i < 3; i++) {
        field = next_csv_field(&cursor);
        if (field == NULL) {
            return 0;
        }
        out->voltage[i] = strtod(field, NULL);
    }

    return 1;
}

static void handle_complete_line(const char *line)
{
    PET_TELEMETRY_T parsed = s_telemetry;

    strncpy(s_scan_diag.last_status, "Notify line received", sizeof(s_scan_diag.last_status) - 1);
    s_scan_diag.last_status[sizeof(s_scan_diag.last_status) - 1] = '\0';
    ui_show_diag();

    if (parse_telemetry_line(line, &parsed)) {
        parsed.frame_count = s_telemetry.frame_count + 1;
        parsed.parse_errors = s_telemetry.parse_errors;
        s_telemetry = parsed;
        ui_show_telemetry(&s_telemetry);
        PR_NOTICE("Telemetry #%lu: %s", (unsigned long)s_telemetry.frame_count, line);
    } else {
        s_telemetry.parse_errors++;
        ui_show_telemetry(&s_telemetry);
        PR_WARN("Telemetry parse failed: %s", line);
    }
}

static void telemetry_rx_append(const uint8_t *data, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++) {
        char ch = (char)data[i];

        if (s_rx_line_len == 0 && ch != '$') {
            continue;
        }

        if (s_rx_line_len >= RX_LINE_BUF_SIZE - 1) {
            s_rx_line_len = 0;
            s_telemetry.parse_errors++;
            PR_WARN("Telemetry line overflow");
            continue;
        }

        s_rx_line[s_rx_line_len++] = ch;

        if (ch == '\n') {
            s_rx_line[s_rx_line_len] = '\0';
            handle_complete_line(s_rx_line);
            s_rx_line_len = 0;
        }
    }
}

static void restart_scan(void)
{
    TAL_BLE_SCAN_PARAMS_T scan = {
        .type = TAL_BLE_SCAN_TYPE_ACTIVE,
        .scan_interval = 0x30,
        .scan_window = 0x30,
        .timeout = 0,
        .filter_dup = 0,
    };

    tal_ble_scan_start(&scan);
    s_ble_state = BLE_STATE_SCANNING;
    strncpy(s_scan_diag.last_status, "Scanning for CityU_49C3", sizeof(s_scan_diag.last_status) - 1);
    s_scan_diag.last_status[sizeof(s_scan_diag.last_status) - 1] = '\0';
    ui_set_status("BLE: scanning for CityU_49C3");
    ui_show_diag();
    PR_NOTICE("Scanning for %s", PET_TARGET_DEVICE_NAME);
}

static void ble_event_cb(TAL_BLE_EVT_PARAMS_T *p_event)
{
    if (p_event == NULL) {
        return;
    }

    switch (p_event->type) {
    case TAL_BLE_STACK_INIT:
        if (p_event->ble_event.init != 0) {
            snprintf(s_scan_diag.last_status, sizeof(s_scan_diag.last_status), "BLE init failed:%d",
                     p_event->ble_event.init);
            ui_set_status("BLE: stack init failed");
            ui_show_diag();
            PR_ERR("BLE stack init failed: %d", p_event->ble_event.init);
            break;
        }
        restart_scan();
        break;

    case TAL_BLE_EVT_ADV_REPORT: {
        TAL_BLE_ADV_REPORT_T *rpt = &p_event->ble_event.adv_report;
        char adv_name[32] = {0};
        int has_name = 0;
        int has_uart_uuid = 0;
        int matched = 0;

        if (s_ble_state != BLE_STATE_SCANNING) {
            break;
        }

        s_scan_diag.scan_reports++;
        s_scan_diag.last_rssi = rpt->rssi;
        has_name = adv_extract_name(rpt->p_data, rpt->data_len, adv_name, sizeof(adv_name));
        has_uart_uuid = adv_has_uuid16(rpt->p_data, rpt->data_len, PET_ADV_UART_SERVICE_UUID);
        if (has_uart_uuid) {
            s_scan_diag.uuid_reports++;
        }
        if (has_name) {
            s_scan_diag.named_reports++;
            strncpy(s_scan_diag.last_name, adv_name, sizeof(s_scan_diag.last_name) - 1);
            s_scan_diag.last_name[sizeof(s_scan_diag.last_name) - 1] = '\0';
        }

        matched = adv_name_matches(rpt->p_data, rpt->data_len, PET_TARGET_DEVICE_NAME, s_peer_name, sizeof(s_peer_name));
        if (!matched && !has_name && has_uart_uuid) {
            strncpy(s_peer_name, "UUID_FFE0", sizeof(s_peer_name) - 1);
            s_peer_name[sizeof(s_peer_name) - 1] = '\0';
            matched = 1;
        }
        if (matched) {
            snprintf(s_scan_diag.last_status, sizeof(s_scan_diag.last_status), "MATCH:%s connecting",
                     has_name ? "name" : "uuid");
        } else if (has_name || has_uart_uuid || (s_scan_diag.scan_reports % 20) == 0) {
            snprintf(s_scan_diag.last_status, sizeof(s_scan_diag.last_status), "Seen name:%d uuidFFE0:%d", has_name,
                     has_uart_uuid);
        }
        s_scan_diag.last_status[sizeof(s_scan_diag.last_status) - 1] = '\0';
        ui_show_diag();

        if (!matched) {
            break;
        }

        PR_NOTICE("Found %s, RSSI=%d, connecting...", s_peer_name, rpt->rssi);
        ui_set_status("BLE: connecting...");
        tal_ble_scan_stop();
        s_ble_state = BLE_STATE_CONNECTING;
        ui_show_diag();

        memset(&s_peer, 0, sizeof(s_peer));
        memcpy(&s_peer.peer_addr, &rpt->peer_addr, sizeof(TAL_BLE_ADDR_T));
        tal_ble_connect_and_discovery(s_peer, TUYAOS_BLE_DEFAULT_CONN_PARAM);
        break;
    }

    case TAL_BLE_EVT_CENTRAL_CONNECT_DISCOVERY:
        if (p_event->ble_event.connect.result != OPRT_OK) {
            PR_ERR("Connect/discovery failed: %d", p_event->ble_event.connect.result);
            snprintf(s_scan_diag.last_status, sizeof(s_scan_diag.last_status), "Connect failed:%d",
                     p_event->ble_event.connect.result);
            ui_set_status("BLE: connect failed, rescanning");
            ui_show_diag();
            restart_scan();
            break;
        }

        memcpy(&s_peer, &p_event->ble_event.connect.peer, sizeof(TAL_BLE_PEER_INFO_T));
        s_ble_state = BLE_STATE_CONNECTED;
        s_rx_line_len = 0;
        snprintf(s_scan_diag.last_status, sizeof(s_scan_diag.last_status), "Connected W:%04x N:%04x",
                 s_peer.char_handle[TAL_COMMON_WRITE_CHAR_INDEX], s_peer.char_handle[TAL_COMMON_NOTIFY_CHAR_INDEX]);
        ui_set_status("BLE: connected, waiting data");
        ui_show_diag();
        PR_NOTICE("Connected to %s", s_peer_name);
        PR_NOTICE("Write handle: 0x%04x, Notify handle: 0x%04x",
                  s_peer.char_handle[TAL_COMMON_WRITE_CHAR_INDEX],
                  s_peer.char_handle[TAL_COMMON_NOTIFY_CHAR_INDEX]);
        break;

    case TAL_BLE_EVT_NOTIFY_RX: {
        TAL_BLE_DATA_REPORT_T *rx = &p_event->ble_event.data_report;
        telemetry_rx_append(rx->report.p_data, rx->report.len);
        break;
    }

    case TAL_BLE_EVT_DISCONNECT:
        PR_NOTICE("Disconnected, reason=0x%02x", p_event->ble_event.disconnect.reason);
        snprintf(s_scan_diag.last_status, sizeof(s_scan_diag.last_status), "Disconnected:%02x",
                 p_event->ble_event.disconnect.reason);
        ui_set_status("BLE: disconnected, rescanning");
        ui_show_diag();
        restart_scan();
        break;

    case TAL_BLE_EVT_MTU_RSP:
        PR_NOTICE("BLE MTU: %d", p_event->ble_event.exchange_mtu.mtu);
        break;

    default:
        break;
    }
}

void user_main(void)
{
    OPERATE_RET rt = OPRT_OK;

    tal_log_init(TAL_LOG_LEVEL_DEBUG, 4096, (TAL_LOG_OUTPUT_CB)tkl_log_output);

    PR_NOTICE("Application information:");
    PR_NOTICE("Project name:        %s", PROJECT_NAME);
    PR_NOTICE("App version:         %s", PROJECT_VERSION);
    PR_NOTICE("TuyaOpen version:    %s", OPEN_VERSION);
    PR_NOTICE("Platform chip:       %s", PLATFORM_CHIP);
    PR_NOTICE("Platform board:      %s", PLATFORM_BOARD);

    tal_kv_init(&(tal_kv_cfg_t){
        .seed = "pet_ble_central",
        .key = "pet_ble_lcd_key",
    });
    tal_sw_timer_init();
    tal_workq_init();

    ui_init();

    TUYA_CALL_ERR_LOG(tal_ble_bt_init(TAL_BLE_ROLE_CENTRAL, ble_event_cb));
}

#if OPERATING_SYSTEM == SYSTEM_LINUX
void main(int argc, char *argv[])
{
    user_main();
    while (1) {
        tal_system_sleep(500);
    }
}
#else
static THREAD_HANDLE ty_app_thread = NULL;

static void tuya_app_thread(void *arg)
{
    (void)arg;

    user_main();

    tal_thread_delete(ty_app_thread);
    ty_app_thread = NULL;
}

void tuya_app_main(void)
{
    THREAD_CFG_T thrd_param;

    memset(&thrd_param, 0, sizeof(THREAD_CFG_T));
    thrd_param.stackDepth = 1024 * 8;
    thrd_param.priority = THREAD_PRIO_1;
    thrd_param.thrdname = "tuya_app_main";

    tal_thread_create_and_start(&ty_app_thread, NULL, NULL, tuya_app_thread, NULL, &thrd_param);
}
#endif
