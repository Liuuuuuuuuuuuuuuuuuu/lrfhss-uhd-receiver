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

## Tight random-gap packetizer sweep

The next conducted sweep shortened only the random post-packet wait while
retaining per-transmission random hopping. Its purpose was to locate and then
remove the receiver packetizer boundary, not to claim that any particular gap
is mandated by LoRaWAN. The curated record is
`validation/board-b-tight-gap-sweep.json`.

| Configured random gap | Packetizer end silence | TX / valid unique | PHY reject | PER | Result |
|---:|---:|---:|---:|---:|---|
| 250–500 ms | 200 ms | 100 / 100 | 0 | 0% | PASS |
| 220–400 ms | 200 ms | 100 / 100 | 0 | 0% | PASS |
| 180–350 ms | 200 ms | 100 / 72 | 11 | 28% | boundary failure |
| 180–350 ms | 150 ms | 100 / 100 | 0 | 0% | PASS |
| 150–300 ms | 120 ms | 100 / 100 | 0 | 0% | PASS |

All trials used Board B on path0 / 30 dB / RF A RX2, 923.2 MHz, 2.5 MS/s,
channel 0 and 0 dB B210 gain. Every trial had zero board TX errors, UHD
overflow/timeouts, decode-queue drops and application failures. The final
150–300 ms trial observed a true minimum metadata gap of 153 ms, decoded all
100 packets, exercised 88 distinct hop IDs and reached 149.031 bit/s gross
32-byte application goodput.

The failed 180–350 / 200 ms trial isolates the boundary mechanism:

- all ten 180–189 ms transitions and all five 190–199 ms transitions lost the
  following packet;
- both observed 200–209 ms transitions lost the following packet, whereas all
  five 210–219 ms transitions preserved it;
- all 11 rejected jobs passed Header CRC and Payload CRC but failed hop-sequence
  validation with 0.96–1.40 MHz residuals;
- the 11 retained reject files occupy 63–129 MB each, approximately two to four
  packet durations, which is consistent with adjacent RF bursts entering one
  decode job;
- TX errors, UHD loss, queue pressure and application corruption were all zero.

The 207 ms minimum shown by accepted packet metadata in that failed trial is
survivor-biased: gap metadata is available only after a packet is accepted.
Reconstructing the deterministic transmitter schedule from session and sequence
shows that the missing packets are associated with the sub-210 ms boundaries.

The receiver now exposes `--packetizer-end-silence`; its default remains 200 ms
for backward compatibility. Reducing only this receiver parameter to 150 ms,
without changing the 180–350 ms transmitter firmware or conducted path,
restored 100/100. A second profile then passed 100/100 at 150–300 ms with a
120 ms threshold. The tested operating rule is therefore:

- 200 ms closing threshold for configured gaps of at least 220 ms;
- 150 ms closing threshold for configured gaps of at least 180 ms;
- 120 ms closing threshold for configured gaps of at least 150 ms.

This margin absorbs the 13.1072 ms FFT window and 3.2768 ms detector step. It is
an empirically validated receiver configuration rule, not a universal protocol
constant. Each sweep point contains 100 conducted single-transmitter packets;
long-duration PER, OTA fading and overlapping multi-user traffic still require
separate qualification.

## Low-gap promotion campaign

The packetizer margin was then reduced in staged conducted tests. Full records,
including the failed long run, are retained in
`validation/board-b-low-gap-campaign.json`.

| Stage | Random gap | End silence | UHD frames | TX / valid | System errors | Result |
|---|---:|---:|---:|---:|---|---|
| A0 promotion | 150–300 ms | 120 ms | 256 | 1000 / 1000 | all zero | PASS |
| A1 short | 120–240 ms | 90 ms | 256 | 200 / 200 | all zero | PASS |
| A2 short | 90–180 ms | 60 ms | 256 | 200 / 200 | all zero | PASS |
| A3 short | 60–150 ms | 35 ms | 256 | 200 / 200 | all zero | PASS |
| A3 long, first | 60–150 ms | 35 ms | 256 | 1000 / 995 | 2 overflow, 5 timeout, 1 reject, 1 truncated | FAIL |
| A3 long, replicate | 60–150 ms | 35 ms | 256 | 1000 / 1000 | all zero | PASS |
| A3 buffer A/B | 60–150 ms | 35 ms | 512 | 1000 / 1000 | all zero | PASS |

