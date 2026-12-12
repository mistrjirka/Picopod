#include "watch_setup.h"
#include "clock_data.h"
#include <esp_sleep.h>

#include <Arduino.h>
#include <Preferences.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <climits>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <DTPK.h>
#include <DTPHotspot.h>
#include <DTPKState.h>
#include <LV_Helper.h>
#include <LilyGoLib.h>
#include <bluetooth.h>
#include <mac.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#ifndef PICOPOD_NODE_ID
#define PICOPOD_NODE_ID 6
#endif
static_assert(PICOPOD_NODE_ID > 0 && PICOPOD_NODE_ID <= UINT16_MAX,
              "PICOPOD_NODE_ID must be 1..65535");

namespace
{
constexpr uint16_t NODE_ID = PICOPOD_NODE_ID;
constexpr uint16_t NO_TARGET = 0; // Zero is reserved for broadcast, not a node.
constexpr uint8_t RADIO_CHANNEL = 2;
constexpr uint8_t RADIO_SF = 8;
constexpr float RADIO_BANDWIDTH_KHZ = 125.0f;
constexpr int8_t RADIO_SQUELCH_DB = 15;
constexpr int8_t RADIO_POWER_DBM = -5;
constexpr uint8_t RADIO_CODING_RATE = 7;
constexpr uint32_t ROUTE_REFRESH_MS = 1000;
constexpr uint32_t SENSOR_REFRESH_MS = 1000;
constexpr uint8_t SETTINGS_BRIGHTNESS_MIN = 5;
constexpr size_t MAX_UI_MESSAGE_BYTES = 112;
constexpr size_t MAX_TABLE_ROUTES = 255;

constexpr std::array<uint32_t, 5> SCREEN_TIMEOUTS = {
    30000u, 60000u, 120000u, 300000u, UINT32_MAX};
constexpr std::array<const char *, 5> QUICK_MESSAGES = {
    "Hello", "OK", "Need help", "Where are you?", "I am safe"};

SX1262 &radio = watch;

struct UiEvent
{
    enum class Type : uint8_t
    {
        Incoming,
        SendResult,
        System
    } type = Type::System;
    uint16_t sender = 0;
    uint16_t ping = 0;
    bool success = false;
    char text[MAX_UI_MESSAGE_BYTES]{};
};

struct AppSettings
{
    uint8_t brightness = 55;
    uint8_t timeoutIndex = 0;
    bool endpoint = false;
    bool haptic = true;
};

QueueHandle_t uiQueue = nullptr;
QueueHandle_t sendResultQueue = nullptr;
std::atomic<bool> wakeRequested{false};
portMUX_TYPE irqMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool pmuIrq = false;
volatile bool motionIrq = false;

AppSettings settings;
bool displayOn = true;
bool usbConnected = false;
bool sending = false;
uint32_t lastRouteRefresh = 0;
uint32_t lastSensorRefresh = 0;
bool bleReady = false;
bool wakeArmed = false;
bool deepRequested = false;
uint32_t sleepSeconds = 0;
uint32_t screenChanged = 0;
uint32_t uiPasses = 0;
uint32_t sensorReads = 0;
watchclock::Date clockDate;
watchclock::State clockState = watchclock::State::IoError;
bool settingsDirty = false;
uint32_t settingsSaveAt = 0;
uint32_t stepCount = 0;
uint16_t selectedTarget = NO_TARGET;
uint8_t selectedQuickMessage = 0;
std::vector<NeighborRecord> routes;

lv_obj_t *tileview = nullptr;
lv_obj_t *homeTime = nullptr;
lv_obj_t *homeDate = nullptr;
lv_obj_t *homeStatus = nullptr;
lv_obj_t *homeMetrics = nullptr;
lv_obj_t *homeEvent = nullptr;
lv_obj_t *targetDropdown = nullptr;
lv_obj_t *quickMessageDropdown = nullptr;
lv_obj_t *sendButton = nullptr;
lv_obj_t *sendStatus = nullptr;
lv_obj_t *inboxLabel = nullptr;
lv_obj_t *meshSummary = nullptr;
lv_obj_t *meshTable = nullptr;
lv_obj_t *brightnessSlider, *brightnessValue, *timeoutDropdown, *hapticSwitch;
lv_obj_t *roleSwitch, *roleText, *radioText, *powerText, *clockText, *sleepStatus;
lv_obj_t *homeRole, *homeLinks, *batteryBar, *routeText, *emptyRoutes;
lv_obj_t *detailPanel = nullptr;
lv_obj_t *apToggle, *apName, *apUrl, *apKey, *apStatus, *apButton;
bool showKey = false;
bool apFailed = false;
void updateHotspot();
lv_obj_t *editor = nullptr;
lv_obj_t *dateFields[5];
lv_obj_t *editStatus;
watchclock::Date editDate;
uint16_t activeRecipient = 0;
bool refreshNeeded = true;
constexpr uint32_t BG = 0x080e14, PANEL = 0x15222e, TEXT = 0xf3f7fa;
constexpr uint32_t MINT = 0x50e2bb, MUTED = 0xa2b9cb, AMBER = 0xffc170;
void updateHomeAndDiagnostics();
void updateSelectedRoute();
void showClockEditor(lv_event_t *);
void requestDeepSleep(lv_event_t *);

bool routeLess(const NeighborRecord &left, const NeighborRecord &right)
{
    if (left.id != right.id)
        return left.id < right.id;
    if (left.distance != right.distance)
        return left.distance < right.distance;
    return left.from < right.from;
}

bool routesEqual(
    const std::vector<NeighborRecord> &left,
    const std::vector<NeighborRecord> &right)
{
    if (left.size() != right.size())
        return false;
    for (size_t index = 0; index < left.size(); ++index)
    {
        if (left[index].id != right[index].id ||
            left[index].from != right[index].from ||
            left[index].distance != right[index].distance)
            return false;
    }
    return true;
}

constexpr size_t MAX_PROTOCOL_STATE_BYTES = 4096;
constexpr size_t MAX_PERSISTENT_DESTINATIONS = 816;
uint32_t persistentWrites = 0;

bool persistProtocolState(const DTPKPersistentState &state)
{
    std::vector<uint8_t> bytes;
    if (state.feasibility.size() > MAX_PERSISTENT_DESTINATIONS ||
        !encodeDTPKState(state, bytes) ||
        bytes.size() > MAX_PROTOCOL_STATE_BYTES)
    {
        Serial.println("DTPK persistent state exceeds storage capacity or is invalid");
        return false;
    }
    Preferences preferences;
    if (!preferences.begin("dtpk", false))
        return false;
    const bool saved =
        preferences.putBytes("routing-state", bytes.data(), bytes.size()) == bytes.size();
    preferences.end();
    if (saved)
        ++persistentWrites;
    return saved;
}

bool loadProtocolState(DTPKPersistentState &state)
{
    Preferences preferences;
    if (!preferences.begin("dtpk", false))
    {
        Serial.println("Cannot open persistent DTPK state storage");
        return false;
    }
    const bool hasState = preferences.isKey("routing-state");
    const size_t size = preferences.getBytesLength("routing-state");
    if (hasState)
    {
        if (size == 0 || size > MAX_PROTOCOL_STATE_BYTES)
        {
            preferences.end();
            Serial.println("Invalid persistent DTPK state size");
            return false;
        }
        std::vector<uint8_t> bytes(size);
        const bool read = preferences.getBytes("routing-state", bytes.data(), size) == size;
        preferences.end();
        if (!read || !decodeDTPKState(bytes.data(), bytes.size(), state))
        {
            Serial.println("Persistent DTPK state is corrupt; refusing unsafe recovery");
            return false;
        }
    }
    else
    {
        // The legacy format stored only the boot counter. It has no route
        // safety history, so first upgrade requires a whole-mesh restart.
        state.originSequence = preferences.getUShort("boot-seq", 0);
        state.feasibility.clear();
        preferences.end();
        Serial.println("First durable DTPK boot: restart the whole mesh for migration");
    }
    state.originSequence = static_cast<uint16_t>(state.originSequence + 1u);
    if (state.originSequence == 0)
        state.originSequence = 1;
    if (!persistProtocolState(state))
    {
        Serial.println("Cannot persist DTPK boot state");
        return false;
    }
    return true;
}

void loadSettings()
{
    Preferences preferences;
    if (!preferences.begin("picopod", false))
        return;
    settings.brightness = std::max<uint8_t>(
        SETTINGS_BRIGHTNESS_MIN,
        std::min<uint8_t>(100, preferences.getUChar("brightness", 55)));
    settings.timeoutIndex = std::min<uint8_t>(
        SCREEN_TIMEOUTS.size() - 1,
        preferences.getUChar("timeout", 0));
    settings.endpoint = preferences.getBool("endpoint", false);
    settings.haptic = preferences.getBool("haptic", true);
    preferences.end();
}

bool saveSettings()
{
    Preferences preferences;
    if (!preferences.begin("picopod", false))
        return false;
    const bool savedBrightness =
        preferences.putUChar("brightness", settings.brightness) == sizeof(uint8_t);
    const bool savedTimeout =
        preferences.putUChar("timeout", settings.timeoutIndex) == sizeof(uint8_t);
    const bool savedRole = preferences.putBool("endpoint", settings.endpoint) == sizeof(bool);
    const bool savedHaptic =
        preferences.putBool("haptic", settings.haptic) == sizeof(bool);
    preferences.end();
    return savedBrightness && savedTimeout && savedHaptic && savedRole;
}

void markSettingsDirty()
{
    settingsDirty = true;
    settingsSaveAt = millis() + 1500u;
}

void saveSettingsWhenDue(uint32_t now)
{
    if (!settingsDirty || static_cast<int32_t>(now - settingsSaveAt) < 0)
        return;
    settingsDirty = !saveSettings();
    if (settingsDirty)
        settingsSaveAt = now + 1500u;
}

void postUiEvent(const UiEvent &event)
{
    if (!uiQueue)
        return;
    if (xQueueSend(uiQueue, &event, 0) != pdTRUE)
    {
        UiEvent discarded;
        (void)xQueueReceive(uiQueue, &discarded, 0);
        (void)xQueueSend(uiQueue, &event, 0);
    }
    wakeRequested.store(true, std::memory_order_release);
}

void postSystemMessage(const char *text)
{
    UiEvent event;
    event.type = UiEvent::Type::System;
    snprintf(event.text, sizeof(event.text), "%s", text ? text : "");
    postUiEvent(event);
}

void onDTPKPacket(DTPKPacketGeneric *packet, uint16_t size)
{
    if (!packet || size < sizeof(DTPKPacketGeneric))
        return;
    UiEvent event;
    event.type = UiEvent::Type::Incoming;
    event.sender = packet->originalSender;
    const size_t payloadSize = size - sizeof(DTPKPacketGeneric);
    const size_t count = std::min(payloadSize, sizeof(event.text) - 1u);
    for (size_t index = 0; index < count; ++index)
    {
        const uint8_t value = packet->data[index];
        event.text[index] = value >= 32 && value < 127
                                ? static_cast<char>(value)
                                : '.';
    }
    event.text[count] = '\0';
    postUiEvent(event);
}

void onSendResult(uint8_t result, uint16_t ping)
{
    UiEvent event;
    event.type = UiEvent::Type::SendResult;
    event.success = result != 0;
    event.ping = ping;
    snprintf(event.text, sizeof(event.text),
             result ? "Delivered in %u ms" : "Delivery failed", ping);
    // Completion must survive an incoming-message burst. The watch allows
    // one outstanding send, so a separate one-slot mailbox cannot overflow.
    if (sendResultQueue)
        (void)xQueueOverwrite(sendResultQueue, &event);
    wakeRequested.store(true, std::memory_order_release);
}

void IRAM_ATTR onPmuInterrupt()
{
    portENTER_CRITICAL_ISR(&irqMux);
    pmuIrq = true;
    portEXIT_CRITICAL_ISR(&irqMux);
}

void IRAM_ATTR onMotionInterrupt()
{
    portENTER_CRITICAL_ISR(&irqMux);
    motionIrq = true;
    portEXIT_CRITICAL_ISR(&irqMux);
}

bool takeIrqFlag(volatile bool &flag)
{
    portENTER_CRITICAL(&irqMux);
    const bool value = flag;
    flag = false;
    portEXIT_CRITICAL(&irqMux);
    return value;
}

void wakeDisplay()
{
    wakeRequested.store(false, std::memory_order_release);
    if (!displayOn)
    {
        setCpuFrequencyMhz(160);
        watch.setBrightness(settings.brightness);
        screenChanged = millis();
        displayOn = true;
        refreshNeeded = true;
        // A touch that wakes the panel must never send a message.
        lv_indev_wait_release(lv_indev_get_next(nullptr));
        lv_obj_invalidate(lv_scr_act());
    }
    lv_disp_trig_activity(nullptr);
}

void turnDisplayOff()
{
    if (!displayOn) return;
    showKey = false;
    if (apKey) lv_label_set_text(apKey, "");
    watch.setBrightness(0);
    displayOn = false;
    screenChanged = millis();
    wakeArmed = false;
    setCpuFrequencyMhz(80);
}

void vibrateNotification()
{
    if (!settings.haptic)
        return;
    watch.setWaveform(0, 15);
    watch.setWaveform(1, 0);
    watch.run();
}

void updateSendButtonState()
{
    if (!sendButton)
        return;
    if (routes.empty() || selectedTarget == NO_TARGET || sending)
        lv_obj_add_state(sendButton, LV_STATE_DISABLED);
    else
        lv_obj_clear_state(sendButton, LV_STATE_DISABLED);
}

void updateRouteWidgets()
{
    if (targetDropdown)
    {
        uint16_t previous = selectedTarget;
        std::string options = routes.empty() ? "No reachable nodes" : "Choose a node";
        for (const NeighborRecord &route : routes)
        {
            char option[48];
            snprintf(option, sizeof(option), "Node %u    /    %u hop%s",
                     route.id, route.distance, route.distance == 1 ? "" : "s");
            if (!options.empty())
                options.push_back('\n');
            options += option;
        }
        lv_dropdown_set_options(targetDropdown, options.c_str());

        selectedTarget = NO_TARGET;
        for (size_t index = 0; index < routes.size(); ++index)
        {
            if (routes[index].id == previous)
            {
                selectedTarget = previous;
                lv_dropdown_set_selected(targetDropdown, index + 1);
                break;
            }
        }
        if (selectedTarget == NO_TARGET && !routes.empty())
            lv_dropdown_set_selected(targetDropdown, 0);
    }

    if (routes.empty()) lv_obj_clear_flag(emptyRoutes, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(emptyRoutes, LV_OBJ_FLAG_HIDDEN);
    if (meshTable)
    {
        const size_t visible = std::min(routes.size(), MAX_TABLE_ROUTES);
        lv_table_set_row_cnt(meshTable, visible + 1);
        lv_table_set_cell_value(meshTable, 0, 0, "Node");
        lv_table_set_cell_value(meshTable, 0, 1, "Via");
        lv_table_set_cell_value(meshTable, 0, 2, "Hop");
        for (size_t index = 0; index < visible; ++index)
        {
            char id[12], via[12], hops[8];
            snprintf(id, sizeof(id), "%u", routes[index].id);
            snprintf(via, sizeof(via), "%u", routes[index].from);
            snprintf(hops, sizeof(hops), "%u", routes[index].distance);
            lv_table_set_cell_value(meshTable, index + 1, 0, id);
            lv_table_set_cell_value(meshTable, index + 1, 1, via);
            lv_table_set_cell_value(meshTable, index + 1, 2, hops);
        }
    }
    updateSelectedRoute();
    updateSendButtonState();
}

void refreshRoutes(bool force)
{
    DTPK *dtpk = DTPK::getInstance();
    if (!dtpk)
        return;
    std::vector<NeighborRecord> current = dtpk->getNeighbours();
    std::sort(current.begin(), current.end(), routeLess);
    if (!force && routesEqual(routes, current))
        return;
    if (!force && (lv_dropdown_is_open(targetDropdown) ||
        lv_obj_has_state(meshTable, LV_STATE_PRESSED))) return;
    routes = std::move(current);
    updateRouteWidgets();
    if (Bluetooth::getInstance()->deviceIsConnected())
        Bluetooth::getInstance()->sendNeighborsUpdate();
}

void processUiEvent(const UiEvent &event)
{
    wakeDisplay();
    if (event.type == UiEvent::Type::Incoming)
    {
        if (homeEvent)
            lv_label_set_text_fmt(homeEvent, "From %u: %s",
                                  event.sender, event.text);
        if (inboxLabel)
            lv_label_set_text_fmt(inboxLabel, "Latest from %u\n%s",
                                  event.sender, event.text);
        vibrateNotification();
    }
    else if (event.type == UiEvent::Type::SendResult)
    {
        sending = false;
        if (sendStatus)
            lv_label_set_text_fmt(sendStatus, "#%u  %s", activeRecipient, event.text);
        if (homeEvent)
            lv_label_set_text(homeEvent, event.text);
        if (event.success)
            vibrateNotification();
        updateSendButtonState();
    }
    else
    {
        if (homeEvent)
            lv_label_set_text(homeEvent, event.text);
    }
}

void processUiEvents()
{
    if (!uiQueue)
        return;
    UiEvent event;
    while (xQueueReceive(uiQueue, &event, 0) == pdTRUE)
        processUiEvent(event);
    if (sendResultQueue && xQueueReceive(sendResultQueue, &event, 0) == pdTRUE)
        processUiEvent(event);
}

void processPmu()
{
    if (!takeIrqFlag(pmuIrq))
        return;
    watch.readPMU();
    if (watch.isVbusInsertIrq())
    {
        usbConnected = true;
        postSystemMessage("USB power connected");
    }
    if (watch.isVbusRemoveIrq())
    {
        usbConnected = false;
        postSystemMessage("Running on battery");
    }
    if (watch.isPekeyShortPressIrq())
    {
        if (displayOn)
            turnDisplayOff();
        else
            wakeDisplay();
    }
    if (watch.isPekeyLongPressIrq())
    {
        if (settingsDirty)
            saveSettings();
        watch.clearPMU();
        watch.shutdown();
    }
    watch.clearPMU();
}

void processMotion()
{
    if (!takeIrqFlag(motionIrq))
        return;
    (void)watch.readBMA();
    if (watch.isDoubleTap())
        wakeDisplay();
}

watchclock::State readClock(watchclock::Date &d)
{
    uint8_t bytes[9];
    Wire.beginTransmission(0x51);
    Wire.write(uint8_t(0));
    if (Wire.endTransmission(false) ||
        Wire.requestFrom(uint8_t(0x51), sizeof(bytes), true) != sizeof(bytes))
        return watchclock::State::IoError;
    for (auto &b : bytes) b = Wire.read();
    return watchclock::decode(bytes, d);
}

bool setClock(const watchclock::Date &d)
{
    if (!d.valid()) return false;
    // Clear STOP only for an explicit time correction.
    Wire.beginTransmission(0x51);
    Wire.write(uint8_t(0));
    Wire.write(uint8_t(0));
    if (Wire.endTransmission()) return false;
    watch.setDateTime(d.year, d.month, d.day, d.hour, d.minute, d.second);
    clockState = readClock(clockDate);
    refreshNeeded = true;
    return clockState == watchclock::State::Valid &&
           clockDate.year == d.year && clockDate.month == d.month &&
           clockDate.day == d.day && clockDate.hour == d.hour &&
           clockDate.minute == d.minute && clockDate.second == d.second;
}

bool backupConfigured()
{
    // getButtonBatteryVoltage reads the target register, not cell voltage.
    return watch.isEanbleButtonBatteryCharge() && watch.getButtonBatteryVoltage() == 3300;
}

void updateSelectedRoute()
{
    RoutingRecord r{};
    if (selectedTarget && DTPK::getInstance()->getRouteDetails(selectedTarget, r)) {
        if (r.distance == 1) lv_label_set_text(routeText, "Direct link");
        else lv_label_set_text_fmt(routeText, "Via #%u   /   %u hops", r.router, r.distance);
    } else lv_label_set_text(routeText, routes.empty() ? "Looking for peers" : "Choose destination");
}

void updateHomeAndDiagnostics()
{
    ++sensorReads;
    updateHotspot();
    clockState = readClock(clockDate);
    if (clockState == watchclock::State::Valid) {
        static const char *months[] = {"Jan","Feb","Mar","Apr","May","Jun",
                                       "Jul","Aug","Sep","Oct","Nov","Dec"};
        lv_label_set_text_fmt(homeTime, "%02d:%02d", clockDate.hour, clockDate.minute);
        lv_label_set_text_fmt(homeDate, "%d %s %d", clockDate.day,
                              months[clockDate.month-1], clockDate.year);
    } else {
        lv_label_set_text(homeTime, "--:--");
        lv_label_set_text(homeDate, "Tap to set time");
    }
    const int battery = watch.getBatteryPercent();
    usbConnected = watch.isVbusIn();
    const bool present = battery >= 0 && battery <= 100;
    lv_bar_set_value(batteryBar, present ? battery : 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(batteryBar, lv_color_hex(battery <= 15 ? AMBER : MINT), LV_PART_INDICATOR);
    if (present)
        lv_label_set_text_fmt(homeStatus, "%s%d%%", usbConnected ? LV_SYMBOL_CHARGE " " : "", battery);
    else lv_label_set_text(homeStatus, usbConnected ? "USB" : "--");
    unsigned direct = 0;
    for (auto &r : routes) if (r.distance == 1) ++direct;
    stepCount = watch.getPedometerCounter();
    bool endpoint = DTPK::getInstance()->isMobileEndpoint();
    const bool connected = Bluetooth::getInstance()->deviceIsConnected();
    lv_label_set_text_fmt(homeRole, "#%u   %s", NODE_ID, endpoint ? "MOBILE" : "RELAY");
    lv_label_set_text_fmt(homeMetrics, LV_SYMBOL_BLUETOOTH " %s     %u steps",
                           connected ? "Linked" : bleReady ? "Ready" : "Off", unsigned(stepCount));
    lv_label_set_text_fmt(homeLinks, "%u nodes    /    %u direct", unsigned(routes.size()), direct);
    lv_label_set_text_fmt(meshSummary, "%u reachable     %u direct", unsigned(routes.size()), direct);
    if (endpoint != lv_obj_has_state(roleSwitch, LV_STATE_CHECKED)) {
        if (endpoint) lv_obj_add_state(roleSwitch, LV_STATE_CHECKED);
        else lv_obj_clear_state(roleSwitch, LV_STATE_CHECKED);
    }
    lv_label_set_text(roleText, endpoint ? "No transit routes" : "Relays for others");
    MAC *mac = MAC::getInstance();
    const auto &diag = mac->getDiagnostics();
    lv_label_set_text_fmt(radioText, "433.425 MHz   /   SF8\nBoot noise  %d dBm\nRX errors %lu   Radio %lu",
                          mac->getNoiseFloorOfChannel(RADIO_CHANNEL),
                          (unsigned long)(diag.rxReadErrors + diag.rxTooShort),
                          (unsigned long)diag.radioCommandErrors);
    lv_label_set_text_fmt(clockText, "RTC  %s     Backup %s", watchclock::description(clockState),
                          backupConfigured() ? "on" : "check");
    lv_label_set_text_fmt(powerText, "%s   %u mV    /    %s", usbConnected ? "USB" : "BAT",
                          watch.getBattVoltage(), watch.isCharging() ? "Charging" : "Idle");
}

void printStatus()
{
    watchclock::Date d;
    auto state = readClock(d);
    Serial.printf("WATCH node=%u awake=%d mhz=%u bl=%d rtc=%s time=%04d-%02d-%02dT%02d:%02d:%02d backup=%d target=%u usb=%d bat=%u pct=%d key=%d wake=%d mesh=%d mobile=%d ble=%d ui=%lu reads=%lu heap=%u stack=%u\n",
        NODE_ID, displayOn, getCpuFrequencyMhz(), watch.isEnableALDO2(),
        watchclock::description(state), d.year,d.month,d.day,d.hour,d.minute,d.second,
        watch.isEanbleButtonBatteryCharge(), watch.getButtonBatteryVoltage(),watch.isVbusIn(),
        watch.getBattVoltage(), watch.getBatteryPercent(), digitalRead(BOARD_PMU_INT),
        int(esp_sleep_get_wakeup_cause()), MAC::getInstance()->isReady(),
        DTPK::getInstance()->isMobileEndpoint(), bleReady, (unsigned long)uiPasses,
        (unsigned long)sensorReads, ESP.getFreeHeap(), uxTaskGetStackHighWaterMark(nullptr));
}

void requestDeepSleep(lv_event_t *)
{
    sleepSeconds = 0;
    deepRequested = true;
}

void configurePmu();
void enterDeepSleep()
{
    deepRequested = false;
    if (DTPHotspot::active() || DTPHotspot::tethered()) {
        lv_label_set_text(sleepStatus, "Disconnect Wi-Fi / USB first");
        return;
    }
    MAC *mac = MAC::getInstance();
    if (sending || mac->getMode() == SENDING || Bluetooth::getInstance()->deviceIsConnected()) {
        lv_label_set_text(sleepStatus, "Busy or BLE linked");
        Serial.println("Sleep blocked: active link");
        return;
    }
    if (settingsDirty && !saveSettings()) {
        lv_label_set_text(sleepStatus, "Save error");
        return;
    }
    settingsDirty = false;
    // Do not let a charge event wake the watch. Keep VBACKUP enabled.
    const bool masked = watch.disableIRQ(XPOWERS_AXP2101_ALL_IRQ);
    watch.clearPMU();
    const bool armed = masked && watch.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ) &&
        digitalRead(BOARD_PMU_INT) == HIGH &&
        esp_sleep_enable_ext1_wakeup(1ULL << BOARD_PMU_INT, ESP_EXT1_WAKEUP_ALL_LOW) == ESP_OK &&
        (!sleepSeconds || esp_sleep_enable_timer_wakeup(1000000ULL * sleepSeconds) == ESP_OK);
    if (!armed || !mac->setMode(SLEEPING)) {
        esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
        configurePmu();
        mac->setMode(RECEIVING);
        lv_label_set_text(sleepStatus, "Sleep failed");
        return;
    }
    Serial.printf("OFFLINE wake=key timer=%us\n", sleepSeconds);
    turnDisplayOff();
    watch.disablePedometer();
    watch.disableAccelerometer();
    watch.disableBLDO2();
    watch.disableALDO3(); // Touch must be power cycled, no hardware reset pin.
    watch.disableALDO4(); // Radio restarts with a fresh persisted sequence.
    esp_deep_sleep_start();
}

#ifdef PICOPOD_UI_TEST
void closeClock();
void showDetails(lv_event_t *);
void closeDetails(lv_event_t *);
#include "../../../tests/watch_capture.h"
#endif

void serviceConsole()
{
    static char line[320];
    static size_t n = 0;
    static bool overflow = false;
    for (int i = 0; i < 384 && Serial.available(); ++i) {
        int c = Serial.read();
        if (c < 0 || c == '\r') continue;
        if (c != '\n') {
            if (n < sizeof(line)-1) line[n++] = char(c);
            else overflow = true;
            continue;
        }
        line[n] = 0;
        n = 0;
        if (overflow) { overflow = false; continue; }
        watchclock::Date d;
        char extra;
        if (DTPHotspot::command(line)) { if (!strncmp(line,"hotspot ",8)) refreshNeeded = true; continue; }
        if (!strcmp(line, "status")) printStatus();
        else if (!strcmp(line, "screen off")) turnDisplayOff();
        else if (!strcmp(line, "screen on")) wakeDisplay();
        else if (!strcmp(line, "sleep test")) {
            sleepSeconds = 12;
            deepRequested = true;
        } else if (sscanf(line, "clock %4d-%2d-%2dT%2d:%2d:%2d%c", &d.year, &d.month,
                          &d.day, &d.hour, &d.minute, &d.second, &extra) == 6)
            Serial.println(setClock(d) ? "CLOCK OK" : "CLOCK ERROR");
#ifdef PICOPOD_UI_TEST
        else testCommand(line);
#endif
    }
}


void onTargetChanged(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED || routes.empty())
        return;
    const uint16_t index = lv_dropdown_get_selected(lv_event_get_target(event));
    selectedTarget = index && index <= routes.size() ? routes[index-1].id : NO_TARGET;
    updateSelectedRoute();
    updateSendButtonState();
}

void onQuickMessageChanged(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED)
        selectedQuickMessage = std::min<uint8_t>(
            QUICK_MESSAGES.size() - 1,
            lv_dropdown_get_selected(lv_event_get_target(event)));
}

