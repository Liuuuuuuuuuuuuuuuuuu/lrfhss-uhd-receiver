# Receiver assumption audit

This audit is anchored at `main@7fedb86c83ce5d1f71bcc1e52afb94c88083b9d9`.
It preserves the existing validation manifests as historical evidence. In particular,
the conditional two-user result remains 20/20, the primary online qualification
remains 9,998/10,000, and the later live regression remains 1,000/1,000. Offline
repair never changes an as-run denominator.

## Baseline reproduction

The source baseline was checked on macOS 26.5.1 arm64 with Apple Clang 21.0.0,
CMake 3.31.10, Python 3.14.6, FFTW 3.3.11, and UHD 4.10.0.0. Before receiver
changes, four Python unit tests passed, all 20 top-level validation manifests parsed,
and all six shell scripts passed `bash -n`.

The original C++ source did not build with libc++ because `fftwf_complex` is a C
array type and therefore cannot be the element type of `std::vector` on this
standard library. The audit changes only the scratch-buffer representation; the
single-maximum algorithm and its historical results are unchanged. After that
portability correction, the C++ vectors pass on the same machine.

The large retained LR1121 IQ named in the manifests is intentionally not stored in
Git. It was not present in this checkout, GitHub releases/actions, or the local
artifact inventory used for this audit. Consequently this run preserves, but does
not claim to have replayed, the original 20/20 capture. The adversarial harness must
be run with the hash-matched isolated LR1121 files before candidate-level results can
be promoted from synthetic regression evidence to hardware-replay evidence.

## Root-cause result

The PHY decode chain is not contradicted. The earliest general multi-user problem is
loss of alternatives before Header acquisition:

1. `detect_hops_single_max_baseline()` retains one FFT argmax per frame. A weaker
   simultaneous peak is absent from every later Header, association, and FEC stage.
2. The historical offline multi-user path discovers persistent CFO residual modes,
   requires non-overlapping masks, reconstructs one full IQ file per mode, and runs
   the single-user decoder independently. Its A/B labels are only frequency ordering.
3. Application board identity is learned after PHY decode. CFO is therefore not
   semantic identity in code, but persistent separated CFO was the only pre-decode
   track separator in the successful recording.
4. That recording was favorable: the two residual CFO modes were about 2.6 kHz
   apart, while the retained masks used 500 Hz half-width. Even nominal same-grid
   coincidences remained at least 2.595 kHz apart in modeled RF frequency.

The 20/20 result remains valid conditional evidence for that recording. It does not
demonstrate coincident-CFO association, same-carrier collision recovery, near-far
robustness, or a continuously loaded gateway.

## Receiver-prior ledger

The classifications are: **standard** for waveform knowledge, **configured** for
receiver settings, **IQ** for a quantity observed from samples, **training** for a
quantity learned from a declared prefix, **TX/application truth** for information
known only at the transmitter or inside the test payload, and **validation** for a
quantity used only after PHY decoding.

| Input or premise | Classification | Where it enters and what it may influence |
|---|---|---|
| RF center frequency | configured | `Config::center_frequency`, UHD tuning, and reported RF coordinates; not inferred by PHY acquisition |
| Sampling rate | configured, UHD-observed | requested by CLI and checked against the UHD actual rate; file replay trusts `--rate` |
| Exact bit rate | standard/configured | `Config::bit_rate=488.28125`; drives durations, demodulation, and FEC timing |
| Integer samples per bit/decimation | configured constraint | `demod_prepare()` rejects non-integral decimation and demodulated samples-per-bit |
| Sync word | standard/configured profile | selected by `--phy-profile`; used by Header correlation, not learned from payload |
| Grid step/base | standard/configured | Header grid code and RP002 constants; the historical blind CFO script folds peaks onto the configured grid |
| Bandwidth profile | standard plus IQ-decoded Header | profile constrains acquisition; decoded Header selects hop theory |
| Header length | standard/configured | fixed 114 physical bits in `Config` |
| Payload-fragment duration | standard/configured | fixed 50 bits divided by bit rate |
| Header count | IQ-decoded Header | parsed from CRC-checked Header and used for expected timing/count; not supplied by application truth |
| Packet boundary and silence | IQ heuristic | `SpectralBurstAssembler` closes a burst after configured aggregate inactivity; useful replay optimization, not a semantic multi-user boundary |
| User count | training in historical script; unknown in shared pool | `discover_cfo_lattices.py` estimates a bounded number of persistent modes; the new candidate pool makes no user-count decision |
| CFO stability | training/model assumption | persistence is required by the historical CFO lattice separator; the shared pool does not require a per-user CFO label |
| CFO separation | IQ plus configured gate in baseline | the historical separator rejects overlapping masks; the shared pool only uses local peak-resolution spacing |
| Doppler model | IQ after Header | `verify_hops()` fits common CFO plus linear drift to Header-derived theoretical hops |
| Expected hop timing | standard plus IQ-decoded Header | Header start, Header count, coding rate, payload length, and standard fragment duration construct the trajectory |
| Expected hop count | IQ-decoded Header | currently used by strict completeness gates before payload FEC |
| Application sequence/session | TX/application truth, validation | parsed only after PHY CRC and hop checks; used for loss/duplicate accounting |
| Board identity | TX/application truth, validation | parsed only from decoded application bytes; never maps a spectral candidate |
| TX hop ID copied into v2 payload | TX/application truth, validation | compared with the independently decoded Header hop ID only after PHY success |
| Header hop ID | IQ-decoded Header | legitimate PHY input to theoretical hop generation and association |
| Header CRC-8 | IQ/PHY constraint | ranks and validates Header hypotheses |
| Payload CRC-16 and tail bits | IQ/PHY constraint | bounded CRC-aided timing-list selection; invocation is reported |
| Application CRC32C/PRBS | TX/application truth, validation | checked in `parse_autotx_payload()` after PHY success; never used for timing, Header, association, or payload candidate selection |