The A0 run contained one recorded operator STOP/START pause near packet 115.
The board and receiver counters still prove 1000/1000 correctness, but its
wall-clock goodput is flagged and excluded from cadence comparisons. The serial
diagnostic helper now refuses manual START/STOP while a qualification PID is
active unless the operator supplies `--force`.

The first A3 long run lost only sequences 270–274. Sequence 269 decoded
normally, two UHD overflows followed, one shortened job passed Header CRC but
failed Payload CRC and hop validation, a second shortened job raised `packet
burst is truncated`, and sequence 275 decoded normally. TX errors, queue drops
and application failures were zero. The retained jobs are only 36.2 MB and
25.7 MB, unlike the 63–129 MB multi-packet jobs from the earlier 200 ms boundary
merge. This classifies the five-packet cluster as a host/USB sample-stream
interruption rather than a 35 ms packetizer merge or split.

An unchanged 256-frame replicate then passed 1000/1000 without any system
error. After `num_recv_frames` was made a manifest parameter, a 512-frame run
also passed 1000/1000. The recommended default is now 512 for subsequent long
qualification. This is a conservative buffer increase, not proof that overflow
has been eliminated: one clean 512-frame run is insufficient for that claim,
and the failed 256-frame run remains part of the reported evidence.

The clean A3 runs establish that 35 ms end silence does not split the present
waveform under the observed 60–150 ms gaps: decode attempts equal transmitted
packets, with no decoder failures or PHY rejects. Gross application goodput in
the clean 1000-packet runs was 165.6 bit/s. Reducing average scheduled silence
from roughly 225 ms to 105 ms improved gross goodput by only about 9%; the
approximately 1.44 s packet airtime is now the dominant throughput term.

The next promotion gate was therefore a 10,000-packet A3 run with 512 UHD
receive frames. Further gap reduction was deferred until that transport-
stability run was classified; its result follows.

## A3 10,000-packet qualification and retained-IQ diagnosis

The A3 promotion gate ran on Board B over path0 / 30 dB / RF A RX2 with the
same 60–150 ms random gap, per-packet random hop ID, 35 ms packetizer closing
threshold and 512 UHD receive frames. The receiver source was commit `e74ed02`.
The transmitter completed sequences 3205 through 13204 with zero radio error.
The complete curated record, artifact hashes and byte-level replay evidence are
in `validation/board-b-a3-qualification-10000.json`.

- transmitted packets / decode jobs: 10,000 / 10,000
- primary-decoder valid unique: 9,998
- PHY rejects / missing sequences: 2 / 4856, 9167
- as-run PER: 2/10,000 = 0.02%; Wilson 95% interval 0.0055–0.0729%
- decoder exceptions / application failures / duplicates: 0 / 0 / 0
- UHD overflow / timeout / queue drop: 0 / 0 / 0
- observed hop IDs: all 384 valid values, range 0–383
- payload/Header hop mismatches: 0
- observed scheduled gaps: 60–150 ms, mean 104.786 ms
- TX window / receiver elapsed: 15,390.640 / 15,396.7 s
- gross 32-byte application goodput: 166.237 bit/s

The Wilson interval is a descriptive packet-level Bernoulli interval under a
stationary/independence approximation; it does not model correlated USB events
or deterministic decoder defects and is not presented as a universal link PER.

This result closes the packetizer and transport questions separately from the
two decoder rejects. Exactly one decode job was emitted per transmission, both
failure windows have a normal single-packet size, and no sample-stream or queue
health counter changed. Both rejected jobs passed Header CRC and hop-sequence
validation but failed payload CRC, so neither is consistent with the earlier
multi-packet merge or UHD-overflow signatures.

| Missing sequence | IQ start sample | Header CRC | Primary payload CRC RX/calc | Hop result | Primary byte errors |
|---:|---:|---|---|---|---|
| 4856 | 6,359,143,952 | 0x55 PASS | 0x81BE / 0x7576 FAIL | ID 98, 76.3 Hz residual, PASS | offsets 7–9; 8 bits |
| 9167 | 22,946,321,936 | 0xC3 PASS | 0x9119 / 0x0932 FAIL | ID 133, 61.0 Hz residual, PASS | offsets 17–19; 7 bits |

