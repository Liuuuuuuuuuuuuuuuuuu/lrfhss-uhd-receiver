# Blind multi-user LR-FHSS / Direct-to-LEO IoT experiment plan

The historical single-user closed loop is now the calibrated foundation rather
than the research endpoint. This plan separates receiver qualification,
multi-user discovery/association, LEO-like dynamics, contact-window goodput and
hardware evidence. A later phase is not promoted merely because a small sample
passed; each phase has an explicit gate and retains negative results. The
research thesis and publication boundary are defined in `RESEARCH_DIRECTION.md`.

## Evidence and safety rules

- Keep 30 dB conducted attenuation in place at -9 dBm TX power.
- Use Board B on path0 / RF A RX2 for single-transmitter qualification.
- Stop the board before changing firmware or receiver configuration.
- Read board-side `tx_ok` before and after every bounded trial. Packet truth is
  the counter difference and sequence interval, not receiver output alone.
- Record firmware build tag and binary SHA-256, receiver commit, session,
  sequence range, packetizer parameters, actual gap distribution and all error
  counters.
- Require a manifest-v2 clean-worktree flag and receiver-binary SHA-256 for new
  promotion runs. A dirty run may be diagnostic evidence but is not a final
  publication point.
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

Phase A status (2026-08-10): A0–A3 short gates are complete. The A3 10,000-
packet run used 512 receive frames and produced exactly 10,000 decode jobs with
zero transport, queue or transmitter error. Its primary decoder accepted 9,998;
the two retained payload-CRC rejects were localized to single-fragment timing
choices and recovered offline by the bounded timing-list decoder. A fresh live
1,000-packet regression then passed 1,000/1,000 and exercised one online timing
recovery with independent application validation. Phase A is frozen; the
original 9,998/10,000 result remains the reported as-run denominator.

## Phase B — frequency and LEO-like dynamics

These tests remain conducted and use the stable Phase A cadence.

1. **B0 offline impairment harness.** Preserve an accepted cf32 capture and add
   deterministic complex rotation in chunks, recording input/output SHA-256,
   initial offset, drift rate and amplitude. A zero-impairment output must be
   bit-exact before the harness is promoted.
2. **B1 static CFO sweep.** Test 0, ±5, ±10, ±20, ±25, ±30 and ±40 kHz on the
   same IQ. Use both signs and keep the same noise realization. Report hop
   detection, Header CRC, Payload CRC, application bytes and estimated common
   offset separately. The ±25 kHz neighborhood covers the approximate maximum
   first-order Doppler magnitude of a 923 MHz LEO link; wider points measure
   implementation margin rather than a specific orbit.
3. **B2 within-packet drift sweep.** Apply linear rates 0, ±100, ±300, ±600 and
   ±1,000 Hz/s with zero initial offset, then repeat selected rates at ±25 kHz.
   Compare the current per-hop residual-CFO correction with a known-rate
   derotation. Promote only after at least 100 independently captured packets
   at each boundary point; repeated transformations of one packet characterize
   algorithm behavior but are not an independent PER sample.
4. **B3 pass trajectory replay.** Generate a time-indexed offset trajectory
   from explicit altitude, closest approach and relative velocity, cross zero
   Doppler once, and apply it continuously across multiple packets. Record the
   commanded value at each packet start and the receiver estimate. Keep channel
   dynamics separate from traffic scheduling in this first run.
5. **B4 short-window scheduler.** Replay 30, 60 and 120 s visibility windows
   using the measured 1.44 s airtime and A3 gap distribution. Compare immediate
   continuous scheduling, guard-aware scheduling and bounded retransmission;
   score delivered unique application bytes before window close, not packets
   merely started before the deadline.
6. **B5 live conducted CFO confirmation.** Without changing cabling, offset the
   B210 center frequency at selected B1 pass/fail points and run bounded packet
   counts. Label this as receiver mistuning, not true time-varying Doppler. It
   confirms that the offline complex rotation did not hide a UHD/front-end
   acquisition limitation.

The common-offset removal already present in hop-sequence validation must not
be mistaken for Doppler compensation: acquisition, GMSK demodulation and
time-varying drift require separate evidence.

Freeze the exact impairment formula and phase convention before collecting a
waterfall. Do not tune thresholds on a point and then report that same point as
an unseen validation set; use separate development and confirmation captures.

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

Status (2026-08-10): Board A on RF B/RX2 passed the first RP002 CR 2/3 antenna
gate at -9 dBm TX and 20 dB B210 RX gain: 20/20 promotion followed by 100/100
qualification, with no PHY/system/application error. An earlier 0 dB
exploration is excluded from Board A PER because a USB detach reset Board B
into autonomous TX and its independently identified payload coupled into
channel 1. Before treating Phase D as complete, record antenna models/gains,
separation, orientation and environment, then run gain/distance repeats with
confidence intervals. See `validation/board-a-ota-rp002-cr23.json`.