The concrete call order is `decode()` -> spectral hop detection -> Header sync/FEC/CRC
-> Header-conditioned association -> payload timing/FEC/CRC/dewhitening -> hop check.
Only after those stages does `main.cpp` call `parse_autotx_payload()` and inspect board,
session, sequence, PRBS, application CRC32C, or the copied TX hop ID. No application
truth reaches PHY candidate construction or selection.

## Old and new acquisition seams

The historical conditional baseline remains available:

```text
mixture IQ -> persistent CFO modes -> non-overlapping masks
           -> one derived IQ per mode -> single-max single-user decoder
```

The bounded change in this audit adds the first shared path:

```text
continuous/shared IQ -> multiple separated peaks per FFT frame
                     -> unresolved candidate JSONL pool
                     -> future Header hypotheses/global association
```

`extract_spectral_candidates()` records frame provenance, sample/time bounds,
frequency, score, absolute power, and frame-noise power. It assigns no board, user,
track, or CFO identity and does not wait for global RF silence. The existing decoder
continues to call the explicitly named `detect_hops_single_max_baseline()` until a
Header-conditioned multi-candidate association is implemented and validated.

Use the shared pool directly on an unpacketized file:

```bash
./build/lrfhss_rx --file shared.cf32 --rate 2.5e6 \
  --candidate-jsonl candidates.jsonl \
  --maximum-peaks-per-frame 4 --minimum-peak-separation-hz 150
```

Setting `--maximum-peaks-per-frame 1` reproduces the candidate-generation baseline.
The C++ regression demonstrates that this baseline loses a simultaneous user 15 dB
below the stronger tone before decoding, while the four-peak pool retains both. An
exact same-carrier/same-time tone remains one physical peak; the test requires that
the receiver not fabricate two user assignments.

## Adversarial mixture harness

`scripts/adversarial_mixture.py` consumes two declared isolated waveform slices. It
normalizes their declared source CFOs to target residuals, applies relative power and
time placement, then invokes the declared `lrfhss_rx` binary for both the single-max
baseline and unresolved multi-peak candidate generation. The isolated-source
expectation remains an independent NumPy reference. The report records the receiver
binary path and SHA-256 of the private executable snapshot actually invoked. Each
source SHA-256 covers the consumed slice read through its opened file description,
not unconsumed bytes in a longer capture, so hashing work is bounded and pathname
replacement cannot relabel completed measurements. Source hardware provenance is
explicitly stored as `caller-declared-unverified`; a waveform digest proves content
identity, not that the waveform originated from an LR1121. The default matrix is 135
cases:

- CFO separation: 3000, 2500, 2000, 1500, 1000, 750, 500, 250, and 0 Hz;
- B relative attenuation: 0, 3, 6, 10, and 15 dB;
- overlap: none, half-duration partial, and full.

Swap the two source arguments for the opposite near-far direction. `--retain-iq-dir`
optionally preserves every generated mixture; otherwise cases are evaluated in
memory to avoid multiplying large IQ artifacts.

The harness rejects non-finite coordinates and IQ, and bounds one run to 1,000 cases,
1,048,576 FFT points, 64 peaks per frame, 10,000,000 samples per isolated slice or
generated mixture, 4,096 analysis frames, 200,000 candidates, and 16 GiB of optional
retained mixtures. It caps one extraction at 67,108,864 frame-points and the four
extraction paths across a whole matrix run at 536,870,912 frame-points. Each receiver
invocation has a 10-second default timeout, configurable up to 60 seconds. These are
execution-safety limits, not measured PHY performance boundaries; larger retained-IQ
sweeps must be partitioned into bounded runs. The final report is published by atomic
replacement only after complete serialization and synchronization.