The original payload demodulator selected one timing phase independently for
each of the seven payload fragments, using local soft-cluster and guard-bit
quality. Retained-IQ replay showed that a lower-ranked local timing hypothesis
was globally correct in fragment 6 of sequence 4856 (`-8` to `0` decimated
samples) and fragment 1 of sequence 9167 (`+8` to `+5`). All other fragments
remained on their original timing. This tightly localizes the defect to timing
hypothesis selection rather than Header parsing, hopping, packet boundaries or
transport.

Commit `9b28ff0` adds a bounded CRC-aided timing list. It retains the three
strongest local timing hypotheses per fragment, decodes the all-primary path
first, and only on payload-CRC failure substitutes one alternate fragment at a
time. For the current seven-fragment packet this is at most 15 complete paths.
A fallback must satisfy both LR-FHSS CRC-16 and the six zero tail bits; the
lowest-cost passing Viterbi path is selected. Application sequence, PRBS and
CRC32C are not used to select the PHY path and remain independent downstream
checks.

The reproducible local A/B command is:

~~~bash
bash scripts/replay_crc_aided_failures.sh
~~~

The script first sets list size 1 and verifies the two original CRC failures
and erroneous byte strings, then uses the default list size 3 and requires both
exact 32-byte payloads. Replay recovered 2/2. The two large cf32 files are not
committed; their sizes and SHA-256 values are in the curated JSON.

This replay does **not** retroactively change the executed qualification to
10,000/10,000. The defensible statement is: the online primary decoder produced
9,998/10,000, two retained rejects were fully diagnosed, and the modified
decoder recovered both offline. CRC-aided selection also changes the false-
accept analysis. Fourteen additional CRC-16 checks give a loose union estimate
of 14/65,536 (about 2.14e-4) only under an unproven independent-random-error
assumption. The tail requirement and independent autotx CRC32C/PRBS checks are
additional safeguards, but publication results must still report list size and
the number of recovered packets explicitly.

### Fresh live regression of the modified decoder

A new 1,000-packet conducted run then used receiver commit `9b28ff0`, the same
A3 transmitter/profile and a clean source tree at launch. Sequences 13205
through 14204 were transmitted and received with no loss:

- 1,000 TX / 1,000 decode attempts / 1,000 unique valid
- 0 PHY reject, decoder exception, duplicate or application failure
- 0 TX error, UHD overflow/timeout or decode-queue drop
- 362 unique hop IDs observed across the full 0–383 range
- observed gaps 60–150 ms, mean 104.272 ms
- TX window 1,538.458 s; receiver elapsed 1,544.48 s
- gross application goodput 165.752 bit/s

Crucially, this run exercised rather than merely bypassed the new path.
Sequence 13798 selected a CRC-aided alternate in payload fragment 3, changing
the timing adjustment from `+8` to `0` decimated samples after 15 complete-path
attempts. It then passed payload CRC-16, hop ID 267 with 68.7 Hz maximum
residual, payload/Header hop agreement, and the independent application
CRC32C/PRBS checks. All other 999 packets used their primary timing path.

The observed regression PER is 0/1,000. The exact one-sided 95% upper bound for
a zero-error binomial sample is 0.2991%, so this run is evidence of no detected
regression, not proof that the true error probability is zero. Together with
the retained-IQ 2/2 replay, it verifies both normal and recovery paths while
keeping the original 10,000-packet as-run result unchanged.

### Manifest-v2 evidence-pipeline smoke checks

Two short runs verified provenance capture rather than decoder performance. A
100-packet diagnostic was started while a generated `scripts/__pycache__` was
visible to Git. It passed 100/100 and manifest v2 correctly recorded source
commit `2d96fa2`, `receiver_source_dirty=true`, the receiver-binary SHA-256,
firmware build, complete command and timing-list size. After generated Python
bytecode was ignored and committed, a 20-packet run passed 20/20 and recorded
commit `ee5f3de` with `receiver_source_dirty=false`; all system counters were
zero in both runs. Their manifest hashes are in the curated JSON. These are
evidence-pipeline smoke checks and are not pooled into the reported PER sample.

## RP002 waveform profiles: first realtime closed loops

On 2026-08-10 Board B was rebuilt with two independently selectable PHY
profiles while preserving the legacy MATLAB-compatible profile. Both used the
LoRaWAN LR-FHSS sync word `0x2C0F7995`, FCC-grid BW code 8 (1523.4 kHz), a
fresh pseudorandom hop ID for every transmission, 32-byte LF v2 truth payloads,
and 300–900 ms pseudorandom gaps. The B210 remained on path0 / 30 dB / RF A
RX2 at 923.2 MHz, 0 dB gain and 2.5 MS/s.

