function payload = dewhiten_payload(whitened)
%DEWHITEN_PAYLOAD Undo the LR-FHSS payload whitening/nibble swap.

whitened = uint8(whitened(:).');
payload = zeros(size(whitened),'uint8');
lfsr = uint8(hex2dec('FF'));

for k = 1:numel(whitened)
    w = whitened(k);
    u = bitor(bitshift(bitand(w,uint8(15)),4), ...
              bitshift(bitand(w,uint8(240)),-4));
    payload(k) = bitxor(u,lfsr);

    newBit = bitxor(bitxor(bitget(lfsr,8),bitget(lfsr,6)), ...
                    bitxor(bitget(lfsr,5),bitget(lfsr,4)));
    lfsr = bitor(bitshift(lfsr,1),uint8(newBit));
end
end
