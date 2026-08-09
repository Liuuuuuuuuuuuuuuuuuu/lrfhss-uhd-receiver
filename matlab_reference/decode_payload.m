function [out, dbg] = decode_payload(iq, hops, hdr, cfg)
%DECODE_PAYLOAD Decode all LR-FHSS payload fragments after a valid header.
%
% Pipeline:
%   refine last header start from sync -> schedule payload hops
%   per-hop downconversion/GMSK soft demod/timing/CFO correction
%   remove 2 guard bits -> payload deinterleave -> depuncture
%   rate-1/3 Viterbi -> CRC-16 -> dewhitening

if ~hdr.crcPass
    error('Payload decode requires a CRC-valid LR-FHSS header.');
end

headerRows = find(strcmp(hops.Type,'Header'));
payloadRows = find(strcmp(hops.Type,'Payload'));

if numel(headerRows) < hdr.headerCountEstimate
    error('Detected only %d Header hops, but Header #1 indicates %d.', ...
        numel(headerRows), hdr.headerCountEstimate);
end
if numel(payloadRows) < hdr.expectedPayloadHops
    error('Detected only %d payload hops, but decoded header expects %d.', ...
        numel(payloadRows), hdr.expectedPayloadHops);
end

headerRows = headerRows(1:hdr.headerCountEstimate);
payloadRows = payloadRows(1:hdr.expectedPayloadHops);
lastHeaderRow = headerRows(end);
[lastHeaderStart, lastHdrDbg] = refine_header_start(iq,hops(lastHeaderRow,:),cfg);
firstPayloadStart = lastHeaderStart + cfg.headerDuration;

inputBits = (hdr.payloadLength + 2)*8 + 6; % payload + CRC16 + 6 zero tail bits
baseEncodedBits = inputBits*3;
keepMask = payload_puncture_mask(baseEncodedBits,hdr.crCode);
puncturedBits = sum(keepMask);

if puncturedBits ~= hdr.payloadCodedBits
    error('Header coded-bit count (%d) disagrees with puncture mask (%d).', ...
        hdr.payloadCodedBits,puncturedBits);
end

fragWidths = 48*ones(1,hdr.expectedPayloadHops);
remaining = puncturedBits;
for k = 1:numel(fragWidths)
    fragWidths(k) = min(48,remaining);
    remaining = remaining-fragWidths(k);
end
if remaining ~= 0
    error('Could not distribute payload coded bits across fragments.');
end

physicalSoft = zeros(1,puncturedBits);
fragmentInfo = cell(1,numel(payloadRows));
writePos = 1;

for k = 1:numel(payloadRows)
    hop = hops(payloadRows(k),:);
    expectedStart = firstPayloadStart + (k-1)*cfg.payloadDuration;
    [fragSoft, info, fragDbg] = demod_payload_fragment(iq,hop,expectedStart,cfg,hdr.demodPolarity); %#ok<ASGLU>

    width = fragWidths(k);
    if numel(fragSoft) < 2+width
        error('Payload hop %d returned too few physical bits.',k);
    end

    dataSoft = fragSoft(3:2+width); % remove two guard bits
    physicalSoft(writePos:writePos+width-1) = dataSoft;
    writePos = writePos+width;

    info.fragment = k;
    info.detectedHop = double(hop.Hop);
    info.rfMHz = double(hop.RF_MHz);
    info.expectedStart = expectedStart;
    info.codedBits = width;
    fragmentInfo{k} = info;
end

% Invert the diagonal LR-FHSS payload interleaver.
pos = payload_interleaver_positions(puncturedBits);
puncturedSoft = zeros(1,puncturedBits);
puncturedSoft(pos) = physicalSoft;

% Restore the erased rate-1/3 coded positions for Viterbi.
depuncturedSoft = zeros(1,baseEncodedBits);
depuncturedSoft(keepMask) = puncturedSoft;
vit = viterbi_payload(depuncturedSoft,keepMask);

byteBits = (hdr.payloadLength+2)*8;
if numel(vit.bits) ~= inputBits
    error('Viterbi returned %d bits; expected %d.',numel(vit.bits),inputBits);
end
codedBytes = bits_to_bytes_msb(vit.bits(1:byteBits));
whitenedPayload = codedBytes(1:hdr.payloadLength);
rxCrc = bitor(bitshift(uint16(codedBytes(hdr.payloadLength+1)),8), ...
              uint16(codedBytes(hdr.payloadLength+2)));
calcCrc = crc16_lrfhss(whitenedPayload);
crcPass = rxCrc == calcCrc;
payloadBytes = dewhiten_payload(whitenedPayload);