## Phase E — multi-user reception

First run two independent boards without temporal overlap to validate identity
and accounting. Then introduce controlled partial and full overlap. The current
single spectral burst buffer cannot separate simultaneous users; candidates
include time-frequency track association, Header candidate clustering and
successive interference cancellation. A two-channel B210 test is useful for
development but is not equivalent to two transmitters combined at one RF
input, so both configurations must be labeled precisely.

Status (2026-08-10): Boards A/B each transmitted 10 RP002 CR 1/3 packets from
matching antennas into one RF A/RX2 input in a 15 cm equilateral-triangle
geometry. Board-side truth is exactly 10+10 with zero TX errors; 48 s / 960 MB
of complete IQ was retained. Control-assisted CFO-lattice separation,
Header-guided association and an RMS-qualified packetizer recovered both
sessions, sequences 0–9, for 20/20 end-to-end valid packets with zero reject or
missing sequence. Sixteen packet pairs overlap for 22.1313 s in total, including
one completely overlapping 2.63003 s pair. This promotes the recording to a
two-user offline baseline, not to a blind or realtime result. See
`validation/dual-ab-ota-cr13-offline-decode.json`.

The matching isolated controls are also retained: A-only 10 packets with B
counter-proven inactive, and B-only 10 packets with A counter-proven inactive,
using the same geometry and receiver settings. Noise-only, A-only, B-only and
simultaneous A+B now form the minimum four-condition analysis matrix. Random
hop/gap draws differ between runs, so the controls support parameter/template
estimation rather than direct sample subtraction. Inventory:
`validation/ab-ota-cr13-iq-dataset-matrix.json`.

## Phase F — blind discovery and global association

This is the active hardware-free research phase. F0/F1/F2 passed on
2026-08-10; F3 is now active.

1. **F0 blind grid-residual discovery — PASS.** Read only the A+B mixture, retain
   multiple peaks per STFT frame, cluster residuals modulo the configured
   25.390625 kHz grid, and estimate the active user count and CFO centers.
2. **F1 held-out discovery gate — PASS.** Freeze an early discovery prefix before
   tuning. Estimate tracks only on that prefix and apply them unchanged to the
   remaining suffix. A-only/B-only CFO values and application identities are
   prohibited inputs. A 4.5 s prefix found offsets -2258.30 and +381.47 Hz.
   The 18 packets beginning after that prefix passed 18/18, and the full trace
   passed 20/20. The two tracks were anonymous until application validation.
3. **F2 hop-level collision truth — PASS.** Regenerate each decoded trajectory and
   label packet overlap, hop overlap, nominal-grid equality and effective
   frequency separation independently. The trace contains 344 hop-time overlap
   events and five exact nominal-center coincidences, but board CFO leaves at
   least 2594.59 Hz modeled separation; no event is within 488.28125 Hz or
   1 kHz. This prevents a false same-carrier collision-recovery claim.
4. **F3 global association.** Replace greedy candidate choice with a full
   candidate graph that allows missing/surplus hops, prevents incompatible
   candidate reuse and compares dynamic-programming/min-cost alternatives.
5. **F4 conditional mixture matrix.** Mix isolated real packets with declared
   time offset, amplitude ratio, CFO separation, per-user Doppler and AWGN.
   Directly summing two receiver recordings also sums their noise and must not
   be reported as an absolute SNR or OTA PER point.
6. **F5 paced replay.** Feed source chunks at 2.5 MS/s wall-clock pace, replace
   full derived-IQ files with bounded track buffers, and report CPU, RAM,
   latency, queue occupancy and drops.

Required baselines are the original single-peak receiver, fixed-control CFO,
blind discovery without association, greedy association and global
association. Development and validation traces must be disjoint.

## Phase G — contact-window receiver/scheduler co-design

After Phase F is stable, replay explicit orbit-derived CFO/Doppler/contact
trajectories with multiple users. Score only application bits whose PHY and
end-to-end validation complete before 5/10/30/60/120 s window close. Compare
coding rate, Header repetitions, payload size, random gap, offered load and
bounded retransmission while reporting device airtime/energy and receiver
compute latency separately. This phase must use the measured receiver model;
an occupancy-only network simulation is not a substitute for signal recovery.

## Publication-quality reporting

For every plotted point retain the exact manifest, source commit, firmware hash
and raw failure evidence. Report denominators and confidence intervals, include
negative results, distinguish generic LR-FHSS PHY testing from LoRaWAN-compliant
profiles, and never interpret a conducted receiver-boundary result as an OTA or
satellite-channel result.
