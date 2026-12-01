// 参数页：采集卡、采集、预处理、拟合报警、物理常量、仿真、存储（规格书 3.2-1、3.2-3、3.4）
// 所有控件按 key 注册，整页参数可以存成 JSON 模板一键调取（规格书 3.4-2）
#pragma once

#include "acq/DigitizerFactory.h"
#include "acq/SimModel.h"
#include "engine/CrdsEngine.h"

#include <QJsonObject>
#include <QMap>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLineEdit;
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

    // 空腔标定后回填（或清零），同时记下标定所用采集卡的标识（crds::calibrationKey）；τ0 = 0 时标识清空
    void setTau0us(double tau0_us, const QString &calibrationKey);
    // 参数页 τ0 是在哪张采集卡上标定的；空 = 来源不明（旧版本保存）
    QString tau0CalibrationKey() const;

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
    void updateDeviceWidgets();  // 仿真卡时禁用序列号等 NI 专用控件

    QMap<QString, QWidget *> m_fields;
    QComboBox *m_devKind = nullptr;
    QLineEdit *m_devSerial = nullptr;
    QCheckBox *m_devTtlWave = nullptr;
    QComboBox *m_edge = nullptr;
    QDoubleSpinBox *m_tau0 = nullptr;
    QLineEdit *m_tau0Key = nullptr;  // 隐藏：τ0 所属采集卡的标识，随参数保存
    QLineEdit *m_root = nullptr;
    QLineEdit *m_sample = nullptr;
};
