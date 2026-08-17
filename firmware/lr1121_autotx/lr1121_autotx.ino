// Autonomous LR-FHSS transmitter for the validated LR1121DVK1TCKS + NUCLEO-L476RG.
//
// USB/serial is optional: after power-on this firmware configures LR1121 and
// continuously sends uniquely verifiable 32-byte packets. Serial commands
// START, STOP and STATUS are handled between blocking transmissions.

#include <Arduino.h>
#include <EEPROM.h>
#include <IWatchdog.h>
#include <RadioLib.h>
#include "stm32l4xx_hal.h"

#ifndef AUTOTX_BOARD_ID
#error "Build with -DAUTOTX_BOARD_ID=A or B"
#endif

#define AUTOTX_STRINGIFY_INNER(x) #x
#define AUTOTX_STRINGIFY(x) AUTOTX_STRINGIFY_INNER(x)

#ifndef AUTOTX_FREQUENCY_MHZ
#define AUTOTX_FREQUENCY_MHZ 923.2f
#endif
#ifndef AUTOTX_POWER_DBM
#define AUTOTX_POWER_DBM -9
#endif
#ifndef AUTOTX_FORCE_HIGH_POWER_PA
#define AUTOTX_FORCE_HIGH_POWER_PA 0
#endif
#ifndef AUTOTX_START_DELAY_MS
#define AUTOTX_START_DELAY_MS 3000UL
#endif
#ifndef AUTOTX_GAP_MIN_MS
#define AUTOTX_GAP_MIN_MS 500UL
#endif
#ifndef AUTOTX_GAP_MAX_MS
#define AUTOTX_GAP_MAX_MS AUTOTX_GAP_MIN_MS
#endif
#ifndef AUTOTX_RANDOM_HOP
#define AUTOTX_RANDOM_HOP 0
#endif
#ifndef AUTOTX_HOP_SEQUENCE
#define AUTOTX_HOP_SEQUENCE 0x13A
#endif
#ifndef AUTOTX_BUILD_TAG
#define AUTOTX_BUILD_TAG local
#endif
#ifndef AUTOTX_PHY_PROFILE
#define AUTOTX_PHY_PROFILE 0
#endif

#define AUTOTX_PHY_LEGACY 0
#define AUTOTX_PHY_RP002_CR13 1
#define AUTOTX_PHY_RP002_CR23 2

