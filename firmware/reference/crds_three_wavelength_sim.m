function result = crds_three_wavelength_sim()
%CRDS_THREE_WAVELENGTH_SIM 三波长CRDS指数衰减信号与吸收系数仿真。
%
% 仿真流程：
%   1. 暂定3个波长，每个波长生成10条带噪指数衰减曲线；
%   2. 对30条曲线分别拟合 I(t) = I0*exp(-t/tau) + B；
%   3. 用每个拟合tau和标准空腔tau0计算lambda：
%          lambda = (1/c) * (1/tau - 1/tau0)
%      这里沿用“lambda”命名；其物理意义对应图中的吸收系数alpha；
%   4. 绘制全部模拟信号以及lambda-波长曲线。
%
% 直接运行：
%   result = crds_three_wavelength_sim();

close all;
clc;
rng(20260902, 'twister');

%% 1. 可修改参数
wavelength_nm = [1649.90, 1650.00, 1650.10];
nWavelength = numel(wavelength_nm);
nRepeat = 10;

c_mps = 299792458;             % 光速，m/s
tau0_us = 50.0;                % 标准空腔衰荡时间tau0，us
tau0_s = tau0_us * 1e-6;

% 为3个波长暂定真实吸收系数，中心波长吸收最强。
% 单位为cm^-1。后续可直接替换成实际标定值。
lambdaTrue_cm_inv = [0.15, 0.60, 0.25] * 1e-6;
lambdaTrue_m_inv = lambdaTrue_cm_inv * 100;

% 根据CRDS公式反算每个波长应有的真实tau。
tauTrue_s = 1 ./ (1/tau0_s + c_mps .* lambdaTrue_m_inv);
tauTrue_us = tauTrue_s * 1e6;

time_us = linspace(0, 160, 1200).';
time_s = time_us * 1e-6;

I0Mean = 1.0;                  % 初始强度
baselineMean = 0.015;          % 直流背景B
noiseStd = 0.008;              % 高斯噪声标准差
tauRepeatJitter = 0.018;       % 同波长重复测量tau抖动，1.8%
amplitudeJitter = 0.025;       % 初始光强抖动，2.5%
baselineJitter = 0.002;

%% 2. 生成“采集信号”，并逐条拟合tau
nSample = numel(time_s);
signals = zeros(nSample, nRepeat, nWavelength);
tauGenerated_s = zeros(nRepeat, nWavelength);
tauFitted_s = zeros(nRepeat, nWavelength);
fitR2 = zeros(nRepeat, nWavelength);

for w = 1:nWavelength
    for k = 1:nRepeat
        tauThis_s = tauTrue_s(w) * (1 + tauRepeatJitter * randn());
        I0This = I0Mean * (1 + amplitudeJitter * randn());
        baselineThis = baselineMean + baselineJitter * randn();

        idealSignal = I0This * exp(-time_s / tauThis_s) + baselineThis;
        acquiredSignal = idealSignal + noiseStd * randn(size(time_s));

        signals(:, k, w) = acquiredSignal;
        tauGenerated_s(k, w) = tauThis_s;

        fitResult = fitSingleDecay(time_s, acquiredSignal, tau0_s);
        tauFitted_s(k, w) = fitResult.tau_s;
        fitR2(k, w) = fitResult.r2;
    end
end

%% 3. 每个拟合tau与标准tau0计算lambda(alpha)
lambda_m_inv = (1/c_mps) .* (1 ./ tauFitted_s - 1/tau0_s);
lambda_cm_inv = lambda_m_inv / 100;

lambdaMean_cm_inv = mean(lambda_cm_inv, 1);
lambdaStd_cm_inv = std(lambda_cm_inv, 0, 1);
tauMean_us = mean(tauFitted_s, 1) * 1e6;
tauStd_us = std(tauFitted_s, 0, 1) * 1e6;

%% 4. 绘制3个波长各10条指数衰减信号
signalFig = figure('Color', 'w', 'Name', 'Simulated CRDS signals', ...
    'Position', [80, 100, 1380, 430]);
tiledlayout(1, nWavelength, 'TileSpacing', 'compact', 'Padding', 'compact');

for w = 1:nWavelength
    nexttile;
    plot(time_us, squeeze(signals(:, :, w)), ...
        'Color', [0.72, 0.77, 0.86], 'LineWidth', 0.65);
    hold on;
    meanSignal = mean(signals(:, :, w), 2);
    plot(time_us, meanSignal, 'b-', 'LineWidth', 2.0);
    yline(1/exp(1), 'k--', '1/e', 'LabelHorizontalAlignment', 'left');
    xlabel('Time / \mus');
    ylabel('Intensity / a.u.');
    title(sprintf('%.2f nm: 10 traces', wavelength_nm(w)));
    grid on;
    xlim([time_us(1), time_us(end)]);
end
sgtitle('Three wavelengths: simulated exponential ring-down signals');

%% 5. 绘制lambda曲线：散点为每次测量，连线为10次均值
lambdaFig = figure('Color', 'w', 'Name', 'Lambda curve', ...
    'Position', [210, 180, 900, 610]);
hold on;

jitterWidth_nm = 0.006;
for w = 1:nWavelength
    xJitter = wavelength_nm(w) + jitterWidth_nm * randn(nRepeat, 1);
    scatter(xJitter, lambda_cm_inv(:, w), 36, ...
        [0.55, 0.68, 0.88], 'filled', ...
        'MarkerFaceAlpha', 0.65, 'HandleVisibility', 'off');
end

