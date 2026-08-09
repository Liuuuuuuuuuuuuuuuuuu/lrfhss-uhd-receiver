function positions = payload_interleaver_positions(nBits)
%PAYLOAD_INTERLEAVER_POSITIONS Invertible LR-FHSS payload interleaver map.
% positions(j) is the original punctured-code bit position (1-based) that
% was transmitted as the j-th payload data bit across the fragments.

step0 = 0;
while step0*step0 < nBits
    step0 = step0 + 1;
end
stepV = floor(step0/2);
step = 2*step0;

positions = zeros(1, nBits);
pos = 0;
stIdx = 0;
stIdxInit = 0;
outIdx = 1;
bitsLeft = nBits;

while bitsLeft > 0
    rowWidth = min(bitsLeft, 48);
    for j = 1:rowWidth %#ok<NASGU>
        positions(outIdx) = pos + 1;
        outIdx = outIdx + 1;

        pos = pos + step;
        if pos >= nBits
            stIdx = stIdx + stepV;
            if stIdx >= step
                stIdxInit = stIdxInit + 1;
                stIdx = stIdxInit;
            end
            pos = stIdx;
        end
    end
    bitsLeft = bitsLeft - 48;
end

if numel(unique(positions)) ~= nBits || min(positions) ~= 1 || max(positions) ~= nBits
    error('Payload interleaver map is not a permutation.');
end
end