The CR 2/3 + two-Header run passed 20/20. Every decoded packet contained nine
payload fragments (417 coded bits) and 11 total hops. The CR 1/3 + three-Header
run also passed 20/20; each packet contained 18 payload fragments (834 coded
bits) and 21 total hops. Across both runs there were zero PHY rejects,
application failures, TX errors, UHD overflows/timeouts, queue drops,
payload/Header hop mismatches or CRC-aided timing recoveries. Maximum
hop-sequence residuals were 76.3 Hz and 91.6 Hz respectively.

UHD reported that the B210 selected a 40 MHz master clock and locked the
requested 2.5 MS/s exactly. This gives an integer hardware ratio of 16, exactly
5120 input samples per 488.28125-bit/s modulation bit, and the decoder's
existing integer decimation of 320 to 16 samples/bit. CR therefore changes
packet length and FEC redundancy, not the required sample rate.

The precise claim is deliberately limited. RP002-1.0.5 does not define an
LR-FHSS data rate in its AS923 table (DR8–DR11 are RFU), and the project payload
is not a LoRaWAN MAC frame. These are successful RP002 waveform-conformant
conducted tests at the established 923.2 MHz bench frequency, not AS923
regional or end-to-end LoRaWAN compliance. Curated parameters, hashes and
artifact paths are in `validation/board-b-rp002-waveform-smoke.json`.

### Clean-commit 100-packet qualification

After committing and pushing the implementation as `891f3e3`, both firmware
images were rebuilt without a dirty suffix and tested for 100 packets. CR 2/3
passed 100/100 in a 199.914 s TX window, covering 89 hop IDs over 0–381. CR 1/3
passed 100/100 in 308.262 s, covering 92 hop IDs and the full observed 0–383
range. Both had zero PHY reject, list recovery, TX/UHD/queue/application error,
duplicate or internal sequence gap. The exact one-sided 95% upper bound from
zero observed errors in 100 trials is 2.9513% for each profile; zero observed
errors must not be reported as a true PER of exactly zero.

At this strong conducted signal level the trials do not distinguish coding
gain, but they do measure its cost. CR 1/3 required 1.542 times the TX window;
the measured gross application goodput was 124.313 bit/s for CR 2/3 versus
81.456 bit/s for CR 1/3. The next discriminating experiment should therefore
compare PER/goodput under controlled attenuation and Doppler, rather than
merely accumulating more high-SNR packets. Full hashes and manifests are in
`validation/board-b-rp002-waveform-qualification-100.json`.

## Reproducible Doppler replay and linear trajectory validation

The receiver can now save the first complete validated spectral burst rather
than relying on an arbitrary fixed IQ window. A Board B RP002 CR 1/3 packet
(sequence 103, hop ID 278) produced a 6,566,880-sample, 2.626752 s baseline
with SHA-256 `56d57a49...e741fe`. The impairment tool applies a documented phase
polynomial and records the input/output hashes, seed, CFO, Doppler rate,
acceleration and optional complex-sample AWGN.

With a +20 kHz initial CFO, injected linear rates of 200, 500 and 1000 Hz/s
all retained zero sync errors and passed Header CRC, payload CRC, application
truth and hop-sequence validation. The fitted rates were 206.9, 501.9 and
997.7 Hz/s; maximum residuals after detrending were 67.6, 50.3 and 66.7 Hz.
Before fitting a linear trajectory, the 1000 Hz/s replay decoded the payload
correctly but was falsely rejected by the constant-CFO-only hop check with a
1358.0 Hz residual.

At 2000 Hz/s the decoder failed Header CRC before hop validation. This is a
useful negative result: fitting a packet-level slope fixes the false hop check
but does not hide the present fixed-frequency demodulation limit within one
Header/hop. Both legacy Board A/B captures still pass after the change. The
exact implementation revision, binary hash, injected-file hashes and claim
limits are in `validation/board-b-rp002-doppler-replay.json`. This is a
single-packet deterministic boundary test, not yet a statistical
PER-versus-Doppler curve.

## Exploratory AWGN and detector-threshold boundary