namespace {

constexpr uint32_t kBootMagic = 0x4C464253UL;  // LFBS
constexpr uint32_t kBootCheckXor = 0xA53C91E7UL;
constexpr size_t kPayloadSize = 32;
constexpr char kBoardId = AUTOTX_STRINGIFY(AUTOTX_BOARD_ID)[0];
#if AUTOTX_PHY_PROFILE == AUTOTX_PHY_LEGACY
constexpr char kPhyName[] = "legacy-cr56";
constexpr uint8_t kBandwidth = RADIOLIB_LRXXXX_LR_FHSS_BW_1574_2;
constexpr uint8_t kCodingRate = RADIOLIB_LRXXXX_LR_FHSS_CR_5_6;
constexpr uint8_t kHeaderCount = 3;
constexpr uint8_t kSyncWord[] = {0x12, 0xAD, 0x10, 0x1B};
#elif AUTOTX_PHY_PROFILE == AUTOTX_PHY_RP002_CR13
constexpr char kPhyName[] = "rp002-cr13";
constexpr uint8_t kBandwidth = RADIOLIB_LRXXXX_LR_FHSS_BW_1523_4;
constexpr uint8_t kCodingRate = RADIOLIB_LRXXXX_LR_FHSS_CR_1_3;
constexpr uint8_t kHeaderCount = 3;
constexpr uint8_t kSyncWord[] = {0x2C, 0x0F, 0x79, 0x95};
#elif AUTOTX_PHY_PROFILE == AUTOTX_PHY_RP002_CR23
constexpr char kPhyName[] = "rp002-cr23";
constexpr uint8_t kBandwidth = RADIOLIB_LRXXXX_LR_FHSS_BW_1523_4;
constexpr uint8_t kCodingRate = RADIOLIB_LRXXXX_LR_FHSS_CR_2_3;
constexpr uint8_t kHeaderCount = 2;
constexpr uint8_t kSyncWord[] = {0x2C, 0x0F, 0x79, 0x95};
#else
#error "AUTOTX_PHY_PROFILE must be 0 (legacy), 1 (RP002 CR1/3), or 2 (RP002 CR2/3)"
#endif
// BW 1574.2/Ngrid=62 and BW 1523.4/Ngrid=60 both use six
// 6-bit polynomials: 6 * 64 valid sequence IDs.
constexpr uint16_t kHopSequenceCount = 6U * 64U;
static_assert(AUTOTX_GAP_MIN_MS <= AUTOTX_GAP_MAX_MS,
              "AUTOTX_GAP_MIN_MS must not exceed AUTOTX_GAP_MAX_MS");
static_assert(AUTOTX_GAP_MAX_MS <= 0xFFFFUL,
              "AUTOTX_GAP_MAX_MS must fit the payload metadata field");
static_assert(AUTOTX_HOP_SEQUENCE < kHopSequenceCount,
              "AUTOTX_HOP_SEQUENCE is invalid for the selected FCC-grid profile");

constexpr uint32_t kRfSwitchPins[] = {
    RADIOLIB_LR11X0_DIO5, RADIOLIB_LR11X0_DIO6,
    RADIOLIB_NC, RADIOLIB_NC, RADIOLIB_NC};
const Module::RfSwitchMode_t kRfSwitchTable[] = {
    {LR11x0::MODE_STBY,  {LOW,  LOW}},
    {LR11x0::MODE_RX,    {HIGH, LOW}},
    {LR11x0::MODE_TX,    {HIGH, HIGH}},
    {LR11x0::MODE_TX_HP, {LOW,  HIGH}},
    {LR11x0::MODE_TX_HF, {LOW,  LOW}},
    {LR11x0::MODE_GNSS,  {LOW,  LOW}},
    {LR11x0::MODE_WIFI,  {LOW,  LOW}},
    END_OF_MODE_TABLE,
};

// Verified shield-to-Nucleo pin map: NSS D7, IRQ D5, RESET A0, BUSY D3.
LR1121 radio = new Module(D7, D5, A0, D3);

struct BootRecord {
  uint32_t magic;
  uint32_t count;
  uint32_t check;
};

uint32_t g_sessionId = 0;
uint32_t g_sequence = 0;
uint32_t g_txOk = 0;
uint32_t g_txErrors = 0;
uint32_t g_nextTxMs = AUTOTX_START_DELAY_MS;
int16_t g_lastRadioCode = 0;
int16_t g_lastConfigCode = 0;
int16_t g_lastTransmitCode = 0;
uint16_t g_lastHopSequence = AUTOTX_HOP_SEQUENCE;
uint32_t g_nextGapMs = AUTOTX_GAP_MIN_MS;
bool g_enabled = true;
char g_command[32];
size_t g_commandLength = 0;

void putU32(uint8_t* out, size_t offset, uint32_t value) {
  out[offset] = static_cast<uint8_t>(value >> 24U);
  out[offset + 1] = static_cast<uint8_t>(value >> 16U);
  out[offset + 2] = static_cast<uint8_t>(value >> 8U);
  out[offset + 3] = static_cast<uint8_t>(value);
}

void putU16(uint8_t* out, size_t offset, uint16_t value) {
  out[offset] = static_cast<uint8_t>(value >> 8U);
  out[offset + 1] = static_cast<uint8_t>(value);
}

uint32_t crc32c(const uint8_t* data, size_t length) {
  uint32_t crc = 0xFFFFFFFFUL;
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      const uint32_t mask = 0UL - (crc & 1UL);
      crc = (crc >> 1U) ^ (0x82F63B78UL & mask);
    }
  }
  return ~crc;
}

uint32_t mix32(uint32_t value) {
  value ^= value >> 16U;
  value *= 0x7FEB352DUL;
  value ^= value >> 15U;
  value *= 0x846CA68BUL;
  value ^= value >> 16U;
  return value;
}

uint32_t nextPrbs(uint32_t& state) {
  if (state == 0) state = 0x6D2B79F5UL;
  state ^= state << 13U;
  state ^= state >> 17U;
  state ^= state << 5U;
  return state;
}

uint16_t hopSequenceFor(uint32_t sequence) {
#if AUTOTX_RANDOM_HOP
  const uint32_t keyed = g_sessionId ^ (sequence * 0x9E3779B9UL) ^
                         (static_cast<uint32_t>(static_cast<uint8_t>(kBoardId)) << 24U) ^
                         0x484F5053UL;  // HOPS
  return static_cast<uint16_t>(mix32(keyed) % kHopSequenceCount);
#else
  (void)sequence;
  return AUTOTX_HOP_SEQUENCE;
#endif
}

