# Research direction: blind multi-user LR-FHSS for Direct-to-LEO IoT

## Central question

Can a commodity, resource-bounded SDR gateway recover concurrent,
asynchronous and standards-shaped LR-FHSS uplinks without prior knowledge of
the user count, packet start, oscillator offset or hopping sequence, under
user-specific Doppler, near-far imbalance and partial collisions, and convert
that receiver gain into more independently verified application bits within a
finite LEO contact window?

The intended artifact is not another single-packet decoder. It is an open,
measurement-driven gateway architecture whose acquisition, association,
decoding, transport health and compute limits are all observable.

## What is and is not novel

The project must not claim novelty for merely:

- porting a MATLAB decoder to C++;
- decoding an LR1121 with a USRP B210;
- implementing the disclosed LR-FHSS frame format;
- tolerating a static CFO or one linear Doppler replay;
- showing that two packet airtimes overlap;
- simulating LR-FHSS capacity without end-to-end signal recovery.

These areas already have strong prior work. Bukhari and Zhang implemented a
software receiver using a real LR-FHSS device and B210 and published real-world
packet-trace results in ACM Transactions on Sensor Networks. Jung et al.
published Doppler/CCI-robust LR-FHSS transceiver designs and ASIC/FPGA
verification. Fraire et al. and Maldonado et al. studied headerless frame
recovery, including Doppler-aware extensions. Relevant starting points are:

- [Real-world LR-FHSS software receiver and traces](https://doi.org/10.1145/3694971)
- [LR-FHSS Direct-to-Satellite transceiver design](https://arxiv.org/abs/2305.13779)
- [Transceiver implementation and verification](https://arxiv.org/abs/2403.14154)
- [Recovering headerless LR-FHSS frames](https://arxiv.org/abs/2306.08360)
- [Enhanced Doppler-aware headerless receiver](https://doi.org/10.1016/j.comnet.2024.111018)

The defensible opportunity is the combination of:

1. blind, standards-aware discovery of multiple sparse hopping users from one
   RF stream;
2. Header-conditioned global association of surplus, missing and colliding
   time-frequency candidates;
3. end-to-end recovery from real commodity transmitters, not occupancy-only
   simulation;
4. explicit realtime CPU, RAM, queue and latency bounds;
5. a finite-contact-window objective based on verified delivered bits;
6. reproducible source IQ, impairment coordinates, negative results and
   independent application truth.

## Receiver research hypothesis

LR-FHSS places each frame on a known regional frequency grid and exposes the
hopping-sequence identity in redundant PHY Headers. Independent transmitters
add slowly varying oscillator and Doppler offsets to those grids. A receiver
should therefore be able to discover users by clustering repeated grid
residuals, then replace greedy peak following with a Header-conditioned graph
over time, frequency, duration and Doppler consistency.

The algorithm must never require a board identity, expected application
sequence or known payload bytes to construct a PHY track. PHY CRC, theoretical
hop residual, application CRC32C and deterministic payload truth remain
independent validation gates after association.

## Planned technical contributions

### C1 — Blind grid-residual discovery

- retain several spectral peaks per STFT frame;
- map each peak to its residual modulo the configured RP002 grid;
- estimate the active user count without A-only/B-only controls;
- track user-specific CFO and Doppler trajectories over time;
- add and retire tracks as users enter and leave the stream;
- report false-user, missed-user and track-switch metrics.

### C2 — Header-conditioned global hop association

- decode multiple Header hypotheses independently;
- generate each hypothesis's expected Header/payload trajectory;
- build a candidate graph with time, frequency, duration and quality costs;
- allow missing and surplus candidates without shifting all later fragments;
- prevent one observed hop from being assigned to incompatible tracks;
- compare greedy, dynamic-programming and min-cost-flow variants;
- reserve CRC and application truth for final validation, not path training.

### C3 — Collision-aware fragment recovery

- distinguish packet overlap, hop overlap and effective same-OBW collision;
- mark corrupted fragments as soft observations or erasures;
- evaluate Header-replica and repeated-observation soft combining;
- quantify capture and near-far behavior;
- add waveform reconstruction/SIC only after blind tracking is stable.

### C4 — Resource-bounded realtime architecture

- replace full derived-IQ files with bounded in-memory track buffers;
- pace file replay at 2.5 MS/s before reconnecting UHD;
- measure stage latency, peak RAM, queue occupancy, CPU and dropped work;
- define overload behavior rather than silently losing samples;
- measure the maximum sustainable number of simultaneous tracks.

### C5 — Finite LEO contact-window goodput

Use independently verified application bits completed before the window closes:

`verified_goodput = valid_application_bits / visibility_window_seconds`

Evaluate coding rate, Header repetitions, payload size, traffic gap, load,
Doppler trajectory, decode latency and bounded retransmission. Packet airtime,
receiver completion time and device energy must be accounted for separately.

## Evidence hierarchy

1. **Unit/vector evidence:** deterministic CRC/FEC/interleaver/hop vectors.
2. **Retained-IQ regression:** exact source hashes and byte counts.
3. **Conditional replay:** real waveforms with declared digital mixing,
   amplitude, CFO, Doppler, fading and AWGN coordinates.
4. **Conducted hardware:** calibrated attenuation and board-side TX truth.
5. **Bench OTA:** recorded antennas, geometry, gain and environment.
6. **LEO emulation:** orbit-derived Doppler/fading/contact trajectories.
7. **Satellite trial:** only this level supports an actual space-link claim.

Evidence must never be promoted across levels. In particular, digital Doppler
is not an orbital trial, packet-time overlap is not same-hop collision, and a
clean bench OTA result is not a sensitivity, range or regulatory claim.

## Required baselines and ablations

- original single-maximum-bin receiver;
- fixed control-estimated CFO separation;
- blind discovery without Header association;
- blind discovery plus greedy Header association;
- blind discovery plus global association;
- optional collision erasure/combining and SIC extensions.

For every variant report user-count error, Header recovery, payload CRC,
application truth, association error, false tracks, packet/hop collisions,
latency, CPU, memory, queue drops and transport health. Use separate development
and held-out recordings; thresholds tuned on a trace cannot be reported as an
unseen result on the same trace.

## Current evidence and immediate gate

The current simultaneous artifact contains two autonomous RP002 CR 1/3 users,
ten packets each, received through one B210 input. Both control-assisted and
mixture-only paths recover 20/20 with zero PHY or application failure. The
blind path uses only the first 4.5 s to discover residual modes at -2258.30 Hz
and +381.47 Hz; the 18 packets beginning after that boundary pass 18/18 with
the estimates frozen. A-only/B-only controls, board identity, sequence truth
and decoder results are not discovery inputs. Track identity is assigned only
after independent application validation.

The immediate gate is now stricter in a different dimension: compute exact
hop-level collision truth and replace full-file two-way separation with a
shared candidate graph and Header-conditioned global association. Sixteen
packet pairs overlap in time, but packet overlap alone is not collision truth.

The first part is now complete. Across 344 hop-time overlap events, five
payload pairs use exactly the same nominal hop center for 0.320052 s. Once the
two boards' fitted CFO/Doppler terms are restored, however, the minimum center
separation is 2594.59 Hz and no event lies within 488.28125 Hz or 1 kHz. The
20/20 result is therefore evidence for blind discovery and resolvable-user
recovery, not same-carrier collision recovery. F3 shared-candidate global
association and an explicit 0–1 kHz residual-CFO mixture sweep are now the
immediate gates.

## Two-week hardware-free program

1. Implement blind CFO/grid-residual discovery and machine-readable reports.
2. Freeze prefix-training/suffix-validation boundaries before tuning.
3. Compute exact packet-, hop- and nominal-OBW overlap truth for the retained
   simultaneous recording.
4. Convert greedy association into a global candidate-track solver.
5. Build a mixer from isolated real packets with declared CFO separation,
   near-far ratio, time offset, Doppler and AWGN coordinates.
6. Run a bounded CFO-separation × near-far × overlap development matrix.
7. Add a paced 2.5 MS/s source and profile CPU, RAM, queue and latency.
8. Freeze promotion gates and plots before new hardware data are collected.

## Publication path

The receiver/measurement paper should focus on blind multi-user acquisition,
global association, real-signal collision recovery and resource bounds. A
satellite-focused systems venue is the most direct first target; the
[International Journal of Satellite Communications and Networking](https://onlinelibrary.wiley.com/page/journal/15420981/homepage/aims.htm)
explicitly covers trials, terminals, interference, performance and signal
processing. A sufficiently general association/scalability contribution may
fit [Computer Networks](https://www.sciencedirect.com/journal/computer-networks)
or ACM Transactions on Sensor Networks.

A later contact-window/cross-layer paper should connect the measured receiver
to device energy, random access, scheduling and verified LEO-window goodput.
That broader end-to-end IoT contribution is the appropriate level for an
ambitious [IEEE Internet of Things Journal](https://ieee-iotj.org/) submission.

## Standard and claim boundary

The current RP002 profiles exercise official waveform-level sync, coding rate,
Header repetition, FCC grid and occupied-channel-width structure. The 32-byte
application truth is intentionally custom. Until regional channel/data-rate
selection and LoRaWAN PHYPayload/MIC processing are added, describe the system
as an RP002-shaped bare-PHY research receiver, not a complete LoRaWAN gateway
or AS923-compliant deployment.