Matched saved bursts were prepared for CR 1/3 and CR 2/3 on the same conducted
path. Added AWGN was defined relative to the mean power of each complete saved
burst; this coordinate is not Eb/N0 or calibrated receiver sensitivity. With
the default 35 dB spectral detector, both profiles passed at -5 dB and failed
to form a Header-like hop at -6 dB. The acquisition threshold therefore hid
the payload coding-rate difference.

Making the detector threshold explicit on the CLI moved that boundary. Both
profiles passed -10 dB at a 30 dB threshold and -15 dB at a 25 dB threshold.
At -20 dB with a 15 dB detector threshold, both found the correct number of
hops and passed Header CRC and hop tracking with three sync errors. CR 1/3 then
passed payload CRC and application truth; CR 2/3 failed payload CRC after 19
timing candidates. At -25 dB neither profile completed.

This is the first condition suggesting the expected CR 1/3 robustness benefit,
but it is only one packet and one noise seed using two distinct RF captures.
It must not be reported as coding gain or a PER/sensitivity number. It instead
defines the next experiment: many packets and seeds, separate acquisition /
Header / payload / application outcomes, and a noise-only false-alarm curve
for each detector threshold. Parameters and hashes are in
`validation/board-b-rp002-awgn-exploration.json`.

### Multi-seed conditional AWGN sweep

The replay controller was then committed and run from a clean tree. It creates
each impaired IQ file in a private temporary directory, executes the complete
receiver, classifies the failure stage and retains only compact JSON. Across
180 unique profile/SNR/seed combinations at a 15 dB detector threshold, the
full-validation pass counts were:

| Added-noise coordinate | CR 1/3 | CR 2/3 |
|---:|---:|---:|
| -18 dB | 10/10 | 10/10 |
| -19 dB | 20/20 | 17/20 |
| -20 dB | 30/30 | 4/30 |
| -21 dB | 16/20 | 0/20 |
| -22 dB | 3/10 | 0/10 |

At the key -20 dB point, CR 1/3's Wilson 95% interval is 0.886–1.000 and
CR 2/3's is 0.053–0.297. All 26 CR 2/3 failures at that point reached payload
decoding and failed payload CRC; this is consistent with the expected FEC
mechanism rather than an acquisition artifact.

The trials are not independent RF packets: each profile reuses one fixed
captured waveform with independent noise seeds, and the profiles use different
hop IDs and airtimes. The x-axis is added complex-noise power relative to mean
saved-burst power, not Eb/N0. This is defensible evidence of a conditional FEC
advantage in the replay harness, but not yet a coding-gain, sensitivity or
packet-PER claim. Consolidated counts, Wilson intervals and raw-result hashes
are in `validation/board-b-rp002-awgn-seed-sweep.json`.

## B210 sample-rate and master-clock smoke

RP002 does not prescribe an SDR sample rate. Three rates were checked against
both B210 hardware clocking and the receiver's integer decimator. At 2.5 MS/s,
UHD selected a 40 MHz master clock (ratio 16); this rate already passed the
100-packet CR 2/3 qualification. At 4 MS/s UHD selected 32 MHz (ratio 8), and
at 5 MS/s it selected 40 MHz (ratio 8). Both higher rates completed clean-
commit 20-packet CR 2/3 closed loops with no loss, overflow, timeout, queue
drop, PHY reject or application error.

Relative to 488.28125 bit/s, the three rates provide exactly 5120, 8192 and
10240 raw samples/bit. Integer decimation by 320, 512 and 640 therefore reaches
the same 7812.5 S/s / 16 samples-per-bit decoder grid. This confirms the design
rule, but does not promote the higher rates: their wider digital margin costs
more USB bandwidth, memory and FFT work, and they have only 20-packet evidence.
2.5 MS/s remains the default until 4/5 MS/s complete long transport and
packetizer qualifications. Details and manifest hashes are in
`validation/board-b-sample-rate-smoke.json`.

## First Board A antenna-path qualification

Board A and B210 RF B/RX2 were changed from the path1 conducted connection to
antennas. Board A was flashed with the same clean `rp002-cr23` transmitter
profile used by the conducted qualification: 923.2 MHz center, -9 dBm TX
power, sync `0x2C0F7995`, CR 2/3, two Headers, FCC grid, BW code 8 / 1523.4
kHz OCW, per-packet random hop IDs and 300–900 ms random gaps. The B210 used
channel 1, 2.5 MS/s, 512 receive frames and 200 ms packetizer end silence.
The autonomous image emitted five packets after flash/reset before the serial
STOP was accepted (`tx_ok=5`, zero TX errors). They preceded the bounded UHD
receiver and its before/after counter gate, so they are explicitly recorded
but excluded from every OTA trial denominator.

