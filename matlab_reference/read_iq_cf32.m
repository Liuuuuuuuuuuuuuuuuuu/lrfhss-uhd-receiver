function [iq, meta] = read_iq_cf32(filename, cfg)
%READ_IQ_CF32 Read little-endian interleaved float32 I/Q.

fid = fopen(filename, 'rb', 'ieee-le');
if fid < 0
    error('Cannot open IQ file: %s', filename);
end
cleanupObj = onCleanup(@() fclose(fid)); %#ok<NASGU>
raw = fread(fid, inf, 'single=>single');

if mod(numel(raw), 2) ~= 0
    error('IQ file has an odd number of float32 values.');
end

iq = complex(raw(1:2:end), raw(2:2:end));
iq = iq(:);

meta.complexSamples = numel(iq);
meta.durationSec = numel(iq) / cfg.fs;
meta.bytes = numel(raw) * 4;
end
