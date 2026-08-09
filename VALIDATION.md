# Validation record

Validated in Ubuntu WSL2 with GCC 15.2, CMake 4.2, FFTW 3.3.10 and UHD 4.9.0.1.

## Decoder regression

`g20.fh200.ch0` at 2.5 MS/s and center frequency 923.2 MHz:

- 10 hops detected
- Header CRC-8: PASS, received/calculated `0xAF`
- sync errors: 0/32
- payload: 32 bytes, CR 5/6, BW code 9, sequence ID `0x13A`
- Payload CRC-16: PASS, received/calculated `0x5094`
- hop sequence: PASS, maximum residual 76.3 Hz
- decoded bytes exactly match the MATLAB result

`g20.fh201.ch1` also passes Header CRC, Payload CRC (`0x0889`) and hop-sequence verification (maximum residual 38.1 Hz).

The companion channels `g20.fh200.ch1` and `g20.fh201.ch0` contain no signal above the configured detector threshold and correctly return `no LR-FHSS-like signal detected`.

## UHD/B210 smoke test

- Device: B210, serial `8000304`
- link: USB 3.0
- firmware/FPGA: 8.0 / 16.0
- register loopback: PASS
- live capture: 5,000,000 complex samples at 2.5 MS/s, 923.2 MHz, RX2, 25 dB
- UHD overflow: none reported
- RF result: no LR-FHSS signal was present in the two-second test window

The receiver hardware and C++ capture path were operational in this smoke test; the conducted LR1121 loop closure was then completed as recorded below.

## Two-board conducted closed loop

The final conducted setup was validated with 30 dB attenuation on both paths:

| LR1121 | Serial port | RF path | B210 input | TX power | Result |
|---|---|---|---|---:|---|
| Board B | `/dev/ttyACM0` | fixed path0 / 30 dB | RF A/RX2, channel 0 | -9 dBm | full decode PASS |
| Board A | `/dev/ttyACM1` | fixed path1 / 20+10 dB | RF B/RX2, channel 1 | -9 dBm | full decode PASS |

Both boards used 923.2 MHz, LR-FHSS BW 1574.2 kHz, CR 5/6, wide/FCC grid and the same known 32-byte payload. B210 RX gain was 0 dB.

- Board B: Header CRC `0xAF` PASS, Payload CRC `0x5094` PASS, sync 0/32 errors, hop-sequence maximum residual 53.4 Hz.
- Board A: Header CRC `0xAF` PASS, Payload CRC `0x5094` PASS, sync 0/32 errors, hop-sequence maximum residual 45.8 Hz.
- Both board status reads ended with `last_operation=tx`, zero IRQ status and zero latched errors.

Successful captures are `closed_loop_board_b.cf32` and `closed_loop_board_a.cf32` in the project directory.

## Board B autonomous continuous-stream milestone

Board B was flashed with `firmware/lr1121_autotx` while kept on its fixed
path0 / 30 dB / RF A RX2 conducted path. Board A retained the protocol 2.0.0
firmware as the rollback/control board.

Firmware readback after reset showed autonomous operation without a host TX
command: board B, session `0xDBFF0919`, monotonically increasing sequence,
zero TX errors and LR1121 driver code 0.

The continuous UHD implementation was then qualified with 3.0 s windows,
1.5 s steps, channel 0, gain 0 dB and
`type=b200,serial=8000304,num_recv_frames=256`.

The final 60 s truth-counted trial is recorded in
`validation/board-b-autotx-60s.json`:

- board TX counter: 32 packets
- receiver: 32 unique packets, sequences 211 through 242
- packet error rate: 0/32 (0%)
- application corruption: 0
- UHD overflow / timeout: 0 / 0
- dropped decode windows: 0
- hop-sequence maximum residual across accepted packets: 38.1 to 99.2 Hz

This is an engineering milestone, not the planned 10,000-packet statistical
qualification. An earlier 60 s run with the UHD default receive-frame count
lost 2/32 packets and reported two overflows; that failure is retained in the
local `outputs/` data and is the reason the validated WSL2 command pins
`num_recv_frames=256`.

The packet-counted pre-qualification soak subsequently transmitted 105 packets
(the first fixed-interval controller overshot its 100-packet target by five)
and received all 105 unique sequences with zero application failures, UHD
overflows, timeouts or decode-queue drops. The controller was then changed to
poll inside the 500 ms gap near its target; a 3-packet boundary test stopped at
exactly 3/3. The soak record is `validation/board-b-autotx-105-packet.json`.

## Dynamic spectral packetizer

A longer fixed-window qualification exposed a receiver-side boundary defect:
five non-tail sequence gaps in the first 962 transmissions all aligned with
`packet burst is truncated`. UHD overflow, board TX errors and application
corruption remained zero. The run was stopped at 963 transmissions rather
than allowing a known slicer defect to contaminate a 10,000-packet result.

The realtime path now detects narrowband spectral activity continuously,
retains 60 ms before burst onset, closes a packet after 200 ms of RF silence,
and retains 60 ms after the last active FFT frame. Fixed 3.0/1.5 s slicing is
no longer the default, but remains available through `--fixed-windows`.