The first 20-packet exploration at 0 dB RX gain is deliberately retained as
an invalid/negative control. Detaching Board B from WSL for the Board A flash
reset Board B into autonomous transmission. The receiver formed three
candidates on channel 1: two PHY rejects and one valid packet whose independent
application identity was Board B, not Board A. This proves that B210 dual-
channel/path coupling contaminated the run; reporting it as Board A OTA PER
would be incorrect. Both boards were explicitly stopped before repeating the
test.

With Board B stopped and B210 RX gain increased to 20 dB, the bounded promotion
run passed 20 TX / 20 unique Board A decodes. Sequences 25–44 were complete;
all 20 packets had distinct observed hop IDs, and there were zero PHY rejects,
application failures, duplicates, UHD overflows/timeouts or dropped decode
windows. The measured gaps spanned 312–878 ms. The 20 dB value is receiver
gain, not LR1121 transmit power.

The unchanged setup then passed the 100-packet gate: sequences 45–144, 100 TX,
100 decode attempts and 100 unique valid packets with no missing sequence,
PHY reject, application error, duplicate, UHD overflow/timeout or queue drop.
The 198.305 s TX window covered 89 hop IDs over the observed range 0–381 and
303–898 ms gaps. Gross application goodput was 125.29 bit/s. With zero observed
errors in 100 trials, the exact one-sided 95% PER upper bound is 2.9513%; this
is not evidence that the true PER is exactly zero.

This promotes only the first single-transmitter bench OTA gate. Antenna model,
gain, separation, orientation, environment, EIRP and received power were not
recorded, so the result is not a calibrated range, sensitivity, fading, link-
budget or regulatory-certification claim. It also remains an RP002 waveform
test at 923.2 MHz with the project 32-byte validation payload, not an AS923
LR-FHSS data-rate/channel-plan or LoRaWAN MAC compliance claim. Curated hashes,
the contaminated-run exclusion and both passing manifests are in
`validation/board-a-ota-rp002-cr23.json`.

## First simultaneous A/B single-input OTA IQ retention

For the first multi-user artifact, Board A and Board B each used a matching
antenna and B210 RF A/RX2 was the only receiver input. The three nodes were
placed 15 cm apart as an equilateral triangle. Both boards were flashed with
the clean `rp002-cr13` image: 923.2 MHz, -9 dBm, sync `0x2C0F7995`, CR 1/3,
three Headers, BW code 8 / 1523.4 kHz, per-packet random hop IDs and 300–900 ms
random gaps. B210 channel 0 recorded at 2.5 MS/s and 0 dB gain.

After two serial worker threads were released by one software barrier, their
START command timestamps differed by 63.467 us. This is command timing, not a
calibrated RF start-time measurement. Board A session `0x0F6D0E21` transmitted
sequences 0–9 and Board B session `0xB6051A00` independently transmitted
sequences 0–9. Both reported exactly 10 successful transmissions, zero TX
errors and stopped state after the capture.

The receiver retained exactly 120,000,000 complex samples: 48.0 s and
960,000,000 bytes of little-endian interleaved complex float32. Its SHA-256 is
`f93968f74c6007343c8bf3e9612af71f803a9aca4249460950649cbc4564430f`.
The file includes receiver pre-roll and post-transmission tail and is stored at
`outputs/ota/dual-cr13-iq/dual-ab-20260810T064943Z.cf32`; it is intentionally
excluded from Git because of its size.

An earlier recorder-ready timeout ended before either START and left both
board counters at zero. Its 17.899776 s / 357,995,520-byte IQ is retained as an
optional same-setup noise-only reference, not as a requested trial. No realtime
multi-user decode rate is claimed yet. The next analysis must detect actual
time-frequency overlap, associate Header/hop tracks, recover both independent
application identities, and classify isolated versus partial/full collisions.
Curated paths, hashes and claim limits are in
`validation/dual-ab-ota-cr13-iq-10.json`.

### Matching A-only and B-only controls

