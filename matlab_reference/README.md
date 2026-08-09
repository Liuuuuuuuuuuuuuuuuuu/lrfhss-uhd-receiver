# LR-FHSS MATLAB Decoder

This project decodes the supplied `g20.fh200.ch0` complex-float32 IQ capture.

## Run

Place the folder at:

`D:\lrfhss_engineering\matlab_decode`

Keep the IQ file at:

`D:\lrfhss_engineering\raw\g20.fh200.ch0`

Then run in MATLAB:

```matlab
cd('D:\lrfhss_engineering\matlab_decode')
run_lrfhss_decode
```

## Decoder pipeline

1. Read little-endian complex float32 IQ (`cf32`)
2. Automatically detect 10 LR-FHSS hops
3. Find Header #1
4. Downconvert and GMSK soft-demodulate
5. Automatically recover bit timing
6. Find sync `0x12AD101B`
7. Header deinterleave
8. Tail-biting rate-1/2 Viterbi
9. Header CRC-8
10. Parse payload length / CR / grid / BW / hopping / hop-sequence ID
11. Refine the last Header timing using the sync word
12. Demodulate all payload hops with per-hop residual CFO and timing correction
13. Remove the 2 guard bits from each payload fragment
14. Payload deinterleave
15. Depuncture according to CR
16. Rate-1/3 Viterbi with six zero tail bits
17. Payload CRC-16 (`poly=0x755B`, `init=0xFFFF`)
18. LR-FHSS dewhitening and payload byte output

## Expected payload for this capture

The supplied capture decodes with payload CRC-16 PASS (`0x5094`).

Decoded 32 bytes:

`B7 F8 00 C8 01 02 59 08 C9 23 9E 1A 32 C4 0F 2F 13 0B 2C 96 2F 2D 91 BE F1 80 87 D0 7C 32 3F 5B`

See `EXPECTED_OUTPUT.txt` for the complete expected result.

## MATLAB requirement

`resample` is used for anti-aliased decimation, so Signal Processing Toolbox is recommended/required depending on MATLAB installation.

## Hop-sequence verification

After Header and Payload decoding pass, the decoder now regenerates the LR-FHSS hopping sequence from the decoded 9-bit Hop Sequence ID and compares every detected carrier against theory.

For this capture (`hop sequence ID = 0x13A`, BW code 9, FCC grid, 3 headers):

- Ngrid = 62
- LFSR polynomial = 54 (`0x36`)
- XOR seed = 58 (`0x3A`)
- Initial skipped PRNG hops = `4 - 3 = 1`
- Grid spacing = 25.390625 kHz
- The common transmitter/receiver RF offset is estimated and removed before checking the relative hopping pattern.
- Expected residuals for `g20.fh200.ch0` are on the order of one FFT bin or less (roughly tens of Hz).
