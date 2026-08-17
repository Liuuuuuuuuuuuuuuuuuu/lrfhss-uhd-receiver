// Minimal conducted-RF diagnostic for LR1121DVK1TCKS + NUCLEO-L476RG.
// Keep at least 40 dB attenuation between the transmitter and the USRP.

#include <Arduino.h>
#include <RadioLib.h>

namespace {

constexpr float kFrequencyMhz = 923.2f;
constexpr int8_t kPowerDbm = -9;
constexpr uint32_t kGapMs = 500;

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

LR1121 radio = new Module(D7, D5, A0, D3);
uint32_t sequence = 0;

}  // namespace

void setup() {
  Serial.begin(115200);
  radio.setRfSwitchTable(kRfSwitchPins, kRfSwitchTable);

  // LoRa BW 125 kHz, SF7, CR 4/5, private sync, XTAL reference.
  int16_t state = radio.begin(
      kFrequencyMhz, 125.0f, 7, 5,
      RADIOLIB_LR11X0_LORA_SYNC_WORD_PRIVATE, kPowerDbm, 8, 0.0f);
  if (state == RADIOLIB_ERR_NONE) {
    // Route through the shield's high-power sub-GHz PA/SMA while retaining
    // the conservative -9 dBm conducted-test power.
    state = radio.setOutputPower(kPowerDbm, true);
  }
  Serial.print("RFTEST init=");
  Serial.print(state);
  Serial.print(" freq_mhz=");
  Serial.print(kFrequencyMhz, 3);
  Serial.print(" power_dbm=");
  Serial.println(kPowerDbm);
}

void loop() {
  char payload[40];
  snprintf(payload, sizeof(payload), "LR1121 RF TEST %lu",
           static_cast<unsigned long>(sequence));
  const int16_t state = radio.transmit(payload);
  Serial.print("RFTEST tx seq=");
  Serial.print(sequence++);
  Serial.print(" code=");
  Serial.println(state);
  delay(kGapMs);
}