The C++ candidate diagnostic path separately caps the opened input stream at
10,000,000 complex samples, 4,096 analysis frames, 200,000 unresolved candidates,
67,108,864 frame-points, and 128 MiB of JSONL. It rejects non-finite IQ before FFT
processing or output creation, and publishes JSONL by atomic replacement.

```bash
mkdir -p matrix-shards
for separation in 3000 2500 2000 1500 1000 750 500 250 0; do
  for near_far in 0 3 6 10 15; do
    for overlap in no partial full; do
      python3 scripts/adversarial_mixture.py isolated-a.cf32 isolated-b.cf32 \
        --receiver ./build/lrfhss_rx \
        --output "matrix-shards/${separation}Hz-${near_far}dB-${overlap}.json" \
        --source-provenance real-lr1121 --rate 2.5e6 --duration-sec 2.0 \
        --source-a-start-sec 0 --source-b-start-sec 0 \
        --source-a-cfo-hz -2258.30 --source-b-cfo-hz 381.47 \
        --cfo-separations-hz "$separation" --near-far-db "$near_far" \
        --overlaps "$overlap"
    done
  done
done
```

At 2.5 MS/s and two seconds, each command is one bounded coordinate shard; the 135
JSON files together are the complete 9 x 5 x 3 matrix. The unpartitioned default axes
are intended for shorter qualification fixtures and are rejected when their aggregate
work exceeds the same run budget.

Every case declares its transforms, candidate/miss/false/collision counts, and the
single-max comparison. Header recovery, association error, payload recovery, and FEC
results are `null` because this bounded PR does not connect the candidate pool to a
multi-Header decoder. The schema is
`validation/schemas/lrfhss-adversarial-mixture-v1.schema.json`.

Physical `sample_overlap_count` is reported separately from collision frames. An
STFT window can span the boundary between two adjacent, non-overlapping packets and
observe both even though their sample intervals have zero overlap.

Adding two receiver recordings also adds two independent noise realizations. The
reported near-far coordinate is an amplitude transform, not calibrated OTA SNR,
Eb/N0, or sensitivity.

## Other confirmed architectural boundaries

### Aggregate silence

`SpectralBurstAssembler` emits only after aggregate inactivity exceeds
`end_silence_sec`, or at end-of-stream flush. Continuous overlapping traffic can
therefore remain one burst. A regression preserves this behavior as an explicit
single-user/replay baseline. The shared candidate API bypasses packetization, but
realtime bounded windows and Header-track lifetime management remain future work.

### Missing fragments and erasures

The payload Viterbi implementation already accepts a `known` mask and treats
punctured positions as unknown. However, `decode()` and `decode_payload()` reject
too few detected hops, and greedy association requires every expected hop, before a
missing fragment can become an erasure. Removing those gates without preserving
expected fragment slots would shift later fragments and invent evidence. This PR
therefore documents the exact seam rather than claiming collision recovery. The next
change must add explicit observed/weak/collided/missing slots and test that only the
missing coded positions receive `known=false`.

### Header acquisition

Current Header acquisition uses the single-max FFT frequency, fixed-frequency GMSK
demodulation, all 16 demod timing phases, both polarities, a full SyncWord scan,
SyncWord correlation/mismatch gates, Header Viterbi, and Header CRC. It does perform
fine bit-phase and residual-frequency estimation, but it does not screen multiple
Header peaks or model within-Header drift/SFO.

Compared with the reference research receiver's explicit multi-peak Header
screening, coarse timing/frequency estimates, and SyncWord-based fine refinement,
the current coarse choice is already collapsed by the single-max detector before
its 16-phase SyncWord search. The shared pool removes that collapse but does not yet
instantiate and globally associate multiple Header hypotheses.

Existing hardware replay evidence shows successful static CFO and linear Doppler up
to about 1 kHz/s, while 2 kHz/s fails at Header CRC. Existing AWGN evidence also
shows that acquisition threshold can fail before FEC differences become visible.
No hash-matched LR1121 IQ was available here for new fractional timing, SFO,
within-Header drift, or stronger-interferer sweeps. The simpler Header method is kept;
replacing it without new failure evidence would be speculative.

## Claim boundary after this audit

**Proven:** real LR1121 -> B210 -> software bare-PHY decode; Header/payload FEC,
CRC, dewhitening and hop validation; controlled single-user qualification; the
historical conditional two-user trace; measured Doppler replay coordinates; and
multi-peak candidate representation on deterministic regression signals.

**Conditional:** two-user recovery when persistent CFO signatures are sufficiently
separated for the historical non-overlapping masks.

**Not proven:** arbitrary blind multi-user gateway operation, equal-CFO user
association, same-carrier collision recovery, near-far PHY recovery, continuously
loaded realtime operation, erasure recovery from missing fragments, SIC, a general
LEO receiver, or a complete LoRaWAN gateway.
