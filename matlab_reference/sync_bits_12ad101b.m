function bits = sync_bits_12ad101b(syncWord)
%SYNC_BITS_12AD101B Bit sequence seen by this GMSK discriminator.
%
% The configured LR-FHSS sync is 0x12AD101B. In the captured stream used
% here, the demodulated hard-bit sequence is byte-little-endian while each
% byte is represented MSB first: 1B 10 AD 12.

bytes = zeros(1,4,'uint8');
for k = 1:4
    bytes(k) = uint8(bitand(bitshift(syncWord, -8*(k-1)), uint32(255)));
end

bits = zeros(1,32);
pos = 1;
for k = 1:4
    for b = 7:-1:0
        bits(pos) = bitget(bytes(k), b+1);
        pos = pos + 1;
    end
end
end