uint32_t gapFor(uint32_t sequence) {
  constexpr uint32_t span = AUTOTX_GAP_MAX_MS - AUTOTX_GAP_MIN_MS + 1UL;
  if (span == 1UL) return AUTOTX_GAP_MIN_MS;
  const uint32_t keyed = g_sessionId ^ (sequence * 0x85EBCA6BUL) ^
                         (static_cast<uint32_t>(static_cast<uint8_t>(kBoardId)) << 16U) ^
                         0x47415053UL;  // GAPS
  return AUTOTX_GAP_MIN_MS + (mix32(keyed) % span);
}

void buildPayload(uint8_t* payload, uint32_t sequence, uint32_t tickMs,
                  uint16_t hopSequence, uint16_t gapAfterMs) {
  memset(payload, 0, kPayloadSize);
  payload[0] = 'L';
  payload[1] = 'F';
  payload[2] = 2;
  payload[3] = static_cast<uint8_t>(kBoardId);
  putU32(payload, 4, g_sessionId);
  putU32(payload, 8, sequence);
  putU32(payload, 12, tickMs);
  putU16(payload, 16, hopSequence);
  putU16(payload, 18, gapAfterMs);
  uint32_t state = g_sessionId ^ (sequence * 0x9E3779B9UL) ^
                   (static_cast<uint32_t>(static_cast<uint8_t>(kBoardId)) << 24U);
  for (size_t offset = 20; offset < 28; offset += 4) {
    putU32(payload, offset, nextPrbs(state));
  }
  putU32(payload, 28, crc32c(payload, 28));
}

uint32_t beginSession() {
  BootRecord record{};
  EEPROM.get(0, record);
  if (record.magic != kBootMagic ||
      record.check != (record.magic ^ record.count ^ kBootCheckXor)) {
    record.magic = kBootMagic;
    record.count = 0;
  }
  ++record.count;
  record.check = record.magic ^ record.count ^ kBootCheckXor;
  EEPROM.put(0, record);  // one emulated-EEPROM update per boot, never per packet

  const uint32_t uid = HAL_GetUIDw0() ^ mix32(HAL_GetUIDw1()) ^ mix32(HAL_GetUIDw2());
  return mix32(uid ^ record.count ^ (static_cast<uint32_t>(kBoardId) << 24U));
}

void printStatus() {
  Serial.print("AUTOTX board=");
  Serial.print(kBoardId);
  Serial.print(" build=");
  Serial.print(AUTOTX_STRINGIFY(AUTOTX_BUILD_TAG));
  Serial.print(" enabled=");
  Serial.print(g_enabled ? 1 : 0);
  Serial.print(" session=0x");
  Serial.print(g_sessionId, HEX);
  Serial.print(" next_seq=");
  Serial.print(g_sequence);
  Serial.print(" tx_ok=");
  Serial.print(g_txOk);
  Serial.print(" tx_errors=");
  Serial.print(g_txErrors);
  Serial.print(" last_radio=");
  Serial.print(g_lastRadioCode);
  Serial.print(" random_hop=");
  Serial.print(AUTOTX_RANDOM_HOP ? 1 : 0);
  Serial.print(" gap_min_ms=");
  Serial.print(AUTOTX_GAP_MIN_MS);
  Serial.print(" gap_max_ms=");
  Serial.print(AUTOTX_GAP_MAX_MS);
  Serial.print(" last_hop=");
  Serial.print(g_lastHopSequence);
  Serial.print(" next_gap_ms=");
  Serial.print(g_nextGapMs);
  Serial.print(" last_config=");
  Serial.print(g_lastConfigCode);
  Serial.print(" last_tx=");
  Serial.print(g_lastTransmitCode);
  Serial.print(" phy=");
  Serial.print(kPhyName);
  Serial.print(" sync=0x");
  for (size_t i = 0; i < sizeof(kSyncWord); ++i) {
    if (kSyncWord[i] < 0x10) Serial.print('0');
    Serial.print(kSyncWord[i], HEX);
  }
  Serial.print(" cr=");
  Serial.print(kCodingRate);
  Serial.print(" headers=");
  Serial.print(kHeaderCount);
  Serial.print(" bw=");
  Serial.println(kBandwidth);
}

