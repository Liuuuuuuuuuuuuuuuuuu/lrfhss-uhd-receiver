function crcOut = crc16_lrfhss(data)
%CRC16_LRFHSS LR-FHSS payload CRC-16: poly 0x755B, init 0xFFFF.
% CRC is calculated over the whitened payload bytes.

data = uint8(data(:).');
crc = uint32(hex2dec('FFFF'));
poly = uint32(hex2dec('755B'));

for k = 1:numel(data)
    crc = bitxor(crc, bitshift(uint32(data(k)),8));
    for b = 1:8 %#ok<NASGU>
        if bitand(crc,uint32(hex2dec('8000'))) ~= 0
            crc = bitxor(bitshift(crc,1),poly);
        else
            crc = bitshift(crc,1);
        end
        crc = bitand(crc,uint32(hex2dec('FFFF')));
    end
end
crcOut = uint16(crc);
end