void onSendClicked(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || sending ||
        selectedTarget == NO_TARGET || !DTPK::getInstance())
        return;

    RoutingRecord route{};
    if (!DTPK::getInstance()->getRouteDetails(selectedTarget, route)) {
        lv_label_set_text(sendStatus, "Route lost");
        refreshRoutes(true);
        return;
    }
    activeRecipient = selectedTarget;
    const char *payload = QUICK_MESSAGES[selectedQuickMessage];
    sending = true;
    updateSendButtonState();
    lv_label_set_text_fmt(sendStatus, "Sending to #%u", selectedTarget);
    const uint16_t id = DTPK::getInstance()->sendPacket(
        selectedTarget,
        reinterpret_cast<unsigned char *>(const_cast<char *>(payload)),
        strlen(payload), 60000, true, onSendResult);
    if (id == 0)
    {
        sending = false;
        lv_label_set_text(sendStatus, "Protocol is busy");
        updateSendButtonState();
    }
}

void onBrightnessChanged(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED)
        return;
    settings.brightness = static_cast<uint8_t>(
        lv_slider_get_value(lv_event_get_target(event)));
    watch.setBrightness(settings.brightness);
    lv_label_set_text_fmt(brightnessValue, "%u%%", settings.brightness);
    markSettingsDirty();
}

