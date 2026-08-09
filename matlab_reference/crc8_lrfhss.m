function [crcByte, crcBits] = crc8_lrfhss(dataBits32)
%CRC8_LRFHSS LR-FHSS header CRC-8: poly 0x2F, init 0xFF, xorout 0x00.

if numel(dataBits32) ~= 32
    error('LR-FHSS header CRC expects exactly 32 data bits.');
end

crc = uint16(255);
poly = uint16(hex2dec('2F'));

for byteIdx = 1:4
    b = uint16(bits_to_uint(dataBits32((byteIdx-1)*8+1:byteIdx*8)));
    crc = bitxor(crc, b);
    for k = 1:8
        if bitand(crc, uint16(128)) ~= 0
            crc = bitxor(bitand(bitshift(crc,1), uint16(255)), poly);
        else
            crc = bitand(bitshift(crc,1), uint16(255));
        end
    end
end

crcByte = uint8(crc);
crcBits = zeros(1,8);
for k = 1:8
    crcBits(k) = bitget(crcByte, 9-k);
end
end
