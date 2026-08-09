clear; clc;

cfg = lrfhss_config();

fprintf('===== LR-FHSS MATLAB Decoder =====\n');
fprintf('IQ file : %s\n', cfg.iqFile);
fprintf('Fs      : %.3f MHz\n', cfg.fs/1e6);
fprintf('Fc      : %.6f MHz\n', cfg.fc/1e6);
fprintf('Sync    : 0x%08X\n\n', cfg.syncWord);

[iq, meta] = read_iq_cf32(cfg.iqFile, cfg);
fprintf('Samples : %d complex samples\n', meta.complexSamples);
fprintf('Duration: %.6f s\n', meta.durationSec);
fprintf('Samples/bit: %.3f\n\n', cfg.samplesPerBit);

[hops, hopDbg] = detect_hops(iq, cfg); %#ok<NASGU>
fprintf('===== Detected Hops =====\n');
disp(hops(:, {'Hop','Start_s','End_s','Duration_ms','RF_MHz','Type'}));
fprintf('Detected %d hops (expected %d).\n\n', height(hops), cfg.expectedHops);

[hdr, hdrDbg] = decode_header1(iq, hops, cfg); %#ok<NASGU>

fprintf('===== Header #1 =====\n');
fprintf('Header RF          : %.6f MHz\n', hdr.headerRFHz/1e6);
fprintf('Header start       : %.6f s\n', hdr.headerStartTime);
fprintf('Sync start         : %.6f s\n', hdr.syncStartTime);
fprintf('Found sync         : 0x%08X\n', hdr.syncWord);
fprintf('Sync bit errors    : %d / 32\n', hdr.syncMismatch);
fprintf('Sync correlation   : %.4f\n', hdr.syncCorrelation);
fprintf('Bit timing phase   : %d / %d samples\n', hdr.bitTimingPhase, hdr.samplesPerBitAfterDecimation);
fprintf('Residual CFO       : %.2f Hz\n', hdr.residualCfoHz);
fprintf('Viterbi cost       : %.6f\n', hdr.viterbiCost);
fprintf('CRC-8              : %s (RX=0x%02X, calc=0x%02X)\n\n', passfail(hdr.crcPass), hdr.crcReceived, hdr.crcCalculated);

fprintf('===== Decoded LR-FHSS Header Fields =====\n');
fprintf('Payload length     : %d bytes\n', hdr.payloadLength);
fprintf('Modulation         : %s (code %d)\n', hdr.modulation, hdr.modulationCode);
fprintf('CR                 : %s (code %d)\n', hdr.cr, hdr.crCode);
fprintf('Grid               : %s\n', hdr.grid);
fprintf('Hopping            : %d\n', hdr.hoppingEnabled);
fprintf('BW                 : %.1f kHz (code %d)\n', hdr.bandwidthKHz, hdr.bwCode);
fprintf('Hop sequence ID    : %d (%s)\n', hdr.hopSequence, hdr.hopSequenceHex);
fprintf('Header sync index  : %d\n', hdr.syncIndex);
fprintf('Estimated headers  : %d\n', hdr.headerCountEstimate);
fprintf('Expected payload hops: %d\n', hdr.expectedPayloadHops);
fprintf('Expected total hops  : %d\n', hdr.expectedTotalHops);

if hdr.crcPass && height(hops) == hdr.expectedTotalHops
    fprintf('\nCHECK: Header CRC PASS and detected hop count matches decoded header.\n\n');
else
    fprintf('\nCHECK: One or more Header consistency checks did not pass.\n\n');
end

if ~hdr.crcPass
    error('Stopping before payload decode because Header CRC-8 failed.');
end

[payload, payloadDbg] = decode_payload(iq,hops,hdr,cfg); %#ok<NASGU>

fprintf('===== Payload Hop Demodulation =====\n');
disp(payload.fragmentTable);
fprintf('Last Header start  : %.6f s\n',payload.lastHeaderStart);
fprintf('First Payload start: %.6f s\n',payload.firstPayloadStart);
fprintf('FEC input bits     : %d\n',payload.baseInputBits);
fprintf('Rate-1/3 bits      : %d\n',payload.baseEncodedBits);
fprintf('After puncturing   : %d bits\n',payload.puncturedBits);
fprintf('Fragment widths    : ');
fprintf('%d ',payload.fragmentWidths);
fprintf('\n');
fprintf('Payload Viterbi cost: %.6f\n',payload.viterbiCost);
fprintf('Tail bits zero       : %s\n',passfail(payload.viterbiTailZeroPass));
fprintf('CRC-16               : %s (RX=0x%04X, calc=0x%04X)\n\n', ...
    passfail(payload.crcPass),payload.crcReceived,payload.crcCalculated);

fprintf('===== Decoded Payload =====\n');
fprintf('Whitened bytes (%d):\n%s\n\n',numel(payload.whitenedPayloadBytes),payload.whitenedHex);
fprintf('Payload bytes (%d):\n%s\n',numel(payload.payloadBytes),payload.hex);
fprintf('ASCII preview:\n%s\n\n',payload.ascii);

if payload.crcPass
    fprintf('CHECK: FULL LR-FHSS PAYLOAD DECODE PASS.\n');
else
    fprintf('CHECK: Payload FEC completed, but CRC-16 FAILED.\n');
end

[hopCheck, hopSeqDbg] = compare_hop_sequence(hops,hdr,cfg); %#ok<NASGU>

fprintf('\n===== Hop Sequence Verification =====\n');
fprintf('Hop sequence ID      : %d (%s)\n', hdr.hopSequence, hdr.hopSequenceHex);
fprintf('Ngrid                : %d\n', hopCheck.info.nGrid);
fprintf('LFSR polynomial      : %d (0x%X)\n', hopCheck.info.polynomial, hopCheck.info.polynomial);
fprintf('XOR seed             : %d (0x%X)\n', hopCheck.info.seed, hopCheck.info.seed);
fprintf('Initial PRNG hops skipped: %d\n', hopCheck.info.initialSkip);
fprintf('Grid step            : %.6f kHz\n', hopCheck.info.gridStepHz/1e3);
fprintf('Estimated common RF offset: %+.2f Hz\n', hopCheck.commonOffsetHz);
fprintf('Residual RMSE        : %.2f Hz\n', hopCheck.rmseResidualHz);
fprintf('Max |residual|       : %.2f Hz\n\n', hopCheck.maxAbsResidualHz);
disp(hopCheck.table);

if hopCheck.matchPass
    fprintf('CHECK: HOP SEQUENCE %s MATCHES ALL DETECTED HOPS.\n', hdr.hopSequenceHex);
else
    fprintf('CHECK: Hop sequence residual exceeds %.1f Hz tolerance.\n', hopCheck.toleranceHz);
end

function s = passfail(v)
if v
    s = 'PASS';
else
    s = 'FAIL';
end
end
