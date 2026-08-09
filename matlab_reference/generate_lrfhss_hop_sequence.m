function [seq, info] = generate_lrfhss_hop_sequence(hdr, cfg, numHops)
%GENERATE_LRFHSS_HOP_SEQUENCE Generate theoretical LR-FHSS hop frequencies.
% Implements the Semtech/RadioLib LR-FHSS LFSR hopping rule, including:
%   - bandwidth-dependent Ngrid
%   - polynomial/seed selection from 9-bit Hop Sequence ID
%   - initial skipped hops: 4 - header_count
%   - FCC/non-FCC grid spacing
%   - alternating header sync-word half-symbol frequency correction
%
% The returned RF frequencies are referenced to cfg.fc.

if nargin < 3 || isempty(numHops)
    numHops = hdr.expectedTotalHops;
end

channelCount = [80 176 280 376 688 792 1480 1584 3120 3224];
poly1 = [33 45 48 51 54 57];
poly2 = [65 68 71 72];
poly3 = [142 149];

if hdr.bwCode < 0 || hdr.bwCode > 9
    error('Unsupported LR-FHSS BW code %d.', hdr.bwCode);
end

if hdr.gridCode == 1
    channelsPerGrid = 8;
    gridPllSteps = 4096;
else
    channelsPerGrid = 52;
    gridPllSteps = 26624;
end

nGrid = channelCount(hdr.bwCode + 1) / channelsPerGrid;
if abs(nGrid - round(nGrid)) > 1e-12
    error('Invalid Ngrid derived from BW/grid configuration.');
end
nGrid = round(nGrid);

hopSeq = uint16(hdr.hopSequence);

switch nGrid
    case {10,22,28,30,35,47}
        state = uint16(6);
        pidx = bitshift(hopSeq, -6) + 1;
        if pidx > numel(poly1) || hopSeq >= 384
            error('Invalid hop sequence ID %d for Ngrid=%d.', hopSeq, nGrid);
        end
        polynomial = uint16(poly1(pidx));
        seed = bitand(hopSeq, uint16(63));

    case {60,62}
        state = uint16(56);
        pidx = bitshift(hopSeq, -6) + 1;
        if pidx > numel(poly1) || hopSeq >= 384
            error('Invalid hop sequence ID %d for Ngrid=%d.', hopSeq, nGrid);
        end
        polynomial = uint16(poly1(pidx));
        seed = bitand(hopSeq, uint16(63));

    case {86,99}
        state = uint16(6);
        pidx = bitshift(hopSeq, -7) + 1;
        if pidx > numel(poly2)
            error('Invalid hop sequence ID %d for Ngrid=%d.', hopSeq, nGrid);
        end
        polynomial = uint16(poly2(pidx));
        seed = bitand(hopSeq, uint16(127));

    case {185,198}
        state = uint16(6);
        pidx = bitshift(hopSeq, -8) + 1;
        if pidx > numel(poly3)
            error('Invalid hop sequence ID %d for Ngrid=%d.', hopSeq, nGrid);
        end
        polynomial = uint16(poly3(pidx));
        seed = bitand(hopSeq, uint16(255));

    case {390,403}
        state = uint16(6);
        polynomial = uint16(264);
        seed = hopSeq;

    otherwise
        error('Unsupported LR-FHSS Ngrid=%d.', nGrid);
end

pllStepHz = 32e6 / 2^25;         % 0.95367431640625 Hz
gridStepHz = gridPllSteps * pllStepHz;
halfChannelHz = 512 * pllStepHz; % 488.28125 Hz
syncCorrectionHz = 256 * pllStepHz; % 244.140625 Hz

gridOffset = (1 + mod(nGrid,2)) * (channelsPerGrid/2);
headerCount = hdr.headerCountEstimate;
skipCount = max(0, 4 - headerCount);

% Per LR-FHSS transmitter/receiver implementation, skip the frequencies in
% the set [0, 4-header_count) before the first transmitted hop.
if hdr.hoppingEnabled
    for k = 1:skipCount
        [~, state] = next_hop(state, nGrid, polynomial, seed);
    end
end

hopNumber = (1:numHops).';
prngHop = zeros(numHops,1);
freqTable = zeros(numHops,1);
headerCorrection = zeros(numHops,1);
offsetHz = zeros(numHops,1);
rfHz = zeros(numHops,1);

for k = 1:numHops
    if hdr.hoppingEnabled
        [hopValue, state] = next_hop(state, nGrid, polynomial, seed);
        ft = double(hopValue) - 1;
    else
        ft = mod(double(hopSeq), nGrid);
        hopValue = uint16(ft + 1);
    end

    if ft >= floor(nGrid/2)
        ft = ft - nGrid;
    end

    corr = 0;
    currentHopZeroBased = k - 1;
    if hdr.hoppingEnabled && currentHopZeroBased < headerCount
        if mod(headerCount - currentHopZeroBased, 2) == 0
            corr = syncCorrectionHz;
        end
    end

    off = -ft * gridStepHz - gridOffset * halfChannelHz + corr;

    prngHop(k) = double(hopValue);
    freqTable(k) = ft;
    headerCorrection(k) = corr;
    offsetHz(k) = off;
    rfHz(k) = cfg.fc + off;
end

seq = table(hopNumber, prngHop, freqTable, offsetHz/1e3, rfHz/1e6, headerCorrection, ...
    'VariableNames', {'Hop','PRNGHop','FreqTable','Offset_kHz','TheoryRF_MHz','HeaderCorrection_Hz'});

info.nGrid = nGrid;
info.channelsPerGrid = channelsPerGrid;
info.gridStepHz = gridStepHz;
info.gridOffset = gridOffset;
info.polynomial = double(polynomial);
info.seed = double(seed);
info.initialSkip = skipCount;
info.pllStepHz = pllStepHz;
info.syncCorrectionHz = syncCorrectionHz;
end

function [hop, state] = next_hop(state, nGrid, polynomial, seed)
while true
    lsb = bitand(state, uint16(1));
    state = bitshift(state, -1);
    if lsb ~= 0
        state = bitxor(state, polynomial);
    end

    hop = seed;
    if hop ~= state
        hop = bitxor(hop, state);
    end

    if double(hop) <= nGrid
        return;
    end
end
end
