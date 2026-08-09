function bytes = bits_to_bytes_msb(bits)
%BITS_TO_BYTES_MSB Convert an MSB-first bit vector to uint8 bytes.

bits = double(bits(:).');
if mod(numel(bits),8) ~= 0
    error('Bit count must be a multiple of 8.');
end

bytes = zeros(1,numel(bits)/8,'uint8');
for k = 1:numel(bytes)
    v = uint8(0);
    for b = 1:8
        v = bitor(bitshift(v,1), uint8(bits((k-1)*8+b) ~= 0));
    end
    bytes(k) = v;
end
end
