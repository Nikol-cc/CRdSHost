// 参数页：采集卡、采集、预处理、拟合报警、物理常量、仿真、存储、报警（规格书 3.2-1、3.2-3、3.4、3.11-3）
// 所有控件按 key 注册，整页参数可以存成 JSON 模板一键调取（规格书 3.4-2）
#pragma once

#include "acq/DigitizerFactory.h"
#include "acq/SimModel.h"
#include "engine/AlarmFeed.h"
#include "engine/CrdsEngine.h"

#include <QJsonObject>
#include <QMap>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLineEdit;
class QPushButton;
class QSpinBox;

class ParamPage : public QWidget {
    Q_OBJECT
public:
    explicit ParamPage(QWidget *parent = nullptr);

    crds::DigitizerChoice digitizerChoice() const;
    crds::AcqConfig acqConfig() const;
    crds::ProcParams procParams() const;
    crds::SimParams simParams() const;
    QString dataRoot() const;
    QString sampleId() const;
    crds::RecordingOptions recordingOptions() const;  // 原始波形 TDMS 模式与单文件上限（开始录制时生效）
    // 报警设置（S2.8b-2a）：SNR 门限取“拟合与报警”里的 SNR 报警阈值；点“应用参数”时生效
    crds::alarm::Config alarmConfig() const;
    crds::alarm::ConcSource alarmConcSource() const;

    // 空腔标定后回填（或清零），同时记下标定所用采集卡的标识（crds::calibrationKeyOf）；τ0 = 0 时标识清空
    void setTau0us(double tau0_us, const QString &calibrationKey);
    // 参数页 τ0 是在哪张采集卡上标定的；空 = 来源不明（旧版本保存、序列号留空且未打开过）
    QString tau0CalibrationKey() const;
    // 工作台告知当前实际打开的采集卡（选择 + 按实际卡算的标识）。手动修改 τ0 时，
    // 若参数页所选就是这张卡，τ0 记在实际卡名下（序列号留空时也能确定是哪张卡）
    void setOpenedDigitizer(const crds::DigitizerChoice &choice, const QString &calibrationKey);

    QJsonObject toJson() const;
    void fromJson(const QJsonObject &o);
    void saveSettings() const;   // 存到 QSettings，下次启动恢复
    void loadSettings();

signals:
    void applyRequested();
    void simParamsChanged();      // 仿真参数（含故障注入）改动后立即生效
    void listDevicesRequested();  // 点了“查找设备”

private:
    QDoubleSpinBox *dbl(QFormLayout *f, const QString &key, const QString &label, double lo, double hi, double val,
                        int decimals, const QString &suffix = QString());
    QSpinBox *integer(QFormLayout *f, const QString &key, const QString &label, int lo, int hi, int val,
                      const QString &suffix = QString());
    QCheckBox *check(QFormLayout *f, const QString &key, const QString &label, bool val);
    QLineEdit *sciEdit(QFormLayout *f, const QString &key, const QString &label, double val);
    double sci(const QString &key) const;
    double d(const QString &key) const;
    int i(const QString &key) const;
    bool b(const QString &key) const;

    void saveTemplate();
    void loadTemplate();
    void updateDeviceWidgets();  // 仿真卡时禁用序列号、查找设备等 NI 专用控件
    QString manualTau0Key() const;  // 手动输入的 τ0 归属哪张采集卡

    QMap<QString, QWidget *> m_fields;
    QComboBox *m_devKind = nullptr;
    QLineEdit *m_devSerial = nullptr;
    QPushButton *m_findDev = nullptr;  // “查找设备”：仅 NI 卡可用
    QCheckBox *m_devTtlWave = nullptr;
    QComboBox *m_edge = nullptr;
    QDoubleSpinBox *m_tau0 = nullptr;
    QLineEdit *m_tau0Key = nullptr;  // 隐藏：τ0 所属采集卡的标识，随参数保存
    QLineEdit *m_root = nullptr;
    QLineEdit *m_sample = nullptr;
    QComboBox *m_rawTdms = nullptr;  // 原始波形 TDMS：下标与 crds::RawTdmsMode 一致
    QComboBox *m_alarmConc = nullptr;  // 浓度报警用哪个浓度：下标与 crds::alarm::ConcSource 一致
    crds::DigitizerChoice m_openedChoice;  // 当前实际打开的采集卡（工作台告知）
    QString m_openedKey;                   // 它的实际标识；空 = 未知
};