void onTimeoutChanged(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED)
        return;
    settings.timeoutIndex = std::min<uint8_t>(
        SCREEN_TIMEOUTS.size() - 1,
        lv_dropdown_get_selected(lv_event_get_target(event)));
    markSettingsDirty();
}

void onHapticChanged(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_VALUE_CHANGED)
        return;
    settings.haptic = lv_obj_has_state(
        lv_event_get_target(event), LV_STATE_CHECKED);
    markSettingsDirty();
    if (settings.haptic)
        vibrateNotification();
}

lv_obj_t *label(lv_obj_t *parent, int x, int y, int width, const char *text,
                const lv_font_t *font = &lv_font_montserrat_14, uint32_t color = TEXT,
                lv_text_align_t align = LV_TEXT_ALIGN_LEFT)
{
    auto *o = lv_label_create(parent);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_width(o, width);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_text_align(o, align, 0);
    lv_label_set_long_mode(o, LV_LABEL_LONG_DOT);
    lv_label_set_text(o, text);
    return o;
}

void surface(lv_obj_t *o, uint32_t color, int radius = 12)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
}

lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, const char *text,
                 lv_event_cb_t action, bool primary = false)
{
    auto *b = lv_btn_create(p);
    surface(b, primary ? MINT : PANEL);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    auto *l = label(b, 0, 0, w, text, &lv_font_montserrat_14,
                    primary ? BG : TEXT, LV_TEXT_ALIGN_CENTER);
    lv_obj_center(l);
    if (action) lv_obj_add_event_cb(b, action, LV_EVENT_CLICKED, nullptr);
    return b;
}

