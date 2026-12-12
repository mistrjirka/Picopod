#include <Arduino.h>
#include <Preferences.h>
#include <RadioLib.h>
#include <SPI.h>

#include <DTPK.h>
#include <DTPHotspot.h>
#include <DTPKState.h>
#include <bluetooth.h>
#include <mac.h>

#ifndef PICOPOD_NODE_ID
#define PICOPOD_NODE_ID 12
#endif
static_assert(PICOPOD_NODE_ID > 0 && PICOPOD_NODE_ID <= UINT16_MAX,
              "PICOPOD_NODE_ID must be 1..65535");

void serviceHotspot()
{
    static char line[320];
    static unsigned n;
    static uint32_t down;
    static bool handled;
    for (int i = 0; i < 384 && Serial.available(); ++i) {
        int c = Serial.read();
        if (c == '\n') {
            if (n < sizeof(line)) {
                line[n] = 0;
                DTPHotspot::command(line);
            }
            n = 0;
        } else if (c != '\r' && n < sizeof(line)) line[n++] = c;
    }
    if (digitalRead(0)) { down = 0; handled = false; }
    else if (!down) down = millis();
    else if (!handled && millis() - down >= 1500) {
        handled = true;
        DTPHotspot::command(DTPHotspot::active() ? "hotspot off" : "hotspot on");
    }
}
namespace
{
constexpr uint16_t NODE_ID = PICOPOD_NODE_ID;
constexpr int RADIO_CS = 8;
constexpr int RADIO_RESET = 12;
constexpr int RADIO_DIO1 = 14;
constexpr int RADIO_BUSY = 13;
constexpr int RADIO_MISO = 11;
constexpr int RADIO_MOSI = 10;
constexpr int RADIO_SCK = 9;
constexpr float RADIO_TCXO_VOLTAGE = 1.8f;
constexpr uint8_t RADIO_CHANNEL = 2;
constexpr uint8_t RADIO_SF = 8;
constexpr float RADIO_BANDWIDTH_KHZ = 125.0f;
constexpr int8_t RADIO_SQUELCH_DB = 15;
constexpr int8_t RADIO_POWER_DBM = -5;
constexpr uint8_t RADIO_CODING_RATE = 7;
constexpr uint16_t RADIO_PREAMBLE = 8;

SPIClass radioBus(FSPI);
SX1262 radio = new Module(
    RADIO_CS,
    RADIO_DIO1,
    RADIO_RESET,
    RADIO_BUSY,
    radioBus);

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

void receivedDTPKPacket(DTPKPacketGeneric *packet, uint16_t size)
{
    if (!packet || size < sizeof(DTPKPacketGeneric))
        return;

    const size_t payloadSize = size - sizeof(DTPKPacketGeneric);
    Serial.printf(
        "DTPK message from %u (%u bytes): ",
        packet->originalSender,
        static_cast<unsigned>(payloadSize));
    for (size_t index = 0; index < payloadSize; ++index)
    {
        const char value = static_cast<char>(packet->data[index]);
        Serial.print(value >= 32 && value < 127 ? value : '.');
    }
    Serial.println();
}

bool initializeRadio()
{
    // Heltec revisions are normally populated with a DIO3-powered 1.8 V TCXO.
    // Retry with an externally powered XTAL setting as a safe board-revision
    // fallback instead of hanging forever on a single assumption.
    constexpr float oscillatorModes[] = {RADIO_TCXO_VOLTAGE, 0.0f};
    int16_t lastError = RADIOLIB_ERR_NONE;
    for (float tcxoVoltage : oscillatorModes)
    {
        for (uint8_t attempt = 0; attempt < 2; ++attempt)
        {
            lastError = radio.begin(
                433.425f,
                RADIO_BANDWIDTH_KHZ,
                RADIO_SF,
                RADIO_CODING_RATE,
                RADIOLIB_SX126X_SYNC_WORD_PRIVATE,
                RADIO_POWER_DBM,
                RADIO_PREAMBLE,
                tcxoVoltage,
                false);
            if (lastError == RADIOLIB_ERR_NONE)
            {
                Serial.printf("SX1262 ready (TCXO %.1f V)\n", tcxoVoltage);
                return true;
            }
            Serial.printf(
                "SX1262 start failed: error=%d tcxo=%.1f attempt=%u\n",
                lastError, tcxoVoltage, attempt + 1u);
            delay(150);
        }
    }
    return false;
}

[[noreturn]] void restartAfterFatal(const char *reason)
{
    Serial.println(reason);
    Serial.println("Restarting in 5 seconds");
    Serial.flush();
    delay(5000);
    ESP.restart();
    while (true)
        delay(1000);
}
} // namespace

