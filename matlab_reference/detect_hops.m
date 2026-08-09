function [hops, dbg] = detect_hops(iq, cfg)
%DETECT_HOPS Detect LR-FHSS hops with a sliding FFT peak tracker.

N = cfg.detectorNfft;
step = cfg.detectorStep;
L = numel(iq);
starts = (1:step:(L-N+1)).';
numFrames = numel(starts);

n = (0:N-1).';
win = 0.5 - 0.5*cos(2*pi*n/(N-1)); % Hann, no toolbox needed

peakFreq = zeros(numFrames,1);
scoreDb = zeros(numFrames,1);

for k = 1:numFrames
    x = double(iq(starts(k):starts(k)+N-1)) .* win;
    X = fftshift(fft(x, N));
    P = abs(X).^2;
    [pmax, imax] = max(P);
    pnoise = median(P);
    peakFreq(k) = ((imax-1) - N/2) * cfg.fs / N;
    scoreDb(k) = 10*log10((pmax + eps) / (pnoise + eps));
end

times = ((starts-1) + N/2) / cfg.fs;
active = scoreDb > cfg.detectorScoreDb;

% Small median smoother, implemented without medfilt1.
peakFreqSmooth = peakFreq;
for k = 2:numFrames-1
    peakFreqSmooth(k) = median(peakFreq(k-1:k+1));
end

activeIdx = find(active);
if isempty(activeIdx)
    error('No LR-FHSS-like signal found. Lower cfg.detectorScoreDb if needed.');
end

% Split the active run whenever the narrowband carrier jumps in frequency.
seg = {};
current = activeIdx(1);
for ii = 2:numel(activeIdx)
    k = activeIdx(ii);
    prev = current(end);
    if (k-prev > 1) || (abs(peakFreqSmooth(k)-peakFreqSmooth(prev)) > cfg.hopChangeHz)
        seg{end+1} = current; %#ok<AGROW>
        current = k;
    else
        current(end+1) = k; %#ok<AGROW>
    end
end
seg{end+1} = current;

numHops = numel(seg);
startSec = zeros(numHops,1);
endSec = zeros(numHops,1);
freqHz = zeros(numHops,1);
score = zeros(numHops,1);
type = cell(numHops,1);

for h = 1:numHops
    idx = seg{h};
    freqHz(h) = median(peakFreq(idx));
    score(h) = median(scoreDb(idx));

    if h == 1
        startSec(h) = max(0, times(idx(1)) - N/(2*cfg.fs));
    else
        prevIdx = seg{h-1};
        startSec(h) = 0.5*(times(prevIdx(end)) + times(idx(1)));
    end

    if h == numHops
        endSec(h) = min(L/cfg.fs, times(idx(end)) + N/(2*cfg.fs));
    else
        nextIdx = seg{h+1};
        endSec(h) = 0.5*(times(idx(end)) + times(nextIdx(1)));
    end

    coarseDur = numel(idx) * step / cfg.fs;
    if coarseDur > cfg.headerClassifySec
        type{h} = 'Header';
    else
        type{h} = 'Payload';
    end
end

% The first/last edge has no neighboring carrier transition. Once classified,
% use the known LR-FHSS hop duration only for that outer edge refinement.
if strcmp(type{1}, 'Header')
    startSec(1) = max(0, endSec(1) - cfg.headerDuration);
end
if strcmp(type{end}, 'Payload')
    endSec(end) = min(L/cfg.fs, startSec(end) + cfg.payloadDuration);
end

durationMs = (endSec-startSec)*1e3;
rfMHz = (cfg.fc + freqHz)/1e6;
hopNo = (1:numHops).';

hops = table(hopNo, startSec, endSec, durationMs, freqHz, rfMHz, type, score, ...
    'VariableNames', {'Hop','Start_s','End_s','Duration_ms','FreqOffset_Hz','RF_MHz','Type','Score_dB'});

dbg.times = times;
dbg.peakFreq = peakFreq;
dbg.scoreDb = scoreDb;
dbg.active = active;
dbg.peakFreqSmooth = peakFreqSmooth;

if cfg.makePlots
    figure('Name','LR-FHSS hop detector');
    plot(times(active), (cfg.fc + peakFreq(active))/1e6, '.');
    xlabel('Time (s)'); ylabel('RF frequency (MHz)'); grid on;
    title(sprintf('Detected LR-FHSS carrier track (%d hops)', numHops));
end
end
