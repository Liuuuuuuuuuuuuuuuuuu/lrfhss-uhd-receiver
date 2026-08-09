function result = viterbi_payload(codedSoft, knownMask)
%VITERBI_PAYLOAD Soft-input rate-1/3 Viterbi for LR-FHSS payload.
% The payload encoder starts in state 0 and appends six zero tail bits,
% therefore the decoder also forces final state 0. Punctured positions are
% represented by knownMask=false and contribute no branch metric.

codedSoft = double(codedSoft(:).');
knownMask = logical(knownMask(:).');
if numel(codedSoft) ~= numel(knownMask)
    error('codedSoft and knownMask must have the same length.');
end
if mod(numel(codedSoft),3) ~= 0
    error('Rate-1/3 coded length must be a multiple of 3.');
end

numBits = numel(codedSoft)/3;
soft = reshape(codedSoft,3,[]).';
known = reshape(knownMask,3,[]).';

scale = median(abs(codedSoft(knownMask)));
if ~isfinite(scale) || scale < 1e-12
    scale = 1;
end
soft = soft/scale;
soft = min(max(soft,-4),4);

numStates = 64;
INF = 1e30;
cost = INF*ones(numStates,1);
cost(1) = 0; % encoder starts in state 0
prevState = zeros(numBits,numStates,'uint8');
prevBit = zeros(numBits,numStates,'uint8');

for i = 1:numBits
    newCost = INF*ones(numStates,1);
    km = known(i,:);
    rx = soft(i,:);

    for state = 0:63
        oldCost = cost(state+1);
        if oldCost >= INF/2
            continue;
        end

        for inBit = 0:1
            nextState = mod(2*state + inBit,64);
            expectedBits = conv13_output_bits(state,inBit);
            expectedSoft = 2*double(expectedBits)-1;
            d = rx(km)-expectedSoft(km);
            branchCost = sum(d.^2);
            candidateCost = oldCost + branchCost;

            if candidateCost < newCost(nextState+1)
                newCost(nextState+1) = candidateCost;
                prevState(i,nextState+1) = uint8(state);
                prevBit(i,nextState+1) = uint8(inBit);
            end
        end
    end
    cost = newCost;
end

% Six zero tail bits terminate the rate-1/3 encoder in state 0.
finalState = 0;
if cost(finalState+1) >= INF/2
    error('Payload Viterbi could not reach state 0.');
end

bits = zeros(1,numBits);
state = finalState;
for i = numBits:-1:1
    bits(i) = double(prevBit(i,state+1));
    state = double(prevState(i,state+1));
end

result.bits = bits;
result.cost = cost(finalState+1);
result.finalState = finalState;
result.tracebackStartState = state;
tailStart = max(1,numel(bits)-5);
result.tailBits = bits(tailStart:end);
result.tailZeroPass = numel(result.tailBits)==6 && all(result.tailBits==0);
result.scale = scale;
end

function outBits = conv13_output_bits(state,inBit)
% Same 64-state convolutional code used by the Semtech/RadioLib LR-FHSS
% payload encoder. Register bit 0 is the new input bit, followed by the six
% state bits. Generator masks are 0x6D, 0x4F, 0x57 in this register order.
reg = uint8(inBit + bitshift(state,1));
masks = uint8([hex2dec('6D') hex2dec('4F') hex2dec('57')]);
outBits = zeros(1,3);
for g = 1:3
    v = bitand(reg,masks(g));
    p = 0;
    for b = 1:7
        p = bitxor(p,bitget(v,b));
    end
    outBits(g) = p;
end
end
