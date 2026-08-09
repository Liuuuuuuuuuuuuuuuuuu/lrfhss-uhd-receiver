function cfg = lrfhss_config()
%LRFHSS_CONFIG Configuration for g20.fh200.ch0 LR-FHSS decoding.

cfg.iqFile = 'D:\lrfhss_engineering\raw\g20.fh201.ch1';
cfg.fs = 2.5e6;
cfg.fc = 923.2e6;
cfg.iqFormat = 'cf32_le';

% LR-FHSS GMSK physical layer
cfg.bitRate = 488.28125;            % bit/s, exactly 2.5e6 / 5120
cfg.samplesPerBit = cfg.fs / cfg.bitRate;
cfg.headerBits = 114;               % 2 guard + 40 coded + 32 sync + 40 coded
cfg.payloadFragmentBits = 50;       % 2 guard + 48 coded payload bits
cfg.headerDuration = cfg.headerBits / cfg.bitRate;
cfg.payloadDuration = cfg.payloadFragmentBits / cfg.bitRate;
cfg.syncWord = uint32(hex2dec('12AD101B'));
cfg.gatewaySyncWord = uint32(hex2dec('2C0F7995')); % common LR-FHSS gateway representation

% Hop detector
cfg.expectedHops = 10;
cfg.detectorNfft = 32768;
cfg.detectorStep = 8192;
cfg.detectorScoreDb = 35;
cfg.hopChangeHz = 10e3;
cfg.headerClassifySec = 0.16;

% Header demod / timing recovery
cfg.headerPadSec = 0.030;
cfg.demodSps = 16;
cfg.maxSyncBitErrors = 4;
cfg.minSyncCorrelation = 0.35;
cfg.payloadPadSec = 0.010;
cfg.payloadTimingSearchSamples = 8; % at cfg.demodSps samples/bit
cfg.syncPhysicalStartBit = 43;      % MATLAB 1-based: guard(1:2), coded(3:42), sync(43:74)

cfg.hopSequenceToleranceHz = 1000; % residual tolerance after common CFO removal

cfg.makePlots = true;
end
