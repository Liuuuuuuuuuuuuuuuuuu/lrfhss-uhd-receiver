function hdr = parse_lrfhss_header(bits)
%PARSE_LRFHSS_HEADER Parse the 40 decoded LR-FHSS header bits.

if numel(bits) ~= 40
    error('Decoded LR-FHSS header must contain 40 bits.');
end
bits = double(bits(:).');

hdr.payloadLength = double(bits_to_uint(bits(1:8)));
hdr.modulationCode = double(bits_to_uint(bits(9:11)));
hdr.crCode = double(bits_to_uint(bits(12:13)));
hdr.gridCode = double(bits(14));
hdr.hoppingEnabled = logical(bits(15));
hdr.bwCode = double(bits_to_uint(bits(16:19)));
hdr.hopSequence = double(bits_to_uint(bits(20:28)));
hdr.syncIndex = double(bits_to_uint(bits(29:30)));
hdr.futureUse = double(bits_to_uint(bits(31:32)));
hdr.crc = double(bits_to_uint(bits(33:40)));

modNames = {'GMSK','code 1','code 2','code 3','code 4','code 5','code 6','code 7'};
crNames = {'5/6','2/3','1/2','1/3'};
bwKHz = [39.06 85.94 136.72 183.59 335.94 386.72 722.66 773.44 1523.4 1574.2];

if hdr.modulationCode+1 <= numel(modNames)
    hdr.modulation = modNames{hdr.modulationCode+1};
else
    hdr.modulation = sprintf('unknown(%d)', hdr.modulationCode);
end
if hdr.crCode+1 <= numel(crNames)
    hdr.cr = crNames{hdr.crCode+1};
else
    hdr.cr = sprintf('unknown(%d)', hdr.crCode);
end
if hdr.bwCode+1 <= numel(bwKHz)
    hdr.bandwidthKHz = bwKHz(hdr.bwCode+1);
else
    hdr.bandwidthKHz = NaN;
end

if hdr.gridCode == 0
    hdr.grid = '25.390625 kHz (FCC grid)';
else
    hdr.grid = '3.90625 kHz (non-FCC grid)';
end

hdr.hopSequenceHex = sprintf('0x%03X', hdr.hopSequence);
hdr.headerCountEstimate = hdr.syncIndex + 1; % valid when this is Header #1

% Cross-check expected number of payload fragments / total hops.
baseBits = (hdr.payloadLength + 2)*8 + 6;
switch hdr.crCode
    case 0 % 5/6, integer arithmetic as used by the radio implementation
        codedBits = floor((baseBits*6 + 4)/5);
    case 1 % 2/3
        codedBits = floor(baseBits*3/2);
    case 2 % 1/2
        codedBits = baseBits*2;
    case 3 % 1/3
        codedBits = baseBits*3;
    otherwise
        codedBits = NaN;
end
hdr.payloadCodedBits = codedBits;
hdr.expectedPayloadHops = ceil(codedBits/48);
hdr.expectedTotalHops = hdr.expectedPayloadHops + hdr.headerCountEstimate;
end
