function [out, dbg] = decode_header1(iq, hops, cfg)
%DECODE_HEADER1 Downconvert, GMSK-demodulate, recover timing/sync, Viterbi + CRC.

if isempty(hops)
    error('Hop table is empty.');
end

% Header #1 is the first long hop in an LR-FHSS packet.
headerRows = find(strcmp(hops.Type, 'Header'));
if isempty(headerRows)
    error('No Header-like hop was detected.');
end
hidx = headerRows(1);
h = hops(hidx,:);

captureDuration = numel(iq)/cfg.fs;
t0 = max(0, h.Start_s - cfg.headerPadSec);
t1 = min(captureDuration, h.End_s + cfg.headerPadSec);
i0 = max(1, floor(t0*cfg.fs)+1);
i1 = min(numel(iq), ceil(t1*cfg.fs));
x = double(iq(i0:i1));

% Mix the detected hop to baseband.
n = (0:numel(x)-1).';
bb = x .* exp(-1j*2*pi*double(h.FreqOffset_Hz)*n/cfg.fs);

% Decimate to a small integer number of samples/bit.
targetFs = cfg.bitRate * cfg.demodSps;
Dexact = cfg.fs / targetFs;
D = round(Dexact);
if abs(Dexact-D) < 1e-9
    y = resample(bb, 1, D);
    fsd = cfg.fs/D;
else
    [p,q] = rat(targetFs/cfg.fs, 1e-12);
    y = resample(bb, p, q);
    fsd = cfg.fs*p/q;
end

sps = round(fsd/cfg.bitRate);
if abs(fsd/cfg.bitRate-sps) > 1e-6
    error('Demodulated samples/bit is not close to an integer.');
end

% GMSK/MSK discriminator: phase slope across +/- 1/4 symbol.
qtr = max(1, round(sps/4));
metric = nan(size(y));
for k = qtr+1:numel(y)-qtr
    metric(k) = angle(y(k+qtr)*conj(y(k-qtr))) / (2*qtr);
end

syncBits = sync_bits_12ad101b(cfg.syncWord);
syncTarget = 2*double(syncBits)-1;
best = [];

for phase = 1:sps
    vals = metric(phase:sps:end).';
    finiteVals = vals(isfinite(vals));
    if numel(finiteVals) < 80, continue; end
    sv = sort(finiteVals);
    nsv = numel(sv);
    p20 = sv(max(1, round(0.20*nsv)));
    p80 = sv(min(nsv, round(0.80*nsv)));
    freqOffsetMetric = 0.5*(p20+p80);

    for polarity = [1 -1]
        soft = polarity*(vals - freqOffsetMetric);
        hard = soft > 0;

        for syncStart = 1:(numel(soft)-31)
            w = soft(syncStart:syncStart+31);
            if any(~isfinite(w)), continue; end
            mismatch = sum(hard(syncStart:syncStart+31) ~= syncBits);
            corr = sum(w .* syncTarget) / (sqrt(sum(w.^2))*sqrt(sum(syncTarget.^2)) + eps);

            if mismatch > cfg.maxSyncBitErrors || corr < cfg.minSyncCorrelation
                continue;
            end

            headerStart = syncStart - (cfg.syncPhysicalStartBit-1);
            if headerStart < 1 || headerStart+cfg.headerBits-1 > numel(soft)
                continue;
            end

            hdrSoft = soft(headerStart:headerStart+cfg.headerBits-1);
            % Physical header: 2 guard, 40 coded, 32 sync, 40 coded.
            physical80 = [hdrSoft(3:42), hdrSoft(75:114)];
            deint = deinterleave_header(physical80);
            dec = viterbi_header(deint);

            candidate.phase = phase;
            candidate.polarity = polarity;
            candidate.syncStart = syncStart;
            candidate.headerStart = headerStart;
            candidate.syncMismatch = mismatch;
            candidate.syncCorrelation = corr;
            candidate.freqMetricOffset = freqOffsetMetric;
            candidate.deintSoft = deint;
            candidate.decoder = dec;

            if isempty(best) || is_better(candidate, best)
                best = candidate;
            end
        end
    end
end

if isempty(best)
    error(['Could not find the LR-FHSS sync / header. ', ...
           'Check hop frequency, sample rate, or raise cfg.maxSyncBitErrors.']);
end

hdr = parse_lrfhss_header(best.decoder.bits);

% Convert timing result back to capture time. headerStart points to the center
% of the first physical header bit; subtract half a bit for the boundary.
centerIdxD = best.phase + (best.headerStart-1)*sps;
headerStartTime = (i0-1)/cfg.fs + (centerIdxD-1)/fsd - 0.5/cfg.bitRate;
syncStartTime = headerStartTime + (cfg.syncPhysicalStartBit-1)/cfg.bitRate;
residualCfoHz = best.freqMetricOffset * fsd/(2*pi);

out = hdr;
out.crcPass = best.decoder.crcPass;
out.crcReceived = best.decoder.crcReceived;
out.crcCalculated = best.decoder.crcCalculated;
out.viterbiCost = best.decoder.cost;
out.tailBitingState = best.decoder.state;
out.syncWord = cfg.syncWord;
out.syncMismatch = best.syncMismatch;
out.syncCorrelation = best.syncCorrelation;
out.bitTimingPhase = best.phase;
out.samplesPerBitAfterDecimation = sps;
out.headerStartTime = headerStartTime;
out.syncStartTime = syncStartTime;
out.residualCfoHz = residualCfoHz;
out.headerHopIndex = hidx;
out.headerRFHz = cfg.fc + double(h.FreqOffset_Hz);
out.demodPolarity = best.polarity;

dbg.y = y;
dbg.metric = metric;
dbg.best = best;
dbg.syncBits = syncBits;
dbg.t0 = t0;
dbg.fsd = fsd;

if cfg.makePlots
    vals = metric(best.phase:sps:end).';
    soft = best.polarity*(vals-best.freqMetricOffset);
    hs = best.headerStart;
    figure('Name','Header #1 GMSK soft bits');
    stem(0:cfg.headerBits-1, soft(hs:hs+cfg.headerBits-1), '.');
    hold on; yline(0,'--');
    xline(42,'--','Sync start'); xline(74,'--','Sync end');
    xlabel('Physical header bit index (0-based)'); ylabel('GMSK soft value'); grid on;
    title(sprintf('Header #1 timing phase %d/%d, CRC %d', best.phase, sps, best.decoder.crcPass));
end
end

function tf = is_better(a, b)
% Prefer CRC pass, then lower Viterbi cost, then fewer sync mismatches,
% then higher sync correlation.
if a.decoder.crcPass ~= b.decoder.crcPass
    tf = a.decoder.crcPass;
    return;
end
if abs(a.decoder.cost-b.decoder.cost) > 1e-12
    tf = a.decoder.cost < b.decoder.cost;
    return;
end
if a.syncMismatch ~= b.syncMismatch
    tf = a.syncMismatch < b.syncMismatch;
    return;
end
tf = a.syncCorrelation > b.syncCorrelation;
end