The conducted phase-coverage regression is recorded in
`validation/board-b-packetizer-150.json`:

- board TX counter: exactly 150 packets
- receiver: exactly 150 decode attempts and 150 unique packets
- sequences: 1317 through 1466, no gaps
- packet error rate: 0/150 (0%)
- decode failures / PHY rejects / duplicates: 0 / 0 / 0
- application corruption: 0
- UHD overflow / timeout: 0 / 0
- decode queue drops: 0

This regression exceeds one complete relative phase cycle of the former
1.5-second slicer and directly exercises the boundary condition that caused
the partial qualification failure.

## Board B 10,000-packet conducted qualification

The packet-counted qualification ran from 2026-08-09 13:24:14 UTC to
2026-08-09 18:46:20 UTC on the same path0 / 30 dB / RF A RX2 conducted path.
Board B used autonomous firmware build `7c8973e`; the B210 remained at
923.2 MHz, 2.5 MS/s, channel 0 and 0 dB gain. The curated record is
`validation/board-b-qualification-10000.json`.

- board TX counter: exactly 10,000 packets, sequences 1467 through 11466
- receiver: 10,000 packetizer/decode attempts and 9,998 unique valid packets
- missing sequences: 1973 and 6715 (transmissions 507 and 5249)
- packet success rate: 99.98%; PER: 2/10,000 = 0.02%
- PHY rejects: 2; decoder exceptions: 0
- TX errors / UHD overflow / UHD timeout / decode-queue drops: 0 / 0 / 0 / 0
- duplicates / application failures: 0 / 0
- receiver exit code: 0
- receiver elapsed time: 19,323.5 s (about 5 h 22 min)

The evidence classifies both losses as **PHY validation rejects**, rather than
transmitter, UHD transport, queue-capacity or application-accounting failures.
The board completed every transmission without an error, UHD delivered a
continuous stream without overflow or timeout, the packetizer produced exactly
10,000 work items, and the only two invalid outcomes were the two PHY rejects
that correspond to the two sequence gaps. The nearby accepted windows retain
the normal packet cadence around both gaps.

The exact PHY subcause cannot be recovered from this run. At the time of the
qualification, a rejected `DecodeResult` incremented only the aggregate counter;
it did not log the individual Header CRC, Payload CRC and hop-sequence results,
and no rejected IQ window was retained. Consequently, it would be unsupported
to label either packet specifically as a CRC failure, hopping failure or RF
fade. The timing entries in the curated JSON are explicitly interpolated from
adjacent accepted packets, not measured reject-window timestamps.

After this finding, stream diagnostics were changed so future PHY rejects emit
their three validation flags and received/calculated CRC values to JSONL, and
the bounded trial supplies a failure directory so each rejected IQ window can
be replayed offline. This instrumentation does not alter the 10,000-packet
result above; it closes the identified observability gap for later experiments.

## Board B random-hop / random-gap regression

The next conducted regression used the same path0 / 30 dB / RF A RX2 path,
923.2 MHz center, 2.5 MS/s and 0 dB B210 gain. The transmitter selected a new
pseudorandom LR-FHSS hop sequence for every packet and a pseudorandom RF-silent
gap in the inclusive 300–900 ms range. Payload version 2 carried the selected
hop ID and post-packet gap as end-to-end truth. The curated record is
`validation/board-b-random-hop-gap-200.json`.

The initial pretest sampled the entire 9-bit Header field (0–511) and exposed a
profile constraint: BW code 9 on the FCC grid has Ngrid=62, implemented by six
polynomials with 64 seeds each, so only IDs 0–383 are valid. Values above that
range caused LR1121 `LR_FHSS_BUILD_FRAME` to return RadioLib `-706`. The board
was stopped before receiver qualification, the selection range was corrected,
and the final result below contains no such error.

- board TX counter: exactly 200 packets, sequences 2 through 201
- receiver: 200 decode attempts and 200 unique valid packets
- packet success rate: 100%; PER: 0/200
- 161 unique hop IDs observed; range 5 through 382; no consecutive repeat
- payload/Header hop-ID mismatch: 0
- scheduled gap range observed in payload: 304 through 898 ms; mean 592.715 ms
- TX/config errors / PHY rejects / decoder exceptions: 0 / 0 / 0
- UHD overflow / timeout / decode-queue drops: 0 / 0 / 0
- duplicates / application failures / sequence gaps: 0 / 0 / 0
- receiver exit code: 0
- TX window: 404.220 s; receiver elapsed time: 410.234 s

This verifies that continuous UHD reception, spectral packetization and C++
decoding do not depend on a fixed 500 ms cadence, and that the decoder follows
the per-packet Header hop ID across a broad valid sequence set. It does not by
itself establish LoRaWAN compliance: sync word, CR, occupied hopping bandwidth
and application/MAC format remain the project's generic test profile.

RP002 requires the LR-FHSS channel/hopping sequence to be randomly selected for
each transmission, but does not impose one universal interval between ordinary
new uplinks. LoRaWAN Class A receive timing, retransmission backoff, regional
parameters and local regulation are separate constraints. The 300–900 ms range
is therefore explicitly an irregular-arrival receiver test, not a claimed
LoRaWAN or OTA-compliant transmission schedule.
