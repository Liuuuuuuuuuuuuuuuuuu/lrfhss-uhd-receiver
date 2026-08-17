# Autonomous transmitter firmware

Target hardware is the two validated Semtech LR1121DVK1TCKS shields on
NUCLEO-L476RG. Both boards use the same source and differ only by the compile
definition `AUTOTX_BOARD_ID`.

Dependencies are pinned to the versions used on the bench:

- Arduino CLI 1.5.1
- STM32 Arduino core 2.12.0
- RadioLib 7.6.0

Build both images:

```bash
bash scripts/build_autotx_firmware.sh
bash scripts/build_autotx_firmware.sh fixed-hp
bash scripts/build_autotx_firmware.sh random
bash scripts/build_autotx_firmware.sh random-250
bash scripts/build_autotx_firmware.sh random-150
bash scripts/build_autotx_firmware.sh random-120
bash scripts/build_autotx_firmware.sh random-90
bash scripts/build_autotx_firmware.sh random-60
bash scripts/build_autotx_firmware.sh rp002-cr13
bash scripts/build_autotx_firmware.sh rp002-cr23
```

The script writes board-specific binaries under `build/firmware-A` and
`build/firmware-B` for the fixed 500 ms / hop `0x13A` baseline, and under
`build/firmware-fixed-hp-A` / `build/firmware-fixed-hp-B` for the same waveform
routed through the shield's high-power sub-GHz PA/SMA while retaining the
configured output power. Use `fixed-hp` only when the conducted cable is
physically connected to that SMA; the default `fixed` profile preserves the
validated low-power PA path. The script writes
`build/firmware-random-A` / `build/firmware-random-B` for per-packet random
hop IDs and 300–900 ms random gaps. The `random-250`, `random-220`,
`random-180`, `random-150`, `random-120`, `random-90` and `random-60` profiles are controlled packetizer-boundary
sweeps. Build tags include `_dirty` when the source
tree has uncommitted changes. The conducted mapping is:

The two `rp002-*` images use sync `0x2C0F7995`, FCC-grid BW code 8
(1523.4 kHz), per-transmission random hop IDs and 300–900 ms gaps.
`rp002-cr13` pairs CR 1/3 with three Headers; `rp002-cr23` pairs CR 2/3
with two Headers. At the bench center frequency of 923.2 MHz these are
RP002 waveform tests, not an AS923 regional-compliance claim.

- Board B `/dev/ttyACM0` -> path0 / 30 dB -> RF A/RX2, UHD channel 0
- Board A `/dev/ttyACM1` -> path1 / 20+10 dB -> RF B/RX2, UHD channel 1

The validated ST-Link identities are:

- Board B: `066CFF3031454D3043073845`
- Board A: `0670FF3234584D3043215150`

USB enumeration can change after reconnect. To prevent writing the wrong
board, the flash helper refuses to run unless exactly one ST-Link is attached
to WSL2 and its hardware serial matches the requested identity. Temporarily
detach the other board with `usbipd`, then run:

```bash
bash scripts/flash_autotx_firmware.sh B
bash scripts/flash_autotx_firmware.sh B fixed-hp
bash scripts/flash_autotx_firmware.sh B random
bash scripts/flash_autotx_firmware.sh B random-250
bash scripts/flash_autotx_firmware.sh B random-150
bash scripts/flash_autotx_firmware.sh B rp002-cr13
bash scripts/flash_autotx_firmware.sh B rp002-cr23
```

Reattach the control board after flashing. The firmware starts transmitting
three seconds after reset at 923.2 MHz and -9 dBm, so the 30 dB conducted
attenuation must remain connected throughout upload/reboot.

Serial is optional after boot. Commands `START`, `STOP`, `STATUS`, and `PING`
are accepted at 115200 baud between transmissions.

The diagnostic helper refuses a manual `START` or `STOP` while the PID recorded
for a bounded qualification is active. This prevents an operator command from
silently contaminating a packet-counted run. Use `--force` only for an
intentional intervention; the intervention and pause must then be recorded with
the experiment.
