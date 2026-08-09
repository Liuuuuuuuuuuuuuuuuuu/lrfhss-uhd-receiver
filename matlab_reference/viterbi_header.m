function result = viterbi_header(codedSoft)
%VITERBI_HEADER Soft-input tail-biting Viterbi for LR-FHSS header rate 1/2 code.

codedSoft = double(codedSoft(:).');
if numel(codedSoft) ~= 80
    error('Header Viterbi expects 80 coded soft bits.');
end

soft = reshape(codedSoft, 2, []).'; % 40 x 2
scale = median(abs(codedSoft));
if ~isfinite(scale) || scale < 1e-9
    scale = 1;
end
soft = soft / scale;
soft = min(max(soft, -3), 3);

% State/input -> next state and 2-bit output. State numbers are 0..15.
nextStates = zeros(16,2);
for s = 0:15
    nextStates(s+1,:) = [2*mod(s,8), 2*mod(s,8)+1];
end

outputs = [ ...
    0 3; 1 2; 2 1; 3 0; 2 1; 3 0; 0 3; 1 2; ...
    3 0; 2 1; 1 2; 0 3; 1 2; 0 3; 3 0; 2 1];

bestFound = false;
bestBits = zeros(1,40);
bestCost = inf;
bestState = 0;
bestCrc = false;

for startState = 0:15
    cost = inf(16,1);
    cost(startState+1) = 0;
    paths = zeros(16,40,'uint8');

    for i = 1:40
        newCost = inf(16,1);
        newPaths = zeros(16,40,'uint8');
        rx = soft(i,:);

        for s = 0:15
            if ~isfinite(cost(s+1)), continue; end
            for inBit = 0:1
                ns = nextStates(s+1,inBit+1);
                outVal = outputs(s+1,inBit+1);
                expectedBits = [bitget(uint8(outVal),2), bitget(uint8(outVal),1)];
                expectedSoft = 2*double(expectedBits)-1;
                branchCost = sum((rx-expectedSoft).^2);
                newVal = cost(s+1) + branchCost;

                if newVal < newCost(ns+1)
                    newCost(ns+1) = newVal;
                    if i > 1
                        newPaths(ns+1,1:i-1) = paths(s+1,1:i-1);
                    end
                    newPaths(ns+1,i) = uint8(inBit);
                end
            end
        end

        cost = newCost;
        paths = newPaths;
    end

    % Tail-biting: end state must equal the assumed starting state.
    bits = double(paths(startState+1,:));
    thisCost = cost(startState+1);
    [~, crcBits] = crc8_lrfhss(bits(1:32));
    crcPass = isequal(crcBits, bits(33:40));

    if ~bestFound || ...
       (crcPass && ~bestCrc) || ...
       (crcPass == bestCrc && thisCost < bestCost)
        bestFound = true;
        bestBits = bits;
        bestCost = thisCost;
        bestState = startState;
        bestCrc = crcPass;
    end
end

result.bits = bestBits;
result.cost = bestCost;
result.state = bestState;
result.crcPass = bestCrc;
[result.crcCalculated, result.crcCalculatedBits] = crc8_lrfhss(bestBits(1:32));
result.crcReceived = uint8(bits_to_uint(bestBits(33:40)));
end
