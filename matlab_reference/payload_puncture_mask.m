function mask = payload_puncture_mask(baseEncodedBits, crCode)
%PAYLOAD_PUNCTURE_MASK LR-FHSS payload puncturing pattern.
% Input is the full rate-1/3 coded length. True entries are transmitted.

if crCode == 3
    mask = true(1, baseEncodedBits); % CR 1/3, no puncturing
    return;
end

basePattern = [1 1 0 0 1 0 1 0 0 0 1 0 1 0 0];
switch crCode
    case 0 % 5/6
        patternLen = 15;
    case 1 % 2/3
        patternLen = 6;
    case 2 % 1/2
        patternLen = 3;
    otherwise
        error('Unsupported LR-FHSS CR code %d.', crCode);
end

mask = false(1, baseEncodedBits);
for k = 1:baseEncodedBits
    mask(k) = basePattern(mod(k-1, patternLen)+1) ~= 0;
end
end