Without moving the three 15 cm triangle nodes or changing the B210 settings,
two additional 48 s / 960 MB captures were recorded. In the A-only run, Board
A session `0x0F6D0E21` sent sequences 10–19 with 10 TX successes and zero TX
errors; Board B's `tx_ok` remained exactly 10 before and after. The IQ SHA-256
is `9c625cf82ea5b40408d76a4a4561ca91d629d205c1519f3b65217e92bf745987`.

In the B-only run, Board B session `0xB6051A00` sent sequences 10–19 with 10 TX
successes and zero TX errors; Board A's `tx_ok` remained exactly 20 before and
after. Its IQ SHA-256 is
`31f4b053b8cb366857f643bda7d4866f56fe7fbcc8c45d6f7547462ed1023826`.
Both inactive-board counter checks are part of the runtime manifests, rather
than assumptions based only on sending STOP.

Because hop IDs, gaps and application sequence fields are generated at run
time, these controls cannot reproduce the simultaneous file bit-for-bit. They
match PHY, RF settings, geometry and packet count, but are not waveforms that
can be aligned and subtracted sample by sample. Together with the noise-only
and A+B files they form a four-condition matrix suitable for estimating each
board's CFO/power/channel template, validating identity on isolated packets,
and then evaluating association in the mixture. The consolidated inventory is
`validation/ab-ota-cr13-iq-dataset-matrix.json`.

### Pre-disconnect IQ sanity check

All four retained source files were re-read and matched their recorded byte
counts and SHA-256 hashes. Equal 1–7 s slices were then inspected. Noise-only
had a maximum narrowband detector score of 28.24 dB, while A-only, B-only and
A+B reached 79.44, 75.76 and 79.09 dB. Their maximum complex magnitudes were
0.01002, 0.00659 and 0.01634 relative to nominal full scale 1.0, so the close
15 cm two-user capture shows no clipping indication.

The unmodified C++ decoder completely recovered the first packet from both
isolated slices. A-only decoded device A, session `0x0F6D0E21`, sequence 10 and
hop ID 336; B-only decoded device B, session `0xB6051A00`, sequence 10 and hop
ID 150. Both had zero sync errors and passed Header CRC, payload CRC, complete
32-byte application truth and theoretical hop-sequence validation. Maximum hop
residuals were 63.9 and 72.2 Hz.

Applying the current single-track decoder directly to the simultaneous slice
returned `packet burst is truncated`. This is the expected present limitation:
the detector sees mixed A/B activity but has no multi-user track association.
Together with the strong unclipped spectra and two isolated end-to-end passes,
it is not classified as file corruption or RF capture failure. Exact quick-
check measurements are included in the consolidated dataset manifest.

### Offline recovery of both simultaneous users

The complete 48 s A+B source was then processed without modifying the retained
recording. The isolated controls measured two stable frequency-grid offsets:
approximately -2.37 kHz for A and +0.26 kHz for B relative to the RP002 FCC
grid model. Their separation of about 2.63 kHz is much larger than one LR-FHSS
GMSK tone, so a two-pass Hann STFT separated the corresponding repeated
25.390625 kHz lattices. Each passband used a 500 Hz half-width. A 6 dB-above-
median activity test and a minimum 15-frame persistence test rejected short
wideband hop-transition artifacts. The broadband noise floor was retained so
the existing maximum-to-median spectral detector remained calibrated.

This reconstruction was first applied to the A-only control. All sequences
10–19 still passed, with zero PHY or application failure, demonstrating that
the transform itself did not corrupt an isolated waveform. In the mixture,
valid Header CRCs supplied the hop-sequence ID, expected three Header replicas,
18 payload fragments and theoretical time/frequency trajectory. A monotonic
association step selected that track from surplus detected hops. It does not
read the expected application sequence, PRBS or CRC answer. The payload still
had to independently pass convolutional decoding invariants, CRC-16, the
1 kHz theoretical-hop tolerance and the 32-byte application CRC32C/PRBS truth.

The remaining packet-boundary problem was caused by very low-energy transition
residue: it could exceed the spectral peak/median score while its total frame
energy was far below a packet. The packetizer therefore gained an optional
minimum-RMS gate, disabled by default for compatibility. On these derived
streams, requiring both the existing 35 dB spectral score and frame RMS at
least 0.001 cleanly separated all autonomous gaps; packet signal RMS was about
0.00625 for B and 0.00870 for A, versus approximately 0.00014 derived-stream
background.

