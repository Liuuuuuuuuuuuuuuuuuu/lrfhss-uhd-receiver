function [check, dbg] = compare_hop_sequence(hops, hdr, cfg)
%COMPARE_HOP_SEQUENCE Compare detected carrier frequencies to hop-sequence theory.
%
% A common RF offset is estimated with the median of observed-theoretical
% frequency error. The residual after removing that common offset tests the
% *relative hopping pattern*, independently of a small receiver/transmitter CFO.

numHops = height(hops);
[theory, info] = generate_lrfhss_hop_sequence(hdr, cfg, numHops);

observedHz = cfg.fc + hops.FreqOffset_Hz;
theoryHz = theory.TheoryRF_MHz * 1e6;
rawErrorHz = observedHz - theoryHz;
commonOffsetHz = median(rawErrorHz);
correctedTheoryHz = theoryHz + commonOffsetHz;
residualHz = observedHz - correctedTheoryHz;

rmseRawHz = sqrt(mean(rawErrorHz.^2));
rmseResidualHz = sqrt(mean(residualHz.^2));
maxAbsResidualHz = max(abs(residualHz));

if isfield(cfg, 'hopSequenceToleranceHz')
    toleranceHz = cfg.hopSequenceToleranceHz;
else
    toleranceHz = 1000;
end
matchPass = maxAbsResidualHz <= toleranceHz;

comparison = table(theory.Hop, theory.PRNGHop, hops.Type, observedHz/1e6, ...
    theoryHz/1e6, rawErrorHz, correctedTheoryHz/1e6, residualHz, ...
    'VariableNames', {'Hop','PRNGHop','Type','ObservedRF_MHz','TheoryRF_MHz', ...
    'RawError_Hz','TheoryPlusCommonOffset_MHz','Residual_Hz'});

check.table = comparison;
check.info = info;
check.commonOffsetHz = commonOffsetHz;
check.rmseRawHz = rmseRawHz;
check.rmseResidualHz = rmseResidualHz;
check.maxAbsResidualHz = maxAbsResidualHz;
check.toleranceHz = toleranceHz;
check.matchPass = matchPass;

% Extra exact cross-check for Header #1, whose frequency estimate is already
% exposed by decode_header1.
check.header1RawErrorHz = hdr.headerRFHz - theoryHz(1);
check.header1ResidualHz = hdr.headerRFHz - (theoryHz(1) + commonOffsetHz);

dbg.theory = theory;
dbg.observedHz = observedHz;
dbg.rawErrorHz = rawErrorHz;
dbg.correctedTheoryHz = correctedTheoryHz;
dbg.residualHz = residualHz;
end