% Build a compact table for command-window inspection.
fragNo = (1:numel(fragmentInfo)).';
hopNo = zeros(size(fragNo));
startS = zeros(size(fragNo));
rfMHz = zeros(size(fragNo));
timingAdjust = zeros(size(fragNo));
residualCfo = zeros(size(fragNo));
quality = zeros(size(fragNo));
guard2Soft = zeros(size(fragNo));
codedCount = zeros(size(fragNo));
for k = 1:numel(fragmentInfo)
    fi = fragmentInfo{k};
    hopNo(k) = fi.detectedHop;
    startS(k) = fi.expectedStart;
    rfMHz(k) = fi.rfMHz;
    timingAdjust(k) = fi.timingAdjustSamples;
    residualCfo(k) = fi.residualCfoHz;
    quality(k) = fi.quality;
    guard2Soft(k) = fi.guard2Soft;
    codedCount(k) = fi.codedBits;
end
fragmentTable = table(fragNo,hopNo,startS,rfMHz,codedCount,timingAdjust,residualCfo,quality,guard2Soft, ...
    'VariableNames',{'Fragment','Hop','Start_s','RF_MHz','CodedBits','TimingAdj_samp','ResidualCFO_Hz','Quality','Guard2Soft'});

out.payloadBytes = payloadBytes;
out.whitenedPayloadBytes = whitenedPayload;
out.crcPass = crcPass;
out.crcReceived = rxCrc;
out.crcCalculated = calcCrc;
out.viterbiCost = vit.cost;
out.viterbiTailZeroPass = vit.tailZeroPass;
out.viterbiBits = vit.bits;
out.baseInputBits = inputBits;
out.baseEncodedBits = baseEncodedBits;
out.puncturedBits = puncturedBits;
out.fragmentWidths = fragWidths;
out.fragmentTable = fragmentTable;
out.lastHeaderStart = lastHeaderStart;
out.firstPayloadStart = firstPayloadStart;
out.hex = bytes_hex(payloadBytes);
out.ascii = bytes_ascii(payloadBytes);
out.whitenedHex = bytes_hex(whitenedPayload);

dbg.lastHeader = lastHdrDbg;
dbg.physicalSoft = physicalSoft;
dbg.interleaverPositions = pos;
dbg.puncturedSoft = puncturedSoft;
dbg.depuncturedSoft = depuncturedSoft;
dbg.viterbi = vit;
dbg.fragmentInfo = fragmentInfo;
end

function [headerStartTime, dbg] = refine_header_start(iq,h,cfg)
% Locate the sync word in a known Header hop to get sub-hop timing.
captureDuration = numel(iq)/cfg.fs;
t0 = max(0,double(h.Start_s)-cfg.headerPadSec);
t1 = min(captureDuration,double(h.End_s)+cfg.headerPadSec);
i0 = max(1,floor(t0*cfg.fs)+1);
i1 = min(numel(iq),ceil(t1*cfg.fs));
x = double(iq(i0:i1));

n = (0:numel(x)-1).';
bb = x .* exp(-1j*2*pi*double(h.FreqOffset_Hz)*n/cfg.fs);
[y,fsd,sps] = decimate_for_demod(bb,cfg);
metric = gmsk_metric(y,sps);

syncBits = sync_bits_12ad101b(cfg.syncWord);
syncTarget = 2*double(syncBits)-1;
bestMismatch = inf;
bestCorr = -inf;
bestHeaderStart = NaN;
bestPhase = NaN;
bestPolarity = NaN;

for phase = 1:sps
    vals = metric(phase:sps:end).';
    finiteVals = vals(isfinite(vals));
    if numel(finiteVals) < 80, continue; end
    sv = sort(finiteVals);
    nsv = numel(sv);
    p20 = sv(max(1,round(0.20*nsv)));
    p80 = sv(min(nsv,round(0.80*nsv)));
    offset = 0.5*(p20+p80);

    for polarity = [1 -1]
        soft = polarity*(vals-offset);
        hard = soft>0;
        for ss = 1:(numel(soft)-31)
            w = soft(ss:ss+31);
            if any(~isfinite(w)), continue; end
            mismatch = sum(hard(ss:ss+31) ~= syncBits);
            corr = sum(w.*syncTarget)/(sqrt(sum(w.^2))*sqrt(sum(syncTarget.^2))+eps);
            headerStart = ss-(cfg.syncPhysicalStartBit-1);
            if headerStart < 1 || headerStart+cfg.headerBits-1 > numel(soft)
                continue;
            end

            if mismatch < bestMismatch || (mismatch==bestMismatch && corr>bestCorr)
                bestMismatch = mismatch;
                bestCorr = corr;
                bestPhase = phase;
                bestPolarity = polarity;
                centerIdxD = phase+(headerStart-1)*sps;
                bestHeaderStart = (i0-1)/cfg.fs+(centerIdxD-1)/fsd-0.5/cfg.bitRate;
            end
        end
    end
end