The final replay recovered A session `0x0F6D0E21` sequences 0–9 and B session
`0xB6051A00` sequences 0–9: 20/20 unique complete messages, zero missing,
duplicate, PHY reject or application failure. A's maximum per-packet hop
residual ranged from 46.3 to 70.6 Hz; B's ranged from 51.7 to 93.5 Hz. The
decoded burst intervals form 16 cross-user overlap pairs totaling 22.1313 s.
A0/B0 overlap for the complete 2.63003 s decoded burst, and both payloads pass
all gates. This establishes recovery of two simultaneously active identities
from one B210 RF input for this retained capture.

The result remains offline and control-assisted. It is one close-range,
high-SNR, two-user realization; CFO centers came from isolated controls, and
there is no claim yet for blind user discovery, coincident CFO, near-far
sweeps, more than two users, realtime compute latency or same-hop collision
statistics. It also remains an RP002 waveform/application experiment rather
than LoRaWAN MAC or AS923 plan compliance. Commands, artifact hashes, overlap
pairs, intermediate failures and exact limits are preserved in
`validation/dual-ab-ota-cr13-offline-decode.json`.

### Mixture-only blind CFO-lattice prefix/hold-out gate

The same immutable A+B source was reprocessed without reading either isolated
control. A blind detector retained up to four separated STFT peaks per frame,
folded their frequencies modulo the known 25.390625 kHz waveform grid and
clustered persistent modes in circular residual space. Only samples from
0.0–4.5 s were available to discovery. The method did not receive board count,
board identity, session/sequence fields, payload bytes, CRC results or decoder
output.

The prefix contained 1,370 STFT frames and 1,663 qualifying peak observations.
It found exactly two modes: -2258.300781 Hz (763 supporting frames) and
+381.469727 Hz (762 supporting frames), each with 61.035 Hz median absolute
residual. They were routed as anonymous track-0/track-1 in offset order. Only
after complete PHY and independent 32-byte application validation did they
resolve to Board A and Board B.

With these estimates frozen, A sequences 1–9 and B sequences 1–9 begin after
the 4.5 s boundary and therefore form a strict suffix: 18/18 passed. Including
the two sequence-0 packets observed inside the prefix, the complete replay was
20/20 with zero PHY reject, application failure, duplicate, missing sequence or
decode failure. This promotes mixture-only user discovery on this recording;
it does not yet promote generalization because thresholds and the final gate
still share one physical trace.

The favorable 2.64 kHz residual separation remains an explicit limitation.
The current separator also assumes exactly two output files and is offline.
Coincident residuals, near-far imbalance, additional users, shared-candidate
global association and bounded realtime execution remain open. The next
section closes the hop-level accounting question while showing that this trace
does not contain a sub-1-kHz same-carrier event. Exact blind-discovery commands,
hashes, leakage boundaries and suffix definition are in
`validation/dual-ab-blind-prefix-holdout.json`.

### Hop-level collision truth

The decoder JSONL was extended with each validated hop's theoretical and
observed interval, nominal hop-sequence RF center, observed RF center and the
RF center modeled by the packet's fitted CFO/linear-Doppler nuisance terms.
JSON precision was explicitly raised to 15 significant digits: six digits at
923 MHz would quantize RF output at roughly 1 kHz and make a narrowband
collision classification invalid.

The 20 validated packets form 16 cross-user active-packet pairs and 344
positive hop-time intersections totaling 20.7684092 s. Five payload/payload
intersections choose exactly the same nominal RF center before oscillator and
Doppler terms. They total 0.320052 s across A3/B3 and A5/B5.

Those five are not same-carrier events in the actual recording. Restoring each
board's fitted CFO/Doppler gives center separations from 2594.59 to 2611.27 Hz.
No overlapping hop pair is within either the declared 488.28125 Hz or 1 kHz
analysis threshold. All 20 packets still pass because this result is computed
from the complete validated trajectories.

This corrects an important possible overclaim: complete packet overlap and
even equal nominal LR-FHSS grid choice do not establish physical narrowband
collision recovery when independent oscillator offsets separate the emitted
carriers. The next conditional replay must deliberately sweep residual CFO
separation through 0–1 kHz along with time offset and near-far ratio. These
center-separation coordinates still do not model relative phase, GMSK
sidelobes, channel response or capture effect. Exact events, hashes and
definitions are in `validation/dual-ab-hop-collision-truth.json`.
