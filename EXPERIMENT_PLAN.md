# LR-FHSS closed-loop experiment plan

This plan separates receiver bring-up, controlled conducted limits, LEO-like
impairments, over-the-air validation and multi-user work. A later phase is not
promoted merely because a small sample passed; each phase has an explicit gate
and retains negative results.

## Evidence and safety rules

- Keep 30 dB conducted attenuation in place at -9 dBm TX power.
- Use Board B on path0 / RF A RX2 for single-transmitter qualification.
- Stop the board before changing firmware or receiver configuration.
- Read board-side `tx_ok` before and after every bounded trial. Packet truth is
  the counter difference and sequence interval, not receiver output alone.
- Record firmware build tag and binary SHA-256, receiver commit, session,
  sequence range, packetizer parameters, actual gap distribution and all error
  counters.
- A trial passes only if TX errors, UHD overflow/timeouts, decode-queue drops,
  missing sequences, duplicates, PHY rejects and application failures are all
  zero, unless the experiment explicitly varies link quality.
- Preserve failed IQ before changing the causal variable. Change one variable
  for the confirming A/B run.
- Do not move to antennas, combine RF paths or transmit both boards into one
  input without a separate physical setup review.

## Phase A — continuous single-user throughput boundary

The transmitter delay begins only after the LR1121 blocking transmit call
returns. It is therefore an inter-packet RF-silent wait, not the complete
packet period. Packet airtime remains approximately 1.44 s for the current
32-byte generic CR 5/6 profile.

| Stage | Random gap | Packetizer end silence | Short gate | Promotion gate |
|---|---:|---:|---:|---:|
| A0 | 150–300 ms | 120 ms | already 100/100 | 1,000 packets |
| A1 | 120–240 ms | 90 ms | 200 packets | 1,000 packets if clean |
| A2 | 90–180 ms | 60 ms | 200 packets | 1,000 packets if clean |
| A3 | 60–150 ms | 35 ms | 200 packets | 1,000 packets if clean |

At each failure, classify whether the assembler merged packets, split one
packet, missed detector activity, produced a valid PHY packet with application
damage, or lost samples before decode. Do not continue to a smaller gap until a
single-variable confirmation explains the failure.

After the smallest clean short gate is found, run a long qualification. Start
with 1,000 packets; promote to 10,000 only when the shorter run has zero system
errors and sufficient disk space for worst-case failure retention.

## Phase B — frequency and LEO-like dynamics

These tests remain conducted and use the stable Phase A cadence.

1. Static carrier-offset sweep in both directions to map acquisition and
   demodulation margin independently of packet loss.
2. Deterministic packet-to-packet frequency ramp that emulates a satellite pass
   crossing zero Doppler. Payload truth records the commanded offset.
3. Add controlled within-packet linear frequency drift in the SDR impairment
   path, then compare an uncompensated decoder with a known-rate derotation.
4. Sweep drift rate and initial offset separately. Report the largest region
   with complete Header CRC, Payload CRC and hop-sequence validation.

The common-offset removal already present in hop-sequence validation must not
be mistaken for Doppler compensation: acquisition, GMSK demodulation and
time-varying drift require separate evidence.

## Phase C — link margin and robustness

- Parameterize LR1121 TX power and perform a conducted power sweep.
- At each point record packet success, PHY reject subtype, Header metric,
  residual CFO and hop residual rather than only PER.
- Repeat selected points with additional known attenuation when hardware is
  available. B210 gain is a receiver setting and is not a substitute for a
  calibrated path-loss sweep.
- Use enough packets near the transition region to attach confidence intervals
  to PER.

## Phase D — antenna over-the-air validation

Replace coax paths only after checking frequency authorization, TX power,
antenna separation and local regulatory constraints. Begin with one board,
short bounded trials and the same payload truth. Compare conducted and OTA
results using identical receiver commits and packet profiles.

## Phase E — multi-user reception

First run two independent boards without temporal overlap to validate identity
and accounting. Then introduce controlled partial and full overlap. The current
single spectral burst buffer cannot separate simultaneous users; candidates
include time-frequency track association, Header candidate clustering and
successive interference cancellation. A two-channel B210 test is useful for
development but is not equivalent to two transmitters combined at one RF
input, so both configurations must be labeled precisely.

## Publication-quality reporting

For every plotted point retain the exact manifest, source commit, firmware hash
and raw failure evidence. Report denominators and confidence intervals, include
negative results, distinguish generic LR-FHSS PHY testing from LoRaWAN-compliant
profiles, and never interpret a conducted receiver-boundary result as an OTA or
satellite-channel result.