lv_obj_t *page(unsigned index, const char *title)
{
    auto *p = lv_tileview_add_tile(tileview, index, 0,
        lv_dir_t((index ? LV_DIR_LEFT : 0) | (index < 5 ? LV_DIR_RIGHT : 0)));
    surface(p, BG, 0);
    if (title) label(p, 14, 8, 216, title, &lv_font_montserrat_18);
    for (unsigned i = 0; i < 6; ++i) {
        auto *dot = lv_obj_create(p);
        surface(dot, i == index ? MINT : 0x364855, 3);
        lv_obj_set_size(dot, i == index ? 14 : 5, 5);
        lv_obj_set_pos(dot, 82 + i*13 + (i > index ? 9 : 0), 229);
    }
    return p;
}

lv_obj_t *dropdown(lv_obj_t *p, int x, int y, int width, const char *options, lv_event_cb_t action)
{
    auto *o = lv_dropdown_create(p);
    surface(o, PANEL);
    lv_obj_set_size(o, width, 38);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_style_pad_hor(o, 10, 0);
    lv_obj_set_style_pad_ver(o, 10, 0);
    lv_dropdown_set_options(o, options);
    lv_obj_add_event_cb(o, action, LV_EVENT_VALUE_CHANGED, nullptr);
    return o;
}