void setup()
{
    Serial.begin(115200);
    delay(500);

    // Wireless Stick Lite V3 wiring: SCK9/MISO11/MOSI10, NSS8, RST12,
    // DIO1 14, BUSY13. DIO2 controls the on-board RF switch and DIO3 the
    // 1.8 V TCXO through RadioLib's SX1262 initialization.
    radioBus.begin(RADIO_SCK, RADIO_MISO, RADIO_MOSI, RADIO_CS);
    if (!initializeRadio())
        restartAfterFatal("SX1262 initialization failed");

    if (!MAC::initialize(
        radio,
        NODE_ID,
        MACRegion::EU433,
        RADIO_CHANNEL,
        RADIO_SF,
        RADIO_BANDWIDTH_KHZ,
        RADIO_SQUELCH_DB,
        RADIO_POWER_DBM,
        RADIO_CODING_RATE))
        restartAfterFatal("MAC initialization failed");
    MAC::getInstance()->setDutyCycleLimitPercent(MAC::getInstance()->recommendedRegionalDutyCyclePercent());
    DTPKPersistentState savedState;
    if (!loadProtocolState(savedState) ||
        !DTPK::initialize(20, savedState.originSequence, false,
                          persistProtocolState, savedState.feasibility))
        restartAfterFatal("DTProtocol initialization failed");

    DTPHotspot::begin(NODE_ID);
    pinMode(0, INPUT_PULLUP);
    Bluetooth::initialize();
    Bluetooth *bluetooth = Bluetooth::getInstance();
    bluetooth->setDeviceName("DTPK-StickLiteV3");
    bluetooth->setDTPKPacketCallback(receivedDTPKPacket);
    if (!bluetooth->setup())
        Serial.println("BLE initialization failed");

    Serial.printf("DTPK v4 node %u ready on EU433\n", NODE_ID);
}

void loop()
{
    Bluetooth::getInstance()->loop();
    DTPHotspot::tick();
    serviceHotspot();

    static uint32_t lastPrint = 0;
    const uint32_t now = millis();
    if (static_cast<uint32_t>(now - lastPrint) >= 5000u)
    {
        lastPrint = now;
        const std::vector<NeighborRecord> neighbors =
            DTPK::getInstance()->getNeighbours();
        MAC *mac = MAC::getInstance();
        const BluetoothDiagnostics bleDiagnostics =
            Bluetooth::getInstance()->getDiagnostics();
        Serial.printf(
            "Routes: %u  radio=%s error=%d  BLE=%s MTU=%u drops=%lu/%lu/%lu state=%lu/%lu\n",
            static_cast<unsigned>(neighbors.size()),
            mac && mac->isReady() ? "ready" : "fault",
            mac ? mac->getLastRadioError() : INT16_MIN,
            Bluetooth::getInstance()->deviceIsConnected()
                ? "connected"
                : "advertising",
            Bluetooth::getInstance()->negotiatedMtu(),
            static_cast<unsigned long>(bleDiagnostics.droppedWrites),
            static_cast<unsigned long>(bleDiagnostics.droppedInboundMessages),
            static_cast<unsigned long>(bleDiagnostics.droppedControlNotifications),
            static_cast<unsigned long>(persistentWrites),
            static_cast<unsigned long>(DTPK::getInstance()->persistentStateFailures()));
        for (const NeighborRecord &neighbor : neighbors)
        {
            Serial.printf(
                "  destination=%u next=%u distance=%u\n",
                neighbor.id,
                neighbor.from,
                neighbor.distance);
        }
    }
    delay(1);
}
