function result = crds_fpga_reference()
%CRDS_FPGA_REFERENCE 用同一批预置数据核对 MATLAB 与 FPGA 定点结果。
% 模型、参数定义和 fminsearch 流程与 crds_three_wavelength_sim.m 一致。

rootDir = fileparts(fileparts(mfilename('fullpath')));
vectorDir = fullfile(rootDir, 'vectors');
nSample = 1200;
nTrace = 30;
qScale = 2^20;
tau0_us = 50.0;
c_mps = 299792458;

sampleWord = readHexSigned32(fullfile(vectorDir, 'samples_q20.mem'));
samples = reshape(double(sampleWord) / qScale, nSample, nTrace);
time_us = linspace(0, 160, nSample).';

tauMatlab_us = zeros(nTrace, 1);
lambdaMatlab_cm = zeros(nTrace, 1);
for k = 1:nTrace
    signal = samples(:, k);
    tailCount = max(20, round(0.12 * numel(signal)));
    baseline0 = median(signal(end-tailCount+1:end));
    amplitude0 = max(signal(1) - baseline0, eps);
    p0 = [log(amplitude0), log(tau0_us), baseline0];
    model = @(p) exp(p(1)) .* exp(-time_us ./ exp(p(2))) + p(3);
    signalScale = max(max(signal) - min(signal), eps);
    loss = @(p) mean(((signal - model(p)) ./ signalScale).^2);
    options = optimset('Display', 'off', 'MaxIter', 500, ...
        'MaxFunEvals', 1800, 'TolX', 1e-12, 'TolFun', 1e-13);
    p = fminsearch(loss, p0, options);
    tauMatlab_us(k) = exp(p(2));
    lambdaMatlab_cm(k) = (1e6/tauMatlab_us(k) - 1e6/tau0_us) / (c_mps*100);
end

fixedTable = readtable(fullfile(vectorDir, 'trace_results.csv'));
fixedTable.MatlabTau_us = tauMatlab_us;
fixedTable.MatlabLambda_cm_inv = lambdaMatlab_cm;
fixedTable.FixedMinusMatlabTau_ns = ...
    (fixedTable.fixed_tau_us - tauMatlab_us) * 1e3;
fixedTable.FixedMinusMatlabLambda_cm_inv = ...
    fixedTable.fixed_lambda_cm_inv - lambdaMatlab_cm;

outFile = fullfile(vectorDir, 'matlab_vs_fpga.csv');
writetable(fixedTable, outFile);

figure('Color', 'w');
wavelengths = unique(fixedTable.wavelength_nm, 'stable');
meanMatlab = zeros(size(wavelengths));
meanFixed = zeros(size(wavelengths));
for w = 1:numel(wavelengths)
    select = fixedTable.wavelength_nm == wavelengths(w);
    meanMatlab(w) = mean(lambdaMatlab_cm(select));
    meanFixed(w) = mean(fixedTable.fixed_lambda_cm_inv(select));
end
plot(wavelengths, meanMatlab, '-o', 'LineWidth', 1.8); hold on;
plot(wavelengths, meanFixed, '--s', 'LineWidth', 1.8);
grid on;
xlabel('Wavelength / nm');
ylabel('\lambda / cm^{-1}');
legend('MATLAB fminsearch', 'FPGA Q12.20 reference', 'Location', 'best');
title('CRDS MATLAB versus FPGA fixed-point result');

fprintf('Comparison written to %s\n', outFile);
fprintf('Maximum |tau fixed - MATLAB| = %.3f ns\n', ...
    max(abs(fixedTable.FixedMinusMatlabTau_ns)));
fprintf('Maximum |lambda fixed - MATLAB| = %.3e cm^-1\n', ...
    max(abs(fixedTable.FixedMinusMatlabLambda_cm_inv)));

result = fixedTable;
end


function values = readHexSigned32(filePath)
fid = fopen(filePath, 'r');
assert(fid >= 0, 'Cannot open %s', filePath);
cleaner = onCleanup(@() fclose(fid)); %#ok<NASGU>
words = textscan(fid, '%s');
u = uint32(hex2dec(words{1}));
values = typecast(u, 'int32');
values = values(:);
end