lv_obj_t *toggle(lv_obj_t *p, int y, bool value, lv_event_cb_t action)
{
    auto *o = lv_switch_create(p);
    lv_obj_set_pos(o, 169, y);
    lv_obj_set_size(o, 57, 30);
    lv_obj_set_ext_click_area(o, 5);
    if (value) lv_obj_add_state(o, LV_STATE_CHECKED);
    lv_obj_add_event_cb(o, action, LV_EVENT_VALUE_CHANGED, nullptr);
    return o;
}

void showMessages(lv_event_t *) { lv_obj_set_tile_id(tileview, 1, 0, LV_ANIM_ON); }
void showRoutes(lv_event_t *) { lv_obj_set_tile_id(tileview, 2, 0, LV_ANIM_ON); }

void createHomePage(lv_obj_t *p)
{
    homeRole = label(p, 14, 11, 124, "", &lv_font_montserrat_14, MINT);
    homeStatus = label(p, 131, 11, 63, "", &lv_font_montserrat_14, TEXT, LV_TEXT_ALIGN_RIGHT);
    batteryBar = lv_bar_create(p);
    lv_obj_set_pos(batteryBar, 200, 15);
    lv_obj_set_size(batteryBar, 26, 9);
    homeTime = label(p, 8, 29, 224, "--:--", &lv_font_montserrat_48, TEXT, LV_TEXT_ALIGN_CENTER);
    homeDate = label(p, 8, 86, 224, "", &lv_font_montserrat_14, MUTED, LV_TEXT_ALIGN_CENTER);
    for (auto *o : {homeTime, homeDate}) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(o, showClockEditor, LV_EVENT_CLICKED, nullptr);
    }
    homeMetrics = label(p, 8, 109, 224, "", &lv_font_montserrat_12, MUTED, LV_TEXT_ALIGN_CENTER);
    auto *net = button(p, 12, 133, 216, 39, "", showRoutes);
    label(net, 10, 10, 22, LV_SYMBOL_WIFI, &lv_font_montserrat_16, MINT);
    homeLinks = label(net, 37, 11, 172, "");
    auto *msg = button(p, 12, 178, 216, 39, "", showMessages);
    label(msg, 10, 10, 22, LV_SYMBOL_ENVELOPE, &lv_font_montserrat_16, MINT);
    homeEvent = label(msg, 37, 11, 172, "Quick message");
    lv_obj_set_height(homeEvent, 18);
}