void handleCommand(const char* command) {
  if (strcmp(command, "START") == 0) {
    g_enabled = true;
    g_nextTxMs = millis();
    Serial.println("OK START");
  } else if (strcmp(command, "STOP") == 0) {
    g_enabled = false;
    Serial.println("OK STOP");
  } else if (strcmp(command, "STATUS") == 0 || strcmp(command, "STATUS?") == 0) {
    printStatus();
  } else if (strcmp(command, "PING") == 0) {
    Serial.println("OK PING");
  } else if (*command != '\0') {
    Serial.println("ERR commands=START,STOP,STATUS,PING");
  }
}

void pollSerial() {
  while (Serial.available()) {
    const char c = static_cast<char>(Serial.read());
    if (c == '\r' || c == '\n') {
      if (g_commandLength != 0) {
        g_command[g_commandLength] = '\0';
        handleCommand(g_command);
        g_commandLength = 0;
      }
    } else if (g_commandLength + 1 < sizeof(g_command)) {
      g_command[g_commandLength++] = c;
    }
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
  g_sessionId = beginSession();
  radio.setRfSwitchTable(kRfSwitchPins, kRfSwitchTable);
  g_lastRadioCode = radio.beginLRFHSS(
      AUTOTX_FREQUENCY_MHZ,
      kBandwidth,
      kCodingRate,
      false,
      AUTOTX_POWER_DBM,
      0.0f);  // E655V01A uses an XTAL, not a TCXO.

  if (g_lastRadioCode == RADIOLIB_ERR_NONE) {
    // RadioLib initializes LR-FHSS with its historical test sync word.
    // Override it explicitly for RP002 profiles (and explicitly restate it for
    // the legacy profile) so the actual on-air value is part of this source.
    uint8_t syncWord[sizeof(kSyncWord)];
    memcpy(syncWord, kSyncWord, sizeof(kSyncWord));
    g_lastRadioCode = radio.setSyncWord(syncWord, sizeof(syncWord));
  }

  if (g_lastRadioCode == RADIOLIB_ERR_NONE && AUTOTX_FORCE_HIGH_POWER_PA) {
    // The conducted bench cable is connected to the shield's high-power
    // sub-GHz SMA. Keep the conservative -9 dBm level while selecting that PA.
    g_lastRadioCode = radio.setOutputPower(AUTOTX_POWER_DBM, true);
  }

  if (g_lastRadioCode != RADIOLIB_ERR_NONE) {
    g_enabled = false;
    Serial.print("AUTOTX INIT ERROR ");
    Serial.println(g_lastRadioCode);
  } else {
    printStatus();
  }
  IWatchdog.begin(10000000UL);
  g_nextTxMs = millis() + AUTOTX_START_DELAY_MS;
}

void loop() {
  pollSerial();
  IWatchdog.reload();
  if (!g_enabled || static_cast<int32_t>(millis() - g_nextTxMs) < 0) return;

  uint8_t payload[kPayloadSize];
  const uint32_t sequence = g_sequence;
  g_lastHopSequence = hopSequenceFor(sequence);
  g_nextGapMs = gapFor(sequence);
  buildPayload(payload, sequence, millis(), g_lastHopSequence,
               static_cast<uint16_t>(g_nextGapMs));
  g_lastConfigCode = radio.setLrFhssConfig(
      kBandwidth, kCodingRate, kHeaderCount, g_lastHopSequence);
  if (g_lastConfigCode == RADIOLIB_ERR_NONE) {
    g_lastTransmitCode = radio.transmit(payload, sizeof(payload));
  } else {
    g_lastTransmitCode = RADIOLIB_ERR_NONE;
  }
  g_lastRadioCode = g_lastConfigCode != RADIOLIB_ERR_NONE
      ? g_lastConfigCode : g_lastTransmitCode;
  if (g_lastRadioCode == RADIOLIB_ERR_NONE) {
    ++g_txOk;
    ++g_sequence;
    Serial.print("TXDONE seq=");
    Serial.print(sequence);
    Serial.print(" hop=");
    Serial.print(g_lastHopSequence);
    Serial.print(" gap_ms=");
    Serial.println(g_nextGapMs);
  } else {
    ++g_txErrors;
    Serial.print("TXERR stage=");
    Serial.print(g_lastConfigCode == RADIOLIB_ERR_NONE ? "transmit" : "config");
    Serial.print(" code=");
    Serial.println(g_lastRadioCode);
  }
  g_nextTxMs = millis() + g_nextGapMs;
  IWatchdog.reload();
}
