function value = bits_to_uint(bits)
%BITS_TO_UINT Convert an MSB-first bit vector to uint32.
value = uint32(0);
for k = 1:numel(bits)
    value = bitshift(value, 1) + uint32(bits(k) ~= 0);
end
end