void createMessagesPage(lv_obj_t *p)
{
    targetDropdown = dropdown(p, 12, 36, 216, "No reachable nodes", onTargetChanged);
    routeText = label(p, 16, 78, 206, "", &lv_font_montserrat_12, MINT);
    std::string choices;
    for (auto *message : QUICK_MESSAGES) {
        if (!choices.empty()) choices += '\n';
        choices += message;
    }
    quickMessageDropdown = dropdown(p, 12, 97, 216, choices.c_str(), onQuickMessageChanged);
    sendButton = button(p, 12, 142, 80, 39, "Send", onSendClicked, true);
    lv_obj_set_style_bg_color(sendButton, lv_color_hex(0x687d8b), LV_STATE_DISABLED);
    lv_obj_set_style_opa(sendButton, LV_OPA_COVER, LV_STATE_DISABLED);
    lv_obj_set_style_bg_opa(sendButton, LV_OPA_COVER, LV_STATE_DISABLED);
    sendStatus = label(p, 101, 146, 127, "With receipt", &lv_font_montserrat_12, MUTED);
    lv_label_set_long_mode(sendStatus, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(sendStatus, 34);
    inboxLabel = label(p, 14, 188, 212, "No messages yet", &lv_font_montserrat_12);
    lv_obj_set_height(inboxLabel, 34);
}

void selectRow(lv_event_t *)
{
    uint16_t row = 0, col = 0;
    lv_table_get_selected_cell(meshTable, &row, &col);
    if (!row || row > routes.size()) return;
    selectedTarget = routes[row-1].id;
    lv_dropdown_set_selected(targetDropdown, row);
    updateSelectedRoute();
    updateSendButtonState();
    showMessages(nullptr);
}

void createMeshPage(lv_obj_t *p)
{
    meshSummary = label(p, 14, 35, 213, "", &lv_font_montserrat_14, MINT);
    meshTable = lv_table_create(p);
    lv_obj_set_pos(meshTable, 12, 60);
    lv_obj_set_size(meshTable, 216, 135);
    lv_table_set_col_cnt(meshTable, 3);
    lv_table_set_col_width(meshTable, 0, 76);
    lv_table_set_col_width(meshTable, 1, 76);
    lv_table_set_col_width(meshTable, 2, 58);
    lv_obj_set_style_border_width(meshTable, 0, 0);
    lv_obj_set_style_bg_color(meshTable, lv_color_hex(PANEL), 0);
    lv_obj_set_style_bg_color(meshTable, lv_color_hex(PANEL), LV_PART_ITEMS);
    lv_obj_set_style_pad_hor(meshTable, 6, LV_PART_ITEMS);
    lv_obj_set_style_pad_ver(meshTable, 8, LV_PART_ITEMS);
    lv_obj_set_scroll_dir(meshTable, LV_DIR_VER);
    lv_obj_add_event_cb(meshTable, selectRow, LV_EVENT_VALUE_CHANGED, nullptr);
    emptyRoutes = label(p, 20, 118, 200, "Listening for nodes", &lv_font_montserrat_14,
                        MUTED, LV_TEXT_ALIGN_CENTER);
    label(p, 14, 202, 212, "Tap a row to message", &lv_font_montserrat_12, MUTED);
}

void changeRole(lv_event_t *)
{
    settings.endpoint = lv_obj_has_state(roleSwitch, LV_STATE_CHECKED);
    DTPK::getInstance()->setMobileEndpoint(settings.endpoint);
    markSettingsDirty();
    refreshNeeded = true;
}

void closeDetails(lv_event_t *)
{
    lv_obj_del_async(detailPanel);
    detailPanel = nullptr;
}

void showDetails(lv_event_t *)
{
    if (detailPanel) return;
    detailPanel = lv_obj_create(lv_scr_act());
    surface(detailPanel, BG, 0);
    lv_obj_set_size(detailPanel, 240, 240);
    label(detailPanel, 12, 10, 220, "Diagnostics", &lv_font_montserrat_18, MINT);
    MAC *mac = MAC::getInstance();
    auto *ble = Bluetooth::getInstance();
    const auto stats = ble->getDiagnostics();
    int quiet = INT_MAX, loud = INT_MIN;
    for (uint8_t i = 0; i < mac->getNumberOfChannels(); ++i) {
        const int db = mac->getNoiseFloorOfChannel(i);
        quiet = std::min(quiet, db);
        loud = std::max(loud, db);
    }
    auto *text = label(detailPanel, 12, 42, 218, "", &lv_font_montserrat_12);
    lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(text, 143);
    lv_obj_set_style_text_line_space(text, 5, 0);
    lv_label_set_text_fmt(text,
        "Radio %s   /   Last error %d\n"
        "Boot range %d to %d dBm\n"
        "BLE MTU %u   /   Drops %u\n"
        "Saved routes %u writes\n"
        "Storage failures %u\n"
        "Backup target %u mV\n"
        "Duty limit %u%%",
        mac->isReady() ? "OK" : "fault", int(mac->getLastRadioError()), quiet, loud,
        ble->negotiatedMtu(), unsigned(stats.droppedWrites + stats.droppedInboundMessages +
                                      stats.droppedControlNotifications),
        unsigned(persistentWrites), unsigned(DTPK::getInstance()->persistentStateFailures()),
        watch.getButtonBatteryVoltage(), mac->getDutyCycleLimitPercent());
    button(detailPanel, 12, 189, 216, 39, "Back", closeDetails);
}

void createNetworkPage(lv_obj_t *p)
{
    label(p, 14, 42, 150, "Mobile endpoint");
    roleText = label(p, 14, 63, 149, "", &lv_font_montserrat_12, MINT);
    roleSwitch = toggle(p, 44, settings.endpoint, changeRole);
    radioText = label(p, 14, 89, 215, "", &lv_font_montserrat_14);
    lv_label_set_long_mode(radioText, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(radioText, 70);
    lv_obj_set_style_text_line_space(radioText, 5, 0);
    powerText = label(p, 14, 162, 216, "", &lv_font_montserrat_12, MUTED);
    clockText = label(p, 14, 184, 216, "", &lv_font_montserrat_12, MUTED);
    button(p, 125, 3, 104, 32, "Details  " LV_SYMBOL_RIGHT, showDetails);
    auto *link = label(p, 14, 205, 215, LV_SYMBOL_WIFI "   Wi-Fi hotspot   " LV_SYMBOL_RIGHT, &lv_font_montserrat_12, MINT);
    lv_obj_add_flag(link, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(link, 6);
    lv_obj_add_event_cb(link, [](lv_event_t *) { lv_obj_set_tile_id(tileview,4,0,LV_ANIM_ON); },
                        LV_EVENT_CLICKED,nullptr);
}

void updateHotspot()
{
    const bool on = DTPHotspot::active();
    if (on) lv_obj_add_state(apToggle, LV_STATE_CHECKED);
    else lv_obj_clear_state(apToggle, LV_STATE_CHECKED);
    lv_label_set_text(apName, on ? DTPHotspot::name() : "Share mesh");
    if (on) {
        lv_label_set_text_fmt(apUrl,"http://%s",DTPHotspot::address());
        lv_label_set_text_fmt(apStatus,"%u connected   /   DHCP on",DTPHotspot::clients());
        lv_obj_clear_state(apButton, LV_STATE_DISABLED);
    } else {
        showKey = false;
        if (DTPHotspot::tethered()) {
            lv_label_set_text_fmt(apUrl,"10.77.%u.254",unsigned(NODE_ID));
            lv_label_set_text(apStatus,"USB tether connected");
        } else {
            lv_label_set_text(apUrl,"Local access only");
            lv_label_set_text(apStatus,apFailed ? "Could not start Wi-Fi" : "Connect a phone or laptop");
        }
        lv_obj_add_state(apButton, LV_STATE_DISABLED);
    }
    lv_label_set_text(apKey,showKey ? DTPHotspot::password() : "");
    lv_label_set_text(lv_obj_get_child(apButton,0),showKey ? "Hide password" : "Show password");
}

void changeHotspot(lv_event_t *)
{
    showKey = false;
    apFailed = false;
    if (lv_obj_has_state(apToggle, LV_STATE_CHECKED))
        apFailed = !DTPHotspot::start();
    else DTPHotspot::stop();
    updateHotspot();
}

void createHotspotPage(lv_obj_t *p)
{
    apName=label(p,14,47,150,"", &lv_font_montserrat_16,MINT);
    apToggle=toggle(p,42,false,changeHotspot);
    apStatus=label(p,14,79,216,"",&lv_font_montserrat_12,MUTED);
    apUrl=label(p,14,103,216,"",&lv_font_montserrat_16);
    apKey=label(p,8,131,224,"",&lv_font_montserrat_14,AMBER,LV_TEXT_ALIGN_CENTER);
    apButton=button(p,12,155,216,36,"Show password",[](lv_event_t *) {
        showKey=!showKey;
        updateHotspot();
    });
    label(p,12,200,216,"Off after 5 min without clients",&lv_font_montserrat_12,MUTED,LV_TEXT_ALIGN_CENTER);
    lv_obj_add_event_cb(tileview,[](lv_event_t *) {
        showKey=false;
        updateHotspot();
    },LV_EVENT_VALUE_CHANGED,nullptr);
    updateHotspot();
}

void createSettingsPage(lv_obj_t *p)
{
    label(p, 14, 38, 138, "Brightness");
    brightnessValue = label(p, 163, 38, 63, "", &lv_font_montserrat_14, MINT, LV_TEXT_ALIGN_RIGHT);
    lv_label_set_text_fmt(brightnessValue, "%u%%", settings.brightness);
    brightnessSlider = lv_slider_create(p);
    lv_obj_set_pos(brightnessSlider, 20, 66);
    lv_obj_set_size(brightnessSlider, 200, 8);
    lv_slider_set_range(brightnessSlider, SETTINGS_BRIGHTNESS_MIN, 100);
    lv_slider_set_value(brightnessSlider, settings.brightness, LV_ANIM_OFF);
    lv_obj_add_event_cb(brightnessSlider, onBrightnessChanged, LV_EVENT_VALUE_CHANGED, nullptr);
    label(p, 14, 99, 100, "Screen off");
    timeoutDropdown = dropdown(p, 115, 88, 112, "30 sec\n1 min\n2 min\n5 min\nAlways", onTimeoutChanged);
    lv_dropdown_set_selected(timeoutDropdown, settings.timeoutIndex);
    label(p, 14, 141, 139, "Vibration");
    hapticSwitch = toggle(p, 135, settings.haptic, onHapticChanged);
    auto *sleep = button(p, 12, 173, 216, 33, "Hold for offline sleep", nullptr);
    lv_obj_add_event_cb(sleep, requestDeepSleep, LV_EVENT_LONG_PRESSED, nullptr);
    sleepStatus = label(p, 12, 208, 216, "Wake with side key", &lv_font_montserrat_12, MUTED, LV_TEXT_ALIGN_CENTER);
}

void closeClock()
{
    lv_obj_del_async(editor);
    editor = nullptr;
    refreshNeeded = true;
}

void editField(lv_event_t *event)
{
    const int action = int(intptr_t(lv_event_get_user_data(event)));
    if (action == 0) { closeClock(); return; }
    if (action == 6) {
        editDate.second = 0;
        if (setClock(editDate)) closeClock();
        else lv_label_set_text(editStatus, "RTC write failed");
        return;
    }
    int *values[] = {&editDate.hour,&editDate.minute,&editDate.day,&editDate.month,&editDate.year};
    const int min[] = {0,0,1,1,2001};
    const int max[] = {23,59,editDate.days(),12,2099};
    const int index = abs(action)-1;
    auto &v = *values[index];
    v += action > 0 ? 1 : -1;
    if (v > max[index]) v = min[index];
    if (v < min[index]) v = max[index];
    editDate.day = std::min(editDate.day, editDate.days());
    for (unsigned i = 0; i < 5; ++i)
        lv_label_set_text_fmt(dateFields[i], "%02d", *values[i]);
}

void showClockEditor(lv_event_t *)
{
    if (editor) return;
    editor = lv_obj_create(lv_scr_act());
    surface(editor, BG, 0);
    lv_obj_set_size(editor, 240, 240);
    editDate = clockDate;
    editStatus = label(editor, 10, 10, 220, "Set local time", &lv_font_montserrat_18, MINT);
    const char *names[] = {"Hour","Min","Day","Mon","Year"};
    const int values[] = {editDate.hour,editDate.minute,editDate.day,editDate.month,editDate.year};
    for (int i = 0; i < 5; ++i) {
        const int x = 5 + i*46;
        label(editor,x,39,44,names[i],&lv_font_montserrat_12,MUTED,LV_TEXT_ALIGN_CENTER);
        dateFields[i] = label(editor,x,105,44,"",&lv_font_montserrat_16,TEXT,LV_TEXT_ALIGN_CENTER);
        lv_label_set_text_fmt(dateFields[i], "%02d", values[i]);
        for (int sign : {-1,1}) {
            auto *b = button(editor,x,sign>0 ? 59 : 131,43,38,sign>0 ? "+" : "-",nullptr);
            void *id = reinterpret_cast<void *>(intptr_t(sign*(i+1)));
            lv_obj_add_event_cb(b, editField, LV_EVENT_SHORT_CLICKED, id);
            lv_obj_add_event_cb(b, editField, LV_EVENT_LONG_PRESSED_REPEAT, id);
        }
    }
    button(editor,8,186,108,42,"Cancel",editField);
    auto *save = button(editor,124,186,108,42,"Save",nullptr,true);
    lv_obj_add_event_cb(save,editField,LV_EVENT_CLICKED,reinterpret_cast<void *>(6));
}

void createUi()
{
    auto *disp = lv_disp_get_default();
    lv_disp_set_theme(disp, lv_theme_default_init(disp,lv_color_hex(MINT),
                      lv_color_hex(AMBER),true,&lv_font_montserrat_14));
    tileview = lv_tileview_create(lv_scr_act());
    lv_obj_set_size(tileview, 240, 240);
    lv_obj_set_style_pad_all(tileview, 0, 0);
    lv_obj_set_scrollbar_mode(tileview, LV_SCROLLBAR_MODE_OFF);
    createHomePage(page(0, nullptr));
    createMessagesPage(page(1, "Messages"));
    createMeshPage(page(2, "Routes"));
    createNetworkPage(page(3, "Network"));
    createHotspotPage(page(4, "Wi-Fi hotspot"));
    createSettingsPage(page(5, "Display & power"));
    lv_obj_set_tile_id(tileview, 0, 0, LV_ANIM_OFF);
}


void configureSensors()
{
    watch.configAccelerometer();
    watch.enableAccelerometer();
    watch.enablePedometer();
    watch.configInterrupt();
    watch.enableFeature(SensorBMA423::FEATURE_STEP_CNTR |
                        SensorBMA423::FEATURE_WAKEUP, true);
    // Keep counting in hardware. Only double tap needs an interrupt.
    watch.enableWakeupIRQ();
    watch.attachBMA(onMotionInterrupt);
}

void configurePmu()
{
    watch.clearPMU();
    watch.disableIRQ(XPOWERS_AXP2101_ALL_IRQ);
    watch.enableIRQ(
        XPOWERS_AXP2101_VBUS_INSERT_IRQ |
        XPOWERS_AXP2101_VBUS_REMOVE_IRQ |
        XPOWERS_AXP2101_PKEY_SHORT_IRQ |
        XPOWERS_AXP2101_PKEY_LONG_IRQ |
        XPOWERS_AXP2101_BAT_CHG_DONE_IRQ |
        XPOWERS_AXP2101_BAT_CHG_START_IRQ);
    watch.attachPMU(onPmuInterrupt);
}
} // namespace

bool watchSetup()
{
    if (!watch.begin(nullptr))
    {
        Serial.println("T-Watch hardware initialization failed");
        return false;
    }
    setCpuFrequencyMhz(160);
    loadSettings();
    watch.setBrightness(settings.brightness);
    usbConnected = watch.isVbusIn();

    configurePmu();
    configureSensors();

    if (!MAC::initialize(
            radio, NODE_ID, MACRegion::EU433, RADIO_CHANNEL, RADIO_SF,
            RADIO_BANDWIDTH_KHZ, RADIO_SQUELCH_DB, RADIO_POWER_DBM,
            RADIO_CODING_RATE))
    {
        Serial.printf("MAC initialization failed: %d\n",
                      MAC::getInstance()
                          ? MAC::getInstance()->getLastRadioError()
                          : INT16_MIN);
        return false;
    }
    MAC *mac = MAC::getInstance();
    mac->setDutyCycleLimitPercent(mac->recommendedRegionalDutyCyclePercent());
    DTPKPersistentState savedState;
    if (!loadProtocolState(savedState) ||
        !DTPK::initialize(20, savedState.originSequence, true,
                          persistProtocolState, savedState.feasibility))
    {
        Serial.println("DTProtocol initialization failed");
        return false;
    }

    DTPK::getInstance()->setMobileEndpoint(settings.endpoint);
    if (!beginLvglHelper(false))
        return false;
    uiQueue = xQueueCreate(8, sizeof(UiEvent));
    sendResultQueue = xQueueCreate(1, sizeof(UiEvent));
    if (!uiQueue || !sendResultQueue)
    {
        Serial.println("UI event queue allocation failed");
        return false;
    }
    if (!DTPHotspot::begin(NODE_ID)) Serial.println("Mesh IP unavailable");
    createUi();

    Bluetooth::initialize();
    Bluetooth *bluetooth = Bluetooth::getInstance();
    bluetooth->setDeviceName("DTPK-LoraWatch");
    bluetooth->setDTPKPacketCallback(onDTPKPacket);
    bleReady = bluetooth->setup();
    if (!bleReady)
        postSystemMessage("BLE unavailable; LoRa remains active");

    refreshRoutes(true);
    updateHomeAndDiagnostics();
    lv_disp_trig_activity(nullptr);
    printStatus();
    Serial.printf("Picopod watch node %u ready: EU433 C%u SF%u BW%.0f\n",
                  NODE_ID, RADIO_CHANNEL, RADIO_SF, RADIO_BANDWIDTH_KHZ);
    return true;
}

void watchLoop()
{
    Bluetooth::getInstance()->loop();
    DTPHotspot::tick();
    processPmu();
    processMotion();
    processUiEvents();

    serviceConsole();
    if (deepRequested) enterDeepSleep();
    if (wakeRequested.exchange(false, std::memory_order_acq_rel))
        wakeDisplay();
    const uint32_t now = millis();
    saveSettingsWhenDue(now);
    const uint32_t timeout = SCREEN_TIMEOUTS[settings.timeoutIndex];
    if (displayOn && timeout != UINT32_MAX && lv_disp_get_inactive_time(nullptr) >= timeout)
        turnDisplayOff();
    if (!displayOn) {
        if (!watch.getTouched()) wakeArmed = true;
        else if (wakeArmed && millis() - screenChanged > 250) wakeDisplay();
    }
    if (displayOn && millis() - screenChanged >= 120) {
        if (refreshNeeded || now - lastRouteRefresh >= ROUTE_REFRESH_MS) {
            lastRouteRefresh = now;
            refreshRoutes(false);
        }
        if (refreshNeeded || now - lastSensorRefresh >= SENSOR_REFRESH_MS) {
            lastSensorRefresh = now;
            updateHomeAndDiagnostics();
            refreshNeeded = false;
        }
        ++uiPasses;
        lv_timer_handler();
    }
    delay(displayOn ? 2 : 10);
}