if ~isfinite(bestHeaderStart) || bestMismatch > cfg.maxSyncBitErrors
    error('Could not refine the final Header hop from the LR-FHSS sync word.');
end
headerStartTime = bestHeaderStart;
dbg.syncMismatch = bestMismatch;
dbg.syncCorrelation = bestCorr;
dbg.phase = bestPhase;
dbg.polarity = bestPolarity;
dbg.fsd = fsd;
end

function [soft,info,dbg] = demod_payload_fragment(iq,h,expectedStart,cfg,polarity)
% Recover one 50-symbol payload hop. The first guard symbol is often
% disturbed by the frequency jump, so timing quality ignores it and uses
% the second guard bit plus the payload clusters.
numPhysicalBits = cfg.payloadFragmentBits;
pad = cfg.payloadPadSec;
t0 = max(0,expectedStart-pad);
t1 = min(numel(iq)/cfg.fs,expectedStart+cfg.payloadDuration+pad);
i0 = max(1,floor(t0*cfg.fs)+1);
i1 = min(numel(iq),ceil(t1*cfg.fs));
x = double(iq(i0:i1));

n = (0:numel(x)-1).';
bb = x .* exp(-1j*2*pi*double(h.FreqOffset_Hz)*n/cfg.fs);
[y,fsd,sps] = decimate_for_demod(bb,cfg);
metric = gmsk_metric(y,sps);

firstInputTime = (i0-1)/cfg.fs;
predictedCenter = 1+(expectedStart+0.5/cfg.bitRate-firstInputTime)*fsd;

bestScore = -inf;
bestSoft = [];
bestDelta = NaN;
bestOffset = NaN;
bestQuality = NaN;

for delta = -cfg.payloadTimingSearchSamples:cfg.payloadTimingSearchSamples
    centers = round(predictedCenter+delta+(0:numPhysicalBits-1)*sps);
    if centers(1) < 1 || centers(end) > numel(metric)
        continue;
    end
    vals = polarity*metric(centers).';
    if any(~isfinite(vals)), continue; end

    med = median(vals);
    lo = vals(vals<med);
    hi = vals(vals>=med);
    if numel(lo)<5 || numel(hi)<5
        continue;
    end
    offset = 0.5*(median(lo)+median(hi));
    thisSoft = vals-offset;

    dataAbs = abs(thisSoft(3:end));
    amp = median(dataAbs);
    scatter = median(abs(dataAbs-amp));
    quality = amp/(scatter+1e-6);

    % Guard bit #2 should be logical zero => negative soft value. Guard #1
    % is intentionally not trusted because the RF hop transition disturbs it.
    guardPenalty = 0;
    if thisSoft(2) > 0
        guardPenalty = 50;
    end
    score = quality-guardPenalty-0.01*abs(delta);

    if score > bestScore
        bestScore = score;
        bestSoft = thisSoft;
        bestDelta = delta;
        bestOffset = offset;
        bestQuality = quality;
    end
end

if isempty(bestSoft)
    error('Could not recover bit timing for payload hop %d.',double(h.Hop));
end

soft = bestSoft;
info.timingAdjustSamples = bestDelta;
info.metricOffset = bestOffset;
info.residualCfoHz = bestOffset*fsd/(2*pi);
info.quality = bestQuality;
info.guard1Soft = soft(1);
info.guard2Soft = soft(2);
info.samplesPerBit = sps;

dbg.y = y;
dbg.metric = metric;
dbg.predictedCenter = predictedCenter;
dbg.fsd = fsd;
end

function [y,fsd,sps] = decimate_for_demod(bb,cfg)
targetFs = cfg.bitRate*cfg.demodSps;
Dexact = cfg.fs/targetFs;
D = round(Dexact);
if abs(Dexact-D) < 1e-9
    y = resample(bb,1,D);
    fsd = cfg.fs/D;
else
    [p,q] = rat(targetFs/cfg.fs,1e-12);
    y = resample(bb,p,q);
    fsd = cfg.fs*p/q;
end
sps = round(fsd/cfg.bitRate);
if abs(fsd/cfg.bitRate-sps)>1e-6
    error('Payload demod samples/bit is not close to an integer.');
end
end

function metric = gmsk_metric(y,sps)
qtr = max(1,round(sps/4));
metric = nan(size(y));
for k = qtr+1:numel(y)-qtr
    metric(k) = angle(y(k+qtr)*conj(y(k-qtr)))/(2*qtr);
end
end

function s = bytes_hex(bytes)
bytes = uint8(bytes(:).');
if isempty(bytes)
    s = '';
    return;
end
s = sprintf('%02X ',bytes);
s = strtrim(s);
end

function s = bytes_ascii(bytes)
b = double(bytes(:).');
c = repmat('.',1,numel(b));
printable = b>=32 & b<=126;
c(printable) = char(b(printable));
s = c;
end