errorbar(wavelength_nm, lambdaMean_cm_inv, lambdaStd_cm_inv, ...
    '-o', 'Color', [0.05, 0.30, 0.72], 'MarkerFaceColor', ...
    [0.05, 0.30, 0.72], 'LineWidth', 1.8, 'MarkerSize', 7, ...
    'DisplayName', 'Fitted mean \pm 1\sigma');
plot(wavelength_nm, lambdaTrue_cm_inv, 'r--s', 'LineWidth', 1.5, ...
    'MarkerFaceColor', 'r', 'DisplayName', 'Simulation truth');

xlabel('Wavelength / nm');
ylabel('\lambda (absorption coefficient) / cm^{-1}');
title(sprintf(['\\lambda = (1/c)(1/\\tau - 1/\\tau_0),  ' ...
    '\\tau_0 = %.1f \\mus'], tau0_us));
grid on;
legend('Location', 'best');
xlim([min(wavelength_nm)-0.04, max(wavelength_nm)+0.04]);

%% 6. 输出计算结果
fprintf('\nStandard empty-cavity tau0 = %.4f us\n', tau0_us);
fprintf('---------------------------------------------------------------\n');
fprintf('Wavelength/nm   tau mean/us   tau std/us   lambda mean/cm^-1\n');
for w = 1:nWavelength
    fprintf('%10.2f      %9.4f     %8.4f      %.6e\n', ...
        wavelength_nm(w), tauMean_us(w), tauStd_us(w), ...
        lambdaMean_cm_inv(w));
end

% 每次拟合结果表：按波长分组，每个波长10行。
wavelengthColumn = repelem(wavelength_nm(:), nRepeat, 1);
repeatColumn = repmat((1:nRepeat).', nWavelength, 1);
tauGenerated_usColumn = tauGenerated_s(:) * 1e6;
tauFitted_usColumn = tauFitted_s(:) * 1e6;
r2Column = fitR2(:);
lambdaColumn = lambda_cm_inv(:);

detailTable = table(wavelengthColumn, repeatColumn, ...
    tauGenerated_usColumn, tauFitted_usColumn, r2Column, lambdaColumn, ...
    'VariableNames', {'Wavelength_nm', 'Repeat', 'GeneratedTau_us', ...
    'FittedTau_us', 'R2', 'Lambda_cm_inv'});

summaryTable = table(wavelength_nm(:), tauTrue_us(:), tauMean_us(:), ...
    tauStd_us(:), lambdaTrue_cm_inv(:), lambdaMean_cm_inv(:), ...
    lambdaStd_cm_inv(:), 'VariableNames', {'Wavelength_nm', ...
    'TrueTau_us', 'MeanFittedTau_us', 'StdFittedTau_us', ...
    'TrueLambda_cm_inv', 'MeanLambda_cm_inv', 'StdLambda_cm_inv'});

%% 7. 保存图像和表格
rootDir = fileparts(mfilename('fullpath'));
outputDir = fullfile(rootDir, 'crds_simple_output');
if ~exist(outputDir, 'dir')
    mkdir(outputDir);
end

writetable(detailTable, fullfile(outputDir, 'all_30_fits.csv'));
writetable(summaryTable, fullfile(outputDir, 'three_wavelength_summary.csv'));
saveFigure(signalFig, fullfile(outputDir, 'simulated_decay_signals.png'));
saveFigure(lambdaFig, fullfile(outputDir, 'lambda_curve.png'));
save(fullfile(outputDir, 'crds_simulation_data.mat'), ...
    'wavelength_nm', 'tau0_us', 'time_us', 'signals', ...
    'tauGenerated_s', 'tauFitted_s', 'fitR2', 'lambda_cm_inv', ...
    'detailTable', 'summaryTable');

fprintf('\nFiles saved to: %s\n\n', outputDir);

result = struct();
result.wavelength_nm = wavelength_nm;
result.tau0_us = tau0_us;
result.time_us = time_us;
result.signals = signals;
result.tauGenerated_us = tauGenerated_s * 1e6;
result.tauFitted_us = tauFitted_s * 1e6;
result.fitR2 = fitR2;
result.lambda_cm_inv = lambda_cm_inv;
result.summary = summaryTable;
result.outputDir = outputDir;
end


function fitResult = fitSingleDecay(time_s, signal, tauGuess_s)
% 使用基础MATLAB的fminsearch完成三参数非线性指数拟合，不需要工具箱。
time_s = double(time_s(:));
signal = double(signal(:));

tailCount = max(20, round(0.12 * numel(signal)));
baseline0 = median(signal(end-tailCount+1:end));
amplitude0 = max(signal(1) - baseline0, eps);

% 对A和tau取对数，保证拟合结果始终为正。
p0 = [log(amplitude0), log(tauGuess_s), baseline0];
signalScale = max(max(signal) - min(signal), eps);
model = @(p) exp(p(1)) .* exp(-time_s ./ exp(p(2))) + p(3);
loss = @(p) mean(((signal - model(p)) ./ signalScale).^2);

options = optimset('Display', 'off', 'MaxIter', 500, ...
    'MaxFunEvals', 1800, 'TolX', 1e-12, 'TolFun', 1e-13);
[p, ~, exitFlag] = fminsearch(loss, p0, options);

fittedSignal = model(p);
residual = signal - fittedSignal;
sse = sum(residual.^2);
sst = sum((signal - mean(signal)).^2);

fitResult.amplitude = exp(p(1));
fitResult.tau_s = exp(p(2));
fitResult.baseline = p(3);
fitResult.r2 = 1 - sse / max(sst, eps);
fitResult.exitFlag = exitFlag;
fitResult.fittedSignal = fittedSignal;
end


function saveFigure(fig, filePath)
try
    exportgraphics(fig, filePath, 'Resolution', 180);
catch
    saveas(fig, filePath);
end
end
